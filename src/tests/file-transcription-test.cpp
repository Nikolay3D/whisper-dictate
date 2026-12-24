#include "../file-transcription.h"
#include "../recognizer-service.h"
#include "../transcription-paths.h"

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

static void put16(QFile &f,quint16 n){char b[2]={char(n&255),char(n>>8)};f.write(b,2);}
static void put32(QFile &f,quint32 n){char b[4]={char(n&255),char((n>>8)&255),char((n>>16)&255),char(n>>24)};f.write(b,4);}
static bool makeWav(const QString &path)
{
    QFile f(path);if(!f.open(QIODevice::WriteOnly))return false;const quint32 size=32000;
    f.write("RIFF",4);put32(f,36+size);f.write("WAVEfmt ",8);put32(f,16);put16(f,1);put16(f,1);put32(f,16000);put32(f,32000);put16(f,2);put16(f,16);f.write("data",4);put32(f,size);return f.write(QByteArray(int(size),0))==size;
}
int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    if(argc>1&&QByteArray(argv[1])=="--recognizer-worker"){
        QByteArray buffer;auto *notifier=new QSocketNotifier(STDIN_FILENO,QSocketNotifier::Read,&app);
        QObject::connect(notifier,&QSocketNotifier::activated,&app,[&](){char data[4096];const ssize_t n=::read(STDIN_FILENO,data,sizeof(data));if(n<=0){app.quit();return;}buffer.append(data,int(n));while(true){const int at=buffer.indexOf('\n');if(at<0)break;const auto o=QJsonDocument::fromJson(buffer.left(at)).object();buffer.remove(0,at+1);const int gen=o.value("generation").toInt();const QString type=o.value("type").toString();
            if(type=="load")printf("{\"protocol\":1,\"type\":\"ready\",\"generation\":%d,\"modelPath\":\"%s\",\"vadEnabled\":false,\"vadModelPath\":\"\",\"backend\":\"cpu\",\"loadMs\":0}\n",gen,o.value("modelPath").toString().toUtf8().constData());
            else if(type=="transcribe"){if(o.value("prompt").toString()=="hold")continue;QFile out(o.value("outputBase").toString()+".txt");if(!out.open(QIODevice::WriteOnly)){app.exit(8);return;}out.write("Тестовый текст");out.close();QFile timed(timedTextPath(out.fileName()));
                if(!timed.open(QIODevice::WriteOnly)||timed.write("[00:00:00.000–00:00:01.000] Тестовый текст\n")<0){app.exit(8);return;}
                timed.close();printf("{\"protocol\":1,\"type\":\"result\",\"generation\":%d,\"requestId\":\"%s\",\"status\":\"ok\",\"reason\":\"\",\"textPath\":\"%s\"}\n",gen,o.value("requestId").toString().toUtf8().constData(),out.fileName().toUtf8().constData());}
            else if(type=="shutdown"){fflush(stdout);app.quit();return;}fflush(stdout);}});
        return app.exec();
    }
    QTemporaryDir temp;if(!temp.isValid())return 1;
    const QString source=temp.filePath(QStringLiteral("лекция.part1.wav"));if(!makeWav(source))return 2;
    QFile model(temp.filePath("model.bin"));if(!model.open(QIODevice::WriteOnly))return 3;model.write("fake");model.close();
    RecognizerService recognizer;recognizer.applySettings(model.fileName(),false,false,QString());
    FileTranscription job(&recognizer);QEventLoop loop;bool ok=false;QString destination=temp.filePath(QStringLiteral("лекция.part1.txt"));
    QObject::connect(&job,&FileTranscription::finished,&loop,[&](bool success,bool empty,bool cancelled,const QString &,const QString &path,int){QFile result(path);ok=success&&!empty&&!cancelled&&path==destination&&result.open(QIODevice::ReadOnly)&&QString::fromUtf8(result.readAll())==QStringLiteral("Тестовый текст");loop.quit();});
    if(!job.start(source,destination,false,QString()))return 4;
    QTimer::singleShot(20000,&loop,&QEventLoop::quit);loop.exec();if(!ok)return 5;
    QFile timed(timedTextPath(destination));
    if(!timed.open(QIODevice::ReadOnly)||timed.readAll()!="[00:00:00.000–00:00:01.000] Тестовый текст\n")return 11;
    const QString sentinel=temp.filePath(QStringLiteral("cancel.txt"));QFile previous(sentinel);if(!previous.open(QIODevice::WriteOnly))return 6;previous.write("previous");previous.close();
    bool cancelled=false;QEventLoop cancelLoop;
    QObject::connect(&job,&FileTranscription::stageChanged,&job,[&](const QString &stage){if(stage==QStringLiteral("WaitingModel"))QTimer::singleShot(100,&job,&FileTranscription::cancel);});
    QObject::connect(&job,&FileTranscription::finished,&cancelLoop,[&](bool success,bool,bool wasCancelled,const QString &,const QString &,int){cancelled=!success&&wasCancelled;cancelLoop.quit();});
    if(!job.start(source,sentinel,false,QStringLiteral("hold"),true))return 7;
    QTimer::singleShot(10000,&cancelLoop,&QEventLoop::quit);cancelLoop.exec();QFile preserved(sentinel);if(!cancelled||!preserved.open(QIODevice::ReadOnly)||preserved.readAll()!="previous")return 8;
    bool rejected=false;QObject::connect(&job,&FileTranscription::finished,&job,[&](bool success,bool,bool,const QString &,const QString &,int){rejected=!success;});
    if(job.start(source,source,false,QString()))return 9;
    return rejected?0:10;
}
