#include "../quickstart/processing.hpp"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDateTime>
#include <QJsonArray>
#include <QEventLoop>
#include <QThread>
#include <cstdio>
#include <stdexcept>
#include <algorithm>
using namespace planetcapture::quickstart;
void require(bool condition,const char* what){if(!condition)throw std::runtime_error(what);}
void put(const QString& path,const QByteArray& content){QDir().mkpath(QFileInfo(path).absolutePath());QFile f(path);require(f.open(QIODevice::WriteOnly),"create fixture");require(f.write(content)==content.size(),"write fixture");}
int main(int argc,char** argv){QCoreApplication app(argc,argv);
    // A controlled external detector verifies partial results, retry and cancellation.
    const auto args=app.arguments();if(args.contains("--batch")) {
        const auto input=args[args.indexOf("--batch")+1];const auto files=QDir(input).entryInfoList({"*.ser"},QDir::Files,QDir::Name);
        if(!files.isEmpty()&&files.first().fileName().endsWith("_hang.ser"))QThread::sleep(10);
        QByteArray csv="source,status,events,output,message\n";
        for(int n=0;n<files.size();++n)csv+=("\""+files[n].absoluteFilePath()+"\","+(n==0?"ok":"error")+",0,,test\n").toUtf8();
        put(input+"/result/run_test/batch_summary.csv",csv);return 0;
    }
    try{
    QTemporaryDir dir;require(dir.isValid(),"temporary directory");const auto root=dir.path();
    const auto sun=root+QStringLiteral("/太阳_Ha/2026-10-16/sun,1.ser"),jupiter=root+QStringLiteral("/木星/2026-10-16/jupiter.avi");
    put(sun,"raw sun");put(jupiter,"raw planet");
    put(root+"/QuickStart_Results/hidden.ser","ignore");put(root+"/AS_P25/hidden.ser","ignore");put(root+"/.quickstart/work/hidden.ser","ignore");put(root+QStringLiteral("/太阳_Ha/2026-10-16/SE/staged.ser"),"ignore");
    auto result=scanCaptureRoot(root,"SE",{QStringLiteral("太阳"),"Sun","Solar"});require(result.sources==2&&result.jobs.size()==3,"only raw inputs, solar gets both stages");
    put(QFileInfo(sun).absolutePath()+"/AS_P25/sun,10_lapl4.tif","wrong source");
    result=scanCaptureRoot(root,"SE",{QStringLiteral("太阳")});require(result.stacked==0,"prefix collision cannot mark another source complete");
    put(QFileInfo(sun).absolutePath()+"/AS_P25/sun,1_lapl4_ap20.tif","stack");
    put(QFileInfo(sun).absolutePath()+"/SE/run_test/batch_summary.csv",QStringLiteral("source,status,events,output,message\r\n\"%1\",跳过,0,,没有事件\r\n").arg(QDir::toNativeSeparators(sun)).toUtf8());
    result=scanCaptureRoot(root,"SE",{QStringLiteral("太阳")});require(result.stacked==1&&result.transitDone==1&&result.jobs.size()==1,"existing stack and no-event CSV skip both completed stages");
    put(QFileInfo(sun).absolutePath()+"/SE/run_test/batch_summary.csv",QStringLiteral("source,status,events,output,message\n\"%1\",error,0,,read failed\n").arg(sun).toUtf8());
    result=scanCaptureRoot(root,"SE",{QStringLiteral("太阳")});require(result.transitDone==0&&result.jobs.size()==2,"failed detector row stays pending");
    const auto planetJob=*std::find_if(result.jobs.begin(),result.jobs.end(),[](const auto& j){return j.target==QStringLiteral("木星");});
    const auto planetInput=planetJob.inputs.first().toObject();
    const auto output=root+"/QuickStart_Results/planet.tif";put(output,"stacked result");
    QJsonObject registry{{planetInput.value("id").toString(),QJsonObject{{"size",planetInput.value("size")},{"modified",planetInput.value("modified")},{"outputs",QJsonArray{output}}}}};require(saveJson(root+"/.quickstart/state.json",registry),"save atomic state");
    require(isProcessingJobComplete(root,planetJob),"old per-file completion records support date batches");
    result=scanCaptureRoot(root,"SE",{QStringLiteral("太阳")});require(result.jobs.size()==1&&result.stacked==2,"registry validates source and output");
    put(jupiter,"replacement planet video");result=scanCaptureRoot(root,"SE",{QStringLiteral("太阳")});require(result.jobs.size()==2,"replaced raw input is requeued");
    const auto fields=parseCsvRow("\"C:/folder/a,b.ser\",skipped,0,\"say \"\"hello\"\"\"");require(fields.size()==4&&fields[0]=="C:/folder/a,b.ser"&&fields[3]=="say \"hello\"","CSV quoting and escaped quotes");
    put(root+"/.quickstart/state.json","{broken");result=scanCaptureRoot(root,"SE",{QStringLiteral("太阳")});require(result.jobs.size()==2,"corrupt state never silently marks work complete");
    QTemporaryDir nested;put(nested.path()+"/Sun/2026-10-16/capture.ser","raw");
    const auto nestedResult=scanCaptureRoot(nested.path()+"/Sun","SE",{"Sun"});
    require(nestedResult.jobs.size()==2&&nestedResult.jobs.first().objectKind=="solar"&&nestedResult.jobs.first().target=="Sun","solar classification survives selecting a target subfolder or nested date layout");
    QTemporaryDir batches;
    put(batches.path()+"/Sun/2026-10-15/Ha/capture.ser","one");put(batches.path()+"/Sun/2026-10-15/Ca/capture.ser","two");
    put(batches.path()+"/Sun/20261016/three.avi","three");put(batches.path()+"/Jupiter/2026_10_16/j.ser","four");
    auto grouped=scanCaptureRoot(batches.path(),"SE",{"Sun"});
    require(grouped.sources==4&&grouped.jobs.size()==4,"group each target/date/stage rather than individual files");
    int twoFileJobs=0;for(const auto& j:grouped.jobs){require(processingInputsValid(batches.path(),j),"validate every source in a date batch");if(j.inputs.size()==2){++twoFileJobs;require(QFileInfo(j.source).fileName()=="2026-10-15","include all filter subfolders in nearest date ancestor");}}
    require(twoFileJobs==2,"same-date duplicate basenames retained in both native batches");
    const auto pair=*std::find_if(grouped.jobs.begin(),grouped.jobs.end(),[](const auto& j){return j.inputs.size()==2;});
    auto roundtrip=ProcessingJob::fromJson(pair.json());require(roundtrip.inputs==pair.inputs,"batch fingerprints survive queue serialization");
    put(batches.path()+"/Sun/2026-10-15/Ha/capture.ser","replaced video");
    require(!processingInputsValid(batches.path(),roundtrip),"one changed file invalidates date snapshot");
    QTemporaryDir outside;put(outside.path()+"/out.ser","outside");auto escaped=roundtrip;const QFileInfo other(outside.path()+"/out.ser");escaped.inputs={QJsonObject{{"source",other.absoluteFilePath()},{"size",other.size()},{"modified",other.lastModified().toMSecsSinceEpoch()}}};require(!processingInputsValid(batches.path(),escaped),"batch cannot escape selected capture root");
    const auto config=batches.path()+"/original.json";put(config,"{\"config\":{\"min_area\":12}}");QJsonObject profile;QString error;
    require(recordProcessingProfile("transit",QStringLiteral("低阈值"),config,batches.path()+"/profiles",&profile,&error),"record named native JSON profile");
    const auto saved=readJson(profile.value("path").toString());put(config,"{\"config\":{\"min_area\":99}}");require(readJson(profile.value("path").toString())==saved,"named parameter snapshots are immutable when original changes");
    put(config,"bad json");require(!recordProcessingProfile("transit","bad",config,batches.path()+"/profiles",&profile,&error),"reject invalid native JSON");
    put(config,"<AutoStakkert>\nSettings\n");require(!recordProcessingProfile("stack","bad",config,batches.path()+"/profiles",&profile,&error),"reject incomplete AS4 session");
    QTemporaryDir partial;put(partial.path()+"/Sun/2026-10-16/a.ser","one");put(partial.path()+"/Sun/2026-10-16/b.ser","two");
    const auto partialScan=scanCaptureRoot(partial.path(),"SE",{"Sun"});
    auto batch=*std::find_if(partialScan.jobs.begin(),partialScan.jobs.end(),[](const auto& j){return j.stage=="transit";});
    ProcessingRunner runner;bool success=false;QString message;QEventLoop loop;
    runner.finished=[&](bool ok,const QString& text,const QString&){success=ok;message=text;loop.quit();};
    const QJsonObject runSettings{{"transit",QCoreApplication::applicationFilePath()},{"timeoutMinutes",1}};
    runner.run(partial.path(),batch,runSettings);loop.exec();
    require(!success&&readJson(partial.path()+"/.quickstart/state.json").size()==1,"normal exit with one error row pauses date batch and records only verified source");
    require(!isProcessingJobComplete(partial.path(),batch),"partially completed date cannot count as complete");
    runner.run(partial.path(),batch,runSettings);loop.exec();
    require(success&&isProcessingJobComplete(partial.path(),batch),"retry submits only missing source and finishes the date");
    QTemporaryDir cancelled;put(cancelled.path()+"/Sun/2026-10-16/hang.ser","raw");const auto cancellationScan=scanCaptureRoot(cancelled.path(),"SE",{"Sun"});
    const auto cancellation=*std::find_if(cancellationScan.jobs.begin(),cancellationScan.jobs.end(),[](const auto& j){return j.stage=="transit";});
    runner.run(cancelled.path(),cancellation,runSettings);QTimer::singleShot(100,&runner,[&]{runner.cancel();});loop.exec();
    require(!success&&!QFileInfo::exists(cancelled.path()+"/.quickstart/state.json"),"cancelling native process never records date complete");
    std::puts("QuickStart scanner, date batches and parameter profiles: passed");return 0;
}catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
