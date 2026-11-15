#include "../recognizer-service.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSocketNotifier>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <unistd.h>

static void reply(const QJsonObject &o)
{
    const auto bytes=QJsonDocument(o).toJson(QJsonDocument::Compact)+'\n';
    std::fwrite(bytes.constData(),1,size_t(bytes.size()),stdout);std::fflush(stdout);
}

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    const QByteArray mode=qgetenv("WHISPER_TEST_BACKEND_MODE");
    if(argc>1&&QByteArray(argv[1])=="--recognizer-worker") {
        QByteArray buffer;int generation=0;bool gpu=false;
        auto *notifier=new QSocketNotifier(STDIN_FILENO,QSocketNotifier::Read,&app);
        QObject::connect(notifier,&QSocketNotifier::activated,&app,[&](){
            char bytes[4096];const ssize_t n=::read(STDIN_FILENO,bytes,sizeof(bytes));
            if(n<=0){app.quit();return;}buffer.append(bytes,int(n));
            while(true) {
                const int at=buffer.indexOf('\n');if(at<0)break;
                const auto o=QJsonDocument::fromJson(buffer.left(at)).object();buffer.remove(0,at+1);
                const QString type=o.value("type").toString();
                QFile trace(QString::fromLocal8Bit(qgetenv("WHISPER_TEST_BACKEND_TRACE")));
                if(!trace.open(QIODevice::Append)){app.exit(10);return;}
                trace.write(QJsonDocument(o).toJson(QJsonDocument::Compact)+'\n');trace.close();
                if(type=="shutdown"){app.quit();return;}
                if(type=="load") {generation=o.value("generation").toInt();gpu=o.value("useGpu").toBool();}
                QJsonObject response{{"protocol",1},{"generation",generation}};
                const bool load=type=="load";
                const bool crash=(gpu&&mode==(load?"load-crash":"decode-crash"))||mode=="both-crash"||mode=="npu-crash";
                if(crash){::_exit(9);}
                const bool error=(load&&mode=="npu-load-error")||(gpu&&((load&&(mode=="load-error"||mode=="warmup-error"))||(!load&&mode=="decode-error")))||
                    (!load&&(mode=="audio-error"||mode=="write-error"));
                if(error) {
                    response.insert("type","error");
                    response.insert("stage",load?(mode=="warmup-error"?"warmup":"load"):
                        (mode=="audio-error"?"audio":mode=="write-error"?"write":"decode"));
                    response.insert("message","тестовый отказ");response.insert("contextUsable",false);
                    if(!load)response.insert("requestId",o.value("requestId"));
                } else if(load) {
                    response.insert("type","ready");response.insert("modelPath",o.value("modelPath"));
                    response.insert("vadEnabled",false);response.insert("vadModelPath",QString());
                    response.insert("backend",o.value("backend")=="npu"?"npu":gpu&&mode!="no-gpu"?"gpu":"cpu");response.insert("loadMs",0);
                } else {
                    QFile output(o.value("outputBase").toString()+".txt");
                    if(!output.open(QIODevice::WriteOnly)){app.exit(11);return;}
                    output.write("результат");output.close();
                    response.insert("type","result");response.insert("requestId",o.value("requestId"));
                    response.insert("status","ok");response.insert("reason",QString());response.insert("textPath",output.fileName());
                }
                reply(response);
            }
        });
        return app.exec();
    }

    QTemporaryDir dir;if(!dir.isValid())return 1;
    for(const QByteArray &scenario:{QByteArray("gpu"),QByteArray("no-gpu"),QByteArray("load-error"),QByteArray("warmup-error"),
            QByteArray("load-crash"),QByteArray("decode-error"),QByteArray("decode-crash"),QByteArray("both-crash"),
            QByteArray("audio-error"),QByteArray("write-error"),QByteArray("npu"),QByteArray("npu-load-error"),QByteArray("npu-crash")}) {
        qputenv("WHISPER_TEST_BACKEND_MODE",scenario);
        const QString tracePath=dir.filePath(QString::fromLatin1(scenario)+".jsonl");
        qputenv("WHISPER_TEST_BACKEND_TRACE",tracePath.toLocal8Bit());
        RecognizerService service;QEventLoop loop;int terminals=0;bool failed=false;
        const bool npu=scenario.startsWith("npu");
        const bool expectedFailure=scenario=="both-crash"||scenario=="audio-error"||scenario=="write-error"||scenario=="npu-load-error"||scenario=="npu-crash";
        service.applySettings(dir.filePath("model.bin"),false,false,QString(),npu?QStringLiteral("npu"):QStringLiteral("auto"),dir.path(),QStringLiteral("/test/env"));
        if(!service.beginSession(false))return 2;
        QObject::connect(&service,&RecognizerService::completed,&loop,[&](bool ok,bool,const QString &path,const QString &){
            ++terminals;
            if(ok==expectedFailure)failed=true;
            if(ok) {QFile result(path);if(!result.open(QIODevice::ReadOnly)||result.readAll()!=QStringLiteral("результат").toUtf8())failed=true;}
            if(!expectedFailure&&terminals==1)service.transcribe(dir.filePath("audio.wav"),dir.filePath("second"),QStringLiteral("слова"));
            else service.endSession();
        });
        QObject::connect(&service,&RecognizerService::sessionStopped,&loop,&QEventLoop::quit);
        service.transcribe(dir.filePath("audio.wav"),dir.filePath("first"),QStringLiteral("слова"));
        QTimer::singleShot(3000,&loop,&QEventLoop::quit);loop.exec();
        QFile trace(tracePath);if(!trace.open(QIODevice::ReadOnly))return 3;
        QList<QJsonObject> loads,jobs;
        for(const auto &line:trace.readAll().split('\n')) {
            const auto o=QJsonDocument::fromJson(line).object();
            if(o.value("type")=="load")loads.append(o);
            if(o.value("type")=="transcribe")jobs.append(o);
        }
        const bool retry=!npu&&scenario!="gpu"&&scenario!="no-gpu"&&scenario!="audio-error"&&scenario!="write-error";
        if(loads.size()!=(retry?2:1)||!loads.first().value("useGpu").toBool())failed=true;
        if(retry&&(loads.last().value("useGpu").toBool(true)||loads.last().value("generation").toInt()!=2))failed=true;
        if(npu&&(loads.first().value("npuModelPath")!=dir.path()||loads.first().value("npuEnv")!="/test/env"))failed=true;
        if(scenario=="decode-error"||scenario=="decode-crash") {
            if(jobs.size()!=3||jobs[0].value("audioPath")!=jobs[1].value("audioPath")||
               jobs[0].value("outputBase")!=jobs[1].value("outputBase")||jobs[0].value("prompt")!=jobs[1].value("prompt")||
               jobs[0].value("requestId")==jobs[1].value("requestId"))failed=true;
        }
        if(terminals!=(expectedFailure?1:2)||service.sessionActive()||failed) {
            std::fprintf(stderr,"Сценарий %s: завершений=%d, загрузок=%lld\n",scenario.constData(),terminals,static_cast<long long>(loads.size()));return 4;
        }
    }
    return 0;
}
