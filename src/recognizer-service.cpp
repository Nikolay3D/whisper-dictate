#include "recognizer-service.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <QDir>
#include <QThread>
#include <QDebug>
#include <cmath>

RecognizerService::RecognizerService(QObject *parent) : QObject(parent)
{
    m_timeout = new QTimer(this);
    m_timeout->setSingleShot(true);
    connect(m_timeout, &QTimer::timeout, this, [this]() {
        if(retryOnCpu(QStringLiteral("Таймаут GPU")))return;
        if (m_process && m_process->state() != QProcess::NotRunning) m_process->kill();
        fail(m_backend==QStringLiteral("npu")?QStringLiteral("NPU не ответил вовремя. Откройте настройки → Проверить NPU; проверьте совместимость модели и драйвера или выберите GPU."):QStringLiteral("Таймаут распознавателя"), false);
    });
    m_shutdownTimer=new QTimer(this);m_shutdownTimer->setSingleShot(true);
    connect(m_shutdownTimer,&QTimer::timeout,this,[this](){
        if(!m_process||m_process->state()==QProcess::NotRunning)return;
        if(m_process->processId()!=0){
            if(!m_terminateSent){m_terminateSent=true;m_process->terminate();m_shutdownTimer->start(2000);}
            else m_process->kill();
        }
    });
}

void RecognizerService::applySettings(const QString &modelPath, bool keep,
                                      bool vadEnabled, const QString &vadModelPath,const QString &backend,
                                      const QString &npuModelPath,const QString &npuEnv)
{
    const QString cleanModel = QDir::cleanPath(QFileInfo(modelPath).absoluteFilePath());
    const QString cleanVad = vadEnabled ? QDir::cleanPath(QFileInfo(vadModelPath).absoluteFilePath()) : QString();
    const bool changed = cleanModel != m_modelPath || keep != m_keep ||
                         vadEnabled != m_vadEnabled || cleanVad != m_vadModelPath || backend!=m_backend ||
                         npuModelPath!=m_npuModelPath||npuEnv!=m_npuEnv;
    m_backend=backend;m_npuModelPath=npuModelPath;m_npuEnv=npuEnv;
    m_modelPath=cleanModel; m_keep=keep; m_vadEnabled=vadEnabled; m_vadModelPath=cleanVad;
    if(changed)m_cpuOnly=false;
    if (changed && m_process) {
        m_ready=false; m_modelState=QStringLiteral("Unloading"); m_expectedExit=true;
        m_error.clear(); m_restartAfterExit=m_keep||m_backend==QStringLiteral("npu");
        send({{"protocol",1},{"type","shutdown"}});
        m_shutdownTimer->start(3000);
        emit stateChanged();
    } else if (changed) {
        m_ready=false; m_modelState=QStringLiteral("Unloaded"); emit stateChanged();
    }
    if (!changed && m_modelState==QStringLiteral("Error") && (m_keep||m_backend==QStringLiteral("npu")) && !m_process && !m_pending) startWorker();
    if ((m_keep||(changed&&m_backend==QStringLiteral("npu"))) && !m_ready && !m_pending && !m_process) startWorker();
}

void RecognizerService::startWorker()
{
    if (m_process || m_modelPath.isEmpty()) return;
    m_modelState=QStringLiteral("Loading"); m_error.clear(); m_terminal=false; emit stateChanged();
    m_process=new QProcess(this); m_buffer.clear(); m_expectedExit=false; m_terminal=false; m_terminateSent=false;
    ++m_generation;
    connect(m_process,&QProcess::readyReadStandardOutput,this,&RecognizerService::readMessages);
    connect(m_process,&QProcess::started,this,[this](){emit processesChanged({workerPid()});});
    connect(m_process,&QProcess::readyReadStandardError,this,[this](){
        if(m_process)qWarning().noquote()<<QStringLiteral("[recognizer] ")+QString::fromLocal8Bit(m_process->readAllStandardError()).trimmed();
    });
    connect(m_process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){
        if (e==QProcess::FailedToStart) {
            QProcess *failed=m_process;m_process=nullptr;m_timeout->stop();
            if(failed)failed->deleteLater();
            fail(QStringLiteral("Не удалось запустить worker"),false);
        }
    });
    connect(m_process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus){
        QProcess *old=m_process; m_process=nullptr; old->deleteLater(); m_timeout->stop();
        emit processesChanged({});
        m_shutdownTimer->stop();
        m_terminateSent=false;
        if (m_expectedExit) { m_expectedExit=false; m_ready=false; m_modelState=m_error.isEmpty()?QStringLiteral("Unloaded"):QStringLiteral("Error"); emit stateChanged();
            const bool restart=m_restartAfterExit;m_restartAfterExit=false;
            if (restart || m_pending) startWorker();
            else if (m_sessionEnding) {
                m_sessionEnding=false; m_sessionActive=false; emit sessionStopped();
            }
            return;
        }
        if(retryOnCpu(QStringLiteral("Worker завершился неожиданно (код %1)").arg(code)))return;
        m_terminal=false;
        QString reason=QStringLiteral("Worker завершился неожиданно (код %1)").arg(code);
        if(m_backend==QStringLiteral("npu"))reason+=QStringLiteral(". Откройте настройки → Проверить NPU. Проверьте совместимость OpenVINO, NPU-драйвера и модели или выберите GPU.");
        fail(reason,false);
    });
    m_process->start(QCoreApplication::applicationFilePath(),{QStringLiteral("--recognizer-worker")});
    QJsonObject load{{"protocol",1},{"type","load"},{"generation",double(m_generation)},
                     {"modelPath",m_modelPath},{"vadEnabled",m_vadEnabled},{"useGpu",!m_cpuOnly},
                     {"backend",m_backend},{"npuModelPath",m_npuModelPath},{"npuEnv",m_npuEnv},
                     {"vadModelPath",m_vadEnabled?m_vadModelPath:QString()}};
    m_timeout->start(m_backend==QStringLiteral("npu")?930000:120000);
    send(load);
}

