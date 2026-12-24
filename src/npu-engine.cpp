#include "npu-engine.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cstdio>
#include <unistd.h>

QString defaultNpuEnv()
{
    // WHISPER_NPU_ENV позволяет держать автономное окружение в другом месте.
    const QString override=qEnvironmentVariable("WHISPER_NPU_ENV");
    if(!override.isEmpty())return QDir::cleanPath(override);
    return QDir::home().filePath(QStringLiteral(".local/share/whisper/npu-native"));
}

QString npuEnvFromPythonPath(const QString &python)
{
    const QFileInfo info(python.trimmed());
    if(python.trimmed().isEmpty())return QString();
    if(info.fileName()!=QStringLiteral("python3")&&info.fileName()!=QStringLiteral("python"))return QString();
    const QDir bin(info.absolutePath());
    if(bin.dirName()!=QStringLiteral("bin"))return QString();
    // Переносим только реально существующее окружение, иначе остаётся путь по умолчанию.
    const QString env=QDir::cleanPath(bin.absolutePath()+QStringLiteral("/.."));
    return npuNativeRuntimeReady(env)?env:QString();
}

namespace {
// Встроенный helper извлекается во временную папку: отдельно ставить не нужно.
QString bundled(const QString &resource,const QString &name)
{
    static QTemporaryDir dir(QDir::tempPath()+QStringLiteral("/whisper-npu-XXXXXX"));
    const QString path=dir.filePath(name);
    if(!QFile::exists(path)) {
        QFile source(resource);
        if(!dir.isValid()||!source.copy(path))return QString();
    }
    return path;
}
}

QString gigaamModelPath()
{
    return QDir::home().filePath(QStringLiteral(".local/share/whisper/models/gigaam-v4-rnnt"));
}

static QString gigaamPython()
{
    return QDir::home().filePath(QStringLiteral(".local/share/whisper/gigaam-runtime/bin/python"));
}

bool gigaamInstalled(const QString &device)
{
    if(!QFileInfo(gigaamPython()).isExecutable())return false;
    const QDir folder(gigaamModelPath());
    for(const char *name:{"config.json","v4_rnnt_encoder.int8.onnx","v4_rnnt_e2e_decoder.int8.onnx",
                           "v4_rnnt_e2e_joint.int8.onnx","v4_rnnt_e2e_vocab.txt"}) {
        const QFileInfo file(folder.filePath(QString::fromLatin1(name)));
        if(!file.isFile()||!file.isReadable()||file.size()==0)return false;
    }
    if(device==QStringLiteral("cpu"))return true;
    if(!QFileInfo(folder.filePath(QStringLiteral("v4_rnnt_encoder.fp16.onnx"))).isReadable())return false;
    if(device==QStringLiteral("npu"))return QFileInfo(QStringLiteral("/dev/accel/accel0")).exists();
    return device==QStringLiteral("gpu")&&
        QFileInfo(folder.filePath(QStringLiteral("v4_rnnt_e2e_decoder.fp16.onnx"))).isReadable()&&
        QFileInfo(folder.filePath(QStringLiteral("v4_rnnt_e2e_joint.fp16.onnx"))).isReadable();
}

QString NpuEngine::helperPath()
{
    const QString override=qEnvironmentVariable("WHISPER_NPU_HELPER");
    if(!override.isEmpty())return override;
    const QString local=QCoreApplication::applicationDirPath()+QStringLiteral("/whisper-npu-native");
    if(QFileInfo(local).isExecutable())return local;
    return QStandardPaths::findExecutable(QStringLiteral("whisper-npu-native"));
}

QString npuEnvScriptPath()
{
    return bundled(QStringLiteral(":/whisper-npu-env"),QStringLiteral("whisper-npu-env"));
}

NpuEngine::~NpuEngine()
{
    if(m_process.state()==QProcess::NotRunning)return;
    m_process.closeWriteChannel();
    if(m_process.state()!=QProcess::NotRunning&&!m_process.waitForFinished(2000)) {
        m_process.kill();m_process.waitForFinished(1000);
    }
}

QString NpuEngine::envError(const QString &envDir)
{
    return QStringLiteral("Окружение NPU не подготовлено: %1\n"
        "Создайте его командой:\n  whisper-npu-env install --env \"%1\"\n"
        "или кнопкой «Подготовить окружение» в настройках NPU.\n"
        "Нужны нативные библиотеки OpenVINO GenAI и whisper-npu-native. Python не используется.")
        .arg(envDir.isEmpty()?defaultNpuEnv():envDir);
}

bool npuNativeRuntimeReady(const QString &envDir)
{
    return QFileInfo(QDir(envDir).filePath(QStringLiteral("runtime/lib/intel64/libopenvino_genai.so"))).isFile();
}

void configureNpuProcess(QProcess &process,const QString &envDir)
{
    auto environment=QProcessEnvironment::systemEnvironment();
    environment.remove(QStringLiteral("PYTHONPATH"));environment.remove(QStringLiteral("PYTHONHOME"));
    const QDir root(envDir);
    environment.insert(QStringLiteral("LD_LIBRARY_PATH"),root.filePath(QStringLiteral("runtime/lib/intel64"))+QLatin1Char(':')+
        root.filePath(QStringLiteral("runtime/3rdparty/tbb/lib"))+QLatin1Char(':')+environment.value(QStringLiteral("LD_LIBRARY_PATH")));
    process.setProcessEnvironment(environment);
}

