#include "resource-monitor.h"
#include "npu-metrics.h"

#include <QDir>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QThread>
#include <QSet>
#include <QMutexLocker>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <set>
#include <unistd.h>

namespace {
struct Proc {
    qint64 pid = 0;
    quint64 start = 0;
    quint64 ticks = 0;
    qint64 parent = 0;
};
struct GpuClient {
    QString device;
    QHash<QString, quint64> engines;
    QHash<QString, double> capacity;
    bool hasVram = false;
    quint64 vram = 0;
};
struct MonitorState {
    QHash<QString, Proc> previousProcs;
    QHash<QString, GpuClient> previousGpu;
    std::chrono::steady_clock::time_point previousAt{};
    bool havePrevious = false;
    QString cpu = QStringLiteral("…");
    QString ram = QStringLiteral("н/д");
    NpuMetrics npu;
};

bool readProc(qint64 pid, Proc &out)
{
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray stat=f.readAll();
    const qsizetype end=stat.lastIndexOf(')');
    if(end<0||end+2>=stat.size())return false;
    const QList<QByteArray> fields=stat.mid(end+2).simplified().split(' ');
    if(fields.size()<=19)return false;
    bool ok1=false,ok2=false,ok3=false,ok4=false;
    out.pid=pid;out.parent=fields[1].toLongLong(&ok1);
    const quint64 user=fields[11].toULongLong(&ok2),system=fields[12].toULongLong(&ok3);
    out.start=fields[19].toULongLong(&ok4);out.ticks=user+system;
    return ok1&&ok2&&ok3&&ok4;
}

void collectTree(qint64 pid,qint64 expectedParent,int depth,QHash<QString,Proc> &found)
{
    if(depth>24||found.size()>512)return;
    Proc p;
    if(!readProc(pid,p)||(expectedParent>0&&p.parent!=expectedParent))return;
    const QString key=QStringLiteral("%1:%2").arg(p.pid).arg(p.start);
    if(found.contains(key))return;
    found.insert(key,p);
    QDir tasks(QStringLiteral("/proc/%1/task").arg(pid));
    const QStringList tids=tasks.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
    QSet<qint64> children;
    for(const QString &tid:tids){
        QFile f(QStringLiteral("/proc/%1/task/%2/children").arg(pid).arg(tid));
        if(!f.open(QIODevice::ReadOnly))continue;
        for(const QByteArray &part:f.readAll().simplified().split(' ')){bool ok=false;const qint64 child=part.toLongLong(&ok);if(ok&&child>0)children.insert(child);}
    }
    for(qint64 child:children)collectTree(child,pid,depth+1,found);
}

bool readPss(const QList<Proc> &procs,quint64 &kb)
{
    kb=0;
    for(const Proc &p:procs){
        QFile f(QStringLiteral("/proc/%1/smaps_rollup").arg(p.pid));
        if(!f.open(QIODevice::ReadOnly))return false;
        const QByteArray data=f.readAll();const auto match=QRegularExpression(QStringLiteral("(?:^|\\n)Pss:\\s+(\\d+)\\s+kB")).match(QString::fromLatin1(data));
        if(!match.hasMatch())return false;
        kb+=match.captured(1).toULongLong();
    }
    return true;
}

bool readRss(const QList<Proc> &procs,quint64 &kb)
{
    kb=0;
    for(const Proc &p:procs){QFile f(QStringLiteral("/proc/%1/status").arg(p.pid));if(!f.open(QIODevice::ReadOnly))return false;const auto m=QRegularExpression(QStringLiteral("(?:^|\\n)VmRSS:\\s+(\\d+)\\s+kB")).match(QString::fromLatin1(f.readAll()));if(!m.hasMatch())return false;kb+=m.captured(1).toULongLong();}
    return true;
}

QHash<QString,GpuClient> readGpu(const QList<Proc> &procs)
{
    QHash<QString,GpuClient> clients;
    static const QRegularExpression field(QStringLiteral("^([^:]+):\\s*(\\d+)(?:\\s+\\w+)?"));
    for(const Proc &p:procs){
        const QDir fd(QStringLiteral("/proc/%1/fdinfo").arg(p.pid));
        for(const QString &name:fd.entryList(QDir::Files)){
            QFile f(fd.filePath(name));if(!f.open(QIODevice::ReadOnly))continue;
            const QString text=QString::fromLatin1(f.readAll());
            QString clientId,device,driver;GpuClient item;
            const QStringList lines=text.split(QLatin1Char('\n'));
            for(const QString &line:lines){
                const auto m=field.match(line);if(!m.hasMatch())continue;
                const QString key=m.captured(1),value=m.captured(2);const quint64 number=value.toULongLong();
                if(key==QStringLiteral("drm-client-id"))clientId=value;
                else if(key==QStringLiteral("drm-pdev"))device=value;
                else if(key==QStringLiteral("drm-driver"))driver=value;
                else if(key.startsWith(QStringLiteral("drm-engine-capacity-")))item.capacity.insert(key.mid(QStringLiteral("drm-engine-capacity-").size()),double(number));
                else if(key.startsWith(QStringLiteral("drm-engine-"))&&!key.startsWith(QStringLiteral("drm-engine-capacity-")))item.engines.insert(key.mid(11),number);
                else if(key==QStringLiteral("drm-resident-vram")){item.hasVram=true;item.vram=number;}
            }
            if(clientId.isEmpty()||(item.engines.isEmpty()&&!item.hasVram))continue;
            if(device.isEmpty())device=driver.isEmpty()?QStringLiteral("unknown"):driver;
            item.device=device;
            const QString unique=QStringLiteral("%1:%2:%3:%4").arg(p.pid).arg(p.start).arg(device,clientId);
            clients.insert(unique,item);
        }
    }
    return clients;
}

QString memoryText(quint64 kb,bool rss)
{
    const double bytes=double(kb)*1024.0;const QLocale locale(QLocale::Russian);
    if(bytes<1073741824.0)return QStringLiteral("%1 %2").arg(locale.toString(qRound64(bytes/1048576.0))).arg(rss?QStringLiteral("МиБ RSS"):QStringLiteral("МиБ"));
    return QStringLiteral("%1 ГиБ%2").arg(locale.toString(bytes/1073741824.0,'f',2)).arg(rss?QStringLiteral(" RSS"):QString());
}

void sample(MonitorState &state,const QList<qint64> &roots,int expectedIntervalMs,QString &cpu,QString &ram,QStringList &gpu,QStringList &npu)
{
    QHash<QString,Proc> current;
    for(qint64 pid:roots)collectTree(pid,0,0,current);
    QList<Proc> processes=current.values();
    const auto now=std::chrono::steady_clock::now();
    const double seconds=state.havePrevious?std::chrono::duration<double>(now-state.previousAt).count():0.0;
    quint64 delta=0;bool cpuValid=state.havePrevious&&seconds>0.0;
    if(cpuValid){for(auto it=current.cbegin();it!=current.cend();++it){auto old=state.previousProcs.constFind(it.key());if(old!=state.previousProcs.cend()){if(it->ticks<old->ticks){cpuValid=false;break;}delta+=it->ticks-old->ticks;}}}
    const long cpuCount=sysconf(_SC_NPROCESSORS_ONLN);
    if(!cpuValid||cpuCount<=0)state.cpu=state.havePrevious?QStringLiteral("н/д"):QStringLiteral("…");
    else state.cpu=QLocale(QLocale::Russian).toString(100.0*double(delta)/(double(sysconf(_SC_CLK_TCK))*seconds*double(cpuCount)),'f',1)+QStringLiteral(" %");
    quint64 ramKb=0;
    if(!readPss(processes,ramKb)){if(!readRss(processes,ramKb))state.ram=QStringLiteral("н/д");else state.ram=memoryText(ramKb,true);}
    else state.ram=memoryText(ramKb,false);

    const auto clients=readGpu(processes);
    QHash<QString,QHash<QString,quint64>> engineDeltas;
    bool anyEngine=false;
    if(state.havePrevious&&seconds>0.0){
        for(auto c=clients.cbegin();c!=clients.cend();++c){auto old=state.previousGpu.constFind(c.key());if(old==state.previousGpu.cend())continue;
            for(auto e=c->engines.cbegin();e!=c->engines.cend();++e){auto prev=old->engines.constFind(e.key());if(prev!=old->engines.cend()&&e.value()>=prev.value()){engineDeltas[c->device][e.key()]+=e.value()-prev.value();anyEngine=true;}}
        }
    }
    QHash<QString,quint64> vramByDevice;QSet<QString> devices;bool anyVram=false;
    for(auto c=clients.cbegin();c!=clients.cend();++c){devices.insert(c->device);if(c->hasVram){vramByDevice[c->device]+=c->vram;anyVram=true;}}
    gpu.clear();
    if(devices.isEmpty()){gpu<<QStringLiteral("GPU: н/д");}
    else for(const QString &device:devices){
        QString usage=state.havePrevious?(anyEngine?QStringLiteral("н/д"):QStringLiteral("…")):QStringLiteral("…");
        double best=-1.0;
        if(anyEngine){
            const auto deviceEngines=engineDeltas.value(device);
            for(auto e=deviceEngines.cbegin();e!=deviceEngines.cend();++e){
                double capacity=1.0;
                for(auto c=clients.cbegin();c!=clients.cend();++c)if(c->device==device&&c->capacity.contains(e.key())){capacity=c->capacity.value(e.key());break;}
                if(capacity<=0)continue;
                best=qMax(best,100.0*double(e.value())/(seconds*1e9*capacity));
            }
            if(best>=0)usage=QLocale(QLocale::Russian).toString(qBound(0.0,best,100.0),'f',1)+QStringLiteral(" %");
        }
        QString vram=anyVram&&vramByDevice.contains(device)?memoryText(vramByDevice.value(device)/1024, false):QStringLiteral("н/д VRAM");
        gpu<<QStringLiteral("GPU %1: %2 · VRAM %3").arg(device,usage,vram);
    }
    npu=state.npu.sample(std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count());
    state.previousProcs=current;state.previousGpu=clients;state.previousAt=now;state.havePrevious=true;
    cpu=state.cpu;ram=state.ram;
    Q_UNUSED(expectedIntervalMs);
}
}

