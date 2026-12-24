#pragma once

#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QList>
#include <QElapsedTimer>
#include <QJsonObject>

class RecognizerService : public QObject
{
    Q_OBJECT
public:
    explicit RecognizerService(QObject *parent = nullptr);
    void applySettings(const QString &modelPath, bool keep, bool vadEnabled,
                       const QString &vadModelPath,const QString &backend=QStringLiteral("auto"),
                       const QString &npuModelPath=QString(),const QString &npuEnv=QString());
    void transcribe(const QString &audioPath, const QString &outputBase,
                    const QString &prompt, double timelineOffset = -1);
    bool beginSession(bool keepWorker);
    void endSession();
    void cancelSession();
    bool sessionActive() const { return m_sessionActive; }
    bool requestActive() const { return m_pending || m_jobActive; }
    QString modelState() const { return m_modelState; }
    QString errorMessage() const { return m_error; }
    bool ready() const { return m_ready; }
    qint64 workerPid() const { return m_process ? qint64(m_process->processId()) : 0; }

signals:
    void stateChanged();
    void completed(bool ok, bool empty, const QString &textPath, const QString &message);
    void processesChanged(const QList<qint64> &pids);
    void progressReceived(int percent);
    void sessionStopped();

private:
    void startWorker();
    bool retryOnCpu(const QString &reason);
    void send(const QJsonObject &message);
    void readMessages();
    void fail(const QString &message, bool preserveContext);

    QProcess *m_process = nullptr;
    QTimer *m_timeout = nullptr;
    QTimer *m_shutdownTimer = nullptr;
    QByteArray m_buffer;
    double m_timelineOffset = -1;
    QString m_modelPath, m_vadModelPath, m_audioPath, m_outputBase, m_prompt;
    QString m_backend=QStringLiteral("auto"),m_npuModelPath,m_npuEnv;
    QString m_modelState = QStringLiteral("Unloaded"), m_error;
    bool m_keep = false, m_vadEnabled = false, m_ready = false;
    bool m_pending = false, m_expectedExit = false, m_terminal = false;
    bool m_jobActive = false;
    bool m_restartAfterExit = false;
    bool m_cpuOnly = false;
    bool m_terminateSent = false;
    bool m_sessionActive = false, m_sessionKeep = false, m_sessionEnding = false;
    quint64 m_generation = 0;
    QString m_requestId;
    QElapsedTimer m_jobTimer;
};
