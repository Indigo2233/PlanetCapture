#include "processing.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFontDatabase>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonDocument>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QMainWindow>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QRegularExpression>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <algorithm>
#include <memory>
#include <climits>

using namespace planetcapture::quickstart;
namespace {
QString stageName(const QString& stage){return stage=="stack"?QStringLiteral("AS4 叠加"):QStringLiteral("太阳凌日检测");}
QString parametersText(const QJsonObject& values,const QJsonArray& fields){
    QStringList result;
    for(const auto& entry:fields){const auto f=entry.toObject();const auto name=f.value("name").toString();if(!values.contains(name))continue;
        auto v=values.value(name);QString text=v.isBool()?(v.toBool()?QStringLiteral("开"):QStringLiteral("关")):v.toVariant().toString();
        if(f.value("type")=="choice"){const auto options=f.value("options").toArray();if(v.toInt()>=0&&v.toInt()<options.size())text=options[v.toInt()].toString();}
        result<<f.value("label").toString()+"="+text;
    }return result.join(QStringLiteral("；"));
}
QJsonObject editParameters(QWidget* parent,const QJsonObject& action,const QJsonObject& previous,bool* accepted){
    QDialog dialog(parent);dialog.setWindowTitle(action.value("label").toString());dialog.resize(520,460);
    auto* root=new QVBoxLayout(&dialog);auto* scroll=new QScrollArea;scroll->setWidgetResizable(true);
    auto* host=new QWidget;auto* form=new QFormLayout(host);QHash<QString,QWidget*> controls;
    for(const auto& entry:action.value("fields").toArray()){
        const auto f=entry.toObject();const auto name=f.value("name").toString();const auto value=previous.contains(name)?previous.value(name):f.value("value");QWidget* control=nullptr;
        if(f.value("type")=="number"){auto* spin=new QDoubleSpinBox;spin->setDecimals(f.value("decimals").toInt());spin->setRange(f.value("minimum").toDouble(),f.value("maximum").toDouble());spin->setValue(value.toDouble());control=spin;}
        else if(f.value("type")=="choice"){auto* combo=new QComboBox;for(const auto& o:f.value("options").toArray())combo->addItem(o.toString());combo->setCurrentIndex(value.toInt());control=combo;}
        else if(f.value("type")=="bool"){auto* box=new QCheckBox;box->setChecked(value.toBool());control=box;}
        else {auto* edit=new QLineEdit(value.toString());control=edit;}
        controls.insert(name,control);form->addRow(f.value("label").toString(),control);
    }
    if(controls.isEmpty())form->addRow(new QLabel(QStringLiteral("此动作使用 PlanetCapture 中已经保存的设置。")));
    scroll->setWidget(host);root->addWidget(scroll);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);root->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    *accepted=dialog.exec()==QDialog::Accepted;if(!*accepted)return previous;QJsonObject values;
    for(auto i=controls.begin();i!=controls.end();++i){
        if(auto* spin=qobject_cast<QDoubleSpinBox*>(i.value()))values.insert(i.key(),spin->value());
        else if(auto* combo=qobject_cast<QComboBox*>(i.value()))values.insert(i.key(),combo->currentIndex());
        else if(auto* box=qobject_cast<QCheckBox*>(i.value()))values.insert(i.key(),box->isChecked());
        else values.insert(i.key(),static_cast<QLineEdit*>(i.value())->text());
    }return values;
}
void moveTableRow(QTableWidget* table,int delta){
    const int row=table->currentRow(),next=row+delta;if(row<0||next<0||next>=table->rowCount())return;
    for(int col=0;col<table->columnCount();++col){auto* a=table->takeItem(row,col);auto* b=table->takeItem(next,col);table->setItem(row,col,b);table->setItem(next,col,a);}table->selectRow(next);
}
class Launcher final:public QMainWindow {
public:
    explicit Launcher(QString configPath):configPath_(std::move(configPath)),network_(this),runner_(this){
        config_=readJson(configPath_);processingProfiles_=readJson(QFileInfo(configPath_).absolutePath()+"/processing-profiles/index.json").value("profiles").toArray();
        for(const auto& v:config_.value("processingProfiles").toArray()){bool found=false;for(const auto& p:processingProfiles_)if(p.toObject().value("id")==v.toObject().value("id"))found=true;if(!found)processingProfiles_.append(v);}
        token_=config_.value("token").toString();if(token_.isEmpty())token_=QUuid::createUuid().toString(QUuid::WithoutBraces);
        setWindowTitle(QStringLiteral("PlanetCapture 快速启动与处理中心 1.1"));resize(1180,840);setMinimumSize(850,650);
        auto* host=new QWidget;auto* root=new QVBoxLayout(host);root->setContentsMargins(20,16,20,16);setCentralWidget(host);
        auto* title=new QLabel(QStringLiteral("PlanetCapture · 观测工作台"));title->setStyleSheet("font-size:23px;font-weight:600;color:#e7efff;");root->addWidget(title);
        auto* subtitle=new QLabel(QStringLiteral("连接设备、执行拍摄流程，将未处理数据依次交给 AS4 和太阳凌日检测器。"));root->addWidget(subtitle);
        tabs_=new QTabWidget;root->addWidget(tabs_,1);buildCapture();buildProcessing();buildSettings();
        log_=new QPlainTextEdit;log_->setReadOnly(true);log_->setMaximumBlockCount(1500);log_->setMaximumHeight(145);log_->setPlaceholderText(QStringLiteral("运行日志"));root->addWidget(log_);
        setStyleSheet("QMainWindow,QWidget{background:#151d2b;color:#dbe5f4;font-family:'Microsoft YaHei UI';font-size:13px;} QTabWidget::pane,QGroupBox{border:1px solid #34425a;border-radius:7px;} QGroupBox{margin-top:14px;padding-top:16px;} QGroupBox::title{subcontrol-origin:margin;left:12px;} QLineEdit,QComboBox,QSpinBox,QDoubleSpinBox,QPlainTextEdit,QTableWidget{background:#0f1724;border:1px solid #394861;border-radius:4px;padding:5px;} QPushButton{background:#2a3b55;border:1px solid #465b7a;border-radius:5px;padding:7px 13px;} QPushButton:hover{background:#3a5376;} QPushButton:disabled{color:#66778e;background:#1c2737;} QPushButton[primary=true]{background:#286bd5;border-color:#4587ed;font-weight:600;} QHeaderView::section{background:#263449;color:#dbe5f4;padding:7px;border:0;} QTabBar::tab{padding:10px 24px;background:#202c40;} QTabBar::tab:selected{background:#315484;} QCheckBox{spacing:7px;} QTableWidget{gridline-color:#29384e;} QProgressBar{border:1px solid #34425a;border-radius:4px;text-align:center;} QProgressBar::chunk{background:#286bd5;}");
        runner_.log=[this](const QString& text){appendLog(text);};
        runner_.finished=[this](bool ok,const QString& message,const QString& result){
            if(currentProcessRow_<0)return;const int row=currentProcessRow_;auto job=jobAt(row);job.state=ok?"completed":"failed";job.message=message;job.result=result;setJob(row,job);
            appendLog(stageName(job.stage)+" · "+QFileInfo(job.source).fileName()+"："+message);persistQueue();
            if(ok)progress_->setValue(processIndex_);
            currentProcessRow_=-1;
            if(!ok||pauseAfterCurrent_){processing_=false;rootLock_.reset();processStatus_->setText(ok?QStringLiteral("已暂停，可继续剩余任务"):QStringLiteral("处理失败，队列已暂停；修正后点“开始 / 继续处理”"));setProcessingEnabled();}
            else QTimer::singleShot(0,this,[this]{nextProcessingJob();});
        };
        appendLog(QStringLiteral("已载入配置。首次使用先到“软件路径与参数”检查路径。"));
        restoreQueue();
    }
    void runWorkflowSmoke(const QString& output){
        tabs_->setCurrentIndex(1);scan_->click();
        auto phase=std::make_shared<int>(0);auto* timer=new QTimer(this);timer->setInterval(200);
        connect(timer,&QTimer::timeout,this,[this,timer,phase,output]{
            if(scanning_)return;
            if(*phase==0){
                if(jobs_->rowCount()==0){saveJson(output,{{"ok",false},{"error","No pending fixture jobs"}});qApp->exit(2);return;}
                grab().save(QFileInfo(output).absolutePath()+"/"+QFileInfo(output).completeBaseName()+"-queue.png");
                *phase=1;processStart_->click();return;
            }
            if(processing_)return;
            timer->stop();QJsonArray results;bool ok=true;
            for(int r=0;r<jobs_->rowCount();++r){auto j=jobAt(r).json();j.insert("visible",!jobs_->isRowHidden(r));results.append(j);if(!jobs_->isRowHidden(r)&&jobs_->item(r,0)->checkState()==Qt::Checked)ok=ok&&jobAt(r).state=="completed";}
            grab().save(QFileInfo(output).absolutePath()+"/"+QFileInfo(output).completeBaseName()+"-completed.png");
            saveJson(output,{{"ok",ok},{"jobs",results}});qApp->exit(ok?0:1);
        });timer->start();
    }
    void screenshotProcessingDialog(const QString& kind,const QString& output){
        tabs_->setCurrentIndex(1);for(int r=0;r<jobs_->rowCount();++r)if(!jobs_->isRowHidden(r)){jobs_->selectRow(r);break;}
        QTimer::singleShot(500,this,[output]{if(auto* modal=qobject_cast<QDialog*>(QApplication::activeModalWidget())){modal->grab().save(output);modal->reject();}else qApp->exit(2);});
        if(kind=="profiles")manageProcessingProfiles();else assignDateParameters();qApp->exit(0);
    }
    void runDateParametersSmoke(const QString& output){
        tabs_->setCurrentIndex(1);for(int r=0;r<jobs_->rowCount();++r)if(!jobs_->isRowHidden(r)){jobs_->selectRow(r);break;}
        if(jobs_->currentRow()<0){qApp->exit(2);return;}const auto original=jobAt(jobs_->currentRow());
        auto chosen=std::make_shared<QStringList>();auto initialValid=std::make_shared<bool>(true);
        QTimer::singleShot(100,this,[this,chosen,initialValid,original]{auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());if(!dialog){*initialValid=false;return;}
            const auto combos=dialog->findChildren<QComboBox*>();if(combos.size()!=2){*initialValid=false;dialog->reject();return;}
            for(int index=0;index<2;++index){const auto stage=index==0?QString("stack"):QString("transit");
                for(int row=0;row<jobs_->rowCount();++row){const auto j=jobAt(row);if(j.source==original.source&&j.target==original.target&&j.stage==stage)*initialValid=*initialValid&&combos[index]->currentData().toString()==j.profileId;}
                combos[index]->setCurrentIndex(combos[index]->count()-1);chosen->append(combos[index]->currentData().toString());
            }dialog->accept();
        });assignDateParameters();bool ok=*initialValid&&chosen->size()==2;QJsonArray jobs;
        const auto assignments=readJson(runRoot_+"/.quickstart/date-parameters.json");
        for(int r=0;r<jobs_->rowCount();++r){const auto j=jobAt(r);if(j.source==original.source&&j.target==original.target){jobs.append(j.json());ok=ok&&chosen->contains(j.profileId)&&assignments.value(j.id)==j.profileId;}}
        saveJson(output,{{"ok",ok},{"jobs",jobs},{"initialSelectionValid",*initialValid}});qApp->exit(ok?0:1);
    }
    void runProfileRecordingSmoke(const QString& stage,const QString& source,const QString& name,const QString& output){
        const int before=processingProfiles_.size();
        QTimer::singleShot(100,this,[stage,source,name]{auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());if(!dialog)return;
            const auto combos=dialog->findChildren<QComboBox*>();const auto edits=dialog->findChildren<QLineEdit*>();if(combos.size()!=1||edits.size()!=2){dialog->reject();return;}
            combos[0]->setCurrentIndex(combos[0]->findData(stage));edits[0]->setText(name);edits[1]->setText(source);
            for(auto* b:dialog->findChildren<QPushButton*>())if(b->text()==QStringLiteral("记录为新预设")){b->click();break;}dialog->accept();
        });manageProcessingProfiles();const bool ok=processingProfiles_.size()==before+1&&processingProfiles_.last().toObject().value("name")==name;
        saveJson(output,{{"ok",ok},{"profile",ok?processingProfiles_.last().toObject():QJsonObject{}}});qApp->exit(ok?0:1);
    }