void RecognizerService::send(const QJsonObject &message)
{
    if (!m_process || m_process->state()==QProcess::NotRunning) return;
    QByteArray line=QJsonDocument(message).toJson(QJsonDocument::Compact)+ '\n';
    m_process->write(line);
}

bool RecognizerService::retryOnCpu(const QString &reason)
{
    if(m_backend!=QStringLiteral("auto")||m_cpuOnly||m_expectedExit||m_sessionEnding)return false;
    // Единственная повторная попытка в новом процессе: драйвер мог повредить контекст.
    m_cpuOnly=true;
    m_pending=m_pending||m_jobActive;
    m_jobActive=false;m_ready=false;m_terminal=false;m_error.clear();
    m_requestId.clear();m_buffer.clear();m_timeout->stop();
    qWarning().noquote()<<QStringLiteral("GPU недоступен, повторяю на CPU: ")+reason;
    if(m_process) {
        m_expectedExit=true;m_restartAfterExit=true;
        m_modelState=QStringLiteral("Unloading");
        m_process->kill();m_shutdownTimer->start(3000);
        emit stateChanged();
    } else startWorker();
    return true;
}

void RecognizerService::readMessages()
{
    if (!m_process||m_expectedExit) return;
    m_buffer+=m_process->readAllStandardOutput();
    while (true) {
        const qsizetype n=m_buffer.indexOf('\n'); if(n<0) break;
        const QByteArray line=m_buffer.left(n); m_buffer.remove(0,n+1);
        QJsonParseError pe; const auto doc=QJsonDocument::fromJson(line,&pe);
        if(pe.error!=QJsonParseError::NoError||!doc.isObject()) { fail(QStringLiteral("Повреждён протокол worker"),false); return; }
        const QJsonObject o=doc.object();
        const QJsonValue protocol=o.value("protocol"),generation=o.value("generation"),typeValue=o.value("type");
        if(!protocol.isDouble()||protocol.toInt()!=1||!generation.isDouble()||std::floor(generation.toDouble())!=generation.toDouble()||generation.toDouble()<1||!typeValue.isString()){
            fail(QStringLiteral("Неверный формат протокола worker"),false);return;
        }
        if(quint64(generation.toDouble())!=m_generation) continue;
        const QString type=o.value("type").toString();
        if(type==QStringLiteral("ready")) {
            if(m_ready){fail(QStringLiteral("Worker повторно прислал ready"),false);return;}
            const QString backend=o.value("backend").toString();
            const QString expected=m_backend.startsWith(QStringLiteral("gigaam-"))?m_backend.mid(7):m_backend;
            const bool validBackend=expected==QStringLiteral("auto")
                ? (backend==QStringLiteral("cpu")||backend==QStringLiteral("gpu"))
                : backend==expected;
            if(!o.value("modelPath").isString()||!o.value("vadEnabled").isBool()||!o.value("vadModelPath").isString()||!o.value("backend").isString()||!validBackend||(m_cpuOnly&&backend!=QStringLiteral("cpu"))||!o.value("loadMs").isDouble()||o.value("loadMs").toDouble()<0||std::floor(o.value("loadMs").toDouble())!=o.value("loadMs").toDouble()){
                fail(QStringLiteral("Неверное сообщение ready"),false);return;
            }
            if(o.value("modelPath").toString()!=m_modelPath||o.value("vadEnabled").toBool()!=m_vadEnabled||o.value("vadModelPath").toString()!=(m_vadEnabled?m_vadModelPath:QString())){
                fail(QStringLiteral("Worker сообщил о другой конфигурации"),false);return;
            }
            if(backend==QStringLiteral("cpu"))m_cpuOnly=true;
            m_timeout->stop(); m_ready=true; m_modelState=QStringLiteral("Ready"); m_error.clear(); emit stateChanged();
            qInfo().noquote()<<QStringLiteral("Recognizer ready: generation=%1 loadMs=%2 backend=%3")
                                  .arg(m_generation).arg(qint64(o.value("loadMs").toDouble())).arg(backend);
            if(m_pending) {
                m_requestId=QUuid::createUuid().toString(QUuid::WithoutBraces); m_terminal=false;
                send({{"protocol",1},{"type","transcribe"},{"generation",double(m_generation)},
                      {"requestId",m_requestId},{"audioPath",m_audioPath},{"outputBase",m_outputBase},
                      {"language","ru"},{"timelineOffset",m_timelineOffset},{"prompt",m_prompt},{"threads",qMax(1,QThread::idealThreadCount())}});
                m_jobActive=true;
                m_jobTimer.start();
                const double seconds=QFileInfo(m_audioPath).size()/32000.0;
                m_timeout->start(qMax(120000,int(qMin(6000000.0,seconds*10000.0))));
                m_pending=false;
            } else if(m_backend==QStringLiteral("npu")&&!m_keep&&!m_sessionActive) {
                // Диагностика при старте завершена; keep=false не удерживает модель.
                m_ready=false;m_modelState=QStringLiteral("Unloading");m_expectedExit=true;
                send({{"protocol",1},{"type","shutdown"}});emit stateChanged();
            }
        } else if(type==QStringLiteral("error")) {
            static const QStringList stages={QStringLiteral("load"),QStringLiteral("warmup"),QStringLiteral("audio"),QStringLiteral("vad"),QStringLiteral("decode"),QStringLiteral("write"),QStringLiteral("protocol")};
            if(!o.value("stage").isString()||!stages.contains(o.value("stage").toString())||!o.value("message").isString()||o.value("message").toString().isEmpty()||!o.value("contextUsable").isBool()){
                fail(QStringLiteral("Неверное сообщение error"),false);return;
            }
            const QString id=o.value("requestId").toString();
            if(!id.isEmpty() && id!=m_requestId) continue;
            if(id.isEmpty()&&o.value("contextUsable").toBool()) {fail(QStringLiteral("Ошибка загрузки worker с исправным контекстом"),false);return;}
            const QString stage=o.value("stage").toString();
            if((stage==QStringLiteral("load")||stage==QStringLiteral("warmup")||stage==QStringLiteral("decode"))&&retryOnCpu(o.value("message").toString()))return;
            fail(o.value("message").toString(QStringLiteral("Ошибка распознавателя")),o.value("contextUsable").toBool());
        } else if(type==QStringLiteral("result")) {
            const QString status=o.value("status").toString(),reason=o.value("reason").toString(),textPath=o.value("textPath").toString();
            if(!o.value("requestId").isString()||!o.value("status").isString()||!o.value("textPath").isString()||!QDir::isAbsolutePath(textPath)||!o.value("reason").isString()||
               (status==QStringLiteral("ok")&&!reason.isEmpty())||(status==QStringLiteral("empty")&&reason!=QStringLiteral("no_speech")&&reason!=QStringLiteral("empty_text"))||
               (status!=QStringLiteral("ok")&&status!=QStringLiteral("empty"))){fail(QStringLiteral("Неверное сообщение result"),false);return;}
            if(o.value("requestId").toString()!=m_requestId||m_terminal) continue;
            if(textPath!=m_outputBase+QStringLiteral(".txt")){fail(QStringLiteral("Worker вернул неожиданный путь TXT"),false);return;}
            const QFileInfo output(textPath);
            if(!output.isFile()||(status==QStringLiteral("empty")&&output.size()!=0)||(status==QStringLiteral("ok")&&output.size()==0)){
                fail(QStringLiteral("Файл результата worker отсутствует или пуст"),false);return;
            }
            m_terminal=true; m_timeout->stop(); m_pending=false;
            m_jobActive=false;
            const bool empty=o.value("status").toString()==QStringLiteral("empty");
            qInfo().noquote()<<QStringLiteral("Recognizer result: generation=%1 elapsedMs=%2 status=%3")
                                  .arg(m_generation).arg(m_jobTimer.elapsed()).arg(status);
            emit completed(true,empty,o.value("textPath").toString(),QString());
            if(!m_keep && !(m_sessionActive && m_sessionKeep)) {
                if (m_sessionActive) {
                    // A non-resident worker remains loaded until endSession().
                    m_sessionKeep=false;
                } else {
                    m_ready=false; m_modelState=QStringLiteral("Unloading"); m_expectedExit=true;
                    send({{"protocol",1},{"type","shutdown"}});
                }
            }
            emit stateChanged();
        } else if(type==QStringLiteral("progress")) {
            const QJsonValue id=o.value("requestId"),percent=o.value("percent");
            if(!id.isString()||!percent.isDouble()||std::floor(percent.toDouble())!=percent.toDouble()||percent.toInt()<0||percent.toInt()>100){fail(QStringLiteral("Неверное сообщение progress"),false);return;}
            if(id.toString()==m_requestId&&m_jobActive)emit progressReceived(percent.toInt());
        } else {
            fail(QStringLiteral("Неизвестный тип сообщения worker"),false);return;
        }
    }
}

