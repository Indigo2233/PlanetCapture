#include "planetary_image_analysis.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace planetcapture::ui {
namespace {
AnalysisRegion clipped(const Frame& frame, AnalysisRegion r)
{
    const auto& d = frame.descriptor;
    if (!r.width || !r.height) return {0,0,d.width,d.height};
    r.x = std::min(r.x,d.width); r.y = std::min(r.y,d.height);
    r.width = std::min(r.width,d.width-r.x); r.height = std::min(r.height,d.height-r.y);
    return r;
}

cv::Mat grayPatch(const Frame& frame, AnalysisRegion r)
{
    const auto& d = frame.descriptor;
    if (!frame.data || r.width==0 || r.height==0 ||
        d.strideBytes < std::uint64_t(d.width)*bytesPerPixel(d.pixelFormat) ||
        frame.data->size() < std::uint64_t(d.strideBytes)*d.height) return {};
    const bool color = d.pixelFormat==PixelFormat::Rgb24 || d.pixelFormat==PixelFormat::Bgr24;
    const bool deep = d.pixelFormat==PixelFormat::Mono16 || d.pixelFormat==PixelFormat::Raw16;
    cv::Mat source(int(d.height),int(d.width),color?CV_8UC3:deep?CV_16UC1:CV_8UC1,
                   const_cast<std::byte*>(frame.data->data()),d.strideBytes);
    // Convert just the selected pixels. Suppress the raw Bayer carrier without
    // changing image coordinates or passing processed preview into the guider.
    auto crop=source(cv::Rect(int(r.x),int(r.y),int(r.width),int(r.height)));
    cv::Mat luminance, result;
    if (color) cv::cvtColor(crop,luminance,d.pixelFormat==PixelFormat::Rgb24?cv::COLOR_RGB2GRAY:cv::COLOR_BGR2GRAY);
    else luminance=crop;
    luminance.convertTo(result,CV_32F,deep?1./65535.:1./255.);
    if ((d.pixelFormat==PixelFormat::Raw8 || d.pixelFormat==PixelFormat::Raw16) && d.bayerPattern!=BayerPattern::None)
        cv::GaussianBlur(result,result,{3,3},0);
    return result;
}

double brennerEnergy(const cv::Mat& patch)
{
    double sum=0.; std::uint64_t count=0;
    for (int y=0; y+2<patch.rows; ++y) {
        const auto* row=patch.ptr<float>(y);
        const auto* below=patch.ptr<float>(y+2);
        for (int x=0; x+2<patch.cols; ++x) {
            const double dx=row[x+2]-row[x], dy=below[x]-row[x];
            sum+=dx*dx+dy*dy; count+=2;
        }
    }
    return count ? sum/count : 0.;
}

struct FrequencyEnergy { double fine{}, signal{}; };
FrequencyEnergy frequencyEnergy(const cv::Mat& patch, const cv::Mat& window)
{
    cv::Mat centered=(patch-cv::mean(patch)[0]).mul(window), spectrum;
    cv::dft(centered,spectrum,cv::DFT_COMPLEX_OUTPUT);
    double fine=0., signal=0., noise=0.;
    int fineCount=0, signalCount=0, noiseCount=0;
    // Unshifted DFT: frequencies wrap around the image origin. Estimate the
    // white-noise floor from the high band and remove it from the signal bands.
    for (int y=0; y<spectrum.rows; ++y) {
        const double fy=double(std::min(y,spectrum.rows-y))/spectrum.rows;
        for (int x=0; x<spectrum.cols; ++x) {
            const double fx=double(std::min(x,spectrum.cols-x))/spectrum.cols;
            const double f=std::hypot(fx,fy);
            const auto c=spectrum.at<cv::Vec2f>(y,x);
            const double e=double(c[0])*c[0]+double(c[1])*c[1];
            if (f>=0.45 && f<=0.65) { noise+=e; ++noiseCount; }
            if (f>=0.04 && f<0.40) {
                signal+=e; ++signalCount;
                if (f>=0.12) { fine+=e; ++fineCount; }
            }
        }
    }
    const auto floor=noise/std::max(1,noiseCount);
    return {std::max(0.,fine-floor*fineCount),std::max(0.,signal-floor*signalCount)};
}
}

