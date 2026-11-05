#include "../audio-file-preparation.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>
#include <QProcess>
#include <cmath>

static void put16(QFile &f,quint16 n){char b[2]={char(n&255),char(n>>8)};f.write(b,2);}
static void put32(QFile &f,quint32 n){char b[4]={char(n&255),char((n>>8)&255),char((n>>16)&255),char((n>>24)&255)};f.write(b,4);}
static bool makeWav(const QString &path,int seconds)
{
    QFile f(path);if(!f.open(QIODevice::WriteOnly))return false;const quint32 bytes=quint32(seconds*16000*2);
    f.write("RIFF",4);put32(f,36+bytes);f.write("WAVEfmt ",8);put32(f,16);put16(f,1);put16(f,1);put32(f,16000);put32(f,32000);put16(f,2);put16(f,16);f.write("data",4);put32(f,bytes);
    QByteArray silence(int(bytes),0);return f.write(silence)==bytes;
}
int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);QTemporaryDir temp;if(!temp.isValid())return 1;
    const QString source=temp.filePath(QStringLiteral("лекция sample.wav"));if(!makeWav(source,2))return 2;
    const auto fixed=AudioFilePreparation::planChunks(1800,{});
    if(fixed.size()!=3||fixed[0]!=qMakePair(0.0,600.0)||fixed[1]!=qMakePair(600.0,1200.0)||fixed[2]!=qMakePair(1200.0,1800.0))return 3;
    const auto edge=AudioFilePreparation::planChunks(901,{});if(edge.size()!=2||edge[1].second!=901.0)return 4;
    const auto silence=AudioFilePreparation::planChunks(1800,{{640,660}});if(silence.isEmpty()||silence[0].second!=650.0)return 5;
    AudioFilePreparation preparation;QEventLoop loop;bool ok=false;
    QObject::connect(&preparation,&AudioFilePreparation::prepared,&preparation,[&](double d,int count){if(d<1.9||d>2.1||count!=1){qWarning("unexpected probe values: %f %d",d,count);loop.quit();return;}preparation.convertChunk(0);});
    QObject::connect(&preparation,&AudioFilePreparation::chunkReady,&preparation,[&](int,const QString &wav,double){QFile f(wav);if(f.open(QIODevice::ReadOnly)){const QByteArray h=f.read(44);ok=h.size()==44&&h.mid(0,4)=="RIFF"&&h.mid(8,4)=="WAVE"&&quint8(h[22])==1&&quint8(h[24])==0x80&&quint8(h[25])==0x3e&&quint8(h[34])==16;if(!ok)qWarning()<<h.toHex();}else qWarning()<<"cannot open chunk"<<wav<<f.errorString();loop.quit();});
    QObject::connect(&preparation,&AudioFilePreparation::failed,&loop,[&](const QString &e){qWarning()<<e;loop.quit();});
    preparation.start(source,temp.path());QTimer::singleShot(15000,&loop,&QEventLoop::quit);loop.exec();
    return ok?0:6;
}
