#include "planetary_image_analysis.hpp"
#include "roi_overview.hpp"
#include <QApplication>
#include <QMouseEvent>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <numbers>
#include <stdexcept>

using namespace planetcapture;
using namespace planetcapture::ui;
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

Frame image(unsigned width,unsigned height, const std::function<double(double,double)>& f, bool deep=false)
{
    Frame frame;
    frame.descriptor.width=width; frame.descriptor.height=height;
    frame.descriptor.pixelFormat=deep?PixelFormat::Mono16:PixelFormat::Mono8;
    frame.descriptor.strideBytes=width*(deep?2:1)+8;
    frame.data=std::make_shared<std::vector<std::byte>>(std::size_t(frame.descriptor.strideBytes)*height);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        auto value=std::clamp(f(x,y),0.,1.);
        auto* p=frame.data->data()+std::size_t(y)*frame.descriptor.strideBytes+x*(deep?2:1);
        if (deep) {
            auto v=unsigned(std::llround(value*65535)); p[0]=std::byte(v&255); p[1]=std::byte(v>>8);
        } else p[0]=std::byte(unsigned(std::llround(value*255)));
    }
    return frame;
}
double texture(double x,double y)
{
    return .43+.13*std::sin(.19*x+.093*y)+.10*std::cos(.087*x-.24*y)+
        .10*std::sin(.29*x+.31*y)+.06*std::cos(.43*x-.12*y)+
        .045*std::sin(.0025*x*y);
}
void testMetrics()
{
    const auto sharp=image(192,192,[](double x,double y) {
        return .5+.17*std::sin(.3*x)+.17*std::sin(1.15*y);
    },true);
    const auto soft=image(192,192,[](double x,double y) {
        return .5+.16*std::sin(.3*x)+.015*std::sin(1.15*y);
    },true);
    const auto a=measureFocusDetail(sharp,{},Brenner|Fourier), b=measureFocusDetail(soft,{},Brenner|Fourier);
    std::cout<<"focus sharp "<<a.brenner<<' '<<a.fourier<<" soft "<<b.brenner<<' '<<b.fourier<<"\n";
    require(a.brenner>3*b.brenner && a.fourier>b.fourier+.3,"both focus metrics should prefer sharp surface");
    const auto uniform=measureFocusDetail(image(128,128,[](double,double){return .3;}),{},Brenner|Fourier);
    require(uniform.brenner<1e-10 && uniform.fourier<1e-10,"uniform image has no focus signal");
    require(measureFocusDetail(sharp,{12,12,96,96},Brenner).fourier==0,"unrequested FFT remains disabled");
}
void testRegistration()
{
    const auto reference=image(240,220,texture,true);
    const auto locked=lockSurfaceGuide(reference,{40,36,160,150},118,110,7);
    require(bool(locked),"lock feature reference");
    const auto moved=image(240,220,[](double x,double y){
        if (x<75 && y<70) return 0.98; // brighter unrelated spot elsewhere in search
        return .12+.73*texture(x-8.35,y+5.6);
    },true);
    const auto m=matchSurfaceGuide(moved,*locked);
    std::cout<<"match x="<<m.x<<" y="<<m.y<<" score="<<m.score<<"\n";
    require(m.valid && std::abs(m.x-126.35)<.35 && std::abs(m.y-104.4)<.35,"same texture follows subpixel displacement");
    const auto empty=image(240,220,[](double,double){return .2;},true);
    require(!matchSurfaceGuide(empty,*locked).valid,"lost texture must not produce a guiding correction");
    require(!matchSurfaceGuide(image(120,110,texture,true),*locked).valid,"changed frame geometry invalidates lock");
    require(!lockSurfaceGuide(empty,{40,36,160,150},118,110,8),"cannot lock textureless region");
}
void sendMouse(QWidget& widget,QEvent::Type type,QPointF p,Qt::MouseButton button,Qt::MouseButtons buttons)
{
    QMouseEvent event(type,p,widget.mapToGlobal(p.toPoint()),button,buttons,Qt::NoModifier);
    QApplication::sendEvent(&widget,&event);
}
void testOverview()
{
    RoiOverview widget;
    widget.resize(220,110);
    widget.setGeometryInfo({1000,800},{100,80,200,160},{4,2});
    QPoint destination; int calls=0;
    widget.onMove=[&](QPoint p){ destination=p; ++calls; };
    // Click near the lower right of the sensor map and drag beyond its edge.
    sendMouse(widget,QEvent::MouseButtonPress,{145,65},Qt::LeftButton,Qt::LeftButton);
    sendMouse(widget,QEvent::MouseMove,{210,105},Qt::NoButton,Qt::LeftButton);
    require(calls==0,"ROI must only apply on release");
    sendMouse(widget,QEvent::MouseButtonRelease,{210,105},Qt::LeftButton,Qt::NoButton);
    require(calls==1 && destination==QPoint(800,640),"ROI remains in sensor and aligns");
    widget.setGeometryInfo({500,400},{50,40,250,200},{8,4});
    sendMouse(widget,QEvent::MouseButtonPress,{145,65},Qt::LeftButton,Qt::LeftButton);
    sendMouse(widget,QEvent::MouseButtonRelease,{210,105},Qt::LeftButton,Qt::NoButton);
    require(calls==2 && destination==QPoint(248,200),"binned ROI respects SDK alignment");
    widget.setEnabled(false);
    sendMouse(widget,QEvent::MouseButtonPress,{145,65},Qt::LeftButton,Qt::LeftButton);
    sendMouse(widget,QEvent::MouseButtonRelease,{210,105},Qt::LeftButton,Qt::NoButton);
    require(calls==2,"disabled ROI cannot change during recording");
}
void replayRealTexture(const char* path)
{
    constexpr unsigned w=240,h=220;
    std::vector<unsigned char> pixels(w*h);
    std::ifstream input(path,std::ios::binary);
    require(bool(input.read(reinterpret_cast<char*>(pixels.data()),pixels.size())),"real replay patch is incomplete");
    const auto sample=[&](double x,double y) {
        x=std::clamp(x,0.,double(w-1)); y=std::clamp(y,0.,double(h-1));
        const auto ix=unsigned(x),iy=unsigned(y);
        const auto at=[&](unsigned a,unsigned b){return pixels[b*w+a]/255.;};
        return std::lerp(std::lerp(at(ix,iy),at(std::min(w-1,ix+1),iy),x-ix),
                         std::lerp(at(ix,std::min(h-1,iy+1)),at(std::min(w-1,ix+1),std::min(h-1,iy+1)),x-ix),y-iy);
    };
    const auto original=image(w,h,sample);
    const auto lock=lockSurfaceGuide(original,{30,30,180,160},120,110,1);
    require(bool(lock),"lock actual lunar texture");
    const auto shifted=image(w,h,[&](double x,double y){return .07+.85*sample(x-5.6,y+3.25);});
    const auto result=matchSurfaceGuide(shifted,*lock);
    std::cout<<"lunar replay displacement "<<result.x-120<<' '<<result.y-110<<" correlation="<<result.score<<"\n";
    require(result.valid && std::abs(result.x-125.6)<0.6 && std::abs(result.y-106.75)<0.6,
            "registration recovers translated lunar texture");
}
}
int main(int argc,char** argv)
{
    QApplication app(argc,argv);
    try { testMetrics(); testRegistration(); testOverview(); if (argc>1) replayRealTexture(argv[1]); }
    catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
    return 0;
}
