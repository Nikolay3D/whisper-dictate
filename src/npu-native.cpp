// Нативный backend OpenVINO GenAI. Python для проверки и распознавания не нужен.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <openvino/openvino.hpp>
#include <openvino/genai/whisper_pipeline.hpp>
#include <cstdio>
#include <csignal>
#include <iostream>
#include <memory>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <unistd.h>

static FILE *protocol=nullptr;
static void reply(bool ok,const QString &message=QString(),const QString &text=QString(),const QJsonArray &segments={})
{
    const auto bytes=QJsonDocument(QJsonObject{{"ok",ok},{"message",message},{"text",text},{"segments",segments}}).toJson(QJsonDocument::Compact)+'\n';
    std::fwrite(bytes.constData(),1,size_t(bytes.size()),protocol);std::fflush(protocol);
}

static QString diagnose(const QString &model)
{
    QStringList issues;
    QDir devices(QStringLiteral("/dev/accel"));
    const auto nodes=devices.entryList({QStringLiteral("accel*")},QDir::System|QDir::Files);
    if(nodes.isEmpty())issues<<QStringLiteral("Устройство Intel NPU не найдено. Проверьте NPU в BIOS, intel_vpu и прошивку; установите intel-npu-driver и перезагрузитесь.");
    else {
        bool accessible=false;
        for(const auto &node:nodes){QFile file(devices.filePath(node));if(file.open(QIODevice::ReadWrite)){accessible=true;break;}}
        if(!accessible)issues<<QStringLiteral("Нет доступа к NPU. Добавьте пользователя в группу render (sudo usermod -aG render \"$USER\") и войдите в сеанс заново.");
    }
    try {
        ov::Core core;QStringList available;
        for(const auto &device:core.get_available_devices())available<<QString::fromStdString(device);
        bool npu=false;for(const auto &device:available)if(device==QStringLiteral("NPU")||device.startsWith(QStringLiteral("NPU.")))npu=true;
        if(!npu)issues<<QStringLiteral("OpenVINO не видит NPU (доступны: %1). На Arch установите intel-npu-driver, level-zero-loader и intel-npu-compiler совместимых версий.").arg(available.join(QStringLiteral(", ")));
    }catch(const std::exception &e){issues<<QStringLiteral("Не удалось опросить NPU. Проверьте версии OpenVINO и драйвера Intel NPU.\n")+QString::fromUtf8(e.what());}
    QDir root(model);
    if(model.isEmpty()||!QFileInfo(model).isDir())issues<<QStringLiteral("Выберите папку модели Whisper OpenVINO IR. Файл GGML .bin не подходит. Готовую модель можно скачать командой whisper-npu-env model.");
    else {
        QStringList missing;
        for(const auto &name:{"openvino_encoder_model.xml","openvino_encoder_model.bin","openvino_decoder_model.xml","openvino_decoder_model.bin",
                "openvino_tokenizer.xml","openvino_tokenizer.bin","openvino_detokenizer.xml","openvino_detokenizer.bin","config.json","generation_config.json","preprocessor_config.json"}) {
            QFileInfo file(root.filePath(QString::fromLatin1(name)));
            if(!file.isFile()||!file.isReadable()||file.size()==0)missing<<QString::fromLatin1(name);
        }
        if(!missing.isEmpty())issues<<QStringLiteral("Модель неполная или недоступна: %1. Повторите загрузку/экспорт модели OpenVINO вместе с токенизатором.").arg(missing.join(QStringLiteral(", ")));
        QFile config(root.filePath(QStringLiteral("config.json"))),generation(root.filePath(QStringLiteral("generation_config.json")));
        if(!config.open(QIODevice::ReadOnly)||QJsonDocument::fromJson(config.readAll()).object().value("model_type").toString()!=QStringLiteral("whisper"))issues<<QStringLiteral("config.json повреждён или модель не является Whisper. Выберите мультиязычную Whisper.");
        if(!generation.open(QIODevice::ReadOnly)||!QJsonDocument::fromJson(generation.readAll()).object().value("lang_to_id").toObject().contains(QStringLiteral("<|ru|>")))issues<<QStringLiteral("В модели не найден русский язык. Выберите мультиязычную Whisper без суффикса .en.");
    }
    return issues.join(QStringLiteral("\n\n"));
}

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    const pid_t parent=getppid();
    if(prctl(PR_SET_PDEATHSIG,SIGTERM)!=0||getppid()!=parent)return 2;
    // Компиляция большой модели должна уступать CPU рабочим приложениям.
    if(setpriority(PRIO_PROCESS,0,10)!=0)std::perror("NPU: приоритет процесса");
    const int output=fcntl(STDOUT_FILENO,F_DUPFD_CLOEXEC,3);
    protocol=output>=0?fdopen(output,"w"):nullptr;
    if(!protocol||dup2(STDERR_FILENO,STDOUT_FILENO)<0)return 2;
    const auto args=app.arguments();
    const int at=args.indexOf(QStringLiteral("--model"));
    const QString model=at>=0&&at+1<args.size()?args[at+1]:QString();
    const QString issue=diagnose(model);
    if(!issue.isEmpty()){reply(false,issue);return 1;}
    if(!args.contains(QStringLiteral("--serve"))){reply(true,QStringLiteral("Нативный OpenVINO видит NPU; устройство и модель доступны. При запуске будет выполнено пробное распознавание. Python не используется."));return 0;}
    try {
        const QString cache=QDir::home().filePath(QStringLiteral(".cache/whisper-dictate/npu-native"));
        if(!QDir().mkpath(cache))throw std::runtime_error("Не удалось создать каталог кэша NPU");
        ov::genai::WhisperPipeline pipeline(model.toStdString(),"NPU",ov::cache_dir(cache.toStdString()));
        auto config=pipeline.get_generation_config();config.language="<|ru|>";config.task="transcribe";
        pipeline.generate(std::vector<float>(16000,0.0f),config);
        reply(true);
        std::string line;
        while(std::getline(std::cin,line)) {
            const auto object=QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
            const auto size=object.value("sampleBytes");const qint64 bytes=size.toInteger(-1);
            if(!size.isDouble()||bytes<0||bytes>256*1024*1024||bytes%qint64(sizeof(float))||size.toDouble()!=double(bytes))throw std::runtime_error("Неверный размер PCM в запросе NPU");
            std::vector<float> pcm(size_t(bytes)/sizeof(float));
            if(!std::cin.read(reinterpret_cast<char *>(pcm.data()),bytes))throw std::runtime_error("Передача аудио на NPU прервалась");
            config.return_timestamps=object.value("timestamps").toBool();
            const auto result=pipeline.generate(pcm,config);
            QJsonArray segments;
            if(result.chunks) {
                for(const auto &chunk:*result.chunks) {
                    const double end=chunk.end_ts<0?pcm.size()/16000.0:chunk.end_ts;
                    segments.append(QJsonObject{{"start",double(chunk.start_ts)},
                                                {"end",end},{"text",QString::fromStdString(chunk.text)}});
                }
            }
            QStringList lines;for(const auto &text:result.texts)lines<<QString::fromStdString(text);
            reply(true,QString(),lines.join(QLatin1Char('\n')),segments);
        }
    }catch(const std::exception &e){reply(false,QStringLiteral("NPU не смог выполнить модель. Проверьте совместимость OpenVINO/драйвера, попробуйте Whisper tiny/small или выберите GPU.\n")+QString::fromUtf8(e.what()));return 1;}
    return 0;
}
