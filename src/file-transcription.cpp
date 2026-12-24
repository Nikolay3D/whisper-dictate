#include "file-transcription.h"
#include "audio-file-preparation.h"
#include "recognizer-service.h"
#include "transcription-paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QDateTime>
#include <QStorageInfo>
#include <QDebug>
#include <sys/stat.h>

FileTranscription::FileTranscription(RecognizerService *recognizer,QObject *parent)
    :QObject(parent),m_recognizer(recognizer)
{
    m_preparation=new AudioFilePreparation(this);
    connect(m_preparation,&AudioFilePreparation::stageChanged,this,&FileTranscription::stageChanged);
    connect(m_preparation,&AudioFilePreparation::validated,this,[this](double,bool){if(m_active)emit processingStarted();});
    connect(m_preparation,&AudioFilePreparation::processesChanged,this,&FileTranscription::processesChanged);
    connect(m_preparation,&AudioFilePreparation::prepared,this,[this](double d,int){m_duration=d;m_chunks=m_preparation->chunks();startChunk(0);});
    connect(m_preparation,&AudioFilePreparation::chunkReady,this,[this](int i,const QString &wav,double seconds){
        if(!m_active||m_cancelled)return;
        m_chunk=i;m_currentSeconds=seconds;
        emit stageChanged(QStringLiteral("WaitingModel"));
        if(!m_recognizer->sessionActive()&&!m_recognizer->beginSession(m_keep)){finish(false,false,false,QStringLiteral("Приложение занято"));return;}
        m_recognizer->transcribe(wav,QDir(m_run->path()).filePath(QStringLiteral("worker-%1").arg(i)),m_prompt,m_chunks.at(i).first);
        if(m_recognizer->ready())emit stageChanged(QStringLiteral("Распознавание речи"));
    });
    connect(m_preparation,&AudioFilePreparation::failed,this,[this](const QString &m){finish(false,false,false,m);});
    connect(m_preparation,&AudioFilePreparation::cancelled,this,[this](){
        if(!m_active)return;
        m_cancelled=true;
        finish(false,false,true,QStringLiteral("Распознавание отменено"));
    });
    connect(m_recognizer,&RecognizerService::completed,this,&FileTranscription::onChunkResult);
    connect(m_recognizer,&RecognizerService::progressReceived,this,[this](int p){
        if(!m_active||m_cancelled||m_chunk>=m_chunks.size())return;
        if(m_recognizer->modelState()==QStringLiteral("Ready"))emit stageChanged(QStringLiteral("Распознавание речи"));
        const double len=m_chunks.at(m_chunk).second-m_chunks.at(m_chunk).first;
        const int percent=qBound(m_lastPercent,int(100.0*(m_doneSeconds+len*p/100.0)/qMax(1.0,m_duration)),99);
        m_lastPercent=percent;if(m_progressClock.elapsed()>=500){m_progressClock.restart();emit progressChanged(percent,QStringLiteral("Чанк %1/%2").arg(m_chunk+1).arg(m_chunks.size()));}
    });
    connect(m_recognizer,&RecognizerService::sessionStopped,this,[this](){
        if(!m_active||!m_ending)return;
        m_ending=false;
        if(m_finishPending){const bool ok=m_finishOk,empty=m_finishEmpty,cancelled=m_finishCancelled;const QString message=m_finishMessage;m_finishPending=false;finish(ok,empty,cancelled,message);}
    });
}

namespace {
bool safeDestination(const QString &source,const QString &destination,bool allowExisting)
{
    const QFileInfo target(destination);
    if(!target.isAbsolute()||target.isSymLink()||
       (target.exists()&&(!target.isFile()||!allowExisting)))return false;
    if(QDir::cleanPath(source)==QDir::cleanPath(destination))return false;
    struct stat input{},output{};
    return ::stat(QFile::encodeName(source).constData(),&input)!=0
        || ::stat(QFile::encodeName(destination).constData(),&output)!=0
        || input.st_dev!=output.st_dev || input.st_ino!=output.st_ino;
}

bool copyText(QFileDevice &input,QFileDevice &output)
{
    while(!input.atEnd()){
        const QByteArray block=input.read(64*1024);
        if(block.isEmpty()||output.write(block)!=block.size())return false;
    }
    return input.error()==QFileDevice::NoError;
}

bool stageText(const QString &source,QSaveFile &target)
{
    QFile input(source);
    target.setDirectWriteFallback(false);
    return input.open(QIODevice::ReadOnly)&&target.open(QIODevice::WriteOnly)&&copyText(input,target);
}
}

bool FileTranscription::validatePaths(QString &message) const
{
    const QFileInfo src(m_source),dst(m_destination);
    const QString timed=timedTextPath(m_destination);
    if(src.isFile()&&!src.isSymLink()&&src.isReadable()&&src.size()>0&&
       dst.isAbsolute()&&safeDestination(src.absoluteFilePath(),m_destination,m_overwriteConfirmed)&&
       safeDestination(src.absoluteFilePath(),timed,m_overwriteConfirmed)&&
       QDir().mkpath(dst.absolutePath())&&QFileInfo(dst.absolutePath()).isWritable())return true;
    message=QStringLiteral("Проверьте исходный файл и пути сохранения");
    return false;
}

