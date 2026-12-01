#include "solar_color_panel.hpp"
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QJsonObject>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace planetcapture::ui {
SolarColorLut makeSolarColorLut(std::vector<ColorGradientStop> stops){
    std::erase_if(stops,[](const auto& s){return !std::isfinite(s.position)||!std::isfinite(s.midpoint)||!s.color.isValid();});
    if(stops.empty())stops={{0,Qt::black,.5},{1,Qt::white,.5}};
    for(auto& s:stops){s.position=std::clamp(s.position,0.,1.);s.midpoint=std::clamp(s.midpoint,.01,.99);}
    std::stable_sort(stops.begin(),stops.end(),[](const auto& a,const auto& b){return a.position<b.position;});
    SolarColorLut lut{};
    for(int i=0;i<256;++i){const double x=i/255.;auto upper=std::upper_bound(stops.begin(),stops.end(),x,[](double v,const auto& s){return v<s.position;});
        if(upper==stops.begin()){lut[i]=upper->color.rgb();continue;}if(upper==stops.end()){lut[i]=stops.back().color.rgb();continue;}
        const auto& a=*(upper-1);const auto& b=*upper;
        double t=(x-a.position)/std::max(1e-9,b.position-a.position);t=std::pow(std::clamp(t,0.,1.),std::log(.5)/std::log(a.midpoint));
        const auto mix=[t](int l,int r){return static_cast<int>(std::lround(l+(r-l)*t));};
        lut[i]=qRgb(mix(a.color.red(),b.color.red()),mix(a.color.green(),b.color.green()),mix(a.color.blue(),b.color.blue()));
    }return lut;
}
namespace {
class GradientStrip final:public QWidget {
public:
    std::vector<ColorGradientStop>* stops{}; std::function<void()> changed; int selected{}; bool middle{};
    explicit GradientStrip(QWidget* parent):QWidget(parent){setMinimumHeight(74);setMinimumWidth(300);}
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);if(!stops)return;const auto lut=makeSolarColorLut(*stops);
        for(int x=10;x<width()-10;++x){p.setPen(QColor::fromRgb(lut[std::clamp((x-10)*255/std::max(1,width()-20),0,255)]));p.drawLine(x,6,x,44);}
        for(int i=0;i<static_cast<int>(stops->size());++i){const auto& s=(*stops)[i];const int x=10+static_cast<int>(s.position*(width()-20));p.setPen(i==selected?Qt::white:Qt::gray);p.setBrush(s.color);p.drawPolygon(QPolygon{{x,45},{x-6,60},{x+6,60}});
            if(i+1<static_cast<int>(stops->size())){const int m=10+static_cast<int>((s.position+((*stops)[i+1].position-s.position)*s.midpoint)*(width()-20));p.setBrush(Qt::white);p.drawPolygon(QPolygon{{m,0},{m-4,4},{m,8},{m+4,4}});}
        }
    }
    void mousePressEvent(QMouseEvent* e)override{
        if(!stops)return;double best=100;middle=e->position().y()<22;
        for(int i=0;i<static_cast<int>(stops->size());++i){double position=(*stops)[i].position;if(middle){if(i+1==static_cast<int>(stops->size()))continue;position+=((*stops)[i+1].position-position)*(*stops)[i].midpoint;}
            const double distance=std::abs(e->position().x()-(10+position*(width()-20)));if(distance<best){best=distance;selected=i;}}
        if(changed)changed();update();
    }
    void mouseMoveEvent(QMouseEvent* e)override{
        if(!stops||!(e->buttons()&Qt::LeftButton))return;
        double x=std::clamp((e->position().x()-10)/std::max(1,width()-20),0.,1.);auto& s=(*stops)[selected];
        if(middle&&selected+1<static_cast<int>(stops->size()))s.midpoint=std::clamp((x-s.position)/std::max(1e-9,(*stops)[selected+1].position-s.position),.01,.99);
        else if(selected>0&&selected+1<static_cast<int>(stops->size()))s.position=std::clamp(x,(*stops)[selected-1].position+.001,(*stops)[selected+1].position-.001);
        if(changed)changed();update();
    }
};
}
SolarColorPanel::SolarColorPanel(QWidget* parent):QWidget(parent){
    setObjectName("solarColorPanel");QSettings settings;enabled_=settings.value("solarColor/enabled",false).toBool();mode_=settings.value("solarColor/mode",0).toInt();single_=QColor(settings.value("solarColor/single","#ffa02d").toString());
    const auto array=QJsonDocument::fromJson(settings.value("solarColor/stops").toByteArray()).array();
    for(const auto& v:array){const auto o=v.toObject();QColor c(o["color"].toString());const double x=o["position"].toDouble(-1);if(c.isValid()&&std::isfinite(x)&&x>=0&&x<=1)stops_.push_back({x,c,std::clamp(o["midpoint"].toDouble(.5),.01,.99)});}
    if(stops_.size()<2)stops_={{0,Qt::black,.5},{.5,QColor("#e84c0a"),.5},{1,QColor("#fff1ab"),.5}};
    std::sort(stops_.begin(),stops_.end(),[](const auto&a,const auto&b){return a.position<b.position;});
    stops_.erase(std::unique(stops_.begin(),stops_.end(),[](const auto&a,const auto&b){return b.position-a.position<.002;}),stops_.end());
    if(stops_.front().position>0)stops_.insert(stops_.begin(),{0,stops_.front().color,.5});
    if(stops_.back().position<1)stops_.push_back({1,stops_.back().color,.5});
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);
    auto* row=new QHBoxLayout;auto* enable=new QCheckBox(tr("太阳预览上色（不改录像）"),this);enable->setObjectName("solarColorEnabled");enable->setChecked(enabled_);layout->addWidget(enable);
    auto* mode=new QComboBox(this);mode->addItems({tr("单色"),tr("渐变色")});mode->setCurrentIndex(std::clamp(mode_,0,1));row->addWidget(mode);
    auto* color=new QPushButton(tr("单色选择"),this);row->addWidget(color);
    auto* edit=new QPushButton(tr("编辑渐变…"),this);edit->setObjectName("solarGradientEditorButton");row->addWidget(edit);layout->addLayout(row);
    connect(enable,&QCheckBox::toggled,this,[this](bool v){enabled_=v;changed();});connect(mode,&QComboBox::currentIndexChanged,this,[this](int v){mode_=v;changed();});
    connect(color,&QPushButton::clicked,this,[this]{const auto c=QColorDialog::getColor(single_,this,tr("单色上色"));if(c.isValid()){single_=c;changed();}});
    connect(edit,&QPushButton::clicked,this,[this]{openGradientEditor();});
}
void SolarColorPanel::setHandler(std::function<void(bool,const SolarColorLut&)> handler){handler_=std::move(handler);changed();}
void SolarColorPanel::setSolarTargetActive(bool active){active_=active;changed();}
void SolarColorPanel::changed(){
    QSettings settings;settings.setValue("solarColor/enabled",enabled_);settings.setValue("solarColor/mode",mode_);settings.setValue("solarColor/single",single_.name());
    QJsonArray array;for(const auto& s:stops_)array.push_back(QJsonObject{{"position",s.position},{"color",s.color.name()},{"midpoint",s.midpoint}});settings.setValue("solarColor/stops",QJsonDocument(array).toJson(QJsonDocument::Compact));
    if(handler_)handler_(enabled_&&active_,makeSolarColorLut(mode_==0?std::vector<ColorGradientStop>{{0,Qt::black,.5},{1,single_,.5}}:stops_));
}
void SolarColorPanel::openGradientEditor(){
    if(editor_){editor_->show();editor_->raise();editor_->activateWindow();return;}
    auto* dialog=new QDialog(this);dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setWindowTitle(tr("太阳渐变编辑器"));dialog->resize(520,270);
    editor_=dialog;dialog->setObjectName("solarGradientEditor");
    auto* layout=new QVBoxLayout(dialog);auto* hint=new QLabel(tr("下方色标控制关键颜色；上方菱形控制两种颜色间的 50% 过渡点。拖动手柄或输入百分比；设置即时应用并保存。"),dialog);hint->setWordWrap(true);layout->addWidget(hint);
    auto* strip=new GradientStrip(dialog);strip->stops=&stops_;layout->addWidget(strip);
    auto* row=new QHBoxLayout;auto* position=new QDoubleSpinBox(dialog);position->setRange(0,100);position->setSuffix(" %");position->setDecimals(2);
    auto* midpoint=new QDoubleSpinBox(dialog);midpoint->setRange(1,99);midpoint->setSuffix(" %");midpoint->setDecimals(2);
    auto* color=new QPushButton(tr("关键点颜色"),dialog);auto* add=new QPushButton(tr("添加色标"),dialog);auto* remove=new QPushButton(tr("删除色标"),dialog);
    row->addWidget(new QLabel(tr("位置"),dialog));row->addWidget(position);row->addWidget(color);row->addWidget(new QLabel(tr("过渡点"),dialog));row->addWidget(midpoint);layout->addLayout(row);layout->addWidget(add);layout->addWidget(remove);
    auto refresh=[this,strip,position,midpoint,remove]{strip->selected=std::clamp(strip->selected,0,static_cast<int>(stops_.size())-1);const auto& s=stops_[strip->selected];const QSignalBlocker a(position),b(midpoint);position->setValue(s.position*100);position->setEnabled(strip->selected>0&&strip->selected+1<static_cast<int>(stops_.size()));midpoint->setValue(s.midpoint*100);midpoint->setEnabled(strip->selected+1<static_cast<int>(stops_.size()));remove->setEnabled(strip->selected>0&&strip->selected+1<static_cast<int>(stops_.size()));strip->update();};
    strip->changed=[this,refresh]{changed();refresh();};
    connect(position,&QDoubleSpinBox::valueChanged,dialog,[this,strip,refresh](double v){const int i=strip->selected;if(i>0&&i+1<static_cast<int>(stops_.size()))stops_[i].position=std::clamp(v/100,stops_[i-1].position+.001,stops_[i+1].position-.001);changed();refresh();});
    connect(midpoint,&QDoubleSpinBox::valueChanged,dialog,[this,strip](double v){stops_[strip->selected].midpoint=v/100;changed();strip->update();});
    connect(color,&QPushButton::clicked,dialog,[this,strip,dialog]{auto& s=stops_[strip->selected];const auto c=QColorDialog::getColor(s.color,dialog);if(c.isValid()){s.color=c;changed();strip->update();}});
    connect(add,&QPushButton::clicked,dialog,[this,strip,refresh]{if(stops_.size()>=32)return;int i=std::min(strip->selected,static_cast<int>(stops_.size())-2);if(stops_[i+1].position-stops_[i].position<.004)return;const double x=(stops_[i].position+stops_[i+1].position)/2;const auto lut=makeSolarColorLut(stops_);stops_.insert(stops_.begin()+i+1,{x,QColor::fromRgb(lut[static_cast<int>(x*255)]),.5});strip->selected=i+1;changed();refresh();});
    connect(remove,&QPushButton::clicked,dialog,[this,strip,refresh]{const int i=strip->selected;if(i>0&&i+1<static_cast<int>(stops_.size())){stops_.erase(stops_.begin()+i);--strip->selected;changed();refresh();}});
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close,dialog);connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::close);layout->addWidget(buttons);refresh();dialog->show();
}
}
