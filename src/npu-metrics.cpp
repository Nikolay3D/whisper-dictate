#include "npu-metrics.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <algorithm>

namespace {
std::optional<quint64> readCounter(const QString &path)
{
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly))return std::nullopt;
    const QByteArray value=file.readAll().trimmed();
    if(value.isEmpty()||!std::all_of(value.cbegin(),value.cend(),[](char c){return c>='0'&&c<='9';}))return std::nullopt;
    bool ok=false;const auto result=value.toULongLong(&ok);
    return ok?std::optional<quint64>(result):std::nullopt;
}

QString npuMemory(std::optional<quint64> bytes)
{
    if(!bytes)return QStringLiteral("н/д");
    const QLocale locale(QLocale::Russian);
    if(*bytes<1073741824ULL)return locale.toString(double(*bytes)/1048576.0,'f',1)+QStringLiteral(" МиБ");
    return locale.toString(double(*bytes)/1073741824.0,'f',2)+QStringLiteral(" ГиБ");
}
}

QStringList NpuMetrics::sample(qint64 monotonicUs)
{
    // Частый опрос busy_time способен мешать отправке заданий драйверу.
    if(m_havePrevious&&monotonicUs>=m_previousAt&&monotonicUs-m_previousAt<1000000)return m_rows;
    if(m_havePrevious&&monotonicUs<=m_previousAt){m_previous.clear();m_havePrevious=false;}
    const qint64 elapsed=m_havePrevious?monotonicUs-m_previousAt:0;
    const QDir root(m_root);
    const QLocale locale(QLocale::Russian);
    QHash<QString,std::optional<quint64>> current;
    m_rows.clear();
    for(const QString &name:root.entryList({QStringLiteral("accel*")},QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name)) {
        if(!QRegularExpression(QStringLiteral("^accel[0-9]+$")).match(name).hasMatch())continue;
        const QString path=root.filePath(name+QStringLiteral("/device/"));
        const QString key=QFileInfo(path).canonicalFilePath();
        const QString id=key.isEmpty()?path:key;
        const auto busy=readCounter(path+QStringLiteral("npu_busy_time_us"));
        const auto old=m_previous.constFind(id);
        QString usage=busy?QStringLiteral("…"):QStringLiteral("н/д");
        if(busy&&old!=m_previous.cend()&&old.value()&&*busy>=*old.value()&&elapsed>0) {
            const double percent=qBound(0.0,100.0*double(*busy-*old.value())/double(elapsed),100.0);
            usage=locale.toString(percent,'f',1)+QStringLiteral(" %");
        }
        auto frequency=readCounter(path+QStringLiteral("freq/current_freq"));
        if(!frequency)frequency=readCounter(path+QStringLiteral("npu_current_frequency_mhz"));
        const QString mhz=frequency?locale.toString(*frequency)+QStringLiteral(" МГц"):QStringLiteral("частота н/д");
        m_rows<<QStringLiteral("NPU %1 (система): %2 · память %3 · %4")
            .arg(name,usage,npuMemory(readCounter(path+QStringLiteral("npu_memory_utilization"))),mhz);
        current.insert(id,busy);
    }
    if(m_rows.isEmpty())m_rows<<(!QFileInfo(m_root).exists()?QStringLiteral("NPU: не обнаружен"):
        !QFileInfo(m_root).isReadable()?QStringLiteral("NPU: н/д (нет доступа к sysfs)"):QStringLiteral("NPU: не обнаружен"));
    m_previous=current;m_previousAt=monotonicUs;m_havePrevious=true;
    return m_rows;
}
