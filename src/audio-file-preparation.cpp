#include "audio-file-preparation.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <QLocale>
#include <QStorageInfo>
#include <QtEndian>
#include <QtMath>
#include <algorithm>

AudioFilePreparation::AudioFilePreparation(QObject *parent) : QObject(parent)
{
    m_timeout = new QTimer(this);
    m_timeout->setSingleShot(true);
    connect(m_timeout, &QTimer::timeout, this, [this]() {
        if (m_process) m_process->kill();
        if (!m_process || m_process->state() == QProcess::NotRunning)
            finishFailure(QStringLiteral("Время ожидания ffmpeg истекло"));
    });
}

void AudioFilePreparation::start(const QString &source, const QString &runDirectory)
{
    if (m_process || m_task != Task::None) { emit failed(QStringLiteral("Приложение занято")); return; }
    m_source = source; m_runDirectory = runDirectory; m_terminal = false;
    m_cancelRequested = false; m_stderr.clear(); m_silences.clear(); m_chunks.clear();
    emit stageChanged(QStringLiteral("Проверка файла"));
    startProcess(QStringLiteral("ffprobe"), {QStringLiteral("-v"),QStringLiteral("error"),
        QStringLiteral("-select_streams"),QStringLiteral("a:0"),QStringLiteral("-show_entries"),
        QStringLiteral("stream=index:format=duration"),QStringLiteral("-of"),QStringLiteral("json"),m_source}, 30000);
    m_task = Task::Probe;
}

void AudioFilePreparation::startProcess(const QString &program, const QStringList &args, int timeoutMs)
{
    m_process = new QProcess(this);
    m_stdout.clear();
    m_process->setProgram(program); m_process->setArguments(args);
    connect(m_process, &QProcess::readyReadStandardError, this, [this]() {
        if (!m_process) return;
        const QByteArray bytes=m_process->readAllStandardError();
        m_stderr += QString::fromLocal8Bit(bytes);
        if (m_task == Task::SilenceScan) {
            const QStringList lines=m_stderr.split(QLatin1Char('\n'));
            for (int i=0;i+1<lines.size();++i) {
                static const QRegularExpression startRe(QStringLiteral("silence_start:\\s*([0-9.]+)"));
                static const QRegularExpression endRe(QStringLiteral("silence_end:\\s*([0-9.]+)"));
                auto sm=startRe.match(lines.at(i)); auto em=endRe.match(lines.at(i));
                bool ok=false;
                if(sm.hasMatch()){double s=sm.captured(1).toDouble(&ok);if(ok)m_silences.append({qBound(0.0,s,m_duration),m_duration});}
                if(em.hasMatch()){
                    double e=em.captured(1).toDouble(&ok);
                    if(ok&&!m_silences.isEmpty()&&m_silences.last().second==m_duration)
                        m_silences.last().second=qBound(m_silences.last().first,e,m_duration);
                }
            }
            // Keep only the incomplete final line; it may receive more bytes.
            m_stderr=lines.isEmpty()?QString():lines.last();
        }
    });
    connect(m_process,&QProcess::readyReadStandardOutput,this,[this](){if(m_process)m_stdout+=m_process->readAllStandardOutput();});
    connect(m_process,&QProcess::started,this,[this](){emit processesChanged({m_process?qint64(m_process->processId()):0});});
    connect(m_process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart) {
            if(m_process){auto *p=m_process;m_process=nullptr;p->deleteLater();}
            m_timeout->stop(); emit processesChanged({});
            if(m_cancelRequested)finishCancelled();else finishFailure(QStringLiteral("Не удалось запустить ffmpeg/ffprobe"));
        }
    });
    connect(m_process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,
            [this](int c,QProcess::ExitStatus s){processFinished(c,s);});
    m_timeout->start(timeoutMs);
    m_process->start();
}

void AudioFilePreparation::processFinished(int code, QProcess::ExitStatus status)
{
    QProcess *finished=m_process; m_process=nullptr; m_timeout->stop();
    m_stdout+=finished->readAllStandardOutput();
    const QByteArray stdoutData=m_stdout;
    m_stderr+=QString::fromLocal8Bit(finished->readAllStandardError());
    finished->deleteLater(); emit processesChanged({});
    if(m_cancelRequested){finishCancelled();return;}
    if(status!=QProcess::NormalExit||code!=0){if(!m_stderr.trimmed().isEmpty())qWarning().noquote()<<QStringLiteral("[file preparation] ")+m_stderr.trimmed();finishFailure(m_task==Task::Probe?QStringLiteral("Не удалось прочитать аудиофайл"):QStringLiteral("Ошибка подготовки аудио, см. журнал"));return;}
    if(m_task==Task::Probe){
        QJsonParseError pe;const auto doc=QJsonDocument::fromJson(stdoutData,&pe);
        const auto streams=doc.object().value(QStringLiteral("streams")).toArray();
        bool ok=false;const double d=doc.object().value(QStringLiteral("format")).toObject().value(QStringLiteral("duration")).toString().toDouble(&ok);
        if(pe.error!=QJsonParseError::NoError||streams.isEmpty()||!ok||!qIsFinite(d)||d<1.0){finishFailure(QStringLiteral("Не удалось прочитать аудиофайл"));return;}
        m_duration=d;
        const qint64 required=qint64(qCeil(32000.0*qMin(d,1200.0)*1.2))+1048576;
        QStorageInfo storage(m_runDirectory);
        if(!storage.isValid()||storage.bytesAvailable()<required){finishFailure(QStringLiteral("Нет места во временном каталоге: нужно %1 МиБ").arg(qCeil(required/1048576.0)));return;}
        emit validated(m_duration,m_duration>900.0);
        if(d>900.0)startSilenceScan();else buildPlan();
        return;
    }
    if(m_task==Task::SilenceScan){
        static const QRegularExpression startRe(QStringLiteral("silence_start:\\s*([0-9.]+)"));
        const auto match=startRe.match(m_stderr);bool ok=false;
        if(match.hasMatch()){const double s=match.captured(1).toDouble(&ok);if(ok)m_silences.append({qBound(0.0,s,m_duration),m_duration});}
        buildPlan();return;
    }
    if(m_task==Task::Convert){
        const QString path=QDir(m_runDirectory).filePath(QStringLiteral("chunk.wav"));
        QFileInfo fi(path);QFile wav(path);QByteArray header;
        if(wav.open(QIODevice::ReadOnly))header=wav.read(44);
        bool valid=fi.isFile()&&fi.size()>44&&header.size()==44&&header.mid(0,4)=="RIFF"&&header.mid(8,4)=="WAVE";
        if(valid){const auto *p=reinterpret_cast<const uchar *>(header.constData());valid=qFromLittleEndian<quint16>(p+22)==1&&qFromLittleEndian<quint32>(p+24)==16000&&qFromLittleEndian<quint16>(p+34)==16&&qFromLittleEndian<quint32>(p+40)>0;}
        if(!valid){finishFailure(QStringLiteral("Ошибка подготовки аудио, см. журнал"));return;}
        const auto chunk=m_chunks.at(m_chunkIndex);
        m_task=Task::None;
        emit chunkReady(m_chunkIndex,path,chunk.second-chunk.first);
    }
}

