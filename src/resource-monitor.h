#pragma once

#include <QMutex>
#include <QWaitCondition>
#include <QThread>
#include <QList>
#include <QStringList>

#include <atomic>

class ResourceMonitor final : public QThread
{
    Q_OBJECT
public:
    explicit ResourceMonitor(QObject *parent = nullptr);
    ~ResourceMonitor() override;
    void setProcesses(const QList<qint64> &pids);
    void setBusy(bool busy);

signals:
    void metricsChanged(const QString &cpu, const QString &ram, const QStringList &gpu,const QStringList &npu);

protected:
    void run() override;

private:
    QMutex m_mutex;
    QWaitCondition m_wake;
    QList<qint64> m_pids;
    bool m_busy = false;
    std::atomic_bool m_stopping{false};
};
