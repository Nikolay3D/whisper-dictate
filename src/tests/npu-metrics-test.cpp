#include "../npu-metrics.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

static bool write(const QString &path,const QByteArray &value)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);return file.open(QIODevice::WriteOnly)&&file.write(value)==value.size();
}

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    QTemporaryDir dir;if(!dir.isValid())return 1;
    const QString dev=dir.filePath(QStringLiteral("accel0/device/"));
    NpuMetrics metrics(dir.path());
    if(!metrics.sample(0).join('\n').contains(QStringLiteral("не обнаружен")))return 2;
    if(!write(dev+"npu_busy_time_us","1000000\n")||!write(dev+"npu_memory_utilization","67108864\n")||
       !write(dev+"npu_current_frequency_mhz","0\n"))return 3;
    QString row=metrics.sample(1000000).first();
    if(!row.contains(QStringLiteral("система"))||!row.contains(QStringLiteral("…"))||
       !row.contains(QStringLiteral("64,0 МиБ"))||!row.contains(QStringLiteral("0 МГц")))return 4;
    if(!write(dev+"npu_busy_time_us","1500000"))return 5;
    // Частые обновления GUI не вызывают дополнительный опрос драйвера.
    if(metrics.sample(1100000).first()!=row)return 6;
    row=metrics.sample(2000000).first();
    if(!row.contains(QStringLiteral("50,0 %")))return 7;
    if(!metrics.sample(3000000).first().contains(QStringLiteral("0,0 %")))return 8;
    if(!write(dev+"npu_busy_time_us","10"))return 9;
    if(!metrics.sample(4000000).first().contains(QStringLiteral("…")))return 10;
    if(!write(dev+"npu_busy_time_us","-1")||!write(dev+"npu_memory_utilization","broken"))return 11;
    row=metrics.sample(5000000).first();
    if(!row.contains(QStringLiteral(": н/д"))||!row.contains(QStringLiteral("память н/д")))return 12;
    if(!write(dev+"npu_busy_time_us","20")||!write(dev+"freq/current_freq","800"))return 13;
    row=metrics.sample(6000000).first();
    if(!row.contains(QStringLiteral("…"))||!row.contains(QStringLiteral("800 МГц")))return 14;
    if(!write(dev+"npu_busy_time_us","3000020"))return 15;
    if(!metrics.sample(7000000).first().contains(QStringLiteral("100,0 %")))return 16;
    const QString other=dir.filePath(QStringLiteral("accel1/device/"));
    if(!write(other+"npu_busy_time_us","100"))return 17;
    const auto rows=metrics.sample(8000000);
    if(rows.size()!=2||!rows[0].contains(QStringLiteral("accel0"))||!rows[1].contains(QStringLiteral("accel1"))||
       !rows[1].contains(QStringLiteral("…"))||!rows[1].contains(QStringLiteral("частота н/д")))return 18;
    if(!metrics.sample(100).first().contains(QStringLiteral("…")))return 19;
    QDir(dir.filePath(QStringLiteral("accel0"))).removeRecursively();
    QDir(dir.filePath(QStringLiteral("accel1"))).removeRecursively();
    if(!metrics.sample(1000100).first().contains(QStringLiteral("не обнаружен")))return 20;
    return 0;
}
