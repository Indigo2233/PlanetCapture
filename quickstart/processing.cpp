#include "processing.hpp"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringConverter>
#include <QTextStream>
#include <QUuid>
#include <algorithm>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace planetcapture::quickstart {
QJsonObject ProcessingJob::json() const {
    return {{"id",id},{"source",source},{"stage",stage},{"target",target},{"objectKind",objectKind},{"state",state},
        {"message",message},{"result",result},{"size",size},{"modified",modified},{"inputs",inputs},{"profileId",profileId}};
}
ProcessingJob ProcessingJob::fromJson(const QJsonObject& o) {
    ProcessingJob j; j.id=o.value("id").toString(); j.source=o.value("source").toString();
    j.stage=o.value("stage").toString(); j.target=o.value("target").toString();
    j.objectKind=o.value("objectKind").toString();
    j.inputs=o.value("inputs").toArray();j.profileId=o.value("profileId").toString();
    j.state=o.value("state").toString("pending"); j.message=o.value("message").toString();
    j.result=o.value("result").toString(); j.size=o.value("size").toInteger(); j.modified=o.value("modified").toInteger(); return j;
}
bool saveJson(const QString& path, const QJsonObject& object, QString* error) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) { if(error)*error=QStringLiteral("无法建立状态目录"); return false; }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(object).toJson()) < 0 || !file.commit()) {
        if(error)*error=file.errorString(); return false;
    } return true;
}
QJsonObject readJson(const QString& path) { QFile f(path); return f.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(f.readAll()).object():QJsonObject{}; }
QStringList parseCsvRow(const QString& line) {
    QStringList fields; QString field; bool quote=false;
    for (int i=0;i<line.size();++i) {
        const auto c=line[i];
        if(c=='"') { if(quote && i+1<line.size() && line[i+1]=='"'){field+='"';++i;}else quote=!quote; }
        else if(c==','&&!quote){fields<<field;field.clear();}else field+=c;
    } fields<<field;return fields;
}
namespace {
bool lunarName(const QString& text) {
    return text.contains(QStringLiteral("月球"))||text.contains(QStringLiteral("月面"))||text.contains(QStringLiteral("月亮"))||
        text.contains("moon",Qt::CaseInsensitive)||text.contains("lunar",Qt::CaseInsensitive)||
        QDir::fromNativeSeparators(text).contains(QStringLiteral("/月/"));
}
bool image(const QFileInfo& f) { return QStringList{"tif","tiff","fit","fits","png"}.contains(f.suffix().toLower())&&f.size()>0; }
bool raw(const QFileInfo& f) { return QStringList{"ser","avi"}.contains(f.suffix().toLower()); }
QString key(const QString& root, const QString& file, const QString& stage) {
    return QString::fromLatin1(QCryptographicHash::hash((QDir(root).relativeFilePath(file).toCaseFolded()+"|"+stage).toUtf8(),QCryptographicHash::Sha256).toHex());
}
QJsonArray inputsOf(const ProcessingJob& job) {
    if(!job.inputs.isEmpty())return job.inputs;
    return {QJsonObject{{"source",job.source},{"size",job.size},{"modified",job.modified},{"id",job.id}}};
}
bool sameInput(const QJsonObject& input) {
    const QFileInfo f(input.value("source").toString());
    return f.isFile()&&f.size()==input.value("size").toInteger()&&f.lastModified().toMSecsSinceEpoch()==input.value("modified").toInteger();
}
QString dateFolder(const QString& root,const QFileInfo& source) {
    const QDir base(QFileInfo(root).canonicalFilePath());
    const auto parts=QDir::fromNativeSeparators(base.relativeFilePath(source.absolutePath())).split('/',Qt::SkipEmptyParts);
    QString path=base.absolutePath();
    const QRegularExpression date("(?:^|[^0-9])(?:19|20)[0-9]{2}(?:[-_.年]?[01]?[0-9])(?:[-_.月]?[0-3]?[0-9])(?:日|$|[^0-9])");
    if(date.match(base.dirName()).hasMatch())return base.absolutePath();
    for(const auto& part:parts){if(part==".")continue;path=QDir(path).filePath(part);if(date.match(part).hasMatch())return path;}
    return source.absolutePath();
}
QStringList outputImages(const QString& folder) {
    QStringList result;QDirIterator it(folder,QDir::Files,QDirIterator::Subdirectories);
    while(it.hasNext()){it.next();if(image(it.fileInfo()))result<<it.filePath();}return result;
}
// Legacy results require a same-source stem and a result at least as new as input.
bool legacyStack(const QFileInfo& source) {
    const QDir parent(source.absolutePath());
    QStringList folders{source.absolutePath()};
    for(const auto& d:parent.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot))
        if(d.fileName().startsWith("AS_",Qt::CaseInsensitive))folders<<d.absoluteFilePath();
    const auto stem=source.completeBaseName();
    for(const auto& folder:folders) {
        QDirIterator it(folder,QDir::Files,folder==source.absolutePath()?QDirIterator::NoIteratorFlags:QDirIterator::Subdirectories);
        while(it.hasNext()) {it.next();const auto f=it.fileInfo();const auto name=f.completeBaseName();
            if(image(f)&&f.lastModified()>=source.lastModified()&&
                (name.compare(stem,Qt::CaseInsensitive)==0||name.startsWith(stem+"_",Qt::CaseInsensitive)||name.startsWith(stem+".",Qt::CaseInsensitive)))return true;
        }
    }return false;
}
bool registryDone(const QJsonObject& entry,const QFileInfo& source) {
    if(entry.value("size").toInteger()!=source.size()||entry.value("modified").toInteger()!=source.lastModified().toMSecsSinceEpoch())return false;
    const auto outputs=entry.value("outputs").toArray(); if(outputs.isEmpty())return false;
    for(const auto& f:outputs) { const QFileInfo out(f.toString());if(!out.isFile()||out.size()==0)return false; }return true;
}
bool successfulTransitRow(const QStringList& fields,const QStringList& headers) {
    // The installed detector writes English status keys (ok/skipped/error).
    for(int i=0;i<headers.size()&&i<fields.size();++i) if(headers[i].trimmed().compare("status",Qt::CaseInsensitive)==0) {
        const auto s=fields[i].trimmed().toLower();return s=="ok"||s=="success"||s=="completed"||s=="skipped"||s=="skip"||s==QStringLiteral("跳过")||s==QStringLiteral("完成");
    }return false;
}
bool transitSummarySuccess(const QString& path,const QString& sourceName) {
    QFile f(path);if(!f.open(QIODevice::ReadOnly))return false;
    QTextStream text(&f);QString header=text.readLine();header.remove(QChar(0xfeff)); const auto headers=parseCsvRow(header);
    while(!text.atEnd()){const auto fields=parseCsvRow(text.readLine());bool matches=false;
        for(const auto& field:fields) if(QFileInfo(QDir::fromNativeSeparators(field)).fileName().compare(sourceName,Qt::CaseInsensitive)==0)matches=true;
        if(matches&&successfulTransitRow(fields,headers))return true;
    }return false;
}
QStringList legacyTransitSummaries(const QString& folder) {
    QStringList result;QDirIterator it(folder,{"batch_summary.csv"},QDir::Files,QDirIterator::Subdirectories);
    while(it.hasNext())result<<it.next();return result;
}
bool hardlink(const QString& source,const QString& target) {
#ifdef Q_OS_WIN
    return CreateHardLinkW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(target).utf16()),
        reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(source).utf16()),nullptr)!=0;
