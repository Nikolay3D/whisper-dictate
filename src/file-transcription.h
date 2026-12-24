#pragma once

#include <QObject>
#include <QTemporaryDir>
#include <QList>
#include <QPair>
#include <QElapsedTimer>

class RecognizerService;
class AudioFilePreparation;

class FileTranscription final : public QObject
{
    Q_OBJECT
public:
    explicit FileTranscription(RecognizerService *recognizer, QObject *parent = nullptr);
    bool start(const QString &source, const QString &destination, bool keepWorker,
               const QString &prompt, bool overwriteConfirmed = false);
    void cancel();
    bool active() const { return m_active; }
    QString destination() const { return m_destination; }
    int committedPercent() const;

signals:
    void processingStarted();
    void stageChanged(const QString &stage);
    void progressChanged(int percent, const QString &detail);
    void processesChanged(const QList<qint64> &pids);
    void finished(bool ok, bool empty, bool cancelled, const QString &message,
                  const QString &destination, int committedPercent);

private:
    bool validatePaths(QString &message) const;
    void startChunk(int index);
    void onChunkResult(bool ok, bool empty, const QString &textPath, const QString &message);
    bool appendChunk(const QString &textPath,bool timed);
    bool publish();
    void finish(bool ok, bool empty, bool cancelled, const QString &message);
    void cleanupRun();

    RecognizerService *m_recognizer = nullptr;
    AudioFilePreparation *m_preparation = nullptr;
    QTemporaryDir *m_run = nullptr;
    QString m_source,m_destination,m_prompt;
    QList<QPair<double,double>> m_chunks;
    double m_duration=0,m_doneSeconds=0,m_currentSeconds=0;
    int m_chunk=0,m_committedEndPercent=0,m_lastPercent=0;
    bool m_keep=false,m_active=false,m_cancelled=false,m_ending=false,m_anyText=false;
    bool m_finishPending=false,m_finishOk=false,m_finishEmpty=false,m_finishCancelled=false;
    bool m_overwriteConfirmed=false;
    QString m_finishMessage;
    QElapsedTimer m_progressClock;
};