ResourceMonitor::ResourceMonitor(QObject *parent):QThread(parent)
{
    m_pids<<QCoreApplication::applicationPid();
}

ResourceMonitor::~ResourceMonitor()
{
    m_stopping=true;
    m_wake.wakeAll();
    if(isRunning())wait();
}

void ResourceMonitor::setProcesses(const QList<qint64> &pids)
{
    QMutexLocker lock(&m_mutex);m_pids=pids;if(!m_pids.contains(QCoreApplication::applicationPid()))m_pids.prepend(QCoreApplication::applicationPid());m_wake.wakeAll();
}

void ResourceMonitor::setBusy(bool busy)
{
    QMutexLocker lock(&m_mutex);if(m_busy!=busy){m_busy=busy;m_wake.wakeAll();}
}

void ResourceMonitor::run()
{
    MonitorState state;
    while(!m_stopping){
        QList<qint64> pids;bool busy=false;{QMutexLocker lock(&m_mutex);pids=m_pids;busy=m_busy;}
        QString cpu,ram;QStringList gpu,npu;sample(state,pids,busy?1000:3000,cpu,ram,gpu,npu);
        emit metricsChanged(cpu,ram,gpu,npu);
        QMutexLocker lock(&m_mutex);
        if(!m_stopping)m_wake.wait(&m_mutex,busy?1000:3000);
    }
}