#else
    return QFile::link(source,target);
#endif
}
}
ScanResult scanCaptureRoot(const QString& root,const QString& subfolder,const QStringList& solarNames) {
    ScanResult result;const QDir rootDir(root);if(!rootDir.exists()){result.error=QStringLiteral("拍摄主文件夹不存在");return result;}
    const auto records=readJson(rootDir.filePath(".quickstart/state.json"));
    QHash<QString,QStringList> summaries;
    std::function<void(const QString&)> visit=[&](const QString& path) {
        const QDir dir(path);
        if(!QFileInfo(path).isReadable()){result.error=QStringLiteral("目录不可读：")+path;return;}
        for(const auto& f:dir.entryInfoList(QDir::Files|QDir::Readable,QDir::Name)) {
            if(!raw(f))continue;++result.sources;
            const auto rel=rootDir.relativeFilePath(f.absoluteFilePath());
            const auto metadata=readJson(f.absoluteFilePath()+".json");
            const auto classification=f.absoluteFilePath()+" "+metadata.value("target").toString();
            bool solar=false;
            for(const auto& s:solarNames) if(!s.trimmed().isEmpty()&&classification.contains(s.trimmed(),Qt::CaseInsensitive))solar=true;
            const bool lunar=lunarName(classification);
            QString target=rel.contains('/')?rel.section('/',0,0):rootDir.dirName();
            auto bodyNames=solarNames;bodyNames<<QStringLiteral("月球")<<QStringLiteral("月面")<<QStringLiteral("月亮")<<"Moon"<<"Lunar"<<QStringLiteral("木星")<<"Jupiter"<<QStringLiteral("土星")<<"Saturn"<<QStringLiteral("火星")<<"Mars"<<QStringLiteral("金星")<<"Venus"<<QStringLiteral("水星")<<"Mercury"<<QStringLiteral("天王星")<<"Uranus"<<QStringLiteral("海王星")<<"Neptune";
            for(const auto& part:QDir::fromNativeSeparators(f.absolutePath()).split('/'))for(const auto& name:bodyNames)
                if(!name.trimmed().isEmpty()&&part.contains(name.trimmed(),Qt::CaseInsensitive))target=part;
            for(const auto& stage:QStringList{"stack","transit"}) {
                if(stage=="transit"&&(!solar||f.suffix().compare("ser",Qt::CaseInsensitive)!=0))continue;
                const auto id=key(root,f.absoluteFilePath(),stage);
                bool done=registryDone(records.value(id).toObject(),f);
                if(!done&&stage=="stack")done=legacyStack(f);
                if(!done&&stage=="transit"){
                    const auto legacy=dir.filePath(subfolder);
                    if(!summaries.contains(legacy))summaries.insert(legacy,legacyTransitSummaries(legacy));
                    for(const auto& s:summaries.value(legacy))
                        if(QFileInfo(s).lastModified()>=f.lastModified()&&transitSummarySuccess(s,f.fileName())){done=true;break;}
                }
                if(done){if(stage=="stack")++result.stacked;else ++result.transitDone;continue;}
                const auto folder=dateFolder(root,f);
                const auto batchId=key(root,folder,"date|"+target+"|"+stage);
                auto batch=std::find_if(result.jobs.begin(),result.jobs.end(),[&](const auto& j){return j.id==batchId;});
                if(batch==result.jobs.end()){
                    ProcessingJob job;job.id=batchId;job.source=folder;job.stage=stage;job.target=target;
                    job.objectKind=solar?"solar":lunar?"lunar":"planet";result.jobs<<job;batch=result.jobs.end()-1;
                }
                batch->inputs.append(QJsonObject{{"id",id},{"source",f.absoluteFilePath()},{"size",f.size()},{"modified",f.lastModified().toMSecsSinceEpoch()}});
            }
        }
        for(const auto& d:dir.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name)) {
            const auto n=d.fileName();
            if(d.isSymLink()||n.startsWith('.')||n.startsWith("AS_",Qt::CaseInsensitive)||
                n.compare(subfolder,Qt::CaseInsensitive)==0||n.compare("QuickStart_Results",Qt::CaseInsensitive)==0)continue;
            visit(d.absoluteFilePath());
        }
    };visit(rootDir.absolutePath());return result;
}
bool isProcessingJobComplete(const QString& root,const ProcessingJob& job) {
    const auto registry=readJson(root+"/.quickstart/state.json");
    for(const auto& v:inputsOf(job)) {const auto input=v.toObject();if(!sameInput(input)||!registryDone(registry.value(input.value("id").toString()).toObject(),QFileInfo(input.value("source").toString())))return false;}
    return true;
}
bool processingInputsValid(const QString& root,const ProcessingJob& job) {
    const QDir base(QFileInfo(root).canonicalFilePath());if(!base.exists())return false;
    for(const auto& v:inputsOf(job)) {const auto input=v.toObject();const QFileInfo f(input.value("source").toString());
        const auto relative=base.relativeFilePath(f.canonicalFilePath());
        if(!sameInput(input)||relative==".."||relative.startsWith("../")||QDir::isAbsolutePath(relative))return false;
    }return true;
}
bool recordProcessingProfile(const QString& stage,const QString& name,const QString& source,const QString& library,QJsonObject* profile,QString* error) {
    auto fail=[&](const QString& text){if(error)*error=text;return false;};
    if(name.trimmed().isEmpty())return fail(QStringLiteral("请填写参数名称"));
    if(stage!="stack"&&stage!="transit")return fail(QStringLiteral("未知处理软件"));
    QFile file(source);if(!file.open(QIODevice::ReadOnly))return fail(QStringLiteral("无法读取软件保存的参数文件：")+file.errorString());
    const auto bytes=file.readAll();
    if(stage=="stack") {
        const auto text=QString::fromLocal8Bit(bytes);
        if(!text.contains("<AutoStakkert>")||!text.contains("_as_version")||!text.contains("_working_directory")||!text.contains("Footer")||!QRegularExpression("(?s)\\r?\\nFiles\\r?\\n.*?\\r?\\nSettings\\r?\\n").match(text).hasMatch())return fail(QStringLiteral("请选择 AS4 通过 Save Session 保存的完整会话文件"));
    } else {QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes,&parse);if(parse.error!=QJsonParseError::NoError||!doc.isObject())return fail(QStringLiteral("请选择凌日软件保存的有效 JSON 参数文件"));}
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);const auto path=QDir(library).absoluteFilePath(id+(stage=="stack"?".as3":".json"));
    if(!QDir().mkpath(library))return fail(QStringLiteral("无法创建参数库目录"));
    QSaveFile out(path);if(!out.open(QIODevice::WriteOnly)||out.write(bytes)!=bytes.size()||!out.commit())return fail(QStringLiteral("参数快照保存失败：")+out.errorString());
    *profile={{"id",id},{"stage",stage},{"name",name.trimmed()},{"path",path},{"source",QFileInfo(source).absoluteFilePath()},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},{"savedUtc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
    return true;
}
ProcessingRunner::ProcessingRunner(QObject* parent):QObject(parent),process_(new QProcess(this)) {
    timer_.setSingleShot(true);
    connect(&timer_,&QTimer::timeout,this,[this]{cancelled_=true;failureReason_=QStringLiteral("处理超时，队列已暂停");process_->kill();if(process_->state()==QProcess::NotRunning)complete(false,failureReason_);});
    connect(process_,&QProcess::readyReadStandardOutput,this,[this]{if(log)log(QString::fromLocal8Bit(process_->readAllStandardOutput()).trimmed());});
    connect(process_,&QProcess::readyReadStandardError,this,[this]{if(log)log(QString::fromLocal8Bit(process_->readAllStandardError()).trimmed());});
    connect(process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){if(e==QProcess::FailedToStart)complete(false,process_->errorString());});
    connect(process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus exit){
        if(completed_)return;
        if(cancelled_||exit!=QProcess::NormalExit||code!=0){complete(false,failureReason_.isEmpty()?QStringLiteral("处理未完成（退出码 %1）").arg(code):failureReason_);return;}
        if(!processingInputsValid(root_,job_)){complete(false,QStringLiteral("处理期间源文件发生变化，未记为完成"));return;}
        QStringList summaries;
        if(job_.stage=="transit") {
            const auto files=legacyTransitSummaries(work_+"/input/result");
            if(files.isEmpty()){complete(false,QStringLiteral("凌日批处理汇总表缺失"));return;}
            QDir().mkpath(QFileInfo(output_).absolutePath());
            if(!QDir().rename(work_+"/input/result",output_)){complete(false,QStringLiteral("无法保存凌日结果，暂存结果保留在 ")+work_);return;}
            for(const auto& f:files)summaries<<output_+f.mid((work_+"/input/result").size());
        }
        auto registry=readJson(root_+"/.quickstart/state.json");
        const auto images=job_.stage=="stack"?outputImages(output_):QStringList{};int verified=0;
        for(const auto& v:activeInputs_) {
            const auto input=v.toObject();const auto alias=input.value("alias").toString();QJsonArray out;
            if(job_.stage=="stack") {
                const auto stem=QFileInfo(alias).completeBaseName();
                for(const auto& file:images){const auto name=QFileInfo(file).completeBaseName();if(name.compare(stem,Qt::CaseInsensitive)==0||name.startsWith(stem+"_",Qt::CaseInsensitive)||name.startsWith(stem+".",Qt::CaseInsensitive))out.append(file);}
            } else for(const auto& s:summaries)if(transitSummarySuccess(s,alias))out.append(s);
            if(out.isEmpty())continue;++verified;
            registry.insert(input.value("id").toString(),QJsonObject{{"size",input.value("size")},{"modified",input.value("modified")},{"stage",job_.stage},
                {"source",input.value("source")},{"outputs",out},{"batchId",job_.id},{"profileId",job_.profileId},{"parameterSha256",parameterHash_},
                {"alias",alias},{"completedUtc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}});
        }
        QString error;if(!saveJson(root_+"/.quickstart/state.json",registry,&error)){complete(false,QStringLiteral("结果已产生，但完成记录保存失败：")+error);return;}
        if(verified!=activeInputs_.size()){complete(false,QStringLiteral("本日期批处理仅完成 %1 / %2 份，队列已暂停；继续时仅提交缺失部分").arg(verified).arg(activeInputs_.size()));return;}
        complete(true,QStringLiteral("本日期批处理完成（%1 份）").arg(verified));
    });
}
bool ProcessingRunner::running()const{return !completed_;}
void ProcessingRunner::cancel(){if(!completed_){cancelled_=true;failureReason_=QStringLiteral("已取消，未记录完成");process_->kill();if(process_->state()==QProcess::NotRunning)complete(false,failureReason_);}}
void ProcessingRunner::complete(bool ok,const QString& message){
    if(completed_)return;completed_=true;timer_.stop();
    // Delete only the hardlink created for this job, never the source path.
    for(const auto& link:stagedLinks_)QFile::remove(link);stagedLinks_.clear();
    if(!work_.isEmpty())saveJson(work_+"/job-result.json",{{"ok",ok},{"message",message},{"result",output_},{"job",job_.json()},{"inputs",activeInputs_},{"parameterSha256",parameterHash_}});
    if(finished)finished(ok,message,output_);
}
void ProcessingRunner::run(const QString& root,const ProcessingJob& job,const QJsonObject& settings) {
    if(running())return;completed_=false;cancelled_=false;job_=job;root_=root;summary_.clear();failureReason_.clear();work_.clear();output_.clear();activeInputs_={};stagedLinks_.clear();parameterHash_.clear();
    if(!processingInputsValid(root,job)){complete(false,QStringLiteral("日期内源文件已改变、丢失或超出主文件夹，请重新扫描"));return;}
    if(isProcessingJobComplete(root,job)){
        const auto outputs=readJson(root+"/.quickstart/state.json").value(inputsOf(job).first().toObject().value("id").toString()).toObject().value("outputs").toArray();
        output_=QFileInfo(outputs.first().toString()).absolutePath();complete(true,QStringLiteral("已有完整结果，已跳过"));return;
    }
    const auto executable=settings.value(job.stage=="stack"?"as4":"transit").toString();
    if(!QFileInfo(executable).isFile()){complete(false,QStringLiteral("请先填写处理软件 exe 路径"));return;}
    work_=root+"/.quickstart/work/"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    if(!QDir().mkpath(work_+"/input")){complete(false,QStringLiteral("无法创建任务目录"));return;}
    output_=root+"/QuickStart_Results/"+job.id.left(12)+"/"+job.stage+"_"+QDateTime::currentDateTimeUtc().toString("yyyyMMdd_HHmmss_zzz");
    const auto registry=readJson(root+"/.quickstart/state.json");
    for(const auto& v:inputsOf(job)) {
        auto input=v.toObject();const auto path=input.value("source").toString();const QFileInfo f(path);
        if(registryDone(registry.value(input.value("id").toString()).toObject(),f))continue;
        // Prefix every input: a.ser / a.avi and a.ser / a_extra.ser must never
        // share or falsely match a stack result, even across filter subfolders.
        const auto alias=input.value("id").toString().left(16)+"_"+f.fileName();
        const auto staged=work_+"/input/"+alias;
        if(!hardlink(path,staged)){complete(false,QStringLiteral("无法建立批处理同盘硬链接（需 NTFS）；请检查磁盘格式和权限"));return;}
        stagedLinks_<<staged;input.insert("alias",alias);input.insert("staged",staged);activeInputs_.append(input);
    }
    QString program=executable;QStringList arguments;
    if(job.stage=="transit") {
        arguments={"--batch",work_+"/input","--output-subfolder","result"};
        const auto config=settings.value("transitConfig").toString();
        if(!config.isEmpty()){
            QFile f(config);QJsonParseError parse;
            if(!f.open(QIODevice::ReadOnly)){complete(false,QStringLiteral("凌日参数文件不存在或无法读取"));return;}
            const auto data=f.readAll();const auto doc=QJsonDocument::fromJson(data,&parse);
            if(parse.error!=QJsonParseError::NoError||!doc.isObject()){complete(false,QStringLiteral("凌日参数文件不是有效 JSON 对象"));return;}
            QFile snapshot(work_+"/parameters.json");if(!snapshot.open(QIODevice::WriteOnly)||snapshot.write(data)!=data.size()){complete(false,QStringLiteral("无法冻结凌日参数"));return;}snapshot.close();
            parameterHash_=QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());arguments<<"--config"<<snapshot.fileName();
        }
    }else {
        // Isolate AS4's ini/LastSession/log writes from the user's installation.
        const QFileInfo tool(executable);
        const auto identity=executable+QString::number(tool.size())+QString::number(tool.lastModified().toMSecsSinceEpoch());
        const auto toolDir=root+"/.quickstart/tools/as4-"+QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256).toHex().left(12));
        QDir().mkpath(toolDir);const QDir installed(tool.absolutePath());
        for(const auto& name:QStringList{QFileInfo(executable).fileName(),"FreeImage.dll","sharpened_filter.acf","AutoStakkert.ini"}) {
            if(installed.exists(name)&&!QFileInfo::exists(toolDir+"/"+name)&&!QFile::copy(installed.filePath(name),toolDir+"/"+name)){complete(false,QStringLiteral("无法准备 AS4 独立运行目录"));return;}
        }
        program=toolDir+"/"+QFileInfo(executable).fileName();
        const auto classification=job.target+" "+job.source;
        const bool solar=job.objectKind=="solar"||(job.objectKind.isEmpty()&&(classification.contains(QStringLiteral("太阳"))||classification.contains("sun",Qt::CaseInsensitive)||classification.contains("solar",Qt::CaseInsensitive)));
        const bool lunar=job.objectKind=="lunar"||(job.objectKind.isEmpty()&&lunarName(classification));
        const auto preset=settings.value(solar?"solarPreset":lunar?"moonPreset":"planetPreset").toString();
        const bool explicitPreset=settings.value("as4ExplicitPreset").toBool(!preset.isEmpty());
        QFile session(preset.isEmpty()?installed.filePath("LastSession.as3"):preset);
        QString sessionText;
        if(session.open(QIODevice::ReadOnly))sessionText=QString::fromLocal8Bit(session.readAll());
        if(!preset.isEmpty()&&(!sessionText.contains("<AutoStakkert>")||!sessionText.contains("Settings"))){complete(false,QStringLiteral("AS4 预设无法读取或不是有效会话文件"));return;}
        const bool surface=solar||lunar;
        if(sessionText.isEmpty()) {
            QFile defaults(":/quickstart/as4_defaults.as3");
            if(defaults.open(QIODevice::ReadOnly))sessionText=QString::fromUtf8(defaults.readAll());
        }
        if(!sessionText.contains("_as_version")||!sessionText.contains("_working_directory")||!sessionText.contains("Footer")) {
            complete(false,QStringLiteral("AS4 会话预设不完整，请从 AS4 重新保存会话"));return;
        }
        QString text=sessionText;
        const auto files=QRegularExpression("(?s)\\r?\\nFiles\\r?\\n.*?\\r?\\nSettings\\r?\\n").match(text);
        if(!files.hasMatch()){complete(false,QStringLiteral("AS4 会话输入区格式无效"));return;}
        QString inputLines;for(const auto& v:activeInputs_)inputLines+="  file         "+QDir::toNativeSeparators(v.toObject().value("staged").toString())+"\r\n";
        parameterHash_=QString::fromLatin1(QCryptographicHash::hash(sessionText.toLocal8Bit(),QCryptographicHash::Sha256).toHex());
        QFile original(work_+"/parameters.as3");if(!original.open(QIODevice::WriteOnly)||original.write(sessionText.toLocal8Bit())<0){complete(false,QStringLiteral("无法冻结 AS4 参数"));return;}original.close();
        text=text.left(files.capturedStart())+"\r\nFiles\r\n"+inputLines+"\r\nSettings\r\n"+text.mid(files.capturedEnd());
        auto overrideSetting=[&](const QString& name,const QString& value){
            const auto expression=QRegularExpression("(?m)^[ \\t]*"+QRegularExpression::escape(name)+"[ \\t]+[^\\r\\n]*");
            const auto match=expression.match(text);const auto line="  "+name.leftJustified(65,' ')+value;
            if(match.hasMatch())text=text.left(match.capturedStart())+line+text.mid(match.capturedEnd());
            else text.insert(text.indexOf("Footer"),line+"\r\n");
        };
        overrideSetting("_working_directory",QDir::toNativeSeparators(work_+"/input")+"\\");
        if(!explicitPreset) {overrideSetting("_stabilization_type",surface?"Surface":"Planet");overrideSetting("_stabilization_surface_find_anchor","True");overrideSetting("_limit_active","False");overrideSetting("_expand_active","0");}
        overrideSetting("_menu_advanced_store_settings","True");
        for(const auto& name:QStringList{"photoviewer","photoshop","registax","detect"})overrideSetting("_stack_send_to_"+name,"False");
        if(!explicitPreset)for(const auto& name:QStringList{"master_dark","master_flat","dead_pixel_map"})overrideSetting("_menu_image_calibration_"+name,"");
        QDir().mkpath(output_);
        const auto sessionPath=work_+"/session.as3";QFile file(sessionPath);
        if(!file.open(QIODevice::WriteOnly)){complete(false,file.errorString());return;}
        // AS4 uses Windows ANSI for session files. Refuse lossy paths.
        if(QString::fromLocal8Bit(text.toLocal8Bit())!=text){complete(false,QStringLiteral("AS4 会话文件无法表示当前路径字符，请使用系统代码页可表示的路径"));return;}
        file.write(text.toLocal8Bit());file.close();
        // AS4 loads both the file list and imaging parameters only when the
        // .as3 session is the positional input. /settingsfile alone leaves
        // stack percentages at the application's defaults in version 4.0.13.
        arguments={QDir::toNativeSeparators(sessionPath),"/outputdirectory",QDir::toNativeSeparators(output_),"/apgrid","/process","/exit"};
        if(surface&&!explicitPreset)arguments<<"/surfaceanchor";
    }
    saveJson(work_+"/batch.json",{{"job",job.json()},{"inputs",activeInputs_},{"program",program},{"arguments",QJsonArray::fromStringList(arguments)},{"parameterSha256",parameterHash_}});
    if(log)log(QStringLiteral("运行 %1 日期批处理：%2（%3 份）").arg(job.stage,job.source).arg(activeInputs_.size()));
    process_->setWorkingDirectory(job.stage=="stack"?QFileInfo(program).absolutePath():work_);
    process_->setProgram(program);process_->setArguments(arguments);
    auto environment=QProcessEnvironment::systemEnvironment();environment.insert("PYTHONUTF8","1");process_->setProcessEnvironment(environment);
    timer_.start(std::clamp(settings.value("timeoutMinutes").toInt(360),1,10080)*60*1000);process_->start();
}
}
