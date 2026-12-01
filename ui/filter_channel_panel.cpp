#include "filter_channel_panel.hpp"
#include "camera_settings_persistence.hpp"
#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>
#include <stdexcept>

namespace planetcapture::ui {
namespace {
QString profileKey(const QString& camera) { return cameraPreferenceGroup(camera) + "/filterChannelsV1"; }
QString formatName(int value) {
    switch (static_cast<PixelFormat>(value)) {
    case PixelFormat::Raw8: return "RAW8"; case PixelFormat::Raw16: return "RAW16";
    case PixelFormat::Mono8: return "MONO8"; case PixelFormat::Mono16: return "MONO16";
    case PixelFormat::Rgb24: return "RGB24"; case PixelFormat::Bgr24: return "BGR24";
    }
    return {};
}
}
FilterChannelPanel::FilterChannelPanel(QWidget* parent) : QWidget(parent) {
    setObjectName("filterChannelParametersPanel");
    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(tr("各滤镜独立记忆相机图像/SDK参数和绝对电调焦位置。手动调整自动保存；切换先等待设备到位。未记录的通道沿用当前相机参数。"), this);
    hint->setWordWrap(true); layout->addWidget(hint);
    focuser_ = new QComboBox(this); focuser_->setObjectName("channelFocuserSelector");
    focuser_->addItem(tr("不记录/不移动电调焦"), 0); layout->addWidget(focuser_);
    table_ = new QTableWidget(this); table_->setObjectName("filterChannelParametersTable");
    table_->setColumnCount(10);
    table_->setHorizontalHeaderLabels({tr("滤镜"),tr("曝光 ms"),tr("增益"),tr("FPS"),tr("格式"),tr("合并"),tr("ROI 宽×高+X+Y"),tr("调焦实例"),tr("调焦位置"),tr("SDK参数 JSON")});
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table_, 1);
    auto* remember = new QPushButton(tr("记录当前通道参数"), this);
    remember->setObjectName("rememberFilterChannel"); layout->addWidget(remember);
    auto* editSdk=new QPushButton(tr("编辑选中通道的其他相机参数…"),this);
    editSdk->setObjectName("editChannelSdkParameters");layout->addWidget(editSdk);
    connect(editSdk,&QPushButton::clicked,this,[this]{editSdkControls();});
    status_ = new QLabel(this); status_->setWordWrap(true); layout->addWidget(status_);
    connect(remember,&QPushButton::clicked,this,[this]{rememberCurrent();});
    connect(table_,&QTableWidget::cellChanged,this,[this](int row,int col){edited(row,col);});
    connect(focuser_,&QComboBox::currentIndexChanged,this,[this]{
        if(applying_||rebuilding_||currentChannel_.isEmpty())return;
        auto p=profiles_.value(currentChannel_).toObject();if(p.isEmpty())return;
        const int id=focuser_->currentData().toInt();if(p["focuser"].toInt()!=id)p.remove("focus");
        p.insert("focuser",id);profiles_.insert(currentChannel_,p);save();rebuildTable();
    });
    auto* timer = new QTimer(this); timer->setInterval(1000);
    connect(timer,&QTimer::timeout,this,[this]{pollDevices();}); timer->start();
}
void FilterChannelPanel::setCamera(ICameraDriver* camera, QString key) {
    if (camera_ == camera && cameraKey_ == key) return;
    rememberCurrent();
    ++generation_; applying_ = false; polling_ = false; focusPolling_ = false; currentApplied_ = false; pendingApply_ = false;
    table_->setEnabled(true); camera_ = camera; cameraKey_ = std::move(key);
    profiles_ = QJsonDocument::fromJson(QSettings{}.value(profileKey(cameraKey_)).toByteArray()).object();
    currentChannel_.clear();
    const auto remembered=QSettings{}.value(cameraPreferenceGroup(cameraKey_)+"/lastFilterChannel").toString();
    if(!cameraKey_.isEmpty()&&!remembered.isEmpty()&&channelChanged_)channelChanged_(remembered,filterNames_);
    rebuildTable();
}
void FilterChannelPanel::setApplyHandler(std::function<CameraSettings(const CameraSettings&)> handler) { apply_ = std::move(handler); }
void FilterChannelPanel::setApplyAllowed(std::function<bool()> handler) { allowed_ = std::move(handler); }
void FilterChannelPanel::setDeviceProviders(std::function<std::shared_ptr<AscomDeviceSession>()> wheel,
    std::function<QHash<int,std::shared_ptr<AscomDeviceSession>>()> focusers) { wheel_=std::move(wheel); focusers_=std::move(focusers); }