void RecognizerService::transcribe(const QString &audioPath,const QString &outputBase,const QString &prompt,double timelineOffset)
{
    if(m_pending||m_jobActive||m_sessionEnding) { emit completed(false,false,QString(),QStringLiteral("Приложение занято")); return; }
    m_audioPath=audioPath; m_outputBase=outputBase; m_prompt=prompt; m_timelineOffset=timelineOffset; m_pending=true;
    if(m_ready) { readMessages();
        if(!m_ready)return;
        m_requestId=QUuid::createUuid().toString(QUuid::WithoutBraces);m_terminal=false;
        send({{"protocol",1},{"type","transcribe"},{"generation",double(m_generation)},
              {"requestId",m_requestId},{"audioPath",m_audioPath},{"outputBase",m_outputBase},
              {"language","ru"},{"timelineOffset",m_timelineOffset},{"prompt",m_prompt},{"threads",qMax(1,QThread::idealThreadCount())}});
        m_pending=false;m_jobActive=true;m_jobTimer.start();m_timeout->start(qMax(120000,int(QFileInfo(audioPath).size()/32000.0*10000.0))); return;
    }
    if(!m_process) startWorker();
}

bool RecognizerService::beginSession(bool keepWorker)
{
    if (m_sessionActive || m_pending || m_jobActive) return false;
    m_sessionActive=true;
    m_sessionKeep=keepWorker;
    m_sessionEnding=false;
    return true;
}

