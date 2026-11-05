#pragma once

#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QList>
#include <QPair>

class AudioFilePreparation final : public QObject
{
    Q_OBJECT
public:
    explicit AudioFilePreparation(QObject *parent = nullptr);
    void start(const QString &source, const QString &runDirectory);
    void convertChunk(int index);
    void cancel();
    double duration() const { return m_duration; }
    QList<QPair<double,double>> chunks() const { return m_chunks; }
    static QList<QPair<double,double>> planChunks(double duration,
                                                  const QList<QPair<double,double>> &silences);

signals:
    void stageChanged(const QString &stage);
    void progressChanged(int percent);
    void validated(double duration, bool scanningBoundaries);
    void prepared(double duration, int chunkCount);
    void chunkReady(int index, const QString &wavPath, double seconds);
    void failed(const QString &message);
    void cancelled();
    void processesChanged(const QList<qint64> &pids);

private:
    void startProcess(const QString &program, const QStringList &args, int timeoutMs);
    void processFinished(int code, QProcess::ExitStatus status);
    void finishFailure(const QString &message);
    void finishCancelled();
    void startSilenceScan();
    void buildPlan();

    QProcess *m_process = nullptr;
    QTimer *m_timeout = nullptr;
    QString m_source, m_runDirectory, m_stderr;
    QByteArray m_stdout;
    QList<QPair<double,double>> m_silences, m_chunks;
    double m_duration = 0;
    int m_chunkIndex = -1;
    enum class Task { None, Probe, SilenceScan, Convert };
    Task m_task = Task::None;
    bool m_cancelRequested = false, m_terminal = false;
};