void AudioFilePreparation::startSilenceScan()
{
    emit stageChanged(QStringLiteral("Поиск границ")); m_task=Task::SilenceScan;m_stderr.clear();
    const int timeout=int(qMin(2147483000.0,qMax(120.0,2.0*m_duration)*1000.0));
    startProcess(QStringLiteral("ffmpeg"),{QStringLiteral("-nostdin"),QStringLiteral("-hide_banner"),QStringLiteral("-nostats"),QStringLiteral("-loglevel"),QStringLiteral("info"),QStringLiteral("-i"),m_source,QStringLiteral("-map"),QStringLiteral("0:a:0"),QStringLiteral("-vn"),QStringLiteral("-af"),QStringLiteral("silencedetect=noise=-35dB:d=1.0"),QStringLiteral("-f"),QStringLiteral("null"),QStringLiteral("-")},timeout);
}

QList<QPair<double,double>> AudioFilePreparation::planChunks(double d,const QList<QPair<double,double>> &silences)
{
    QList<QPair<double,double>> result;
    if(!qIsFinite(d)||d<1.0)return result;
    if(d<=900.0){result.append({0.0,d});return result;}
    double b=0.0;
    while(d-b>780.0){
        QList<double> candidates;
        for(const auto &silence:silences){const double c=(qBound(0.0,silence.first,d)+qBound(0.0,silence.second,d))/2.0;if(c>b&&c<d)candidates.append(c);}
        auto choose=[&](double lo,double hi)->double{
            double best=-1,bestDistance=1e100;
            for(double c:candidates){const double delta=c-b;if(delta<lo||delta>hi)continue;const double distance=qAbs(c-(b+600));if(distance<bestDistance||(qFuzzyCompare(distance,bestDistance)&&c<best)){best=c;bestDistance=distance;}}
            return best;
        };
        double c=choose(420.0,780.0);if(c<0)c=choose(300.0,1200.0);if(c<0)c=b+600.0;
        c=qMin(c,d);result.append({b,c});b=c;
    }
    result.append({b,d});return result;
}

void AudioFilePreparation::buildPlan()
{
    m_chunks=planChunks(m_duration,m_silences);
    m_task=Task::None;
    emit prepared(m_duration,m_chunks.size());
}

void AudioFilePreparation::convertChunk(int index)
{
    if(m_process||index<0||index>=m_chunks.size()||m_cancelRequested)return;
    m_chunkIndex=index;const auto c=m_chunks.at(index);const QString out=QDir(m_runDirectory).filePath(QStringLiteral("chunk.wav"));QFile::remove(out);
    auto number=[](double n){return QLocale::c().toString(n,'f',3);};
    const int timeout=int(qMin(2147483000.0,qMax(120.0,2.0*(c.second-c.first))*1000.0));
    m_task=Task::Convert;emit stageChanged(QStringLiteral("Подготовка аудио"));
    startProcess(QStringLiteral("ffmpeg"),{QStringLiteral("-nostdin"),QStringLiteral("-loglevel"),QStringLiteral("error"),QStringLiteral("-y"),QStringLiteral("-ss"),number(c.first),QStringLiteral("-i"),m_source,QStringLiteral("-t"),number(c.second-c.first),QStringLiteral("-map"),QStringLiteral("0:a:0"),QStringLiteral("-vn"),QStringLiteral("-ac"),QStringLiteral("1"),QStringLiteral("-ar"),QStringLiteral("16000"),QStringLiteral("-c:a"),QStringLiteral("pcm_s16le"),out},timeout);
}

void AudioFilePreparation::cancel()
{
    if(m_terminal)return;
    m_cancelRequested=true;
    if(m_process){m_process->kill();return;}
    finishCancelled();
}

void AudioFilePreparation::finishFailure(const QString &message)
{ if(m_terminal)return;m_terminal=true;m_task=Task::None;emit failed(message); }
void AudioFilePreparation::finishCancelled()
{ if(m_terminal)return;m_terminal=true;m_task=Task::None;emit cancelled(); }