void FilterChannelPanel::setChannelChangedHandler(std::function<void(const QString&,const QStringList&)> handler) { channelChanged_=std::move(handler); }
QJsonObject FilterChannelPanel::channelProfile(const QString& name) const { return profiles_.value(name).toObject(); }
QJsonObject FilterChannelPanel::snapshot() const {
    if (!camera_ || !camera_->isConnected()) return {};
    const auto s = camera_->settings();
    QJsonObject controls;
    for (const auto& d : camera_->cameraControls()) {
        if (!d.writable || d.momentary) continue;
        try { const auto v=camera_->cameraControl(d.id); controls.insert(QString::fromStdString(d.key),QJsonObject{{"value",static_cast<qint64>(v.value)},{"auto",v.automatic}}); } catch (...) {}
    }
    auto p = profiles_.value(currentChannel_).toObject();
    p.insert("exposure",static_cast<qint64>(s.exposureMicroseconds)); p.insert("gain",static_cast<qint64>(s.gain));
    p.insert("fps",s.requestedFramesPerSecond); p.insert("format",static_cast<int>(s.pixelFormat)); p.insert("bin",static_cast<int>(s.binning));
    p.insert("x",static_cast<int>(s.roi.x)); p.insert("y",static_cast<int>(s.roi.y)); p.insert("w",static_cast<int>(s.roi.width)); p.insert("h",static_cast<int>(s.roi.height));
    p.insert("controls",controls); return p;
}
void FilterChannelPanel::save() { if (!cameraKey_.isEmpty()) {QSettings settings;settings.setValue(profileKey(cameraKey_),QJsonDocument(profiles_).toJson(QJsonDocument::Compact));if(!currentChannel_.isEmpty())settings.setValue(cameraPreferenceGroup(cameraKey_)+"/lastFilterChannel",currentChannel_);} }
void FilterChannelPanel::rememberCurrent() {
    if (applying_ || !currentApplied_ || currentChannel_.isEmpty() || !camera_ || !camera_->isConnected()) return;
    try { const auto p=snapshot(); if(p.isEmpty())return; profiles_.insert(currentChannel_,p); save(); rebuildTable(); } catch(const std::exception& e){status_->setText(QString::fromUtf8(e.what()));}
}
void FilterChannelPanel::rebuildTable() {
    rebuilding_=true; const QSignalBlocker blocker(table_);
    auto names=profiles_.keys(); for(const auto& name:filterNames_)if(!names.contains(name))names.push_back(name);
    if(!currentChannel_.isEmpty()&&!names.contains(currentChannel_))names.push_back(currentChannel_);
    table_->setRowCount(names.size());
    for(int r=0;r<names.size();++r){
        const auto p=profiles_.value(names[r]).toObject();
        QStringList cells{names[r]};
        if(p.isEmpty())cells << "" << "" << "" << "" << "" << "" << "0" << "" << "{}";
        else cells << QString::number(p["exposure"].toDouble()/1000.,'f',3) << QString::number(p["gain"].toInteger())
            << QString::number(p["fps"].toDouble()) << formatName(p["format"].toInt()) << QString::number(p["bin"].toInt())
            << QString("%1x%2+%3+%4").arg(p["w"].toInt()).arg(p["h"].toInt()).arg(p["x"].toInt()).arg(p["y"].toInt())
            << QString::number(p["focuser"].toInt()) << (p.contains("focus")?QString::number(p["focus"].toInt()):QString{})
            << QString::fromUtf8(QJsonDocument(p["controls"].toObject()).toJson(QJsonDocument::Compact));
        for(int c=0;c<cells.size();++c){auto* item=new QTableWidgetItem(cells[c]);if(c==0)item->setFlags(item->flags()&~Qt::ItemIsEditable);table_->setItem(r,c,item);}
    }
    rebuilding_=false;
}
void FilterChannelPanel::edited(int row,int col) {
    if(rebuilding_||applying_||!camera_||!camera_->isConnected())return;
    const auto name=table_->item(row,0)->text(); auto p=profiles_.value(name).toObject();
    if(p.isEmpty()){try{p=snapshot();p.remove("focus");p.insert("focuser",0);}catch(...){return;}}
    const auto text=table_->item(row,col)->text().trimmed(); bool okay=true;
    if(col==1){const auto v=text.toDouble(&okay);okay=okay&&std::isfinite(v)&&v>0&&v<=3600000;if(okay)p.insert("exposure",static_cast<qint64>(std::llround(v*1000)));}
    else if(col==2){const auto v=text.toLongLong(&okay);okay=okay&&v>=0;if(okay)p.insert("gain",v);}
    else if(col==3){const auto v=text.toDouble(&okay);okay=okay&&std::isfinite(v)&&v>0;if(okay)p.insert("fps",v);}
    else if(col==4){okay=false;for(int v=0;v<=static_cast<int>(PixelFormat::Bgr24);++v)if(formatName(v)==text.toUpper()){p.insert("format",v);okay=true;break;}}
    else if(col==5){const auto v=text.toInt(&okay);okay=okay&&v>=1&&v<=32;if(okay)p.insert("bin",v);}
    else if(col==6){const auto m=QRegularExpression("^(\\d+)[x×](\\d+)\\+(\\d+)\\+(\\d+)$").match(text);okay=m.hasMatch()&&m.captured(1).toUInt()>0&&m.captured(2).toUInt()>0;if(okay){p.insert("w",m.captured(1).toInt());p.insert("h",m.captured(2).toInt());p.insert("x",m.captured(3).toInt());p.insert("y",m.captured(4).toInt());}}
    else if(col==7||col==8){if(col==8&&text.isEmpty())p.remove("focus");else{const auto v=text.toInt(&okay);okay=okay&&v>=0;if(okay){if(col==7&&v!=p["focuser"].toInt())p.remove("focus");p.insert(col==7?"focuser":"focus",v);}}}
    else if(col==9){QJsonParseError error;const auto doc=QJsonDocument::fromJson(text.toUtf8(),&error);okay=error.error==QJsonParseError::NoError&&doc.isObject();if(okay)p.insert("controls",doc.object());}
    if(!okay){status_->setText(tr("输入无效，保留原值。"));rebuildTable();return;}
    if(col==1||col==2){auto controls=p["controls"].toObject();controls.remove(col==1?"exposure":"gain");p.insert("controls",controls);}
    profiles_.insert(name,p);save();
    if(name==currentChannel_){currentApplied_=false;pendingApply_=true;activateChannel(name);}else rebuildTable();
}
void FilterChannelPanel::editSdkControls(){
    if(!camera_||!camera_->isConnected()||applying_)return;
    int row=table_->currentRow();if(row<0){for(int i=0;i<table_->rowCount();++i)if(table_->item(i,0)->text()==currentChannel_)row=i;}
    if(row<0)return;const auto name=table_->item(row,0)->text();const auto profile=profiles_.value(name).toObject();
    if(profile.isEmpty()){status_->setText(tr("请先记录该通道，再编辑其他相机参数。"));return;}
    auto* dialog=new QDialog(this);dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setObjectName("channelSdkEditor");dialog->setWindowTitle(tr("%1 · 相机参数").arg(name));dialog->resize(500,370);
    auto* layout=new QVBoxLayout(dialog);auto* table=new QTableWidget(dialog);table->setObjectName("channelSdkControlsTable");table->setColumnCount(4);table->setHorizontalHeaderLabels({tr("参数"),tr("值"),tr("自动"),tr("单位")});layout->addWidget(table);
    struct Editor {QString key;double scale;QDoubleSpinBox* value;QCheckBox* automatic;};std::vector<Editor> editors;
    const auto saved=profile["controls"].toObject();
    for(const auto& d:camera_->cameraControls()){
        if(!d.writable||d.momentary)continue;
        const int r=table->rowCount();table->insertRow(r);auto* label=new QTableWidgetItem(QString::fromStdString(d.displayName));label->setFlags(label->flags()&~Qt::ItemIsEditable);table->setItem(r,0,label);
        const double scale=d.displayScale>0?d.displayScale:1.;auto* value=new QDoubleSpinBox(table);value->setDecimals(d.displayDecimals);value->setRange(d.range.minimum*scale,d.range.maximum*scale);value->setSingleStep(std::max(1.0,static_cast<double>(d.range.step))*scale);
        const QString key=QString::fromStdString(d.key);const auto entry=saved[key].toObject();qint64 actual=entry["value"].toInteger(d.range.defaultValue);
        if(key=="exposure")actual=profile["exposure"].toInteger();if(key=="gain")actual=profile["gain"].toInteger();value->setValue(actual*scale);table->setCellWidget(r,1,value);
        auto* automatic=new QCheckBox(table);automatic->setEnabled(d.automaticSupported);automatic->setChecked(d.automaticSupported&&entry["auto"].toBool());table->setCellWidget(r,2,automatic);
        auto* unit=new QTableWidgetItem(QString::fromStdString(d.unit));unit->setFlags(unit->flags()&~Qt::ItemIsEditable);table->setItem(r,3,unit);editors.push_back({key,scale,value,automatic});
    }
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel,dialog);layout->addWidget(buttons);connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::close);
    connect(buttons,&QDialogButtonBox::accepted,dialog,[this,dialog,name,editors]{
        QJsonObject controls;for(const auto& e:editors)controls.insert(e.key,QJsonObject{{"value",static_cast<qint64>(std::llround(e.value->value()/e.scale))},{"auto",e.automatic->isChecked()}});
        for(int i=0;i<table_->rowCount();++i)if(table_->item(i,0)->text()==name){table_->item(i,9)->setText(QString::fromUtf8(QJsonDocument(controls).toJson(QJsonDocument::Compact)));break;}
        dialog->close();
    });dialog->show();
}
void FilterChannelPanel::finishApply(bool success,const QString& error,Completion completion){
    applying_=false; currentApplied_=success; table_->setEnabled(true);status_->setText(success?tr("通道 %1 参数已应用并保存。").arg(currentChannel_):tr("通道应用失败：%1").arg(error));
    if(success)rememberCurrent(); if(completion)completion(success,error);
}
void FilterChannelPanel::activateChannel(const QString& name,Completion completion){
    if(applying_){if(completion)completion(false,tr("正在应用另一个通道"));return;}
    if(name.isEmpty()){if(completion)completion(false,tr("未选择滤镜通道"));return;}
    if(name==currentChannel_&&currentApplied_){if(completion)completion(true,{});return;}
    if(allowed_&&!allowed_()){const auto error=tr("录像、写盘或自动调节中，暂不应用通道参数；已编辑参数仍会保存。");status_->setText(error);if(completion)completion(false,error);return;}
    pendingApply_=false;
    if(!currentChannel_.isEmpty())rememberCurrent();
    const int id=focuser_->currentData().toInt();const auto focus=focusers_?focusers_().value(id):nullptr;
    // A user can finish focusing and immediately switch filters, before the
    // periodic position poll. Read the old channel's settled position before
    // issuing the new channel's move, rather than losing that last adjustment.
    if(currentApplied_&&id>0&&focus&&focus->connected()){
        const auto previous=currentChannel_;const auto generation=++generation_;
        applying_=true;polling_=false;focusPolling_=false;table_->setEnabled(false);
        focus->queryAsync({{"position","Position",{},false},{"moving","IsMoving",{},false},{"absolute","Absolute",{},false}},this,
            [this,generation,previous,id,name,completion](const DeviceQuerySnapshot& s){
                if(generation!=generation_)return;
                if(!s.errors.contains("position")&&!s.errors.contains("moving")&&s.values.value("absolute").toBool()&&!s.values.value("moving").toBool()){
                    auto p=profiles_.value(previous).toObject();if(!p.isEmpty()){p.insert("focuser",id);p.insert("focus",s.values.value("position").toInt());profiles_.insert(previous,p);save();}
                }
                applying_=false;table_->setEnabled(true);applyChannel(name,completion);
            });
    }else applyChannel(name,completion);
}
void FilterChannelPanel::applyChannel(const QString& name,Completion completion){
    if(allowed_&&!allowed_()){if(completion)completion(false,tr("设备忙，通道参数暂未应用"));return;}
    currentChannel_=name;
    currentApplied_=false;
    if(channelChanged_)channelChanged_(name,filterNames_);
    if(!camera_||!camera_->isConnected()){rebuildTable();if(completion)completion(true,{});return;}
    const auto p=profiles_.value(name).toObject();
    if(p.isEmpty()){currentApplied_=true;rememberCurrent();if(completion)completion(true,{});return;}
    applying_=true;polling_=false;focusPolling_=false;table_->setEnabled(false);const auto generation=++generation_;
    {
        const QSignalBlocker block(focuser_);focuser_->clear();focuser_->addItem(tr("不记录/不移动电调焦"),0);
        if(focusers_){const auto devices=focusers_();auto ids=devices.keys();std::sort(ids.begin(),ids.end());for(int id:ids)focuser_->addItem(devices[id]->title(),id);}
        focuser_->setCurrentIndex(std::max(0,focuser_->findData(p["focuser"].toInt())));
    }
    try {
        auto s=camera_->settings();s.exposureMicroseconds=p["exposure"].toInteger();s.gain=static_cast<std::uint32_t>(p["gain"].toInteger());
        s.requestedFramesPerSecond=p["fps"].toDouble();s.pixelFormat=static_cast<PixelFormat>(p["format"].toInt());s.binning=p["bin"].toInt();
        s.roi={static_cast<std::uint32_t>(p["x"].toInt()),static_cast<std::uint32_t>(p["y"].toInt()),static_cast<std::uint32_t>(p["w"].toInt()),static_cast<std::uint32_t>(p["h"].toInt())};
        // Restore writable controls only; one-shot white/black-balance actions
        // must never be invoked merely because the filter changed.
        for(const auto& d:camera_->cameraControls()){
            const auto v=p["controls"].toObject().value(QString::fromStdString(d.key)).toObject();
            if(d.writable&&!d.momentary&&!v.isEmpty()&&d.key!="exposure"&&d.key!="gain")
                camera_->setCameraControl(d.id,v["value"].toInteger(),v["auto"].toBool());
        }
        if(apply_)apply_(s);else camera_->applySettings(s);
        for(const auto& d:camera_->cameraControls()){
            const auto v=p["controls"].toObject().value(QString::fromStdString(d.key)).toObject();
            if(d.writable&&!d.momentary&&!v.isEmpty()&&(d.key=="exposure"||d.key=="gain"))
                camera_->setCameraControl(d.id,v["value"].toInteger(),v["auto"].toBool());
        }
    }catch(const std::exception& e){finishApply(false,QString::fromUtf8(e.what()),completion);return;}
    const auto focus=focusers_?focusers_().value(p["focuser"].toInt()):nullptr;
    if(p["focuser"].toInt()>0&&p.contains("focus")){
        if(!focus||!focus->connected()){finishApply(false,tr("保存的电调焦设备未连接；未开始拍摄"),completion);return;}
        status_->setText(tr("通道 %1：等待电调焦到位…").arg(name));
        focus->queryAsync({{"absolute","Absolute",{},false},{"maximum","MaxStep",{},false}},this,
            [this,focus,generation,position=p["focus"].toInt(),completion](const DeviceQuerySnapshot& s){
                if(generation!=generation_)return;
                if(!s.values.value("absolute").toBool()||s.errors.contains("absolute")||position<0||
                    (!s.errors.contains("maximum")&&position>s.values.value("maximum").toInt())){
                    finishApply(false,tr("通道调焦位置需要绝对式电调焦，且必须在设备行程内"),completion);return;
                }
                focus->invokeAsync("Move",{position},this,[this,generation,completion](bool ok,const QString& error){
                    if(generation!=generation_)return;
                    QTimer::singleShot(ok?500:0,this,[this,generation,ok,error,completion]{if(generation==generation_)finishApply(ok,error,completion);});
                },{"IsMoving",false,0},120000);
            });
    }else finishApply(true,{},completion);
}
void FilterChannelPanel::selectChannel(const QString& name,Completion completion){
    if(applying_||(allowed_&&!allowed_())){if(completion)completion(false,tr("设备忙，暂不能切换滤镜"));return;}
    const auto wheel=wheel_?wheel_():nullptr;const int slot=filterNames_.indexOf(name);
    if(wheel&&wheel->connected()&&slot>=0){
        rememberCurrent();applying_=true;polling_=false;focusPolling_=false;table_->setEnabled(false);const auto gen=++generation_;
        wheel->writeAsync("Position",slot,this,[this,gen,name,completion](bool ok,const QString& error){if(gen!=generation_)return;applying_=false;table_->setEnabled(true);if(!ok){if(completion)completion(false,error);status_->setText(error);return;}activateChannel(name,completion);},{"Position",slot,0},60000);
    }else activateChannel(name,completion);
}
void FilterChannelPanel::pollDevices(){
    if(applying_||polling_)return;
    if(focusers_){const auto devices=focusers_();const int selected=focuser_->currentData().toInt();const QSignalBlocker block(focuser_);focuser_->clear();focuser_->addItem(tr("不记录/不移动电调焦"),0);auto ids=devices.keys();std::sort(ids.begin(),ids.end());for(int id:ids)focuser_->addItem(devices[id]->title(),id);focuser_->setCurrentIndex(std::max(0,focuser_->findData(selected)));}
    const auto wheel=wheel_?wheel_():nullptr;
    if(wheel&&wheel->connected()&&!wheel->busy()&&(!allowed_||allowed_())){
        polling_=true;const auto gen=generation_;
        wheel->queryAsync({{"position","Position",{},false},{"names","Names",{},false}},this,[this,gen](const DeviceQuerySnapshot& s){
            if(gen!=generation_)return;polling_=false;if(applying_)return;
            auto names=s.values.value("names").toStringList();if(names.isEmpty()){for(const auto& v:s.values.value("names").toList())names.push_back(v.toString());}
            if(!names.isEmpty()&&filterNames_!=names){filterNames_=names;if(channelChanged_)channelChanged_(currentChannel_,filterNames_);rebuildTable();}
            bool ok=false;const int slot=s.values.value("position").toInt(&ok);
            if(ok&&slot>=0&&slot<filterNames_.size()&&(filterNames_[slot]!=currentChannel_||pendingApply_))activateChannel(filterNames_[slot]);
        });
    }else if(!wheel&&pendingApply_&&!currentChannel_.isEmpty()&&(!allowed_||allowed_()))activateChannel(currentChannel_);
    const int id=focuser_->currentData().toInt();const auto focus=focusers_?focusers_().value(id):nullptr;
    if(id>0&&focus&&focus->connected()&&!focus->busy()&&!focusPolling_&&currentApplied_&&!currentChannel_.isEmpty()&&(!allowed_||allowed_())){
        focusPolling_=true;
        const auto gen=generation_;const auto channel=currentChannel_;
        focus->queryAsync({{"position","Position",{},false},{"moving","IsMoving",{},false},{"absolute","Absolute",{},false}},this,[this,gen,channel,id](const DeviceQuerySnapshot& s){
            if(gen!=generation_)return;focusPolling_=false;
            if(applying_||!currentApplied_||channel!=currentChannel_||focuser_->currentData().toInt()!=id||(allowed_&&!allowed_())||s.errors.contains("position")||s.errors.contains("moving")||!s.values.value("absolute").toBool()||s.values.value("moving").toBool())return;
            auto p=profiles_.value(channel).toObject();if(p.isEmpty())return;
            const int position=s.values.value("position").toInt();if(p["focus"].toInt(-1)==position&&p["focuser"].toInt()==id)return;
            p.insert("focus",position);p.insert("focuser",id);profiles_.insert(channel,p);save();rebuildTable();
        });
    }
}
}
