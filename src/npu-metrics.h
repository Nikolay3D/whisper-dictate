#pragma once

#include <QHash>
#include <QStringList>
#include <optional>

// Системные счётчики устройства; их нельзя приписывать отдельному приложению.
class NpuMetrics
{
public:
    explicit NpuMetrics(const QString &sysfsRoot=QStringLiteral("/sys/class/accel")):m_root(sysfsRoot){}
    QStringList sample(qint64 monotonicUs);
private:
    QString m_root;
    QHash<QString,std::optional<quint64>> m_previous;
    qint64 m_previousAt=0;
    bool m_havePrevious=false;
    QStringList m_rows;
};
