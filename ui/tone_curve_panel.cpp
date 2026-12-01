#include "tone_curve_panel.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QKeyEvent>

namespace planetcapture::ui {
namespace {
class CurveCanvas final : public QWidget {
public:
    const DisplayTone* tone{};
    int channel{}, selected{};
    std::function<void(int,int,int)> edit;
    std::function<void(int)> remove;
    explicit CurveCanvas(QWidget* parent):QWidget(parent) { setMinimumSize(220,180); setFocusPolicy(Qt::StrongFocus); setObjectName("toneCurveCanvas"); }
    QRectF plot() const { return rect().adjusted(16,12,-12,-22); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.fillRect(rect(),QColor("#09131c"));
        const auto box=plot(); p.setPen(QColor("#294052"));
        for(int i=0;i<=4;++i) { p.drawLine(QPointF(box.left()+box.width()*i/4.,box.top()),QPointF(box.left()+box.width()*i/4.,box.bottom())); p.drawLine(QPointF(box.left(),box.top()+box.height()*i/4.),QPointF(box.right(),box.top()+box.height()*i/4.)); }
        p.setPen(QColor("#526371"));p.drawLine(box.bottomLeft(),box.topRight());
        const QColor colors[]={QColor("#dce7ef"),QColor("#ff7979"),QColor("#6ce09a"),QColor("#73baff")};
        if (!tone) return;
        QPainterPath path;
        for(int x=0;x<256;++x) { QPointF point(box.left()+x/255.*box.width(),box.bottom()-toneCurveValue(tone->channels[channel],x/255.)*box.height()); if(x==0)path.moveTo(point);else path.lineTo(point); }
        p.setPen(QPen(colors[channel],2));p.drawPath(path);
        int i=0;for(const auto& point:tone->channels[channel]) { const QPointF pos(box.left()+point.x()*box.width(),box.bottom()-point.y()*box.height()); p.setBrush(i++==selected?QColor("#ffca62"):colors[channel]);p.drawEllipse(pos,4,4); }
        p.setPen(QColor("#93a4b4"));p.drawText(QRectF(box.left(),box.bottom()+3,box.width(),18),Qt::AlignCenter,tr("输入 0 → 255"));
    }
    void mousePressEvent(QMouseEvent* e) override {
        if(!tone || !plot().contains(e->position()))return;
        setFocus();const auto box=plot();int found=-1;double best=11.;
        for(std::size_t i=0;i<tone->channels[channel].size();++i) { const auto& p=tone->channels[channel][i]; const double d=std::hypot(box.left()+p.x()*box.width()-e->position().x(),box.bottom()-p.y()*box.height()-e->position().y());if(d<best){found=static_cast<int>(i);best=d;} }
        if(e->button()==Qt::RightButton) { if(found>0 && found+1<static_cast<int>(tone->channels[channel].size()))remove(found);return; }
        if(e->button()!=Qt::LeftButton)return;
        edit(found,qRound((e->position().x()-box.left())/box.width()*255),qRound((box.bottom()-e->position().y())/box.height()*255));
    }
    void mouseMoveEvent(QMouseEvent* e) override { if(!(e->buttons()&Qt::LeftButton))return;const auto box=plot();edit(selected,qRound((e->position().x()-box.left())/box.width()*255),qRound((box.bottom()-e->position().y())/box.height()*255)); }
    void keyPressEvent(QKeyEvent* e) override { if(e->key()==Qt::Key_Delete || e->key()==Qt::Key_Backspace)remove(selected);else QWidget::keyPressEvent(e); }
};
}
ToneCurvePanel::ToneCurvePanel(QWidget* parent):QWidget(parent) {
    setObjectName("previewToneCurves");
    const auto saved=QJsonDocument::fromJson(QSettings{}.value("preview/toneCurves").toByteArray());
    if(saved.isObject()) toneFromJson(saved.object(),&tone_);
    auto* layout=new QVBoxLayout(this);auto* row=new QHBoxLayout;
    enabled_=new QCheckBox(tr("启用曲线"),this);enabled_->setObjectName("toneCurvesEnabled");enabled_->setChecked(tone_.curvesEnabled);row->addWidget(enabled_);
    channel_=new QComboBox(this);channel_->setObjectName("toneCurveChannel");channel_->addItems({tr("RGB 总通道"),tr("红 R"),tr("绿 G"),tr("蓝 B")});row->addWidget(channel_);layout->addLayout(row);
    auto* canvas=new CurveCanvas(this);canvas_=canvas;canvas->tone=&tone_;layout->addWidget(canvas,1);
    auto* values=new QHBoxLayout;input_=new QSpinBox(this);output_=new QSpinBox(this);input_->setObjectName("toneCurveInput");output_->setObjectName("toneCurveOutput");input_->setRange(0,255);output_->setRange(0,255);
    values->addWidget(new QLabel(tr("输入"),this));values->addWidget(input_);values->addWidget(new QLabel(tr("输出"),this));values->addWidget(output_);layout->addLayout(values);
    auto* buttons=new QHBoxLayout;auto* reset=new QPushButton(tr("重置当前通道"),this);auto* all=new QPushButton(tr("全部重置"),this);auto* contrast=new QPushButton(tr("S 形对比"),this);reset->setObjectName("toneCurveResetChannel");all->setObjectName("toneCurveResetAll");buttons->addWidget(contrast);buttons->addWidget(reset);buttons->addWidget(all);layout->addLayout(buttons);
    auto* hint=new QLabel(tr("点击添加控制点，拖动或输入数值调整；右键 / Delete 删除中间点。仅影响预览，自动保存。"),this);hint->setWordWrap(true);layout->addWidget(hint);
    canvas->edit=[this](int i,int x,int y){editPoint(i,x,y);};
    canvas->remove=[this](int i){auto& points=tone_.channels[channel_->currentIndex()];if(i>0 && i+1<static_cast<int>(points.size())){points.erase(points.begin()+i);selected_=std::min(i,static_cast<int>(points.size())-1);refresh(true);}};
    connect(channel_,&QComboBox::currentIndexChanged,this,[this]{selected_=0;refresh(false);});
    connect(enabled_,&QCheckBox::toggled,this,[this](bool on){tone_.curvesEnabled=on;refresh(true);});
    connect(input_,&QSpinBox::valueChanged,this,[this](int value){editPoint(selected_,value,output_->value());});
    connect(output_,&QSpinBox::valueChanged,this,[this](int value){editPoint(selected_,input_->value(),value);});
    connect(reset,&QPushButton::clicked,this,[this]{tone_.channels[channel_->currentIndex()]={{0,0},{1,1}};selected_=0;refresh(true);});
    connect(all,&QPushButton::clicked,this,[this]{tone_=DisplayTone{};selected_=0;refresh(true);});
    connect(contrast,&QPushButton::clicked,this,[this]{tone_.channels[channel_->currentIndex()]={{0,0},{64/255.,44/255.},{192/255.,212/255.},{1,1}};tone_.curvesEnabled=true;selected_=1;refresh(true);});
    refresh(false);
}
void ToneCurvePanel::editPoint(int index,int x,int y) {
    auto& points=tone_.channels[channel_->currentIndex()];x=std::clamp(x,0,255);y=std::clamp(y,0,255);
    if(index<0) {
        if(points.size()>=16)return;
        auto it=std::lower_bound(points.begin(),points.end(),x/255.,[](const QPointF& p,double v){return p.x()<v;});
        if(it!=points.end() && qRound(it->x()*255)==x)index=static_cast<int>(it-points.begin());
        else {index=static_cast<int>(it-points.begin());points.insert(it,QPointF(x/255.,y/255.));}
    }
    if(index>=static_cast<int>(points.size()))return;
    if(index==0)x=0;else if(index+1==static_cast<int>(points.size()))x=255;
    else x=std::clamp(x,qRound(points[index-1].x()*255)+1,qRound(points[index+1].x()*255)-1);
    points[index]={x/255.,y/255.};selected_=index;tone_.curvesEnabled=true;refresh(true);
}
void ToneCurvePanel::refresh(bool save) {
    const QSignalBlocker inputBlock(input_),outputBlock(output_),enableBlock(enabled_);
    const auto& point=tone_.channels[channel_->currentIndex()][selected_];input_->setValue(qRound(point.x()*255));output_->setValue(qRound(point.y()*255));input_->setEnabled(selected_>0 && selected_+1<static_cast<int>(tone_.channels[channel_->currentIndex()].size()));enabled_->setChecked(tone_.curvesEnabled);
    auto* canvas=static_cast<CurveCanvas*>(canvas_);canvas->channel=channel_->currentIndex();canvas->selected=selected_;canvas->update();
    if(save){QSettings{}.setValue("preview/toneCurves",QJsonDocument(toneToJson(tone_)).toJson(QJsonDocument::Compact));if(onChanged)onChanged(tone_);}
}
}