bool NpuEngine::receive(QJsonObject &message,int timeout,QString &error)
{
    QElapsedTimer clock;clock.start();
    while(clock.elapsed()<timeout) {
        m_buffer+=m_process.readAllStandardOutput();
        const QByteArray diagnostics=m_process.readAllStandardError();
        m_stderr=(m_stderr+diagnostics).right(8192);
        if(!diagnostics.isEmpty())std::fwrite(diagnostics.constData(),1,size_t(diagnostics.size()),stderr);
        const auto at=m_buffer.indexOf('\n');
        if(at>=0) {
            QJsonParseError parse;
            const auto doc=QJsonDocument::fromJson(m_buffer.left(at),&parse);m_buffer.remove(0,at+1);
            if(parse.error!=QJsonParseError::NoError||!doc.isObject()){error=QStringLiteral("Повреждён ответ распознавателя %1").arg(m_engineName);return false;}
            message=doc.object();
            if(message.value("ok").toBool())return true;
            error=message.value("message").toString(QStringLiteral("Ошибка распознавателя %1").arg(m_engineName));return false;
        }
        if(m_process.state()==QProcess::NotRunning) {
            error=QStringLiteral("Процесс %1 завершился (код %2).\n%3")
                .arg(m_engineName).arg(m_process.exitCode()).arg(QString::fromUtf8(m_stderr));return false;
        }
        m_process.waitForReadyRead(100);
    }
    m_process.kill();
    error=QStringLiteral("%1 не ответил вовремя.").arg(m_engineName);return false;
}

bool NpuEngine::load(const QString &envDir,const QString &model,QString &error)
{
    if(!npuNativeRuntimeReady(envDir)){error=envError(envDir);return false;}
    const QString helper=helperPath();
    if(helper.isEmpty()){error=QStringLiteral("Не найден whisper-npu-native. Соберите приложение с C++ SDK OpenVINO GenAI и установите оба исполняемых файла.");return false;}
    configureNpuProcess(m_process,envDir);
    m_process.start(helper,{QStringLiteral("--serve"),QStringLiteral("--model"),model});
    if(!m_process.waitForStarted(5000)){error=envError(envDir);return false;}
    QJsonObject response;return receive(response,900000,error);
}

bool NpuEngine::loadGigaam(const QString &model,const QString &device,QString &error)
{
    m_engineName=QStringLiteral("GigaAM (%1)").arg(device.toUpper());
    const QString script=bundled(QStringLiteral(":/gigaam-runtime.py"),QStringLiteral("gigaam-runtime.py"));
    if(script.isEmpty()||!gigaamInstalled(device)){
        error=QStringLiteral("Не установлены модель или окружение GigaAM.");
        return false;
    }
    if(device==QStringLiteral("gpu")) {
        const QDir root(QDir::home().filePath(QStringLiteral(".local/share/whisper/gigaam-gpu")));
        if(QFileInfo(root.filePath(QStringLiteral("icd/intel.icd"))).isFile()) {
            auto environment=QProcessEnvironment::systemEnvironment();
            environment.insert(QStringLiteral("OCL_ICD_VENDORS"),root.filePath(QStringLiteral("icd")));
            const QString existing=environment.value(QStringLiteral("LD_LIBRARY_PATH"));
            const QString libs=root.filePath(QStringLiteral("lib"));
            environment.insert(QStringLiteral("LD_LIBRARY_PATH"),existing.isEmpty()?libs:libs+QLatin1Char(':')+existing);
            m_process.setProcessEnvironment(environment);
        }
    }
    m_process.start(gigaamPython(),{QStringLiteral("-I"),script,model,QString::number(getpid()),device.toUpper()});
    if(!m_process.waitForStarted(5000)){error=m_process.errorString();return false;}
    QJsonObject response;
    return receive(response,110000,error);
}

bool NpuEngine::decode(const std::vector<float> &samples,QStringList &lines,QString &error,QJsonArray *segments)
{
    const qint64 bytes=qint64(samples.size()*sizeof(float));
    const auto request=QJsonDocument(QJsonObject{{"sampleBytes",bytes},{"timestamps",segments!=nullptr}}).toJson(QJsonDocument::Compact)+'\n';
    // PCM идёт по pipe: при отмене на диске не остаётся дополнительной копии аудио.
    if(m_process.write(request)!=request.size()||m_process.write(reinterpret_cast<const char *>(samples.data()),bytes)!=bytes){error=QStringLiteral("Не удалось передать аудио в %1").arg(m_engineName);return false;}
    QJsonObject response;
    if(!receive(response,6000000,error))return false;
    if(!response.value("text").isString()){error=QStringLiteral("%1 вернул неверный результат распознавания").arg(m_engineName);return false;}
    if(segments) {
        if(!response.value("segments").isArray()){
            error=QStringLiteral("%1 не вернул временные метки").arg(m_engineName);
            return false;
        }
        *segments=response.value("segments").toArray();
    }
    const QString text=response.value("text").toString().trimmed();
    if(!text.isEmpty())lines<<text;
    return true;
}