bool FileTranscription::start(const QString &source,const QString &destination,bool keepWorker,const QString &prompt,bool overwriteConfirmed)
{
    if(m_active)return false;
    m_source=source;m_destination=destination;m_keep=keepWorker;m_prompt=prompt;
    m_overwriteConfirmed=overwriteConfirmed;
    m_cancelled=false;m_ending=false;m_anyText=false;m_chunk=0;m_doneSeconds=0;m_lastPercent=0;m_committedEndPercent=0;
    QString error;if(!validatePaths(error)){emit finished(false,false,false,error,m_destination,0);return false;}
    const QString base=QDir::home().filePath(QStringLiteral(".local/share/whisper/tmp/filetrans"));
    QDir().mkpath(base);
    QDir root(base);const auto old=root.entryInfoList({QStringLiteral("run-*")},QDir::Dirs|QDir::NoDotAndDotDot);
    const QDateTime cutoff=QDateTime::currentDateTimeUtc().addSecs(-24*60*60);
    for(const QFileInfo &fi:old)if(fi.lastModified().toUTC()<cutoff)QDir(fi.absoluteFilePath()).removeRecursively();
    m_run=new QTemporaryDir(base+QStringLiteral("/run-XXXXXX"));
    if(!m_run->isValid()){delete m_run;m_run=nullptr;emit finished(false,false,false,QStringLiteral("Не удалось создать временный каталог"),m_destination,0);return false;}
    m_active=true;m_progressClock.start();emit stageChanged(QStringLiteral("Проверка файла"));emit progressChanged(-1,QStringLiteral("Проверка файла"));
    m_preparation->start(m_source,m_run->path());
    return true;
}

void FileTranscription::startChunk(int index)
{
    if(!m_active||m_cancelled)return;
    if(index>=m_chunks.size()){
        if(m_anyText){m_lastPercent=100;emit progressChanged(100,QStringLiteral("Готово"));finish(true,false,false,QString());}
        else finish(true,true,false,QStringLiteral("Ничего не распознано"));
        return;
    }
    m_chunk=index;m_currentSeconds=m_chunks.at(index).second-m_chunks.at(index).first;
    m_preparation->convertChunk(index);
}

void FileTranscription::onChunkResult(bool ok,bool empty,const QString &textPath,const QString &message)
{
    if(!m_active||m_cancelled)return;
    if(!ok){finish(false,false,false,message.isEmpty()?QStringLiteral("Ошибка распознавания, см. журнал"):message);return;}
    if(!empty){
        if(!appendChunk(textPath,false)||!appendChunk(timedTextPath(textPath),true)||!publish()){finish(false,false,false,QStringLiteral("Не удалось сохранить текст"));return;}
        m_anyText=true;m_committedEndPercent=qBound(0,int(100.0*m_chunks.at(m_chunk).second/qMax(1.0,m_duration)),100);
        emit stageChanged(QStringLiteral("Сохранение текста"));
    }
    m_doneSeconds=m_chunks.at(m_chunk).second;
    m_lastPercent=qMax(m_lastPercent,qBound(0,int(100.0*m_doneSeconds/qMax(1.0,m_duration)),99));
    QFile::remove(textPath);QFile::remove(timedTextPath(textPath));QFile::remove(QDir(m_run->path()).filePath(QStringLiteral("chunk.wav")));
    startChunk(m_chunk+1);
}

bool FileTranscription::appendChunk(const QString &textPath,bool timed)
{
    QFile input(textPath);
    const QDir run(m_run->path());
    QFile output(run.filePath(timed?QStringLiteral("result.timed.txt"):QStringLiteral("result.txt")));
    if(!input.open(QIODevice::ReadOnly)||!output.open(QIODevice::WriteOnly|QIODevice::Append))return false;
    if(!timed&&m_anyText&&output.write("\n\n",2)!=2)return false;
    return copyText(input,output)&&output.flush();
}

bool FileTranscription::publish()
{
    const QString timed=timedTextPath(m_destination);
    const bool allowExisting=m_overwriteConfirmed||m_anyText;
    const QString source=QFileInfo(m_source).absoluteFilePath();
    if(!safeDestination(source,m_destination,allowExisting)||!safeDestination(source,timed,allowExisting))return false;

    const QDir run(m_run->path());
    QSaveFile plainOut(m_destination),timedOut(timed);
    // Подготавливаем оба файла до замены, чтобы ошибка записи не оставила один новый TXT.
    if(!stageText(run.filePath(QStringLiteral("result.txt")),plainOut)||
       !stageText(run.filePath(QStringLiteral("result.timed.txt")),timedOut))return false;
    return timedOut.commit()&&plainOut.commit();
}

void FileTranscription::cancel()
{
    if(!m_active||m_cancelled)return;
    m_cancelled=true;
    m_preparation->cancel();
}

void FileTranscription::finish(bool ok,bool empty,bool cancelled,const QString &message)
{
    if(!m_active)return;
    if(m_recognizer->sessionActive()){
        m_finishPending=true;m_finishOk=ok;m_finishEmpty=empty;m_finishCancelled=cancelled;m_finishMessage=message;
        if(!m_ending){m_ending=true;if(cancelled)m_recognizer->cancelSession();else m_recognizer->endSession();}
        return;
    }
    m_active=false;m_ending=false;cleanupRun();
    emit finished(ok,empty,cancelled,message,m_destination,m_committedEndPercent);
}

void FileTranscription::cleanupRun()
{if(m_run){m_run->remove();delete m_run;m_run=nullptr;}emit processesChanged({});}

int FileTranscription::committedPercent() const{return m_committedEndPercent;}