FocusDetailResult measureFocusDetail(const Frame& frame, AnalysisRegion region, unsigned requested)
{
    FocusDetailResult result;
    if (!requested) return result;
    const auto r=clipped(frame,region);
    const auto side=std::min({64u,r.width,r.height});
    if (side<12) return result;
    cv::Mat window;
    if (requested&Fourier) cv::createHanningWindow(window,{int(side),int(side)},CV_32F);
    double totalFine=0., totalSignal=0.; unsigned patches=0;
    // Sample across the region, avoiding a resize that would change focus
    // frequencies or add interpolation artifacts.
    const unsigned nx=r.width>=side*2 ? 3 : 1, ny=r.height>=side*2 ? 3 : 1;
    for (unsigned iy=0; iy<ny; ++iy) for (unsigned ix=0; ix<nx; ++ix) {
        const auto x=r.x+(nx==1 ? (r.width-side)/2 : (r.width-side)*ix/(nx-1));
        const auto y=r.y+(ny==1 ? (r.height-side)/2 : (r.height-side)*iy/(ny-1));
        const auto patch=grayPatch(frame,{x,y,side,side});
        if (patch.empty()) continue;
        if (requested&Brenner) result.brenner+=brennerEnergy(patch);
        if (requested&Fourier) {
            const auto energy=frequencyEnergy(patch,window);
            totalFine+=energy.fine; totalSignal+=energy.signal;
        }
        ++patches;
    }
    if (patches) result.brenner/=patches;
    if (totalSignal>1e-8) result.fourier=std::clamp(totalFine/totalSignal,0.,1.);
    return result;
}

struct SurfaceGuideReference::Template { cv::Mat pixels; };

std::shared_ptr<const SurfaceGuideReference> lockSurfaceGuide(
    const Frame& frame, AnalysisRegion search, double x, double y, std::uint64_t generation)
{
    search=clipped(frame,search);
    if (!std::isfinite(x) || !std::isfinite(y) || x<search.x || y<search.y ||
        x>=search.x+search.width || y>=search.y+search.height) return {};
    const auto side=std::min({64u,search.width/2,search.height/2});
    if (side<16) return {};
    const auto px=std::clamp(std::llround(x-side/2.),static_cast<long long>(search.x),
                             static_cast<long long>(search.x+search.width-side));
    const auto py=std::clamp(std::llround(y-side/2.),static_cast<long long>(search.y),
                             static_cast<long long>(search.y+search.height-side));
    auto ref=std::make_shared<SurfaceGuideReference>();
    ref->search=search; ref->patch={unsigned(px),unsigned(py),side,side};
    auto data=std::make_shared<SurfaceGuideReference::Template>();
    data->pixels=grayPatch(frame,ref->patch);
    if (data->pixels.empty()) return {};
    cv::Scalar mean, sigma;
    cv::meanStdDev(data->pixels,mean,sigma);
    if (sigma[0]<0.0015) return {};
    ref->image=std::move(data); ref->anchorX=x; ref->anchorY=y;
    ref->frameWidth=frame.descriptor.width; ref->frameHeight=frame.descriptor.height;
    ref->format=frame.descriptor.pixelFormat; ref->bayer=frame.descriptor.bayerPattern;
    ref->generation=generation;
    return ref;
}

SurfaceGuideMatch matchSurfaceGuide(const Frame& frame, const SurfaceGuideReference& ref)
{
    const auto& d=frame.descriptor;
    if (!ref.image || d.width!=ref.frameWidth || d.height!=ref.frameHeight ||
        d.pixelFormat!=ref.format || d.bayerPattern!=ref.bayer) return {};
    const auto current=grayPatch(frame,ref.search);
    if (current.empty()) return {};
    cv::Mat response;
    cv::matchTemplate(current,ref.image->pixels,response,cv::TM_CCOEFF_NORMED);
    double peak; cv::Point best;
    cv::minMaxLoc(response,nullptr,&peak,nullptr,&best);
    if (!std::isfinite(peak) || peak<0.65) return {};
    double subX=0., subY=0.;
    if (best.x>0 && best.y>0 && best.x+1<response.cols && best.y+1<response.rows) {
        const auto f=[&](int dx,int dy){return double(response.at<float>(best.y+dy,best.x+dx));};
        const double gx=(f(1,0)-f(-1,0))/2., gy=(f(0,1)-f(0,-1))/2.;
        const double xx=f(1,0)+f(-1,0)-2*peak, yy=f(0,1)+f(0,-1)-2*peak;
        const double xy=(f(1,1)-f(1,-1)-f(-1,1)+f(-1,-1))/4.;
        const double determinant=xx*yy-xy*xy;
        if (xx<0. && yy<0. && determinant>1e-10) {
            subX=std::clamp((-yy*gx+xy*gy)/determinant,-0.75,0.75);
            subY=std::clamp((xy*gx-xx*gy)/determinant,-0.75,0.75);
        }
    }
    const int exclusion=std::max(4,int(ref.patch.width/4));
    const auto neighborhood=cv::Rect(best.x-exclusion,best.y-exclusion,2*exclusion+1,2*exclusion+1)&
        cv::Rect(0,0,response.cols,response.rows);
    response(neighborhood).setTo(-1);
    double second;
    cv::minMaxLoc(response,nullptr,&second);
    if (peak-second<0.035) return {};
    return {ref.anchorX+ref.search.x+best.x+subX-ref.patch.x,
            ref.anchorY+ref.search.y+best.y+subY-ref.patch.y,peak,true};
}
}