private:
    QString configPath_,token_;QJsonObject config_;QNetworkAccessManager network_;ProcessingRunner runner_;
    QTabWidget* tabs_{};QPlainTextEdit* log_{};QComboBox *profile_{},*action_{},*order_{},*targetFilter_{};QCheckBox *autoConnect_{},*solarSafety_{};
    QTableWidget *steps_{},*jobs_{},*software_{};QLabel *captureStatus_{},*processStatus_{};QProgressBar* progress_{};
    QLineEdit *captureRoot_{},*solarNames_{},*transitSubfolder_{},*solarPreset_{},*moonPreset_{},*planetPreset_{},*transitConfig_{};
    QSpinBox *port_{},*timeout_{};QPushButton *captureStart_{},*captureRead_{},*scan_{},*processStart_{},*processPause_{},*processCancel_{};
    QVector<QWidget*> captureEdits_,processEdits_;QJsonArray catalog_;QJsonArray captureQueue_;int captureIndex_{},currentProcessRow_{-1};
    bool capturing_{},captureStop_{},processing_{},pauseAfterCurrent_{},scanning_{};QVector<int> processRows_;int processIndex_{};
    std::unique_ptr<QLockFile> rootLock_;
    QString runRoot_;QJsonObject runSettings_;
    QJsonArray processingProfiles_;
    QHash<QString,QJsonObject> runJobSettings_;
    QPushButton* button(const QString& text,QHBoxLayout* row,std::function<void()> callback,bool primary=false){auto* b=new QPushButton(text);b->setProperty("primary",primary);row->addWidget(b);connect(b,&QPushButton::clicked,this,std::move(callback));return b;}
    void appendLog(const QString& text){if(text.isEmpty())return;const auto line=QDateTime::currentDateTime().toString("HH:mm:ss")+"  "+text;log_->appendPlainText(line);
        const auto folder=QFileInfo(configPath_).absolutePath()+"/logs";QDir().mkpath(folder);QFile f(folder+"/"+QDateTime::currentDateTime().toString("yyyy-MM-dd")+".log");if(f.open(QIODevice::WriteOnly|QIODevice::Append))f.write((line+"\n").toUtf8());}
    void problem(const QString& text){appendLog(text);QMessageBox::warning(this,QStringLiteral("需要处理"),text);}
    QString exe(const QString& key)const{for(int i=0;i<software_->rowCount();++i)if(software_->item(i,0)->data(Qt::UserRole).toString()==key)return software_->item(i,1)->text().trimmed();return {};}
    QJsonObject processingSettings()const{return {{"as4",exe("as4")},{"transit",exe("transit")},{"solarPreset",solarPreset_->text().trimmed()},{"moonPreset",moonPreset_->text().trimmed()},{"planetPreset",planetPreset_->text().trimmed()},{"transitConfig",transitConfig_->text().trimmed()},{"timeoutMinutes",timeout_->value()}};}
    void buildCapture(){
        auto* page=new QWidget;auto* root=new QVBoxLayout(page);root->setContentsMargins(15,15,15,15);
        auto* connection=new QGroupBox(QStringLiteral("启动与设备预设"));auto* box=new QVBoxLayout(connection);auto* row=new QHBoxLayout;
        row->addWidget(new QLabel(QStringLiteral("设备预设")));profile_=new QComboBox;profile_->setEditable(true);profile_->setMinimumWidth(240);profile_->setCurrentText(config_.value("profile").toString());row->addWidget(profile_,1);
        captureRead_=button(QStringLiteral("启动并读取预设 / 动作"),row,[this]{saveConfig();captureRead_->setEnabled(false);ensureCapture([this](bool ok){captureRead_->setEnabled(true);if(ok)captureStatus_->setText(QStringLiteral("设备预设与动作已更新"));});});box->addLayout(row);
        autoConnect_=new QCheckBox(QStringLiteral("启动流程时连接所选设备预设"));autoConnect_->setChecked(config_.value("autoConnect").toBool(true));box->addWidget(autoConnect_);
        solarSafety_=new QCheckBox(QStringLiteral("本次太阳指向前，已确认太阳滤镜、光路及周围人员安全"));box->addWidget(solarSafety_);root->addWidget(connection);
        auto* addRow=new QHBoxLayout;action_=new QComboBox;action_->setMinimumWidth(330);addRow->addWidget(action_,1);
        auto* add=button(QStringLiteral("添加动作"),addRow,[this]{const auto a=action_->currentData().toJsonObject();if(a.isEmpty())return;if(!a.value("available").toBool()){problem(QStringLiteral("该动作等待在 PlanetCapture 中实现，当前不能执行。"));return;}bool ok=false;const auto params=editParameters(this,a,{},&ok);if(ok)addStep(a,params,true);});root->addLayout(addRow);
        steps_=new QTableWidget(0,4);steps_->setHorizontalHeaderLabels({QStringLiteral("执行"),QStringLiteral("动作"),QStringLiteral("参数"),QStringLiteral("状态")});steps_->setSelectionBehavior(QAbstractItemView::SelectRows);steps_->setSelectionMode(QAbstractItemView::SingleSelection);steps_->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);steps_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::Stretch);steps_->setColumnWidth(0,50);steps_->setColumnWidth(3,150);steps_->setEditTriggers(QAbstractItemView::NoEditTriggers);root->addWidget(steps_,1);
        auto* editRow=new QHBoxLayout;auto* edit=button(QStringLiteral("编辑参数"),editRow,[this]{editStep();});auto* up=button(QStringLiteral("上移"),editRow,[this]{moveTableRow(steps_,-1);});auto* down=button(QStringLiteral("下移"),editRow,[this]{moveTableRow(steps_,1);});auto* remove=button(QStringLiteral("移除"),editRow,[this]{if(steps_->currentRow()>=0)steps_->removeRow(steps_->currentRow());});editRow->addStretch();root->addLayout(editRow);
        auto* note=new QLabel(QStringLiteral("自动调焦、调谐、拍摄和脚本使用 PlanetCapture 中已保存的详细设置。太阳居中预留为后续接口。"));note->setWordWrap(true);root->addWidget(note);
        auto* startRow=new QHBoxLayout;captureStart_=button(QStringLiteral("启动拍摄流程"),startRow,[this]{startCapture();},true);button(QStringLiteral("停止后续步骤"),startRow,[this]{captureStop_=true;captureStatus_->setText(QStringLiteral("当前动作继续完成，随后停止"));});captureStatus_=new QLabel(QStringLiteral("尚未连接 PlanetCapture"));startRow->addWidget(captureStatus_,1);root->addLayout(startRow);
        captureEdits_={profile_,autoConnect_,solarSafety_,action_,add,edit,up,down,remove,steps_,captureRead_};
        tabs_->addTab(page,QStringLiteral("拍摄区"));
        for(const auto& s:config_.value("steps").toArray()){const auto o=s.toObject();addStep(o.value("descriptor").toObject(),o.value("parameters").toObject(),o.value("enabled").toBool(true));}
        connect(steps_,&QTableWidget::cellDoubleClicked,this,[this](int,int){if(!capturing_)editStep();});
    }
    void addStep(const QJsonObject& a,const QJsonObject& params,bool enabled){const int r=steps_->rowCount();steps_->insertRow(r);auto* check=new QTableWidgetItem;check->setFlags(Qt::ItemIsEnabled|Qt::ItemIsSelectable|Qt::ItemIsUserCheckable);check->setCheckState(enabled?Qt::Checked:Qt::Unchecked);check->setData(Qt::UserRole,QJsonObject{{"descriptor",a},{"parameters",params}});steps_->setItem(r,0,check);steps_->setItem(r,1,new QTableWidgetItem(a.value("label").toString()));steps_->setItem(r,2,new QTableWidgetItem(parametersText(params,a.value("fields").toArray())));steps_->setItem(r,3,new QTableWidgetItem(QStringLiteral("待执行")));}
    void editStep(){const int r=steps_->currentRow();if(r<0)return;auto entry=steps_->item(r,0)->data(Qt::UserRole).toJsonObject();auto a=entry.value("descriptor").toObject();for(const auto& c:catalog_)if(c.toObject().value("id")==a.value("id"))a=c.toObject();bool ok=false;const auto params=editParameters(this,a,entry.value("parameters").toObject(),&ok);if(ok){entry.insert("descriptor",a);entry.insert("parameters",params);steps_->item(r,0)->setData(Qt::UserRole,entry);steps_->item(r,2)->setText(parametersText(params,a.value("fields").toArray()));}}
    QLineEdit* pathField(QFormLayout* form,const QString& label,const QString& value,const QString& filter,bool directory=false){
        auto* host=new QWidget;auto* row=new QHBoxLayout(host);row->setContentsMargins(0,0,0,0);auto* edit=new QLineEdit(value);row->addWidget(edit,1);auto* browse=new QPushButton(QStringLiteral("浏览…"));row->addWidget(browse);connect(browse,&QPushButton::clicked,this,[this,edit,filter,directory]{const auto value=directory?QFileDialog::getExistingDirectory(this,QStringLiteral("选择文件夹"),edit->text()):QFileDialog::getOpenFileName(this,QStringLiteral("选择文件"),edit->text(),filter);if(!value.isEmpty())edit->setText(QDir::toNativeSeparators(value));});form->addRow(label,host);return edit;
    }
    void buildProcessing(){
        auto* page=new QWidget;auto* root=new QVBoxLayout(page);root->setContentsMargins(15,15,15,15);auto* form=new QFormLayout;
        captureRoot_=pathField(form,QStringLiteral("拍摄主文件夹"),config_.value("captureRoot").toString(),{},true);root->addLayout(form);
        auto* row=new QHBoxLayout;scan_=button(QStringLiteral("扫描日期文件夹"),row,[this]{scan();},true);
        row->addWidget(new QLabel(QStringLiteral("天体")));targetFilter_=new QComboBox;targetFilter_->addItem(QStringLiteral("全部天体"),"");targetFilter_->setMinimumWidth(135);row->addWidget(targetFilter_);
        connect(targetFilter_,&QComboBox::currentIndexChanged,this,[this]{applyTargetFilter();});
        order_=new QComboBox;order_->addItems({QStringLiteral("按天体 / 日期依次处理"),QStringLiteral("凌日检测优先"),QStringLiteral("AS4 叠加优先")});order_->setCurrentIndex(config_.value("order").toInt());row->addWidget(order_);auto* sort=button(QStringLiteral("应用排序"),row,[this]{if(!processing_&&!scanning_){sortJobs();applyTargetFilter();persistQueue();}});row->addStretch();root->addLayout(row);
        jobs_=new QTableWidget(0,6);jobs_->setHorizontalHeaderLabels({QStringLiteral("处理"),QStringLiteral("天体"),QStringLiteral("日期文件夹 / 待处理数量"),QStringLiteral("批处理软件"),QStringLiteral("本日期参数"),QStringLiteral("状态")});jobs_->setSelectionBehavior(QAbstractItemView::SelectRows);jobs_->setSelectionMode(QAbstractItemView::SingleSelection);jobs_->setEditTriggers(QAbstractItemView::NoEditTriggers);jobs_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::Stretch);jobs_->setColumnWidth(0,50);jobs_->setColumnWidth(1,110);jobs_->setColumnWidth(3,135);jobs_->setColumnWidth(4,160);jobs_->setColumnWidth(5,150);root->addWidget(jobs_,1);
        auto* params=new QHBoxLayout;auto* assign=button(QStringLiteral("设置本日期参数"),params,[this]{assignDateParameters();},true);auto* record=button(QStringLiteral("参数库 / 记录参数…"),params,[this]{manageProcessingProfiles();});params->addWidget(new QLabel(QStringLiteral("每个日期分别选择 AS4 与凌日预设；双击日期也可设置。")),1);root->addLayout(params);
        auto* edit=new QHBoxLayout;auto* up=button(QStringLiteral("上移"),edit,[this]{moveTableRow(jobs_,-1);applyTargetFilter();persistQueue();});auto* down=button(QStringLiteral("下移"),edit,[this]{moveTableRow(jobs_,1);applyTargetFilter();persistQueue();});auto* select=button(QStringLiteral("全选当前天体"),edit,[this]{for(int r=0;r<jobs_->rowCount();++r)if(!jobs_->isRowHidden(r))jobs_->item(r,0)->setCheckState(Qt::Checked);});auto* clear=button(QStringLiteral("取消当前选择"),edit,[this]{for(int r=0;r<jobs_->rowCount();++r)if(!jobs_->isRowHidden(r))jobs_->item(r,0)->setCheckState(Qt::Unchecked);});button(QStringLiteral("打开选中结果"),edit,[this]{const int row=jobs_->currentRow();if(row>=0&&!jobAt(row).result.isEmpty())QDesktopServices::openUrl(QUrl::fromLocalFile(jobAt(row).result));});edit->addStretch();root->addLayout(edit);
        auto* note=new QLabel(QStringLiteral("一个日期、一个软件为一项批处理，文件自动合并提交。仅执行当前天体筛选内的勾选项；太阳 SER 可用两款软件，AVI 仅叠加。"));note->setWordWrap(true);root->addWidget(note);
        progress_=new QProgressBar;progress_->setRange(0,1);progress_->setValue(0);root->addWidget(progress_);
        auto* run=new QHBoxLayout;processStart_=button(QStringLiteral("开始 / 继续处理"),run,[this]{startProcessing();},true);processPause_=button(QStringLiteral("本项完成后暂停"),run,[this]{pauseAfterCurrent_=true;processStatus_->setText(QStringLiteral("当前任务完成后暂停"));});processCancel_=button(QStringLiteral("取消当前任务"),run,[this]{pauseAfterCurrent_=true;runner_.cancel();});root->addLayout(run);
        processStatus_=new QLabel(QStringLiteral("选择拍摄主文件夹，扫描后生成待处理顺序。"));processStatus_->setWordWrap(true);root->addWidget(processStatus_);
        processEdits_={captureRoot_->parentWidget(),order_,targetFilter_,scan_,sort,jobs_,up,down,select,clear,assign,record};tabs_->addTab(page,QStringLiteral("处理区"));setProcessingEnabled();
        connect(jobs_,&QTableWidget::cellDoubleClicked,this,[this](int,int){if(!processing_&&!scanning_)assignDateParameters();});
    }
    void buildSettings(){
        auto* page=new QWidget;auto* root=new QVBoxLayout(page);root->setContentsMargins(15,15,15,15);
        auto* label=new QLabel(QStringLiteral("可填写任意软件 exe。勾选“随拍摄启动”的附加软件会在拍摄流程开始时打开。"));label->setWordWrap(true);root->addWidget(label);
        software_=new QTableWidget(0,3);software_->setHorizontalHeaderLabels({QStringLiteral("软件"),QStringLiteral("exe 路径"),QStringLiteral("随拍摄启动")});software_->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);software_->setColumnWidth(0,180);software_->setColumnWidth(2,120);software_->setMaximumHeight(200);root->addWidget(software_);
        auto entries=config_.value("software").toArray();
        if(entries.isEmpty())entries={QJsonObject{{"key","planetcapture"},{"name","PlanetCapture"},{"path",QDir::toNativeSeparators(QApplication::applicationDirPath()+"/planetcapture.exe")}},QJsonObject{{"key","as4"},{"name","AutoStakkert! 4"},{"path","D:\\AutoStakkert_4.0.13_x64\\AutoStakkert.exe"}},QJsonObject{{"key","transit"},{"name",QStringLiteral("太阳凌日检测器")},{"path","D:\\SunTransitDetector_Windows64_Portable_20261009\\SunTransitDetector\\SunTransitDetector.exe"}}};
        for(const auto& entry:entries)addSoftware(entry.toObject());
        auto* buttons=new QHBoxLayout;button(QStringLiteral("选择 exe…"),buttons,[this]{const int r=software_->currentRow();if(r<0)return;const auto path=QFileDialog::getOpenFileName(this,QStringLiteral("选择软件"),software_->item(r,1)->text(),"Windows 程序 (*.exe)");if(!path.isEmpty())software_->item(r,1)->setText(QDir::toNativeSeparators(path));});button(QStringLiteral("添加软件"),buttons,[this]{addSoftware({{"key",QUuid::createUuid().toString()},{"name",QStringLiteral("附加软件")}});});button(QStringLiteral("移除附加软件"),buttons,[this]{const int r=software_->currentRow();if(r>=3)software_->removeRow(r);});button(QStringLiteral("打开选中软件"),buttons,[this]{const int r=software_->currentRow();if(r<0)return;const auto path=software_->item(r,1)->text().trimmed();if(!QFileInfo(path).isFile()){problem(QStringLiteral("exe 路径不存在"));return;}QProcess::startDetached(path,{},QFileInfo(path).absolutePath());});buttons->addStretch();root->addLayout(buttons);
        auto* scroll=new QScrollArea;scroll->setWidgetResizable(true);auto* opts=new QWidget;auto* form=new QFormLayout(opts);
        solarPreset_=pathField(form,QStringLiteral("AS4 太阳预设（可选）"),config_.value("solarPreset").toString(),"AS4 会话 (*.as3 *.as4);;所有文件 (*)");
        moonPreset_=pathField(form,QStringLiteral("AS4 月球预设（可选）"),config_.value("moonPreset").toString(),"AS4 会话 (*.as3 *.as4);;所有文件 (*)");
        planetPreset_=pathField(form,QStringLiteral("AS4 行星预设（可选）"),config_.value("planetPreset").toString(),"AS4 会话 (*.as3 *.as4);;所有文件 (*)");
        auto* help=new QLabel(QStringLiteral("以上为默认参数。处理区可记录命名预设，并为每个日期分别指定。AS4 使用 Save Session 保存的完整会话，按预设保留图像处理、帧段和暗平场设置；自动布点并关闭外部后处理。未指定预设时按天体选择基础模式。"));help->setWordWrap(true);form->addRow(help);
        transitConfig_=pathField(form,QStringLiteral("凌日检测参数（可选）"),config_.value("transitConfig").toString(),"参数文件 (*.json);;所有文件 (*)");
        solarNames_=new QLineEdit(config_.value("solarNames").toString(QStringLiteral("太阳,Sun,Solar")));form->addRow(QStringLiteral("太阳目录识别词（逗号分隔）"),solarNames_);
        transitSubfolder_=new QLineEdit(config_.value("transitSubfolder").toString("SE"));form->addRow(QStringLiteral("已有凌日结果子目录"),transitSubfolder_);
        timeout_=new QSpinBox;timeout_->setRange(1,10080);timeout_->setValue(config_.value("timeoutMinutes").toInt(360));timeout_->setSuffix(QStringLiteral(" 分钟"));form->addRow(QStringLiteral("单项处理超时"),timeout_);
        port_=new QSpinBox;port_->setRange(1024,65535);port_->setValue(config_.value("port").toInt(8624));form->addRow(QStringLiteral("PlanetCapture 本机端口"),port_);
        scroll->setWidget(opts);root->addWidget(scroll,1);auto* save=new QHBoxLayout;button(QStringLiteral("保存全部设置"),save,[this]{saveConfig();appendLog(QStringLiteral("设置已保存：")+configPath_);},true);save->addStretch();root->addLayout(save);tabs_->addTab(page,QStringLiteral("软件路径与参数"));
    }
    void addSoftware(const QJsonObject& entry){const int r=software_->rowCount();software_->insertRow(r);auto* name=new QTableWidgetItem(entry.value("name").toString());name->setData(Qt::UserRole,entry.value("key").toString());software_->setItem(r,0,name);software_->setItem(r,1,new QTableWidgetItem(entry.value("path").toString()));auto* check=new QTableWidgetItem;check->setFlags(Qt::ItemIsUserCheckable|Qt::ItemIsEnabled);check->setCheckState(entry.value("capture").toBool()?Qt::Checked:Qt::Unchecked);software_->setItem(r,2,check);}
    void saveConfig(){
        config_={{"token",token_},{"profile",profile_->currentText()},{"autoConnect",autoConnect_->isChecked()},{"captureRoot",captureRoot_->text().trimmed()},{"solarNames",solarNames_->text()},{"transitSubfolder",transitSubfolder_->text().trimmed()},{"order",order_->currentIndex()},{"port",port_->value()},{"targetFilter",targetFilter_->currentData().toString()},{"processingProfiles",processingProfiles_}};
        const auto settings=processingSettings();for(auto i=settings.begin();i!=settings.end();++i)config_.insert(i.key(),i.value());
        QJsonArray software;for(int r=0;r<software_->rowCount();++r)software.append(QJsonObject{{"key",software_->item(r,0)->data(Qt::UserRole).toString()},{"name",software_->item(r,0)->text()},{"path",software_->item(r,1)->text()},{"capture",software_->item(r,2)->checkState()==Qt::Checked}});config_.insert("software",software);
        QJsonArray steps;for(int r=0;r<steps_->rowCount();++r){auto entry=steps_->item(r,0)->data(Qt::UserRole).toJsonObject();entry.insert("enabled",steps_->item(r,0)->checkState()==Qt::Checked);steps.append(entry);}config_.insert("steps",steps);
        QString error;if(!saveJson(configPath_,config_,&error)||!saveJson(QFileInfo(configPath_).absolutePath()+"/processing-profiles/index.json",{{"profiles",processingProfiles_}},&error))problem(QStringLiteral("配置或参数库保存失败：")+error);
    }
    void api(const QString& route,const QJsonObject& body,std::function<void(bool,QJsonObject,QString)> callback,bool post=false){
        QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1/automation/%2").arg(port_->value()).arg(route)));request.setRawHeader("X-PlanetCapture-Token",token_.toUtf8());request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");request.setTransferTimeout(10000);
        auto* reply=post?network_.post(request,QJsonDocument(body).toJson(QJsonDocument::Compact)):network_.get(request);
        connect(reply,&QNetworkReply::finished,this,[reply,callback]{const auto object=QJsonDocument::fromJson(reply->readAll()).object();const bool success=reply->error()==QNetworkReply::NoError&&object.value("ok").toBool();const auto message=object.value("error").toString(reply->errorString());reply->deleteLater();callback(success,object,message);});
    }
    void loadCatalog(const QJsonObject& result){catalog_=result.value("actions").toArray();action_->clear();for(const auto& entry:catalog_){const auto a=entry.toObject();action_->addItem(a.value("label").toString(),a);}
        const auto desired=profile_->currentText();profile_->clear();for(const auto& p:result.value("profiles").toArray())profile_->addItem(p.toString());const auto chosen=desired.isEmpty()?result.value("selectedProfile").toString():desired;profile_->setCurrentText(chosen);}
    void ensureCapture(std::function<void(bool)> callback){
        api("catalog",{},[this,callback](bool ok,QJsonObject object,QString error){if(ok){loadCatalog(object);callback(true);return;}
            if(error.contains("QuickStart")||object.contains("error")){problem(QStringLiteral("端口已有程序但无法自动控制。请关闭旧的 PlanetCapture，或修改本机端口后重试。\n")+error);callback(false);return;}
            const auto path=exe("planetcapture");if(!QFileInfo(path).isFile()){problem(QStringLiteral("请在软件路径中选择随本启动器提供的 PlanetCapture.exe"));callback(false);return;}
            QProcess process;auto env=QProcessEnvironment::systemEnvironment();env.insert("PLANETCAPTURE_AUTOMATION_TOKEN",token_);process.setProcessEnvironment(env);process.setProgram(path);process.setArguments({"--automation-port",QString::number(port_->value())});process.setWorkingDirectory(QFileInfo(path).absolutePath());
            if(!process.startDetached()){problem(QStringLiteral("PlanetCapture 启动失败"));callback(false);return;}appendLog(QStringLiteral("已启动 PlanetCapture，等待本机接口…"));waitCaptureReady(60,callback);
        });
    }
    void waitCaptureReady(int attempts,std::function<void(bool)> callback){QTimer::singleShot(1000,this,[this,attempts,callback]{api("catalog",{},[this,attempts,callback](bool ok,QJsonObject o,QString e){if(ok){loadCatalog(o);callback(true);}else if(attempts>1)waitCaptureReady(attempts-1,callback);else{problem(QStringLiteral("等待 PlanetCapture 接口超时。请检查是否选择了配套版本，以及端口是否占用。\n")+e);callback(false);}});});}
    void startCapture(){if(capturing_)return;
        captureQueue_={};
        if(autoConnect_->isChecked()){if(profile_->currentText().trimmed().isEmpty()){problem(QStringLiteral("先读取并选择设备预设"));return;}captureQueue_.append(QJsonObject{{"action","profile/connect"},{"parameters",QJsonObject{{"profile",profile_->currentText()}}},{"row",-1},{"label",QStringLiteral("连接设备预设")}});}
        for(int r=0;r<steps_->rowCount();++r){if(steps_->item(r,0)->checkState()!=Qt::Checked)continue;const auto entry=steps_->item(r,0)->data(Qt::UserRole).toJsonObject();const auto descriptor=entry.value("descriptor").toObject();const auto id=descriptor.value("id").toString();auto params=entry.value("parameters").toObject();
            if(id=="sun/slew"){if(!solarSafety_->isChecked()){problem(QStringLiteral("请先勾选本次太阳光路安全确认"));return;}params.insert("solarSafetyConfirmed",true);}
            captureQueue_.append(QJsonObject{{"action",id},{"parameters",params},{"row",r},{"label",descriptor.value("label")}});steps_->item(r,3)->setText(QStringLiteral("待执行"));}
        if(captureQueue_.isEmpty()){problem(QStringLiteral("请选择设备自动连接或添加拍摄动作"));return;}
        saveConfig();capturing_=true;tabs_->setTabEnabled(2,false);captureStop_=false;captureIndex_=0;captureStart_->setEnabled(false);for(auto* w:captureEdits_)w->setEnabled(false);
        ensureCapture([this](bool ok){if(!ok){endCapture(QStringLiteral("启动失败"));return;}for(int r=3;r<software_->rowCount();++r)if(software_->item(r,2)->checkState()==Qt::Checked){const auto path=software_->item(r,1)->text().trimmed();if(!QFileInfo(path).isFile()||!QProcess::startDetached(path,{},QFileInfo(path).absolutePath())){endCapture(QStringLiteral("附加软件启动失败：")+path);return;}}nextCaptureAction();});
    }
    void endCapture(const QString& message){capturing_=false;tabs_->setTabEnabled(2,!processing_&&!scanning_);captureStart_->setEnabled(true);for(auto* w:captureEdits_)w->setEnabled(true);solarSafety_->setChecked(false);captureStatus_->setText(message);appendLog(message);}
    void nextCaptureAction(){if(captureStop_){endCapture(QStringLiteral("已停止后续步骤"));return;}if(captureIndex_>=captureQueue_.size()){endCapture(QStringLiteral("拍摄流程全部完成"));return;}
        const auto step=captureQueue_[captureIndex_].toObject();captureStatus_->setText(step.value("label").toString());const int row=step.value("row").toInt();if(row>=0)steps_->item(row,3)->setText(QStringLiteral("执行中"));appendLog(QStringLiteral("执行：")+step.value("label").toString());
        api("run",step,[this,row](bool ok,QJsonObject object,QString error){if(!ok){if(row>=0)steps_->item(row,3)->setText(QStringLiteral("失败"));endCapture(QStringLiteral("流程暂停：")+error);return;}pollCaptureJob(object.value("job").toObject().value("id").toString(),row,0);},true);
    }
    void pollCaptureJob(const QString& id,int row,int errors){QTimer::singleShot(500,this,[this,id,row,errors]{api("job",{},[this,id,row,errors](bool ok,QJsonObject object,QString error){if(!ok){if(errors<4){pollCaptureJob(id,row,errors+1);return;}endCapture(QStringLiteral("连接中断；当前动作可能仍在 PlanetCapture 中执行：")+error);return;}
        const auto job=object.value("job").toObject();if(job.value("id")!=id){endCapture(QStringLiteral("远端任务已改变，后续步骤已停止"));return;}const auto phase=job.value("phase").toString();if(phase=="running"){pollCaptureJob(id,row,0);return;}if(row>=0)steps_->item(row,3)->setText(phase=="completed"?QStringLiteral("已完成"):QStringLiteral("失败"));
        if(phase!="completed"){endCapture(QStringLiteral("流程暂停：")+job.value("message").toString());return;}++captureIndex_;nextCaptureAction();});});}
    QJsonObject processingProfile(const QString& id)const{for(const auto& v:processingProfiles_)if(v.toObject().value("id")==id)return v.toObject();return {};}
    QString processingProfileName(const QString& id)const{return id.isEmpty()?QStringLiteral("默认参数"):processingProfile(id).value("name").toString(QStringLiteral("预设已丢失，请重选"));}
    void populateProfiles(QComboBox* combo,const QString& stage,const QString& selected) {
        combo->addItem(QStringLiteral("默认参数（软件路径与参数页）"),"");
        for(const auto& v:processingProfiles_){const auto p=v.toObject();if(p.value("stage")==stage)combo->addItem(p.value("name").toString(),p.value("id").toString());}
        const int index=combo->findData(selected);if(index>=0)combo->setCurrentIndex(index);
        else if(!selected.isEmpty()){combo->addItem(QStringLiteral("预设已丢失，请重新选择"),selected);combo->setCurrentIndex(combo->count()-1);}
    }
    void assignDateParameters(){
        const int row=jobs_->currentRow();if(row<0||jobs_->isRowHidden(row)){problem(QStringLiteral("请先选择一个日期文件夹"));return;}
        const auto selected=jobAt(row);QString stackId,transitId;bool hasStack=false,hasTransit=false;
        for(int r=0;r<jobs_->rowCount();++r){const auto j=jobAt(r);if(j.source==selected.source&&j.target==selected.target){if(j.stage=="stack"){hasStack=true;stackId=j.profileId;}else {hasTransit=true;transitId=j.profileId;}}}
        QDialog dialog(this);dialog.setWindowTitle(QStringLiteral("设置日期参数 · ")+QFileInfo(selected.source).fileName());dialog.resize(570,250);auto* form=new QFormLayout(&dialog);
        auto* label=new QLabel(selected.target+"\n"+QDir::toNativeSeparators(selected.source));label->setWordWrap(true);form->addRow(label);
        auto* stack=new QComboBox;populateProfiles(stack,"stack",stackId);stack->setEnabled(hasStack);form->addRow(QStringLiteral("AS4 叠加参数"),stack);
        auto* transit=new QComboBox;populateProfiles(transit,"transit",transitId);transit->setEnabled(hasTransit);form->addRow(QStringLiteral("凌日检测参数"),transit);
        auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);form->addRow(buttons);connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        if(dialog.exec()!=QDialog::Accepted)return;
        for(int r=0;r<jobs_->rowCount();++r){auto j=jobAt(r);if(j.source==selected.source&&j.target==selected.target){j.profileId=(j.stage=="stack"?stack:transit)->currentData().toString();setJob(r,j);}}
        persistQueue();appendLog(QStringLiteral("已保存日期参数：")+selected.source);
    }
    void manageProcessingProfiles(){
        QDialog dialog(this);dialog.setWindowTitle(QStringLiteral("参数库 · 打开软件设置后记录"));dialog.resize(740,500);auto* root=new QVBoxLayout(&dialog);auto* form=new QFormLayout;
        auto* kind=new QComboBox;kind->addItem("AutoStakkert! 4","stack");kind->addItem(QStringLiteral("太阳凌日检测器"),"transit");form->addRow(QStringLiteral("处理软件"),kind);
        auto* name=new QLineEdit;name->setPlaceholderText(QStringLiteral("例如：太阳 Ha 叠加 25% / 凌日低阈值"));form->addRow(QStringLiteral("参数名称"),name);
        auto* path=pathField(form,QStringLiteral("软件已保存的参数文件"),{},QStringLiteral("参数文件 (*.as3 *.as4 *.json);;所有文件 (*)"));root->addLayout(form);
        auto* help=new QLabel(QStringLiteral("① 打开软件，手动设置需要的参数。\n② AS4 使用 Save Session 保存会话，或正常关闭后使用 LastSession.as3；凌日软件保存设置到 .sun_transit_settings.json。\n③ 选择该参数文件，填写名称，点“记录为新预设”。记录的是已保存文件，尚未保存的界面数值无法读取。"));help->setWordWrap(true);root->addWidget(help);
        auto* list=new QPlainTextEdit;list->setReadOnly(true);root->addWidget(list,1);
        auto refresh=[&]{QStringList lines;for(const auto& v:processingProfiles_){const auto p=v.toObject();lines<<stageName(p.value("stage").toString())+"  ·  "+p.value("name").toString()+"  ·  "+p.value("savedUtc").toString();}list->setPlainText(lines.join('\n'));};refresh();
        auto suggest=[&]{const auto stage=kind->currentData().toString();const auto dir=QFileInfo(exe(stage=="stack"?"as4":"transit")).absolutePath();path->setText(QDir::toNativeSeparators(dir+(stage=="stack"?"/LastSession.as3":"/.sun_transit_settings.json")));};suggest();
        connect(kind,&QComboBox::currentIndexChanged,&dialog,[&]{suggest();});
        auto* buttons=new QHBoxLayout;button(QStringLiteral("打开软件调整参数"),buttons,[&]{const auto program=exe(kind->currentData()=="stack"?"as4":"transit");if(!QFileInfo(program).isFile()||!QProcess::startDetached(program,{},QFileInfo(program).absolutePath()))QMessageBox::warning(&dialog,QStringLiteral("启动失败"),QStringLiteral("请检查软件 exe 路径"));});
        button(QStringLiteral("记录为新预设"),buttons,[&]{QJsonObject profile;QString error;
            if(!recordProcessingProfile(kind->currentData().toString(),name->text(),path->text(),QFileInfo(configPath_).absolutePath()+"/processing-profiles",&profile,&error)){QMessageBox::warning(&dialog,QStringLiteral("记录失败"),error);return;}
            processingProfiles_.append(profile);saveConfig();refresh();appendLog(QStringLiteral("已记录参数快照：")+profile.value("name").toString());name->clear();
        },true);button(QStringLiteral("关闭"),buttons,[&]{dialog.accept();});root->addLayout(buttons);dialog.exec();
    }
    void applyTargetFilter(){if(!jobs_)return;const auto target=targetFilter_->currentData().toString();for(int r=0;r<jobs_->rowCount();++r)jobs_->setRowHidden(r,!target.isEmpty()&&jobAt(r).target!=target);}
    void refreshTargetFilter(){const auto selected=targetFilter_->currentData().toString().isEmpty()?config_.value("targetFilter").toString():targetFilter_->currentData().toString();
        targetFilter_->blockSignals(true);targetFilter_->clear();targetFilter_->addItem(QStringLiteral("全部天体"),"");QStringList targets;for(int r=0;r<jobs_->rowCount();++r)if(!targets.contains(jobAt(r).target))targets<<jobAt(r).target;targets.sort();for(const auto& target:targets)targetFilter_->addItem(target,target);
        const int index=targetFilter_->findData(selected);targetFilter_->setCurrentIndex(index<0?0:index);targetFilter_->blockSignals(false);applyTargetFilter();}
    ProcessingJob jobAt(int row)const{return ProcessingJob::fromJson(jobs_->item(row,0)->data(Qt::UserRole).toJsonObject());}
    void setJob(int row,const ProcessingJob& job){auto* check=jobs_->item(row,0);if(!check){check=new QTableWidgetItem;check->setFlags(Qt::ItemIsUserCheckable|Qt::ItemIsEnabled|Qt::ItemIsSelectable);check->setCheckState(Qt::Checked);jobs_->setItem(row,0,check);}check->setData(Qt::UserRole,job.json());
        const QStringList values{job.target,QFileInfo(job.source).fileName()+QStringLiteral(" · %1 份").arg(job.inputs.isEmpty()?1:job.inputs.size()),stageName(job.stage),processingProfileName(job.profileId),job.state=="completed"?QStringLiteral("已完成"):job.state=="running"?QStringLiteral("处理中"):job.state=="failed"?QStringLiteral("失败：")+job.message:QStringLiteral("待处理")};
        for(int c=0;c<values.size();++c){auto* item=jobs_->item(row,c+1);if(!item){item=new QTableWidgetItem;jobs_->setItem(row,c+1,item);}item->setText(values[c]);item->setToolTip(c==1?job.source:job.message);}}
    void sortJobs(){QVector<ProcessingJob> list;QHash<QString,Qt::CheckState> checks;for(int r=0;r<jobs_->rowCount();++r){const auto j=jobAt(r);list<<j;checks[j.id]=jobs_->item(r,0)->checkState();}
        const int order=order_->currentIndex();std::stable_sort(list.begin(),list.end(),[order](const auto& a,const auto& b){if(order&&a.stage!=b.stage)return order==1?a.stage=="transit":a.stage=="stack";if(a.source!=b.source)return a.source.localeAwareCompare(b.source)<0;return a.stage<b.stage;});jobs_->clearContents();jobs_->setRowCount(list.size());for(int r=0;r<list.size();++r){setJob(r,list[r]);jobs_->item(r,0)->setCheckState(checks.value(list[r].id,Qt::Checked));}}
    void scan(){if(scanning_||processing_)return;const auto root=captureRoot_->text().trimmed();if(!QFileInfo(root).isDir()){problem(QStringLiteral("请选择存在的拍摄主文件夹"));return;}const auto sub=transitSubfolder_->text().trimmed();if(sub.isEmpty()||sub.contains('/')||sub.contains('\\')||sub=="."||sub==".."){problem(QStringLiteral("凌日结果子目录应为单个文件夹名，例如 SE"));return;}
        const auto desiredFilter=targetFilter_->count()>1?targetFilter_->currentData().toString():config_.value("targetFilter").toString();
        saveConfig();scanning_=true;setProcessingEnabled();processStatus_->setText(QStringLiteral("正在扫描天体、日期文件夹和已有处理记录…"));auto* watcher=new QFutureWatcher<ScanResult>(this);connect(watcher,&QFutureWatcher<ScanResult>::finished,this,[this,watcher,root,desiredFilter]{const auto result=watcher->result();watcher->deleteLater();scanning_=false;setProcessingEnabled();if(!result.error.isEmpty()){problem(result.error);return;}jobs_->clearContents();jobs_->setRowCount(result.jobs.size());for(int r=0;r<result.jobs.size();++r)setJob(r,result.jobs[r]);sortJobs();restoreSavedOrder(root);runRoot_=root;refreshTargetFilter();const int filterIndex=targetFilter_->findData(desiredFilter);targetFilter_->setCurrentIndex(filterIndex<0?0:filterIndex);persistQueue();processStatus_->setText(QStringLiteral("视频 %1 份；已有叠加 %2 份、凌日 %3 份；待处理日期批次 %4 项。").arg(result.sources).arg(result.stacked).arg(result.transitDone).arg(result.jobs.size()));});
        watcher->setFuture(QtConcurrent::run([root,sub,names=solarNames_->text().split(QRegularExpression("[,，]"),Qt::SkipEmptyParts)]{return scanCaptureRoot(root,sub,names);}));
    }
    void restoreQueue(){
        const auto root=captureRoot_->text().trimmed();if(!QFileInfo(root).isDir())return;
        const auto entries=readJson(root+"/.quickstart/queue.json").value("jobs").toArray();
        for(const auto& entry:entries){const auto object=entry.toObject();auto job=ProcessingJob::fromJson(object);const QFileInfo source(job.source);
            if(job.inputs.isEmpty()||!processingInputsValid(root,job)||job.state=="completed"||isProcessingJobComplete(root,job))continue;
            if(job.state=="running"){job.state="pending";job.message=QStringLiteral("上次运行中断，等待重试");}
            const int row=jobs_->rowCount();jobs_->insertRow(row);setJob(row,job);jobs_->item(row,0)->setCheckState(object.value("enabled").toBool(true)?Qt::Checked:Qt::Unchecked);
        }
        runRoot_=root;refreshTargetFilter();if(jobs_->rowCount())processStatus_->setText(QStringLiteral("已恢复上次日期批次 %1 项，可继续处理或重新扫描。").arg(jobs_->rowCount()));
    }
    void restoreSavedOrder(const QString& root){
        QHash<QString,QJsonObject> previous;QHash<QString,int> rank;int index=0;
        for(const auto& entry:readJson(root+"/.quickstart/queue.json").value("jobs").toArray()){const auto o=entry.toObject();rank.insert(o.value("id").toString(),index++);previous.insert(o.value("id").toString(),o);}
        QVector<ProcessingJob> list;for(int r=0;r<jobs_->rowCount();++r)list<<jobAt(r);
        std::stable_sort(list.begin(),list.end(),[&](const auto& a,const auto& b){return rank.value(a.id,INT_MAX)<rank.value(b.id,INT_MAX);});
        const auto assignments=readJson(root+"/.quickstart/date-parameters.json");
        jobs_->clearContents();for(int r=0;r<list.size();++r){auto j=list[r];j.profileId=assignments.value(j.id).toString(previous.value(j.id).value("profileId").toString());setJob(r,j);jobs_->item(r,0)->setCheckState(previous.value(j.id).value("enabled").toBool(true)?Qt::Checked:Qt::Unchecked);}
    }
    void persistQueue(){
        if(runRoot_.isEmpty())return;
        std::unique_ptr<QLockFile> localLock;
        if(!rootLock_){QDir().mkpath(runRoot_+"/.quickstart");localLock=std::make_unique<QLockFile>(runRoot_+"/.quickstart/processing.lock");localLock->setStaleLockTime(0);if(!localLock->tryLock())return;}
        auto assignments=readJson(runRoot_+"/.quickstart/date-parameters.json");QJsonArray entries;for(int r=0;r<jobs_->rowCount();++r){auto j=jobAt(r).json();assignments.insert(jobAt(r).id,jobAt(r).profileId);j.insert("enabled",jobs_->item(r,0)->checkState()==Qt::Checked);entries.append(j);}QString error;if(!saveJson(runRoot_+"/.quickstart/queue.json",{{"jobs",entries},{"savedUtc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}},&error)||!saveJson(runRoot_+"/.quickstart/date-parameters.json",assignments,&error))appendLog(QStringLiteral("队列或日期参数保存失败：")+error);
    }
    void setProcessingEnabled(){for(auto* w:processEdits_)w->setEnabled(!processing_&&!scanning_);processStart_->setEnabled(!processing_&&!scanning_);processPause_->setEnabled(processing_);processCancel_->setEnabled(processing_);tabs_->setTabEnabled(2,!processing_&&!capturing_&&!scanning_);}
    void startProcessing(){if(processing_||scanning_)return;if(runRoot_.isEmpty()||QDir::cleanPath(runRoot_)!=QDir::cleanPath(captureRoot_->text().trimmed())){problem(QStringLiteral("请先扫描当前拍摄主文件夹"));return;}
        processRows_.clear();for(int r=0;r<jobs_->rowCount();++r)if(!jobs_->isRowHidden(r)&&jobs_->item(r,0)->checkState()==Qt::Checked&&jobAt(r).state!="completed")processRows_<<r;
        if(processRows_.isEmpty()){problem(QStringLiteral("没有勾选待处理任务"));return;}
        QDir().mkpath(runRoot_+"/.quickstart");rootLock_=std::make_unique<QLockFile>(runRoot_+"/.quickstart/processing.lock");rootLock_->setStaleLockTime(0);if(!rootLock_->tryLock()){rootLock_.reset();problem(QStringLiteral("此主文件夹已有启动器在处理，请等待它完成"));return;}
        saveConfig();runSettings_=processingSettings();runJobSettings_.clear();
        const auto frozen=runRoot_+"/.quickstart/parameter-runs/"+QUuid::createUuid().toString(QUuid::WithoutBraces);QDir().mkpath(frozen);
        for(const int row:processRows_) {
            const auto job=jobAt(row);auto settings=runSettings_;const auto presetKey=job.stage=="transit"?QString("transitConfig"):job.objectKind=="solar"?QString("solarPreset"):job.objectKind=="lunar"?QString("moonPreset"):QString("planetPreset");
            QString path=settings.value(presetKey).toString();bool explicitPreset=!path.isEmpty();
            if(!job.profileId.isEmpty()) {
                const auto p=processingProfile(job.profileId);path=p.value("path").toString();QFile file(path);
                if(p.isEmpty()||p.value("stage")!=job.stage||!file.open(QIODevice::ReadOnly)||QString::fromLatin1(QCryptographicHash::hash(file.readAll(),QCryptographicHash::Sha256).toHex())!=p.value("sha256").toString()){rootLock_.reset();problem(QStringLiteral("日期参数预设缺失或文件被修改，请重新记录并选择：")+processingProfileName(job.profileId));return;}
                explicitPreset=true;
            }
            if(path.isEmpty()&&job.stage=="stack") {path=QFileInfo(exe("as4")).absolutePath()+"/LastSession.as3";if(!QFileInfo(path).isFile())path=":/quickstart/as4_defaults.as3";}
            if(!path.isEmpty()) {
                const auto copy=frozen+"/"+job.id+(job.stage=="stack"?".as3":".json");
                if(!QFile::copy(path,copy)){rootLock_.reset();problem(QStringLiteral("无法保存本轮日期参数快照：")+path);return;}settings.insert(presetKey,copy);
            }
            settings.insert("as4ExplicitPreset",explicitPreset);runJobSettings_.insert(job.id,settings);
        }
        processing_=true;pauseAfterCurrent_=false;processIndex_=0;progress_->setRange(0,processRows_.size());progress_->setValue(0);setProcessingEnabled();nextProcessingJob();
    }
    void nextProcessingJob(){if(processIndex_>=processRows_.size()){processing_=false;rootLock_.reset();currentProcessRow_=-1;processStatus_->setText(QStringLiteral("当前天体下全部选中日期批处理完成"));setProcessingEnabled();persistQueue();return;}currentProcessRow_=processRows_[processIndex_++];auto j=jobAt(currentProcessRow_);j.state="running";j.message.clear();setJob(currentProcessRow_,j);progress_->setValue(processIndex_-1);processStatus_->setText(QStringLiteral("%1 / %2 · %3 · %4").arg(processIndex_).arg(processRows_.size()).arg(stageName(j.stage),QFileInfo(j.source).fileName()));persistQueue();runner_.run(runRoot_,j,runJobSettings_.value(j.id));}
    void closeEvent(QCloseEvent* event)override{if(capturing_||processing_||scanning_){QMessageBox::information(this,QStringLiteral("任务进行中"),QStringLiteral("请先停止后续拍摄步骤，或暂停 / 取消当前处理任务，再关闭启动器。"));event->ignore();return;}saveConfig();persistQueue();event->accept();}
};
}
int main(int argc,char** argv){
    QApplication app(argc,argv);QApplication::setApplicationName("PlanetCaptureQuickStart");QApplication::setApplicationVersion("1.1.0");QApplication::setOrganizationName("PlanetCapture");const auto args=app.arguments();
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyh.ttc"));
    app.setFont(QFont(QStringLiteral("Microsoft YaHei"),10));
    if(args.contains("--record-profile")) {const int i=args.indexOf("--record-profile"),dest=args.indexOf("--output");if(i+4>=args.size()||dest<0||dest+1>=args.size())return 2;QJsonObject profile;QString error;const bool ok=recordProcessingProfile(args[i+1],args[i+2],args[i+3],args[i+4],&profile,&error);saveJson(args[dest+1],{{"ok",ok},{"profile",profile},{"error",error}});return ok?0:1;}
    if(args.contains("--scan")){const int i=args.indexOf("--scan");if(i+1>=args.size())return 2;const auto result=scanCaptureRoot(args[i+1],"SE",{QStringLiteral("太阳"),"Sun","Solar"});QJsonArray jobs;for(const auto& j:result.jobs)jobs.append(j.json());const QJsonObject out{{"sources",result.sources},{"stacked",result.stacked},{"transitDone",result.transitDone},{"jobs",jobs},{"error",result.error}};const int dest=args.indexOf("--output");if(dest>=0&&dest+1<args.size())return saveJson(args[dest+1],out)&&result.error.isEmpty()?0:1;QFile f;f.open(stdout,QIODevice::WriteOnly);f.write(QJsonDocument(out).toJson());return result.error.isEmpty()?0:1;}
    if(args.contains("--process-one")){const int i=args.indexOf("--process-one");if(i+4>=args.size())return 2;const QFileInfo source(args[i+1]);ProcessingJob j;j.source=source.absoluteFilePath();j.stage=args[i+2];j.size=source.size();j.modified=source.lastModified().toMSecsSinceEpoch();j.target=source.dir().dirName();j.id=QString::fromLatin1(QCryptographicHash::hash((QDir(args[i+3]).relativeFilePath(j.source).toCaseFolded()+"|"+j.stage).toUtf8(),QCryptographicHash::Sha256).toHex());ProcessingRunner runner;runner.log=[](const QString& text){qInfo().noquote()<<text;};runner.finished=[&app](bool ok,const QString& m,const QString& p){qInfo().noquote()<<m<<p;app.exit(ok?0:1);};QTimer::singleShot(0,&runner,[&]{runner.run(args[i+3],j,readJson(args[i+4]));});return app.exec();}
    const int configIndex=args.indexOf("--config");const auto path=configIndex>=0&&configIndex+1<args.size()?args[configIndex+1]:QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/settings.json";
    Launcher window(path);window.show();
    const int workflow=args.indexOf("--workflow-smoke");if(workflow>=0&&workflow+1<args.size())QTimer::singleShot(0,&window,[&]{window.runWorkflowSmoke(args[workflow+1]);});
    const int panel=args.indexOf("--dialog-screenshot");if(panel>=0&&panel+2<args.size())QTimer::singleShot(0,&window,[&]{window.screenshotProcessingDialog(args[panel+1],args[panel+2]);});
    const int dateSmoke=args.indexOf("--date-parameters-smoke");if(dateSmoke>=0&&dateSmoke+1<args.size())QTimer::singleShot(0,&window,[&]{window.runDateParametersSmoke(args[dateSmoke+1]);});
    const int profileSmoke=args.indexOf("--profile-dialog-smoke");if(profileSmoke>=0&&profileSmoke+4<args.size())QTimer::singleShot(0,&window,[&]{window.runProfileRecordingSmoke(args[profileSmoke+1],args[profileSmoke+2],args[profileSmoke+3],args[profileSmoke+4]);});
    const int screenshot=args.indexOf("--screenshot");if(screenshot>=0&&screenshot+1<args.size())QTimer::singleShot(600,&window,[&]{const int t=args.indexOf("--tab");if(t>=0&&t+1<args.size())window.findChild<QTabWidget*>()->setCurrentIndex(args[t+1].toInt());window.grab().save(args[screenshot+1]);app.exit(0);});return app.exec();
}