void RecognizerService::endSession()
{
    if (!m_sessionActive || m_sessionEnding) return;
    if (m_pending || m_jobActive) return;
    m_sessionEnding=true;
    if (m_sessionKeep || !m_process) {
        m_sessionEnding=false;
        m_sessionActive=false;
        if (!m_sessionKeep) { m_ready=false; m_modelState=QStringLiteral("Unloaded"); }
        emit stateChanged();
        emit sessionStopped();
        return;
    }
    m_ready=false; m_modelState=QStringLiteral("Unloading"); m_expectedExit=true;
    m_restartAfterExit=false;
    emit stateChanged();
    if (m_process->state()!=QProcess::NotRunning) {
        send({{"protocol",1},{"type","shutdown"}});
        m_shutdownTimer->start(3000);
    } else {
        m_process->deleteLater(); m_process=nullptr;
        m_sessionEnding=false; m_sessionActive=false;
        emit sessionStopped();
    }
}

void RecognizerService::cancelSession()
{
    if (!m_sessionActive) return;
    m_sessionEnding=true;
    m_pending=false;
    if (m_jobActive && !m_terminal) {
        m_terminal=true; m_jobActive=false; m_timeout->stop();
        emit completed(false,false,QString(),QStringLiteral("Распознавание отменено"));
    }
    if (!m_process || m_process->state()==QProcess::NotRunning) {
        m_sessionKeep=false;
        m_sessionEnding=false;
        endSession();
        return;
    }
    m_ready=false; m_modelState=QStringLiteral("Unloading");
    m_expectedExit=true; m_restartAfterExit=false;
    emit stateChanged();
    m_process->kill();
    m_shutdownTimer->start(3000);
}

void RecognizerService::fail(const QString &message,bool preserveContext)
{
    if(m_terminal) return;
    m_terminal=true; m_timeout->stop(); m_error=message;
    if(m_pending||m_jobActive) { m_pending=false;m_jobActive=false; emit completed(false,false,QString(),message); }
    if(!preserveContext) { m_ready=false; m_modelState=QStringLiteral("Error"); if(m_process) {m_expectedExit=true;m_process->kill();} }
    else m_modelState=m_ready?QStringLiteral("Ready"):QStringLiteral("Error");
    emit stateChanged();
}
