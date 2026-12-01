#include "filter_channel_panel.hpp"
#include "preview_stream_panel.hpp"
#include "preview_access_security.hpp"
#include "solar_color_panel.hpp"
#include "preview_widget.hpp"
#include "tone_curve_panel.hpp"
#include "ascom_operation_panel.hpp"
#include "planetcapture/drivers/simulator_camera_driver.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QtConcurrentRun>
#include <atomic>
#include <cmath>
#include <QFontDatabase>
#include <QFile>
#include <QGroupBox>
#include <QHostAddress>
#include <QSettings>
#include <QPushButton>
#include <QNetworkInterface>
#include <QSpinBox>
#include <QSslSocket>
#include <QSslConfiguration>
#include <QUrlQuery>
#include <QLineEdit>
#include <QTableWidget>
#include <QTcpSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>
#include <cstdio>
#include <stdexcept>
using namespace planetcapture;
using namespace planetcapture::ui;
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void artifact(QWidget* widget,const QString& filename){const auto directory=qEnvironmentVariable("PLANETCAPTURE_ARTIFACT_DIR");if(directory.isEmpty())return;QDir().mkpath(directory);require(widget->grab().save(QDir(directory).filePath(filename)),"artifact render save");}
bool spin(const std::function<bool()>& ready,int milliseconds=3500){
    QElapsedTimer time;time.start();do{QApplication::processEvents();if(ready())return true;QThread::msleep(5);}while(time.elapsed()<milliseconds);return ready();
}
int rowFor(QTableWidget* table,const QString& name){for(int i=0;i<table->rowCount();++i)if(table->item(i,0)->text()==name)return i;throw std::runtime_error("missing channel row");}
void edit(QTableWidget* table,const QString& name,int col,const QString& value){table->item(rowFor(table,name),col)->setText(value);}
void activate(FilterChannelPanel& panel,const QString& name){bool done=false,okay=false;panel.activateChannel(name,[&](bool value,const QString&){done=true;okay=value;});require(spin([&]{return done;})&&okay,"channel activation failed");}
void channelTests(){
    SimulatorCameraDriver camera;camera.connect(camera.enumerate().front().id);
    auto settings=camera.settings();settings.roi={0,0,320,240};camera.applySettings(settings);
    FilterChannelPanel panel;panel.setCamera(&camera,"simulator|channel-regression");panel.activateChannel("R");
    settings=camera.settings();settings.exposureMicroseconds=12000;settings.gain=121;camera.applySettings(settings);camera.setCameraControl(3,70,false);panel.rememberCurrent();
    panel.activateChannel("B");settings=camera.settings();settings.exposureMicroseconds=30000;settings.gain=240;camera.applySettings(settings);camera.setCameraControl(3,30,false);panel.rememberCurrent();
    panel.activateChannel("R");require(camera.settings().exposureMicroseconds==12000&&camera.settings().gain==121&&camera.cameraControl(3).value==70,"R settings/SDK restore");
    auto* table=panel.findChild<QTableWidget*>("filterChannelParametersTable");require(table&&table->columnCount()==10,"channel table missing");
    edit(table,"R",2,"200");require(camera.settings().gain==200,"table gain overridden by stale SDK value");
    edit(table,"R",1,"14");require(camera.settings().exposureMicroseconds==14000,"table exposure overridden by stale SDK value");
    edit(table,"R",1,"invalid");require(camera.settings().exposureMicroseconds==14000,"invalid input changed camera");
    table->setCurrentCell(rowFor(table,"R"),0);panel.findChild<QPushButton*>("editChannelSdkParameters")->click();
    auto* sdk=panel.findChild<QDialog*>("channelSdkEditor");require(sdk,"friendly SDK editor missing");auto* sdkTable=sdk->findChild<QTableWidget*>("channelSdkControlsTable");
    for(int i=0;i<sdkTable->rowCount();++i)if(sdkTable->item(i,0)->text()=="WRed")qobject_cast<QDoubleSpinBox*>(sdkTable->cellWidget(i,1))->setValue(75);
    artifact(sdk,"channel-sdk-editor.png");sdk->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();require(camera.cameraControl(3).value==75,"friendly SDK edit not applied");
    bool allowed=false;panel.setApplyAllowed([&]{return allowed;});
    edit(table,"R",2,"225");require(camera.settings().gain==200&&panel.channelProfile("R")["gain"].toInt()==225,"recording guard failed");
    panel.rememberCurrent();require(panel.channelProfile("R")["gain"].toInt()==225,"pending table edit overwritten");
    allowed=true;panel.activateChannel("R");require(camera.settings().gain==225,"pending edit not applied");
    auto focuser=std::make_shared<AscomDeviceSession>("Test focuser","Focuser","Focuser",1);
    focuser->selectBackend("simulator",{});require(focuser->setConnected(true),"simulator focuser connect");
    panel.setDeviceProviders({},[focuser]{return QHash<int,std::shared_ptr<AscomDeviceSession>>{{1,focuser}};});
    activate(panel,"B");edit(table,"R",7,"1");edit(table,"R",8,"16000");
    bool complete=false,success=false;QElapsedTimer elapsed;elapsed.start();
    panel.activateChannel("R",[&](bool ok,const QString&){complete=true;success=ok;});
    require(panel.applying()&&!complete,"focus completed without stabilization wait");
    require(spin([&]{return complete;})&&success&&elapsed.elapsed()>=480,"focus completion/settling failed");
    QVariant position;require(focuser->read("Position",&position)&&position.toInt()==16000,"focus position not restored");
    focuser->invoke("Move",{17000});require(spin([&]{return panel.channelProfile("R")["focus"].toInt()==17000;}),"manual focus not auto saved");
    focuser->invoke("Move",{18000});activate(panel,"B");require(panel.channelProfile("R")["focus"].toInt()==18000,"immediate filter switch lost latest focus position");edit(table,"R",7,"99");edit(table,"R",8,"17000");
    complete=false;panel.activateChannel("R",[&](bool ok,const QString&){success=ok;complete=true;});require(complete&&!success,"missing focuser allowed capture");
    complete=false;panel.activateChannel("R",[&](bool ok,const QString&){success=ok;complete=true;});require(complete&&!success,"failed channel falsely reported success on retry");
    edit(table,"R",7,"1");edit(table,"R",8,"17000");require(spin([&]{return !panel.applying();}),"focus retry did not finish");
    panel.setCamera(nullptr,{});FilterChannelPanel restored;restored.setDeviceProviders({},[focuser]{return QHash<int,std::shared_ptr<AscomDeviceSession>>{{1,focuser}};});restored.setCamera(&camera,"simulator|channel-regression");
    restored.activateChannel("R");require(spin([&]{return !restored.applying();})&&camera.settings().gain==225,"channel profile restart persistence");
    require(restored.channelProfile("R")["focus"].toInt()==17000,"focus restart persistence");
    FilterChannelPanel other;other.setCamera(&camera,"simulator|different-camera");require(other.channelProfile("R").isEmpty(),"profiles leaked between cameras");
    auto wheel=std::make_shared<AscomDeviceSession>("Test wheel","FilterWheel","FilterWheel",1);wheel->selectBackend("simulator",{});require(wheel->setConnected(true),"wheel connect");
    other.setDeviceProviders([wheel]{return wheel;},{});require(spin([&]{return other.filterNames().size()==5;}),"hardware filter names not loaded");
    complete=false;other.selectChannel("B",[&](bool ok,const QString&){complete=true;success=ok;});require(spin([&]{return complete;})&&success,"wheel switch failed");
    require(wheel->read("Position",&position)&&position.toInt()==3,"wrong filter slot");
    restored.resize(1100,420);artifact(&restored,"channel-parameters.png");camera.disconnect();std::puts("PASS channel restore, SDK/table edits, busy guard, focus wait, persistence, wheel switch");
}
void colorTests(){
    auto lut=makeSolarColorLut({{0,Qt::black,.25},{1,Qt::red,.5}});
    require(lut.front()==qRgb(0,0,0)&&lut.back()==qRgb(255,0,0),"gradient endpoints");require(std::abs(qRed(lut[64])-128)<=1,"gradient midpoint");
    SolarColorPanel panel;bool active=false;panel.setHandler([&](bool v,const SolarColorLut&){active=v;});
    panel.findChild<QCheckBox*>("solarColorEnabled")->setChecked(true);require(active,"color enable");panel.setSolarTargetActive(false);require(!active,"color leaked to non-solar target");panel.setSolarTargetActive(true);require(active,"solar color not restored");
    panel.openGradientEditor();panel.openGradientEditor();require(panel.findChildren<QDialog*>("solarGradientEditor").size()==1,"duplicate gradient editors");
    artifact(panel.findChild<QDialog*>("solarGradientEditor"),"solar-gradient-editor.png");panel.resize(360,90);artifact(&panel,"solar-color-controls.png");
    PreviewWidget preview;preview.resize(480,360);Frame frame;frame.descriptor.width=320;frame.descriptor.height=240;frame.descriptor.strideBytes=320;frame.descriptor.pixelFormat=PixelFormat::Mono8;frame.data=std::make_shared<std::vector<std::byte>>(320*240,std::byte{127});preview.setFrame(frame);
    const auto raw=preview.sourceImageSnapshot();preview.setSolarColorization(true,lut);require(preview.sourceImageSnapshot()==raw,"colorization changed source pixels");
    const auto colored=preview.grab().toImage();preview.setSolarColorization(false,lut);require(preview.grab().toImage()!=colored,"colorization did not affect display");
    std::puts("PASS gradient midpoints, target gating, single editor, display-only colorization");
}
Frame grayFrame(int width,int height,bool patterned=false){
    Frame frame;frame.descriptor.width=width;frame.descriptor.height=height;
    frame.descriptor.strideBytes=width;frame.descriptor.pixelFormat=PixelFormat::Mono8;
    frame.data=std::make_shared<std::vector<std::byte>>(static_cast<std::size_t>(width)*height,std::byte{83});
    if(patterned)for(int y=0;y<height;++y)for(int x=0;x<width;++x)
        (*frame.data)[static_cast<std::size_t>(y)*width+x]=std::byte((x*37+y*13)%256);
    return frame;
}
void exportTests(){
    PreviewWidget preview;preview.resize(400,300);preview.setFrame(grayFrame(2048,1536,true));
    PreviewExportOptions native;native.maximumSize={};native.followView=false;native.includeOverlays=false;
    const auto raw=preview.sourceImageSnapshot().convertToFormat(QImage::Format_RGB32);
    require(preview.exportPreview(native)==raw,"native export lost original pixels / enlarged widget screenshot");
    native.maximumSize={1280,720};require(preview.exportPreview(native).size()==QSize(960,720),"resolution aspect ratio");
    native.maximumSize={3840,2160};require(preview.exportPreview(native).size()==raw.size(),"small frame unnecessarily upscaled");
    native.maximumSize={};
    const auto before=preview.grab().toImage();const auto originalSize=preview.size();
    static_cast<void>(preview.exportPreview(native));
    require(preview.grab().toImage()==before&&preview.size()==originalSize,"export changed main preview");
    // Preserve pan/zoom in follow-view mode without carrying it into full-frame export.
    QWheelEvent wheel(QPointF(190,140),QPointF(190,140),{},QPoint(0,120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
    QApplication::sendEvent(&preview,&wheel);const auto zoom=preview.zoomFactor();const auto pan=preview.viewPanOffset();
    PreviewExportOptions followed=native;followed.followView=true;
    require(preview.exportPreview(followed)!=raw,"follow-view ignored zoom");
    require(preview.exportPreview(native)==raw&&preview.zoomFactor()==zoom&&preview.viewPanOffset()==pan,"full export reset zoom/pan");
    preview.setStfAdjustment(0,.30,1);
    require(preview.exportPreview(native)!=raw&&preview.sourceImageSnapshot().convertToFormat(QImage::Format_RGB32)==raw,"export missed processing or altered source");
    preview.setStfAdjustment(0,.5,1);preview.resetView();preview.resize(800,600);preview.setFrame(grayFrame(800,600));
    preview.setAnalysisOverlay(400,300,300,true);
    preview.setScientificAnnotations(true,"Moon",1800,1.2,27,false,true,true,true,true,{});
    preview.setGuidingSearchOverlay(QRectF(80,90,160,120),QPointF(130,150),true,true);
    preview.setTuningOverlay(QPointF(400,300),QPointF(440,280),150,80,true,true);
    preview.setAdcOverlay(QPointF(1,2),QPointF(-2,1),true,true);
    preview.setTransientMarker(100,400,8,0,true);
    QImage reference(800,600,QImage::Format_RGB32);reference.fill(Qt::red);
    preview.setReferenceImage(reference);preview.setReferenceOverlayMode(PreviewWidget::ReferenceOverlayMode::Ghost,.3);
    SolarOverlayState solar;solar.enabled=true;solar.features={{"AR 1234",20,-20,false},{"Flare C1.5",-20,20,true}};
    preview.setSolarOverlay(solar);
    CelestialOverlayState celestial;celestial.enabled=true;celestial.selectedTargetName="Saturn";
    celestial.solution.success=true;celestial.solution.rightAscensionHours=5;celestial.solution.declinationDegrees=10;
    celestial.solution.pixelScaleArcseconds=1.2;celestial.solution.rotationDegrees=27;
    celestial.fieldSolutionValid=true;celestial.fieldSolution=celestial.solution;
    celestial.selectedTargetCoordinatesValid=true;celestial.selectedTargetRightAscensionHours=5.1;
    celestial.selectedTargetDeclinationDegrees=10;
    celestial.annotations={{"HIP 1",QString::fromUtf8("恒星"),5,10,2},{"M 1","Deep Sky",5.002,10.01,4},{"Titan",QString::fromUtf8("卫星"),4.998,10.01,4}};
    celestial.showLinkedCameraFootprint=true;celestial.linkedCameraSolution=celestial.solution;
    celestial.linkedCameraWidthPixels=200;celestial.linkedCameraHeightPixels=200;
    preview.setCelestialOverlay(celestial);
    const auto plain=preview.exportPreview(native);
    PreviewExportOptions isolated=native;isolated.includeOverlays=true;isolated.layers.fill(false);
    require(preview.exportPreview(isolated)==plain,"unconditional annotations remain after every layer disabled");
    for(const auto layer:{PreviewExportLayer::FrameInfo,PreviewExportLayer::Reticle,PreviewExportLayer::BodyOutline,
            PreviewExportLayer::CoordinateGrid,PreviewExportLayer::AxisCompass,PreviewExportLayer::ScaleBar,
            PreviewExportLayer::PlanetDetails,PreviewExportLayer::CatalogStars,PreviewExportLayer::DeepSky,
            PreviewExportLayer::Satellites,PreviewExportLayer::SolarActiveRegions,PreviewExportLayer::SolarFlares,
            PreviewExportLayer::Guiding,PreviewExportLayer::Tuning,PreviewExportLayer::AnalysisAids,
            PreviewExportLayer::MeasurementTools,PreviewExportLayer::ReferenceImages,
            PreviewExportLayer::TargetNavigator,PreviewExportLayer::LinkedCameraFootprint}){
        isolated.layers.fill(false);isolated.layers[static_cast<std::size_t>(layer)]=true;
        if(preview.exportPreview(isolated)==plain){std::fprintf(stderr,"layer index %zu not drawn\n",static_cast<std::size_t>(layer));require(false,"independent export layer not rendered");}
    }
    // Flares intentionally pulse with wall-clock time; exclude that animation
    // from the exact main-preview state comparison.
    solar.showFlares=false;preview.setSolarOverlay(solar);
    const auto withAnnotations=preview.grab().toImage();isolated.layers.fill(false);static_cast<void>(preview.exportPreview(isolated));
    require(preview.grab().toImage()==withAnnotations,"layer filtering changed main annotations");
    preview.setSolarOverlay({});preview.setCelestialOverlay({});preview.setReticleMode(PreviewWidget::ReticleMode::None);
    isolated.layers.fill(false);isolated.layers[static_cast<std::size_t>(PreviewExportLayer::Reticle)]=true;
    require(preview.exportPreview(isolated)==plain,"export enabled hidden main-preview layer");
    PreviewExportOptions styled = native; styled.annotationTextScale = 2.0; styled.annotationStrokeScale = 3.0;
    require(preview.exportPreview(styled)==plain, "annotation styling changed camera pixels with overlays disabled");
    styled.includeOverlays = true; styled.layers.fill(false); styled.layers[static_cast<std::size_t>(PreviewExportLayer::FrameInfo)] = true;
    const auto largeText = preview.exportPreview(styled); styled.annotationTextScale = 1.0;
    require(preview.exportPreview(styled) != largeText, "export annotation font size ignored");
    preview.setReticleMode(PreviewWidget::ReticleMode::Crosshair);
    styled.layers.fill(false); styled.layers[static_cast<std::size_t>(PreviewExportLayer::Reticle)] = true;
    const auto heavyLines = preview.exportPreview(styled); styled.annotationStrokeScale = .5;
    const auto lightLines = preview.exportPreview(styled);
    const auto changedPixels = [&plain](const QImage& result) {
        int changed = 0;
        for (int y=0; y<result.height(); ++y) for (int x=0; x<result.width(); ++x) changed += result.pixel(x,y) != plain.pixel(x,y);
        return changed;
    };
    require(changedPixels(heavyLines) > changedPixels(lightLines) * 2, "export line thickness ignored");
    const auto viewBeforeStyle = preview.grab().toImage(); static_cast<void>(preview.exportPreview(styled));
    require(preview.grab().toImage() == viewBeforeStyle, "visitor annotation style changed the main preview");
    preview.clearFrame();require(preview.exportPreview(native).isNull(),"empty camera exported stale image");
    std::puts("PASS native pixels, output bounds, processing, independent annotation layers, main-view preservation");
}
void visitorAppearanceTests() {
    PreviewWidget preview; preview.resize(640,480); preview.setFrame(grayFrame(2048,1536));
    preview.setReticleMode(PreviewWidget::ReticleMode::Crosshair);
    QSettings{}.setValue("previewStream/publicAccess", false);
    QSettings{}.setValue("previewStream/followView", false);
    PreviewStreamPanel panel;
    panel.findChild<QCheckBox*>("previewStreamPublicAccess")->setChecked(false);
    panel.findChild<QComboBox*>("previewStreamResolution")->setCurrentIndex(3);
    panel.findChild<QGroupBox*>("previewStreamOverlays")->setChecked(true);
    panel.findChild<QCheckBox*>("previewStreamLayer_reticle")->setChecked(true);
    panel.findChild<QCheckBox*>("previewStreamLayer_frameInfo")->setChecked(true);
    QVector<QPointF> styles;
    panel.setFrameProvider([&](const PreviewExportOptions& options) {
        styles.push_back({options.annotationTextScale,options.annotationStrokeScale}); return preview.exportPreview(options);
    });
    require(panel.start(), "visitor appearance loopback listen");
    const auto get = [&](const QByteArray& target) {
        QTcpSocket socket; QByteArray result; socket.connectToHost(QHostAddress::LocalHost,panel.port());
        require(spin([&] { return socket.state()==QAbstractSocket::ConnectedState; }), "appearance client connect");
        QObject::connect(&socket,&QTcpSocket::readyRead,[&] { result += socket.readAll(); });
        socket.write("GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        require(spin([&] { return socket.state()==QAbstractSocket::UnconnectedState; },7000), "appearance response timeout");
        result += socket.readAll(); return result;
    };
    const auto jpeg = [](const QByteArray& response) {
        QImage result;
        for (qsizetype pos=0;;) {
            const auto begin=response.indexOf(QByteArray::fromHex("ffd8"),pos); if(begin<0) break;
            const auto end=response.indexOf(QByteArray::fromHex("ffd9"),begin); if(end<0) break;
            const auto frame=QImage::fromData(response.mid(begin,end-begin+2),"JPEG"); if(!frame.isNull()) result=frame; pos=end+2;
        }
        return result;
    };
    const auto page=get("/?res=640&text=200&stroke=250");
    require(page.contains("id=\"zoomIn\"") && page.contains("id=\"resolution\"") && page.contains("id=\"textScale\"") &&
        page.contains("id=\"strokeScale\"") && page.contains("data-text=\"200\"") && !page.contains("%12"), "viewer appearance controls / initial settings missing");
    for(const auto* path:{"/?res=999", "/frame.jpg?res=640&res=1280", "/?text=NaN", "/?text=49", "/?text=251", "/?stroke=0", "/?stroke=301", "/?text=100&text=200", "/?text=110", "/?stroke=%3Cscript%3E"})
        require(get(path).startsWith("HTTP/1.1 400"),"unsafe viewer parameter accepted");
    const auto regular=jpeg(get("/frame.jpg?layers=2&res=640&text=100&stroke=100"));
    const auto thick=jpeg(get("/frame.jpg?layers=2&res=640&text=100&stroke=300"));
    require(regular.size()==QSize(640,480) && thick.size()==regular.size() && regular!=thick,"JPEG resolution / rendered line thickness ignored");
    const auto textSmall=jpeg(get("/frame.jpg?layers=1&res=640&text=100"));
    const auto textLarge=jpeg(get("/frame.jpg?layers=1&res=640&text=200"));
    require(textSmall.size()==QSize(640,480) && textSmall!=textLarge,"JPEG font size ignored");
    require(jpeg(get("/frame.jpg?res=3840")).size()==QSize(1440,1080),"visitor bypassed operator resolution cap");
    QTcpSocket first,second; QByteArray firstBytes,secondBytes;
    QObject::connect(&first,&QTcpSocket::readyRead,[&]{firstBytes+=first.readAll();});
    QObject::connect(&second,&QTcpSocket::readyRead,[&]{secondBytes+=second.readAll();});
    first.connectToHost(QHostAddress::LocalHost,panel.port()); second.connectToHost(QHostAddress::LocalHost,panel.port());
    require(spin([&]{return first.state()==QAbstractSocket::ConnectedState && second.state()==QAbstractSocket::ConnectedState;}),"independent style clients connect");
    first.write("GET /stream.mjpg?layers=3&res=640&text=200&stroke=100 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    second.write("GET /stream.mjpg?layers=3&res=1280&text=100&stroke=300 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    require(spin([&]{return jpeg(firstBytes).size()==QSize(640,480) && jpeg(secondBytes).size()==QSize(960,720);},7000),"visitor resolutions mixed between streams");
    require(styles.contains(QPointF(2,1)) && styles.contains(QPointF(1,3)),"visitor styles mixed between streams");
    require(panel.exportOptions().maximumSize==QSize(1920,1080) && panel.exportOptions().annotationTextScale==1 && panel.exportOptions().annotationStrokeScale==1,"visitor changed operator options");
    first.abort();second.abort();
    DisplayTone guestTone;guestTone.stfEnabled=true;guestTone.midtones=.2;
    const auto toneParameter=toneKey(guestTone);
    require(get("/?tone="+toneParameter).contains("id=\"webStfEnabled\"") &&
            get("/?tone="+toneParameter).contains("id=\"webCurveCanvas\""),"viewer tone controls / initial values missing");
    for(const auto* path:{"/?tone=broken","/?tone=e30&tone=e30","/?tone=","/?tone=%3Cscript%3E"})
        require(get(path).startsWith("HTTP/1.1 400"),"invalid visitor tone accepted");
    const auto observerBefore=preview.exportPreview(panel.exportOptions());
    const auto neutral=jpeg(get("/frame.jpg?layers=0&res=640"));
    require(jpeg(get("/frame.jpg?layers=0&res=640&tone="+toneParameter))!=neutral,"HTTP tone parameters ignored");
    require(preview.exportPreview(panel.exportOptions())==observerBefore,"HTTP visitor tone changed observer image");
    firstBytes.clear();secondBytes.clear();
    first.connectToHost(QHostAddress::LocalHost,panel.port());second.connectToHost(QHostAddress::LocalHost,panel.port());
    require(spin([&]{return first.state()==QAbstractSocket::ConnectedState && second.state()==QAbstractSocket::ConnectedState;}),"tone clients connect");
    first.write("GET /stream.mjpg?layers=0&res=640 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    second.write("GET /stream.mjpg?layers=0&res=640&tone="+toneParameter+" HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    require(spin([&]{return !jpeg(firstBytes).isNull()&&!jpeg(secondBytes).isNull();},7000),"independent tone streams unavailable");
    require(jpeg(firstBytes)!=jpeg(secondBytes),"visitor tone variants mixed across simultaneous streams");
    first.abort();second.abort();
    panel.findChild<QComboBox*>("previewStreamResolution")->setCurrentIndex(0);
    require(jpeg(get("/frame.jpg?res=source")).size()==QSize(2048,1536),"native visitor resolution lost");
    panel.stop();
    std::puts("PASS visitor resolution/style isolation, source dimensions, operator cap, rendered JPEG pixels, strict read-only parameter validation");
}
void streamTests(){
    PreviewStreamPanel panel;int calls=0;panel.setFrameProvider([&](const PreviewExportOptions&){++calls;QImage frame(64,48,QImage::Format_RGB32);frame.fill(Qt::red);return frame;});require(panel.start(),"loopback stream listen");
    require(panel.findChild<QTcpServer*>()->serverAddress()==QHostAddress::LocalHost,"default listener exposed outside localhost");
    panel.resize(420,720);artifact(&panel,"preview-stream-controls.png");spin([]{return false;},220);require(calls==0,"encoding without consumers");
    QTcpSocket client;QByteArray received;QObject::connect(&client,&QTcpSocket::readyRead,[&]{received+=client.readAll();});client.connectToHost(QHostAddress::LocalHost,panel.port());require(spin([&]{return client.state()==QAbstractSocket::ConnectedState;}),"stream connect");
    client.write("GET /stream.mjpg HTTP/1.1\r\nHost: localhost\r\n\r\n");require(spin([&]{return received.contains(QByteArray::fromHex("ffd9"));}),"no JPEG stream frame");
    require(received.startsWith("HTTP/1.1 200 OK")&&received.contains("multipart/x-mixed-replace")&&calls>0,"invalid stream headers");
    const int start=received.indexOf(QByteArray::fromHex("ffd8")),end=received.indexOf(QByteArray::fromHex("ffd9"),start);const auto image=QImage::fromData(received.mid(start,end-start+2),"JPEG");require(image.size()==QSize(64,48)&&qRed(image.pixel(0,0))>240,"invalid stream JPEG or unnecessary upscale");
    QTcpSocket page;QByteArray html;QObject::connect(&page,&QTcpSocket::readyRead,[&]{html+=page.readAll();});page.connectToHost(QHostAddress::LocalHost,panel.port());require(spin([&]{return page.state()==QAbstractSocket::ConnectedState;}),"page connect");page.write("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");require(spin([&]{return html.contains("src='/stream.mjpg'");}),"OBS page missing stream");
    panel.stop();require(spin([&]{return client.state()==QAbstractSocket::UnconnectedState;}),"stream socket not closed");
    auto* lan=panel.findChild<QCheckBox*>("previewStreamLan");lan->setChecked(true);
    auto* resolution=panel.findChild<QComboBox*>("previewStreamResolution");resolution->setCurrentIndex(0);
    panel.findChild<QComboBox*>("previewStreamView")->setCurrentIndex(1);
    panel.findChild<QSpinBox*>("previewStreamFps")->setValue(5);
    panel.findChild<QSpinBox*>("previewStreamPort")->setValue(8877);
    panel.findChild<QCheckBox*>("previewStreamLayer_solarFlares")->setChecked(false);
    panel.findChild<QGroupBox*>("previewStreamOverlays")->setChecked(false);
    PreviewWidget nativePreview;nativePreview.resize(320,240);nativePreview.setFrame(grayFrame(2048,1536));
    panel.setFrameProvider([&](const PreviewExportOptions& options){return nativePreview.exportPreview(options);});
    require(panel.start()&&panel.findChild<QTcpServer*>()->serverAddress()==QHostAddress::AnyIPv4,"LAN listener not enabled");
    require(!lan->isEnabled(),"LAN binding can change while listener active");
    // Exercise the real LAN interface when available, not only 127.0.0.1.
    const auto chosen=panel.findChild<QComboBox*>("previewStreamAddress")->currentData().toString();
    panel.findChild<QPushButton*>("previewStreamCopyAddress")->click();
    require(QApplication::clipboard()->text()==QString("http://%1:%2/").arg(chosen).arg(panel.port()),"copied address incorrect");
    QTcpSocket lanClient;QByteArray lanReceived;
    QObject::connect(&lanClient,&QTcpSocket::readyRead,[&]{lanReceived+=lanClient.readAll();});
    lanClient.connectToHost(QHostAddress(chosen),panel.port());
    require(spin([&]{return lanClient.state()==QAbstractSocket::ConnectedState;}),"LAN interface connect");
    lanClient.write("GET /stream.mjpg HTTP/1.1\r\nHost: lan\r\n\r\n");
    require(spin([&]{return lanReceived.contains(QByteArray::fromHex("ffd9"));}),"LAN native stream missing");
    const auto jpegStart=lanReceived.indexOf(QByteArray::fromHex("ffd8")),jpegEnd=lanReceived.indexOf(QByteArray::fromHex("ffd9"),jpegStart);
    require(QImage::fromData(lanReceived.mid(jpegStart,jpegEnd-jpegStart+2),"JPEG").size()==QSize(2048,1536),"native JPEG silently capped at 1080p");
    lanReceived.clear();resolution->setCurrentIndex(2);
    require(spin([&]{return lanReceived.contains(QByteArray::fromHex("ffd9"));}),"resolution change did not update stream");
    const auto nextStart=lanReceived.indexOf(QByteArray::fromHex("ffd8")),nextEnd=lanReceived.indexOf(QByteArray::fromHex("ffd9"),nextStart);
    require(QImage::fromData(lanReceived.mid(nextStart,nextEnd-nextStart+2),"JPEG").size()==QSize(960,720),"stream dynamic resolution incorrect");
    panel.stop();require(spin([&]{return lanClient.state()==QAbstractSocket::UnconnectedState;}),"LAN stream stop");
    PreviewStreamPanel restored;
    require(restored.findChild<QCheckBox*>("previewStreamLan")->isChecked()&&
            restored.findChild<QSpinBox*>("previewStreamPort")->value()==8877&&
            restored.findChild<QSpinBox*>("previewStreamFps")->value()==5&&
            restored.exportOptions().maximumSize==QSize(1280,720)&&!restored.exportOptions().followView&&
            !restored.exportOptions().includeOverlays&&
            !restored.exportOptions().layers[static_cast<std::size_t>(PreviewExportLayer::SolarFlares)],"stream settings not restored");
    restored.findChild<QGroupBox*>("previewStreamOverlays")->setChecked(true);
    require(!restored.exportOptions().includes(PreviewExportLayer::SolarFlares)&&restored.exportOptions().includes(PreviewExportLayer::Reticle),"master toggle destroyed individual choices");
    std::printf("PASS OBS page, JPEG transport, LAN interface %s, native/dynamic resolution, settings restoration, idle guard, shutdown\n",qPrintable(chosen));
}
void secureStreamTests(){
    const QString secret=QStringLiteral("Test-only-Preview-Secret-2026");
    PreviewStreamPanel panel;int frames=0;
    panel.setFrameProvider([&](const PreviewExportOptions&){++frames;QImage image(64,48,QImage::Format_RGB32);image.fill(Qt::green);return image;});
    panel.findChild<QCheckBox*>("previewStreamPublicAccess")->setChecked(true);
    panel.findChild<QLineEdit*>("previewStreamPublicHost")->setText("127.0.0.1");
    panel.findChild<QCheckBox*>("previewStreamRequirePassword")->setChecked(true);
    require(!panel.start(),"public listener started without credentials");
    require(!panel.setAccessPassword("short"),"weak short password accepted");
    require(panel.setAccessPassword(secret),"access password setup");
    require(panel.findChild<QLineEdit*>("previewStreamAccessPassword")->text().isEmpty(),"saved password retained in UI");
    for(const auto& key:QSettings{}.allKeys())
        require(!QSettings{}.value(key).toByteArray().contains(secret.toUtf8()),"plaintext password persisted");
    QString error;auto identity=PreviewTlsIdentity::loadOrCreate("127.0.0.1",&error);
    if(!identity.valid())std::fprintf(stderr,"certificate error %s\n",qPrintable(error));
    require(identity.valid(),"native certificate generation failed");
    auto restoredIdentity=PreviewTlsIdentity::loadOrCreate("127.0.0.1",&error);
    require(restoredIdentity.certificate.toDer()==identity.certificate.toDer()&&
            restoredIdentity.privateKey.toDer()==identity.privateKey.toDer(),"DPAPI certificate/key restart changed identity");
    require(QSettings{}.value("previewStream/tls/protectedKey").toByteArray()!=identity.privateKey.toDer(),"private key saved as plaintext");
    const auto certFile=qEnvironmentVariable("PLANETCAPTURE_ARTIFACT_DIR")+"/preview-public-test.cer";
    if(!qEnvironmentVariable("PLANETCAPTURE_ARTIFACT_DIR").isEmpty()){
        require(panel.exportCertificate(certFile,&error),"public certificate export failed");
        QFile file(certFile);require(file.open(QIODevice::ReadOnly)&&file.readAll()==identity.certificate.toDer(),"certificate export leaked other data");
    }
    require(panel.start(),"HTTPS start");panel.resize(460,1000);artifact(&panel,"preview-public-controls.png");
    panel.findChild<QSpinBox*>("previewStreamPublicPort")->setValue(panel.port());
    panel.findChild<QPushButton*>("previewStreamCopyAddress")->click();
    require(QApplication::clipboard()->text()==QString("https://127.0.0.1:%1/").arg(panel.port())&&
            !QApplication::clipboard()->text().contains(secret),"secure URL incorrect or leaked password");
    QTcpSocket plaintext;QByteArray plaintextReply;
    QObject::connect(&plaintext,&QTcpSocket::readyRead,[&]{plaintextReply+=plaintext.readAll();});
    plaintext.connectToHost(QHostAddress::LocalHost,panel.port());
    require(spin([&]{return plaintext.state()==QAbstractSocket::ConnectedState;}),"plaintext test connect");
    plaintext.write("GET /frame.jpg HTTP/1.1\r\nHost: localhost\r\n\r\n");
    require(spin([&]{return plaintext.state()==QAbstractSocket::UnconnectedState;},6000)&&
            !plaintextReply.contains("HTTP/1.1 200"),"HTTPS service downgraded to plaintext HTTP");
    const auto connectTls=[&](QSslSocket& socket){
        auto configuration=QSslConfiguration::defaultConfiguration();configuration.addCaCertificate(identity.certificate);
        socket.setSslConfiguration(configuration);socket.connectToHostEncrypted("127.0.0.1",panel.port());
        const auto ready=spin([&]{return socket.isEncrypted()||socket.state()==QAbstractSocket::UnconnectedState;},6000);
        if(!socket.isEncrypted())std::fprintf(stderr,"TLS error %s\n",qPrintable(socket.errorString()));
        require(ready&&socket.isEncrypted(),"HTTPS handshake/certificate verification failed");
    };
    const auto request=[&](const QByteArray& wire, const QHostAddress& source = QHostAddress{}){
        QSslSocket socket;QByteArray bytes;QObject::connect(&socket,&QSslSocket::readyRead,[&]{bytes+=socket.readAll();});
        if (!source.isNull()) require(socket.bind(source), "test source-address binding");
        connectTls(socket);socket.write(wire);
        const bool done=spin([&]{return socket.state()==QAbstractSocket::UnconnectedState;},7000);
        if(!done)std::fprintf(stderr,"HTTPS route timeout: %s state=%d response-bytes=%lld\n",wire.left(wire.indexOf(" HTTP/")).split('?').front().constData(),static_cast<int>(socket.state()),static_cast<long long>(bytes.size()));
        require(done,"HTTPS reply timeout");
        bytes+=socket.readAll();return bytes;
    };
    // An external NAT port need not equal the listener port; browsers send
    // matching Host/Origin for the URL they actually visited.
    const QByteArray host="Host: 127.0.0.1:8767\r\n";
    const QByteArray browserOrigin="Origin: https://127.0.0.1:8767\r\n";
    auto page=request("GET / HTTP/1.1\r\n"+host+"\r\n");
    require(page.startsWith("HTTP/1.1 200")&&page.contains("action=\"/login\"")&&!page.contains("stream.mjpg"),"unauthenticated page exposed preview");
    require(page.contains("Referrer-Policy: same-origin\r\n")&&!page.contains("Referrer-Policy: no-referrer"),"login page policy would erase browser form Origin and cause HTTP403");
    require(request("GET /stream.mjpg HTTP/1.1\r\n"+host+"\r\n").startsWith("HTTP/1.1 401"),"anonymous stream allowed");
    require(request("GET /frame.jpg HTTP/1.1\r\n"+host+"\r\n").startsWith("HTTP/1.1 401"),"anonymous snapshot allowed");
    require(frames==0,"anonymous request triggered frame provider");
    const auto login=[&](const QString& password, const QHostAddress& source = QHostAddress{}){
        QUrlQuery query;query.addQueryItem("password",password);const auto body=query.toString(QUrl::FullyEncoded).toUtf8();
        return request("POST /login HTTP/1.1\r\n"+host+browserOrigin+"Content-Type: application/x-www-form-urlencoded\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body, source);
    };
    {
        struct BusyImageWorkers {
            std::atomic<bool> release{}, started{};
            int previousThreads = QThreadPool::globalInstance()->maxThreadCount();
            QFuture<void> future;
            BusyImageWorkers() {
                QThreadPool::globalInstance()->waitForDone();
                QThreadPool::globalInstance()->setMaxThreadCount(1);
                future = QtConcurrent::run([this] {
                    started = true;
                    while (!release.load()) QThread::msleep(5);
                });
            }
            ~BusyImageWorkers() {
                release = true; future.waitForFinished();
                QThreadPool::globalInstance()->setMaxThreadCount(previousThreads);
            }
        } busy;
        require(spin([&]{return busy.started.load();}), "image worker saturation setup");
        require(login(secret).startsWith("HTTP/1.1 303"),
                "login is blocked by unrelated global image-processing workers");
    }
    for (int i = 0; i < 6; ++i)
        require(login(secret).startsWith("HTTP/1.1 303"), "successful logins must not consume password-failure quota");
    require(request("GET /login HTTP/1.1\r\n"+host+"\r\n").startsWith("HTTP/1.1 200"), "GET login page should be retryable");
    require(login("wrong-password-123").startsWith("HTTP/1.1 401"),"wrong password accepted");
    auto authenticated=login(secret);
    require(authenticated.startsWith("HTTP/1.1 303")&&authenticated.contains("Secure; HttpOnly; SameSite=Strict"),"login / secure cookie missing");
    const auto cookieStart=authenticated.indexOf("Set-Cookie: ")+12;
    const auto cookie=authenticated.mid(cookieStart,authenticated.indexOf(';',cookieStart)-cookieStart);
    require(cookie.startsWith("pc_preview=")&&cookie.size()==54,"session cookie malformed");
    require(request("POST /login HTTP/1.1\r\n"+host+browserOrigin+"Cookie: "+cookie+"\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: 0\r\n\r\n").startsWith("HTTP/1.1 303"), "authenticated form replay should redirect without another KDF");
    require(request("GET /login HTTP/1.1\r\n"+host+"Cookie: "+cookie+"\r\n\r\n").startsWith("HTTP/1.1 303"), "authenticated login URL should return to preview");
    page=request("GET / HTTP/1.1\r\n"+host+"Cookie: "+cookie+"\r\n\r\n");
    require(page.contains("src='/stream.mjpg'"),"authenticated preview page unavailable");
    require(request("GET /stream.mjpg?password="+secret.toUtf8()+" HTTP/1.1\r\n"+host+"\r\n").startsWith("HTTP/1.1 401"),"password-in-URL bypass");
    QSslSocket stream;QByteArray framesReceived;QObject::connect(&stream,&QSslSocket::readyRead,[&]{framesReceived+=stream.readAll();});
    connectTls(stream);stream.write("GET /stream.mjpg HTTP/1.1\r\n"+host+"Cookie: "+cookie+"\r\n\r\n");
    require(spin([&]{return framesReceived.contains(QByteArray::fromHex("ffd9"));}),"authenticated HTTPS MJPEG unavailable");
    auto snapshot=request("GET /frame.jpg HTTP/1.1\r\n"+host+"Cookie: "+cookie+"\r\n\r\n");
    require(snapshot.startsWith("HTTP/1.1 200")&&snapshot.contains("Content-Type: image/jpeg"),"authenticated snapshot unavailable");
    require(request("POST /logout HTTP/1.1\r\n"+host+"Cookie: "+cookie+"\r\nContent-Length: 0\r\n\r\n").startsWith("HTTP/1.1 303"),"logout failed");
    require(spin([&]{return stream.state()==QAbstractSocket::UnconnectedState;}),"logout left stream authorized");
    require(request("GET /frame.jpg HTTP/1.1\r\n"+host+"Cookie: "+cookie+"\r\n\r\n").startsWith("HTTP/1.1 401"),"revoked session accepted");
    // Duplicate length / smuggling and cross-origin login are rejected.
    require(request("POST /login HTTP/1.1\r\n"+host+"Content-Length: 0\r\nContent-Length: 0\r\n\r\n").startsWith("HTTP/1.1 400"),"duplicate lengths accepted");
    require(request("POST /login HTTP/1.1\r\n"+host+"Content-Type: application/x-www-form-urlencoded\r\nOrigin: https://attacker.invalid\r\nContent-Length: 0\r\n\r\n").startsWith("HTTP/1.1 403"),"cross-origin login allowed");
    require(request("POST /login HTTP/1.1\r\n"+host+"Content-Type: application/x-www-form-urlencoded\r\nOrigin: null\r\nContent-Length: 0\r\n\r\n").startsWith("HTTP/1.1 403"),"opaque cross-origin login accepted");
    require(request("POST /login HTTP/1.1\r\n"+host+"Content-Type: application/x-www-form-urlencoded\r\nOrigin: https://127.0.0.1:8768\r\nContent-Length: 0\r\n\r\n").startsWith("HTTP/1.1 403"),"different-origin port accepted");
    require(login("wrong-password-123").startsWith("HTTP/1.1 401"),"wrong login response");
    require(login("wrong-password-123").startsWith("HTTP/1.1 401"),"wrong login response 2");
    require(login("wrong-password-123").startsWith("HTTP/1.1 401"),"wrong login response 3");
    require(login("wrong-password-123").startsWith("HTTP/1.1 401"),"wrong login response 4");
    require(login("wrong-password-123").startsWith("HTTP/1.1 401"),"wrong login response 5");
    const auto limited = login("wrong-password-123");
    require(limited.startsWith("HTTP/1.1 429") && limited.contains("Retry-After:") &&
            limited.contains("url=/") && limited.contains("href=\"/\""), "login failure limit / GET recovery missing");
    require(login(secret, QHostAddress("127.0.0.2")).startsWith("HTTP/1.1 303"), "one client failure ban must not lock out another source");
    if (qEnvironmentVariableIntValue("PLANETCAPTURE_AUTH_LONG_TEST")) {
        std::puts("WAIT: verifying real 61-second login cooldown recovery"); std::fflush(stdout);
        QElapsedTimer cooldown; cooldown.start();
        require(spin([&]{return cooldown.elapsed() >= 61000;}, 63000), "real cooldown timer");
        require(login(secret).startsWith("HTTP/1.1 303"), "login remained blocked after real cooldown");
        std::puts("PASS: actual TLS login recovered after 61 seconds");
    }
    panel.stop();require(panel.setAccessPassword(secret+"-changed"),"password rotation failed");require(panel.start(),"restart after rotation");
    require(request("GET /frame.jpg HTTP/1.1\r\n"+host+"Cookie: "+cookie+"\r\n\r\n").startsWith("HTTP/1.1 401"),"restart retained old cookie");
    require(login(secret).startsWith("HTTP/1.1 401"),"old password survived change");
    require(login(secret+"-changed").startsWith("HTTP/1.1 303"),"new password rejected");
    panel.stop();PreviewStreamPanel restored;
    require(restored.findChild<QCheckBox*>("previewStreamPublicAccess")->isChecked()&&restored.port()==0,"public preferences / startup state incorrect");
    require(restored.findChild<QLineEdit*>("previewStreamAccessPassword")->text().isEmpty(),"plaintext password restored to UI");
    require(normalizedPreviewHost("https://example.com").isEmpty()&&normalizedPreviewHost("bad/host").isEmpty(),"invalid certificate host accepted");
    std::puts("PASS HTTPS verified certificate, DPAPI key persistence, password hashing, login, protected JPEG routes, logout, rotation, throttling, no URL bypass");
}
void loginGuardTests() {
    using Guard = planetcapture::ui::PreviewLoginGuard;
    Guard guard;
    require(guard.reserve("first", 0).result == Guard::Result::Allowed, "first verifier slot");
    require(guard.reserve("second", 0).result == Guard::Result::Allowed, "second verifier slot");
    const auto busy = guard.reserve("third", 0);
    require(busy.result == Guard::Result::Busy && busy.retrySeconds <= 2, "capacity is brief busy, not a 60s ban");
    guard.complete("first", true, 1); guard.complete("second", true, 1);
    require(guard.pending() == 0, "all completed slots released");
    for (int i = 0; i < 5; ++i) {
        require(guard.reserve("first", 10 + i).result == Guard::Result::Allowed, "five real failures allowed for verification");
        guard.complete("first", false, 10 + i);
    }
    require(guard.reserve("first", 100).result == Guard::Result::PeerLimited, "failed-source cooldown");
    require(guard.reserve("other-device", 100).result == Guard::Result::Allowed, "other peer still admitted");
    guard.complete("other-device", true, 101);
    const auto almost = guard.reserve("first", 60009);
    require(almost.result == Guard::Result::PeerLimited && almost.retrySeconds == 1, "actual remaining cooldown returned");
    require(guard.reserve("first", 60010).result == Guard::Result::Allowed, "cooldown expires without extending on rejected requests");
    guard.complete("first", true, 60011);
    require(guard.pending() == 0, "cooldown recovery releases slot");
    guard.reset();
    for (int i = 0; i < 20; ++i) {
        require(guard.reserve("good", 0).result == Guard::Result::Allowed, "successful burst budget");
        guard.complete("good", true, 0);
    }
    require(guard.reserve("new", 0).result == Guard::Result::Busy, "global CPU work budget remains bounded");
    require(guard.reserve("new", 500).result == Guard::Result::Allowed, "global capacity refills promptly, not a shared minute lockout");
    guard.complete("new", false, 501);
    std::puts("PASS monotonic login guard, independent clients, expiry, success reset, bounded verifier capacity");
}
void boundedMountSessionTests() {
    AscomDeviceSession mount("Isolated mount", "Telescope", "Telescope", 1);
    mount.selectBackend("simulator", {}); require(mount.setConnected(true), "motion simulator connection");
    require(mount.write("Tracking", true), "motion simulator tracking");
    QVariant before, after, tracking;
    require(mount.read("RightAscension", &before), "initial simulator RA");
    bool done = false, okay = false;
    mount.moveAxisForAsync(0, .02, 150, qApp, [&](bool value, const QString&) { done = true; okay = value; });
    require(mount.busy() && !done, "bounded axis move completed before its duration");
    QThread::msleep(600); // Stall GUI intentionally: serial worker must stop on its own.
    require(!mount.busy() && !done, "bounded axis stop depended on a GUI callback");
    require(spin([&] { return done; }) && okay, "worker bounded axis completion");
    require(mount.read("RightAscension", &after) && (after.toDouble() - before.toDouble()) * 15 > .002 &&
            (after.toDouble() - before.toDouble()) * 15 < .005, "bounded axis displacement / RA hours conversion");
    require(mount.read("Tracking", &tracking) && tracking.toBool(), "bounded move changed tracking state");
    done = false; bool stopped = false; QElapsedTimer elapsed; elapsed.start();
    mount.moveAxisForAsync(1, -.02, 900, qApp, [&](bool value, const QString&) { done = true; okay = value; });
    QThread::msleep(60);
    mount.invokeEmergencyAsync("AbortSlew", {}, qApp, [&](bool value, const QString&) { stopped = value; });
    require(spin([&] { return done && stopped; }) && !okay && elapsed.elapsed() < 500, "emergency stop did not interrupt bounded movement");
    done = false;
    mount.moveAxisForAsync(0, .2, 100, qApp, [&](bool value, const QString&) { done = true; okay = value; });
    require(spin([&] { return done; }) && !okay && !mount.busy(), "unsafe rate accepted by bounded session API");
    require(mount.setConnected(false), "motion simulator disconnect");
    std::puts("PASS bounded session duration, worker-only stop during GUI stall, RA units, tracking, emergency abort, rate validation");
}
void publicViewerTests() {
    QSettings{}.remove("previewStream/auth");
    QSettings{}.remove("previewStream/requirePassword"); // An old saved password is not required for public display.
    PreviewStreamPanel panel;
    auto* passwordRequired = panel.findChild<QCheckBox*>("previewStreamRequirePassword");
    require(passwordRequired && !passwordRequired->isChecked(), "showcase must default to no password");
    require(panel.findChild<QLineEdit*>("previewStreamAccessPassword")->isHidden(), "public showcase exposes password UI");
    panel.findChild<QCheckBox*>("previewStreamPublicAccess")->setChecked(true);
    panel.findChild<QLineEdit*>("previewStreamPublicHost")->setText("live.example.test");
    panel.findChild<QSpinBox*>("previewStreamPublicPort")->setValue(443);
    panel.findChild<QSpinBox*>("previewStreamFps")->setValue(30);
    panel.findChild<QGroupBox*>("previewStreamOverlays")->setChecked(true);
    panel.findChild<QCheckBox*>("previewStreamLayer_frameInfo")->setChecked(true);
    panel.findChild<QCheckBox*>("previewStreamLayer_reticle")->setChecked(true);
    int rendered = 0;
    panel.setFrameProvider([&](const PreviewExportOptions& options) {
        ++rendered; QImage frame(64, 48, QImage::Format_RGB32);
        frame.fill(qRgb(options.includes(PreviewExportLayer::FrameInfo) ? 255 : 0,
                        options.includes(PreviewExportLayer::Reticle) ? 255 : 0, 30));
        return frame;
    });
    require(panel.start(), "public HTTPS requires a password unexpectedly");
    QString error; const auto identity = PreviewTlsIdentity::loadOrCreate("live.example.test", &error);
    require(identity.valid() && identity.certificate.subjectAlternativeNames().values(QSsl::DnsEntry).contains("live.example.test"), "domain SAN missing");
    panel.findChild<QPushButton*>("previewStreamCopyAddress")->click();
    require(QApplication::clipboard()->text() == "https://live.example.test/", "clean domain URL contains internal or default port");
    const auto tlsConnect = [&](QSslSocket& socket) {
        auto config = QSslConfiguration::defaultConfiguration(); config.addCaCertificate(identity.certificate);
        socket.setSslConfiguration(config); socket.setPeerVerifyName("live.example.test");
        socket.connectToHostEncrypted("127.0.0.1", panel.port());
        require(spin([&] { return socket.isEncrypted() || socket.state() == QAbstractSocket::UnconnectedState; }, 6000)
                && socket.isEncrypted() && socket.sslHandshakeErrors().isEmpty(), "domain certificate verification failed");
    };
    const auto request = [&](const QByteArray& target, const QByteArray& method = "GET") {
        QSslSocket socket; QByteArray result; tlsConnect(socket);
        QObject::connect(&socket, &QSslSocket::readyRead, [&] { result += socket.readAll(); });
        socket.write(method + " " + target + " HTTP/1.1\r\nHost: live.example.test\r\n\r\n");
        require(spin([&] { return socket.state() == QAbstractSocket::UnconnectedState; }, 7000), "public viewer response timeout");
        result += socket.readAll(); return result;
    };
    const auto page = request("/");
    require(page.startsWith("HTTP/1.1 200") && page.contains("src='/stream.mjpg'") &&
            page.contains("data-layer='1'") && page.contains("/viewer.js") && !page.contains("/logout") &&
            !page.contains("/login") && !page.contains("Set-Cookie:"), "anonymous viewer page / marker controls missing");
    require(rendered == 0, "page HTML triggered unnecessary image rendering");
    const auto script = request("/viewer.js");
    require(script.startsWith("HTTP/1.1 200") && script.contains("text/javascript") && script.contains("localStorage") &&
            script.contains("layers=") && script.contains("script-src 'self'"), "visitor-specific controls JS unavailable");
    require(request("/?embed=1&layers=2").contains("class=\"embed\"") && request("/?layers=2").contains("/stream.mjpg?layers=2"), "OBS embed / shareable layer selection missing");
    require(request("/login").startsWith("HTTP/1.1 303"), "old login bookmark did not return to public homepage");
    for (const auto& path : {"/login", "/logout", "/api/mount/slew", "/settings"})
        require(request(path, "POST").startsWith("HTTP/1.1 405"), "public display exposes a mutable route");
    require(request("/api/mount").startsWith("HTTP/1.1 404"), "public display exposes device API");
    for (const auto& path : {"/?layers=1000000", "/frame.jpg?layers=zz", "/?layers=1&layers=2", "/?layers=%3Cscript%3E"})
        require(request(path).startsWith("HTTP/1.1 400"), "invalid marker selection accepted");

    const auto lastJpeg = [](const QByteArray& bytes) {
        QImage result;
        for (qsizetype position = 0; ; ) {
            const auto start = bytes.indexOf(QByteArray::fromHex("ffd8"), position);
            if (start < 0) break;
            const auto end = bytes.indexOf(QByteArray::fromHex("ffd9"), start);
            if (end < 0) break;
            const auto frame = QImage::fromData(bytes.mid(start, end - start + 2), "JPEG");
            if (!frame.isNull()) result = frame;
            position = end + 2;
        }
        return result;
    };
    QSslSocket first, second; QByteArray firstFrames, secondFrames;
    QObject::connect(&first, &QSslSocket::readyRead, [&] { firstFrames += first.readAll(); });
    QObject::connect(&second, &QSslSocket::readyRead, [&] { secondFrames += second.readAll(); });
    tlsConnect(first); first.write("GET /stream.mjpg?layers=1 HTTP/1.1\r\nHost: live.example.test\r\n\r\n");
    tlsConnect(second); second.write("GET /stream.mjpg?layers=2 HTTP/1.1\r\nHost: live.example.test\r\n\r\n");
    require(spin([&] { return !lastJpeg(firstFrames).isNull() && !lastJpeg(secondFrames).isNull(); }), "independent anonymous video streams unavailable");
    const auto firstPixel = lastJpeg(firstFrames).pixel(32, 24), secondPixel = lastJpeg(secondFrames).pixel(32, 24);
    require(qRed(firstPixel) > 240 && qGreen(firstPixel) < 12 && qRed(secondPixel) < 12 && qGreen(secondPixel) > 240,
            "visitors received each other's overlay combination");
    const auto snapshot = request("/frame.jpg?layers=0");
    const auto plain = lastJpeg(snapshot);
    require(snapshot.startsWith("HTTP/1.1 200") && !plain.isNull() && qRed(plain.pixel(32, 24)) < 12 && qGreen(plain.pixel(32, 24)) < 12,
            "anonymous snapshot / independent no-overlay rendering failed");
    require(panel.exportOptions().includes(PreviewExportLayer::FrameInfo) && panel.exportOptions().includes(PreviewExportLayer::Reticle),
            "visitor controls altered operator settings");
    firstFrames.clear(); secondFrames.clear();
    panel.findChild<QCheckBox*>("previewStreamLayer_frameInfo")->setChecked(false);
    require(spin([&] {
        const auto a = lastJpeg(firstFrames), b = lastJpeg(secondFrames);
        return !a.isNull() && !b.isNull() && qRed(a.pixel(32, 24)) < 12 && qGreen(b.pixel(32, 24)) > 240;
    }), "operator allow-list ignored / changed another visitor's selection");
    artifact(&panel, "public-showcase-controls.png");
    const auto directory = qEnvironmentVariable("PLANETCAPTURE_ARTIFACT_DIR");
    if (!directory.isEmpty()) {
        QFile html(QDir(directory).filePath("viewer.html")); require(html.open(QIODevice::WriteOnly), "viewer HTML artifact"); html.write(page.mid(page.indexOf("\r\n\r\n") + 4));
        QFile js(QDir(directory).filePath("viewer.js")); require(js.open(QIODevice::WriteOnly), "viewer script artifact"); js.write(script.mid(script.indexOf("\r\n\r\n") + 4));
    }
    QTcpSocket pendingHandshake;
    pendingHandshake.connectToHost(QHostAddress::LocalHost, panel.port());
    require(spin([&] { return pendingHandshake.state() == QAbstractSocket::ConnectedState; }), "pending handshake setup");
    spin([] { return false; }, 80); // Accept TCP without sending a TLS ClientHello.
    panel.stop();
    require(spin([&] { return first.state() == QAbstractSocket::UnconnectedState && second.state() == QAbstractSocket::UnconnectedState; }), "public stream shutdown");
    spin([] { return false; }, 5200); // Past the old QSslServer timeout: closing must not crash.
    require(pendingHandshake.state() == QAbstractSocket::UnconnectedState, "unfinished TLS socket survived stop");
    panel.findChild<QSpinBox*>("previewStreamPublicPort")->setValue(9443);
    panel.findChild<QPushButton*>("previewStreamCopyAddress")->click();
    require(QApplication::clipboard()->text() == "https://live.example.test:9443/", "nonstandard public NAT port not advertised");
    PreviewStreamPanel restored;
    require(!restored.findChild<QCheckBox*>("previewStreamRequirePassword")->isChecked() &&
            restored.findChild<QSpinBox*>("previewStreamPublicPort")->value() == 9443 && restored.port() == 0,
            "public mode / advertised port not persisted safely (or listener auto-started)");
    std::puts("PASS public no-password HTTPS, domain SAN / advertised NAT port, independent viewer overlays, snapshots, allow-list, read-only routes, settings");
}
void focuserStepTests() {
    auto session=std::make_shared<AscomDeviceSession>("Test focus steps","Focuser","Focuser",91);
    session->selectBackend("simulator",{});require(session->setConnected(true),"focus simulator connect");
    AscomOperationPanel panel(session,true);
    auto* coarse=panel.findChild<QSpinBox*>("focuserCoarseStepSpin");auto* fine=panel.findChild<QSpinBox*>("focuserFineStepSpin");
    require(coarse&&fine&&coarse->value()==1000&&fine->value()==100,"default focus steps");
    coarse->setValue(1234);fine->setValue(57);
    AscomOperationPanel devicePage(session,false);require(devicePage.findChild<QSpinBox*>("focuserCoarseStepSpin")->value()==1234&&devicePage.findChild<QSpinBox*>("focuserFineStepSpin")->value()==57,"focus step settings not restored across panels");
    devicePage.findChild<QSpinBox*>("focuserFineStepSpin")->setValue(61);panel.refreshNow();require(fine->value()==61,"focus step edits not shared between console and device page");
    auto position=[&]{QVariant value;require(session->read("Position",&value),"read simulated focus position");return value.toInt();};
    auto jog=[&](const char* button,int expected){panel.findChild<QPushButton*>(button)->click();require(spin([&]{return position()==expected&&!panel.automationBusy();}),"configured focus jog distance/direction");};
    panel.findChild<QSpinBox*>("focuserTargetSpin")->setValue(40000);
    jog("focuserJog_100",12061);jog("focuserJog_-100",12000);jog("focuserJog_1000",13234);jog("focuserJog_-1000",12000);
    const int before=position();panel.findChild<QPushButton*>("focuserJog_1000")->click();panel.findChild<QPushButton*>("focuserHaltButton")->click();
    require(spin([&]{return !panel.automationBusy();})&&position()==before,"Halt failed to cancel pending jog position read");
    coarse->setValue(2'000'000'000);jog("focuserJog_1000",50000);jog("focuserJog_-1000",0);
    auto second=std::make_shared<AscomDeviceSession>("Independent focus","Focuser","Focuser",92);second->selectBackend("simulator",{});AscomOperationPanel independent(second);
    require(independent.findChild<QSpinBox*>("focuserFineStepSpin")->value()==100,"focus step values leaked between devices");
    coarse->setValue(1234);panel.resize(340,430);artifact(&panel,"focuser-steps.png");
    std::puts("PASS configurable focus coarse/fine steps, real-position jog origin, both directions, per-instance persistence, shared panels, limits and pending-jog Halt");
}
void toneCurveTests() {
    DisplayTone tone;const auto identity=toneLookup(tone);
    for(int c=0;c<3;++c)for(int v=0;v<256;++v)require(identity[c][v]==v,"identity tone changed pixels");
    tone.curvesEnabled=true;tone.channels[1]={{0,0},{128/255.,220/255.},{1,1}};
    const auto red=toneLookup(tone);require(red[0][128]==220&&red[1][128]==128&&red[2][128]==128,"channel curve leaks into other colors");
    DisplayTone restored;require(toneFromJson(toneToJson(tone),&restored)&&toneKey(tone)==toneKey(restored),"curve persistence round trip");
    auto bad=toneToJson(tone);bad["stf"]=QJsonArray{.9,.5,.1};require(!toneFromJson(bad,&restored),"reversed STF bounds accepted");
    bad=toneToJson(tone);auto channels=bad["channels"].toArray();channels[0]=QJsonArray{QJsonArray{0,0},QJsonArray{0,90},QJsonArray{255,255}};bad["channels"]=channels;
    require(!toneFromJson(bad,&restored),"duplicate curve x accepted");
    PreviewWidget preview;preview.resize(320,240);preview.setFrame(grayFrame(320,240));
    PreviewExportOptions plain;plain.maximumSize={};plain.followView=false;plain.includeOverlays=false;
    const auto raw=preview.sourceImageSnapshot();const auto before=preview.exportPreview(plain);
    auto guest=plain;guest.visitorTone.stfEnabled=true;guest.visitorTone.midtones=.25;
    require(preview.exportPreview(guest)!=before&&preview.exportPreview(plain)==before&&preview.sourceImageSnapshot()==raw,"visitor STF changed observer or raw frame");
    preview.setToneCurves(tone);require(preview.exportPreview(plain)!=before&&preview.sourceImageSnapshot()==raw,"desktop curve ignored or changed original data");
    preview.setToneCurves(DisplayTone{});
    ToneCurvePanel panel;int changes=0;panel.onChanged=[&](const DisplayTone&){++changes;};
    panel.findChild<QComboBox*>("toneCurveChannel")->setCurrentIndex(1);
    panel.findChild<QSpinBox*>("toneCurveOutput")->setValue(38);
    require(changes>0&&panel.tone().curvesEnabled&&qRound(panel.tone().channels[1][0].y()*255)==38,"desktop curve editing did not apply");
    ToneCurvePanel saved;require(saved.tone().curvesEnabled&&qRound(saved.tone().channels[1][0].y()*255)==38,"desktop curves not restored");
    panel.resize(430,430);artifact(&panel,"desktop-tone-curves.png");
    saved.findChild<QPushButton*>("toneCurveResetAll")->click();require(saved.tone().identity(),"desktop curve reset failed");
    std::puts("PASS curve LUT channels, validation, raw/observer isolation, control edits and persistence");
}
int viewerBrowserFixture(QApplication& app) {
    // Local-only, synthetic data, temporary QSettings; never connect a camera or mount.
    PreviewWidget preview; preview.resize(800, 600);
    auto frame = grayFrame(800, 600);
    for (int y = 0; y < 600; ++y) for (int x = 0; x < 800; ++x) {
        const double distance = std::hypot(x - 400.0, y - 300.0);
        (*frame.data)[static_cast<std::size_t>(y) * 800 + x] = std::byte(distance < 235 ? 170 + (x * 13 + y * 7) % 45 : 4);
    }
    preview.setFrame(frame);
    preview.setScientificAnnotations(true, "Moon", 1800, 1.2, 27, false, true, true, true, true, {});
    QSettings{}.setValue("previewStream/followView", false);
    PreviewStreamPanel panel;
    panel.setFrameProvider([&](const PreviewExportOptions& options) { return preview.exportPreview(options); });
    require(panel.start(), "local browser fixture listen");
    const auto directory = qEnvironmentVariable("PLANETCAPTURE_ARTIFACT_DIR");
    require(QDir().mkpath(directory), "browser fixture artifacts");
    QFile url(QDir(directory).filePath("viewer-url.txt")); require(url.open(QIODevice::WriteOnly), "browser fixture address");
    url.write(QString("http://127.0.0.1:%1/").arg(panel.port()).toUtf8()); url.close();
    QTimer::singleShot(600000, &app, &QApplication::quit);
    return app.exec();
}
}
int main(int argc,char** argv){QApplication app(argc,argv);require(initializePreviewTls(),"preview OpenSSL TLS backend unavailable");
#ifdef _WIN32
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");app.setFont(QFont("Microsoft YaHei",9));
#endif
    QTemporaryDir temporary;require(temporary.isValid(),"temporary settings");QCoreApplication::setOrganizationName("PlanetCaptureTest");QCoreApplication::setApplicationName("ChannelPreview");QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temporary.path());try{if(qEnvironmentVariableIntValue("PLANETCAPTURE_VIEWER_BROWSER_TEST"))return viewerBrowserFixture(app);loginGuardTests();focuserStepTests();boundedMountSessionTests();channelTests();colorTests();exportTests();streamTests();secureStreamTests();publicViewerTests();visitorAppearanceTests();toneCurveTests();return 0;}catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
