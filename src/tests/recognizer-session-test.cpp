#include "../recognizer-service.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>
#include <QEventLoop>
#include <QSocketNotifier>
#include <cstdio>
#include <unistd.h>

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    if(argc>1&&QByteArray(argv[1])=="--recognizer-worker"){
        QByteArray buffer;
        auto *notifier=new QSocketNotifier(STDIN_FILENO,QSocketNotifier::Read,&app);
        QObject::connect(notifier,&QSocketNotifier::activated,&app,[&](){
            char chunk[4096];const ssize_t n=::read(STDIN_FILENO,chunk,sizeof(chunk));if(n<=0){app.quit();return;}buffer.append(chunk,int(n));
            while(true){const int at=buffer.indexOf('\n');if(at<0)break;const auto line=buffer.left(at);buffer.remove(0,at+1);const auto o=QJsonDocument::fromJson(line).object();
                const int gen=o.value("generation").toInt();const QString type=o.value("type").toString();
                if(type=="load")printf("{\"protocol\":1,\"type\":\"ready\",\"generation\":%d,\"modelPath\":\"%s\",\"vadEnabled\":false,\"vadModelPath\":\"\",\"backend\":\"cpu\",\"loadMs\":0}\n",gen,o.value("modelPath").toString().toUtf8().constData());
                else if(type=="transcribe"){
                    QFile f(o.value("outputBase").toString()+".txt");if(!f.open(QIODevice::WriteOnly)){app.exit(9);return;}f.write("fixture transcript");f.close();
                    printf("{\"protocol\":1,\"type\":\"result\",\"generation\":%d,\"requestId\":\"%s\",\"status\":\"ok\",\"reason\":\"\",\"textPath\":\"%s\"}\n",gen,o.value("requestId").toString().toUtf8().constData(),f.fileName().toUtf8().constData());
                }else if(type=="shutdown"){printf("{\"protocol\":1,\"type\":\"shutdown\",\"generation\":%d}\n",gen);fflush(stdout);app.quit();return;}
                fflush(stdout);
            }
        });
        return app.exec();
    }

    QTemporaryDir temp;
    if(!temp.isValid())return 1;
    QFile model(temp.filePath("model.bin"));if(!model.open(QIODevice::WriteOnly))return 4;model.write("fixture");model.close();
    QFile wav(temp.filePath("chunk.wav"));if(!wav.open(QIODevice::WriteOnly))return 5;wav.write("fixture");wav.close();
    const QString exe=QCoreApplication::applicationFilePath();
    Q_UNUSED(exe);
    for(bool keep:{false,true}){
        RecognizerService service;
        service.applySettings(model.fileName(),keep,false,QString());
        if(!service.beginSession(keep))return 2;
        QEventLoop loop;int requests=0;qint64 pid=0;bool failed=false;
        QObject::connect(&service,&RecognizerService::completed,&loop,[&](bool ok,bool,const QString &,const QString &){
            if(!ok){failed=true;loop.quit();return;}++requests;
            if(requests==1){pid=service.workerPid();service.transcribe(wav.fileName(),temp.filePath("out2"),QString());}
            else if(requests==2){if(service.workerPid()!=pid)failed=true;service.endSession();}
        });
        QObject::connect(&service,&RecognizerService::sessionStopped,&loop,&QEventLoop::quit);
        service.transcribe(wav.fileName(),temp.filePath("out1"),QString());
        QTimer::singleShot(15000,&loop,&QEventLoop::quit);loop.exec();
        if(failed||requests!=2||service.sessionActive())return 3;
    }
    return 0;
}
