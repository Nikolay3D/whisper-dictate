// Проверка настроек NPU без реального OpenVINO: подменённое окружение и его отсутствие.
#include "../npu-settings-widget.h"
#include "../npu-engine.h"
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QLineEdit>
#include <QPushButton>
#include <QTextEdit>
#include <QTemporaryDir>
#include <QSettings>
#include <QFile>
#include <QFileInfo>
#include <QEventLoop>
#include <QTimer>
#include <cstdio>

static bool writeFakeNative(const QString &envDir)
{
    const QString bin=QDir(envDir).filePath(QStringLiteral("bin"));
    if(!QDir().mkpath(bin))return false;
    QFile marker(QDir(envDir).filePath(QStringLiteral("runtime/lib/intel64/libopenvino_genai.so")));
    QDir().mkpath(QFileInfo(marker).absolutePath());
    if(!marker.open(QIODevice::WriteOnly))return false;marker.write("fixture");marker.close();
    QFile fake(QDir(bin).filePath(QStringLiteral("helper")));
    qputenv("WHISPER_NPU_HELPER",fake.fileName().toUtf8());
    if(!fake.open(QIODevice::WriteOnly))return false;
    fake.write("#!/bin/sh\nprintf '%s\\n' '{\"ok\":true,\"message\":\"NPU ready\"}'\n");fake.close();
    fake.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner);
    return fake.permissions().testFlag(QFile::ExeOwner);
}

int main(int argc,char **argv)
{
    QTemporaryDir dir;if(!dir.isValid())return 1;
    // Изолируем настройки и путь окружения от пользовательской конфигурации.
    if(!QDir().mkpath(dir.filePath(QStringLiteral("config"))))return 1;
    qputenv("XDG_CONFIG_HOME",dir.filePath(QStringLiteral("config")).toUtf8());
    const QString defaultEnv=dir.filePath(QStringLiteral("default-npu-env"));
    qputenv("WHISPER_NPU_ENV",defaultEnv.toUtf8());
    QApplication app(argc,argv);
    NpuSettingsWidget widget;
    if(widget.backend()!=QStringLiteral("auto"))return 2;
    auto *backend=widget.findChild<QComboBox *>(QStringLiteral("recognizerBackend"));
    auto *env=widget.findChild<QLineEdit *>(QStringLiteral("npuEnv"));
    auto *model=widget.findChild<QLineEdit *>(QStringLiteral("npuModelPath"));
    auto *report=widget.findChild<QTextEdit *>(QStringLiteral("npuReport"));
    auto *prepare=widget.findChild<QPushButton *>(QStringLiteral("prepareNpu"));
    if(!backend||!env||!model||!report||!prepare)return 3;
    // Скрипт подготовки окружения встроен в бинарник и извлекается целиком.
    const QString script=npuEnvScriptPath();
    if(script.isEmpty()||!QFileInfo(script).isFile())return 11;
    QFile scriptFile(script);
    if(!scriptFile.open(QIODevice::ReadOnly)||!scriptFile.readAll().contains("Автономное окружение"))return 12;
    if(env->text()!=defaultEnv){std::fprintf(stderr,"env=[%s]\n",env->text().toUtf8().constData());return 4;}
    backend->setCurrentIndex(1);
    const QString envDir=dir.filePath(QStringLiteral("npu-env"));
    if(!writeFakeNative(envDir))return 5;
    env->setText(envDir);model->setText(dir.path());
    bool ok=false;QEventLoop loop;
    QObject::connect(&widget,&NpuSettingsWidget::checkFinished,&loop,[&](bool value){ok=value;loop.quit();});
    QTimer::singleShot(0,&loop,[&](){widget.check();});
    QTimer::singleShot(5000,&loop,&QEventLoop::quit);loop.exec();
    if(!ok||!widget.verified()||widget.checking()||!report->toPlainText().contains(QStringLiteral("NPU ready")))return 6;
    model->setText(dir.filePath(QStringLiteral("other")));if(widget.verified())return 7;
    env->setText(dir.filePath(QStringLiteral("missing-env")));ok=true;
    QTimer::singleShot(0,&loop,[&](){widget.check();});
    QTimer::singleShot(5000,&loop,&QEventLoop::quit);loop.exec();
    if(ok||widget.verified()||widget.checking())return 8;
    if(!report->toPlainText().contains(QStringLiteral("Окружение NPU не подготовлено")))return 9;
    // Без выбранной директории подготовка не запускается и сразу сообщает причину.
    ok=true;env->clear();
    QObject::connect(&widget,&NpuSettingsWidget::checkFinished,&loop,[&](bool value){ok=value;loop.quit();});
    QTimer::singleShot(0,&loop,[&](){widget.prepare();});
    QTimer::singleShot(5000,&loop,&QEventLoop::quit);loop.exec();
    if(ok||widget.preparing())return 10;
    return 0;
}
