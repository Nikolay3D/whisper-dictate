#pragma once

#include <QProcess>
#include <QJsonObject>
#include <QJsonArray>
#include <QStringList>
#include <vector>

// Нативные библиотеки OpenVINO GenAI; интерпретатор Python не нужен.
QString defaultNpuEnv();
QString gigaamModelPath();
bool gigaamInstalled(const QString &device);
bool npuNativeRuntimeReady(const QString &envDir);
void configureNpuProcess(QProcess &process,const QString &envDir);
// Директория окружения по старому сохранённому пути к интерпретатору;
// пустая строка, если такой директории нет.
QString npuEnvFromPythonPath(const QString &python);
// Извлечённый из ресурсов helper подготовки окружения (whisper-npu-env).
QString npuEnvScriptPath();

// Запускается только в worker; диагностику GUI выполняет отдельный QProcess.
class NpuEngine
{
public:
    ~NpuEngine();
    static QString helperPath();
    static QString envError(const QString &envDir);
    bool load(const QString &envDir,const QString &model,QString &error);
    bool loadGigaam(const QString &model,const QString &device,QString &error);
    bool decode(const std::vector<float> &samples,QStringList &lines,QString &error,QJsonArray *segments=nullptr);
private:
    bool receive(QJsonObject &message,int timeout,QString &error);
    QString m_engineName=QStringLiteral("OpenVINO NPU");
    QProcess m_process;
    QByteArray m_buffer,m_stderr;
};
