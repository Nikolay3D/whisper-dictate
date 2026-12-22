// Проверяем видимый итог, отдельный полный отчёт, копирование и сброс проверки.
#include "../npu-settings-widget.h"
#include "../npu-engine.h"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

static bool fixture(const QString &envDir,bool ok,const QString &message)
{
    const QString bin=QDir(envDir).filePath(QStringLiteral("bin"));
    if(!QDir().mkpath(bin))return false;
    QFile marker(QDir(envDir).filePath(QStringLiteral("runtime/lib/intel64/libopenvino_genai.so")));
    QDir().mkpath(QFileInfo(marker).absolutePath());
    if(!marker.open(QIODevice::WriteOnly))return false;
    marker.write("fixture");marker.close();
    QFile helper(QDir(bin).filePath(QStringLiteral("helper")));
    if(!helper.open(QIODevice::WriteOnly))return false;
    const auto json=QJsonDocument(QJsonObject{{"ok",ok},{"message",message}}).toJson(QJsonDocument::Compact);
    helper.write("#!/bin/sh\nsleep 0.1\ncat <<'REPORT'\n"+json+"\nREPORT\n");helper.close();
    helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner);
    qputenv("WHISPER_NPU_HELPER",helper.fileName().toUtf8());
    return helper.permissions().testFlag(QFile::ExeOwner);
}

int main(int argc,char **argv)
{
    QTemporaryDir dir;if(!dir.isValid())return 1;
    if(!QDir().mkpath(dir.filePath(QStringLiteral("config"))))return 1;
    qputenv("XDG_CONFIG_HOME",dir.filePath(QStringLiteral("config")).toUtf8());
    const QString defaultEnv=dir.filePath(QStringLiteral("default-npu-env"));
    qputenv("WHISPER_NPU_ENV",defaultEnv.toUtf8());
    QApplication app(argc,argv);
    NpuSettingsWidget widget;
    auto *backend=widget.findChild<QComboBox *>(QStringLiteral("recognizerBackend"));
    auto *env=widget.findChild<QLineEdit *>(QStringLiteral("npuEnv"));
    auto *model=widget.findChild<QLineEdit *>(QStringLiteral("npuModelPath"));
    auto *report=widget.findChild<QPlainTextEdit *>(QStringLiteral("npuReport"));
    auto *prepare=widget.findChild<QPushButton *>(QStringLiteral("prepareNpu"));
    auto *check=widget.findChild<QPushButton *>(QStringLiteral("checkNpu"));
    auto *title=widget.findChild<QLabel *>(QStringLiteral("npuStatusTitle"));
    auto *advanced=widget.findChild<QToolButton *>(QStringLiteral("npuAdvanced"));
    auto *details=widget.findChild<QPushButton *>(QStringLiteral("npuDetails"));
    auto *copy=widget.findChild<QPushButton *>(QStringLiteral("copyNpuReport"));
    if(!backend||!env||!model||!report||!prepare||!check||!title||!advanced||!details||!copy)return 2;
    if(widget.backend()!=QStringLiteral("gpu")||env->text()!=defaultEnv)return 3;
    QFile script(npuEnvScriptPath());if(!script.open(QIODevice::ReadOnly)||!script.readAll().contains("Автономное окружение"))return 4;
    backend->setCurrentIndex(backend->findData(QStringLiteral("npu")));widget.resize(640,380);widget.show();app.processEvents();
    if(advanced->isChecked()||env->isVisible()||report->isVisible())return 5;
    const QString envDir=dir.filePath(QStringLiteral("npu-env"));
    const QString modelDir=dir.filePath(QStringLiteral("whisper-large-v3-turbo-int8-ov"));QDir().mkpath(modelDir);
    const QString success=QStringLiteral("NPU ready\n\nУстройство: Intel NPU\nДоступ: разрешён\nБиблиотеки: OpenVINO GenAI\nМодель: whisper-large-v3-turbo-int8-ov\nРусский язык: доступен\n\nПервый запуск подготовит модель.\nПоследняя строка полного отчёта.");
    if(!fixture(envDir,true,success))return 6;
    env->setText(envDir);model->setText(modelDir);
    bool busyUsable=false;
    auto runCheck=[&](bool &ok){
        QEventLoop loop;bool answered=false;
        QObject::connect(&widget,&NpuSettingsWidget::checkFinished,&loop,[&](bool value){answered=true;ok=value;loop.quit();});
        QTimer::singleShot(0,&loop,[&](){widget.check();if(widget.checking())busyUsable=!backend->isEnabled()&&!check->isEnabled()&&details->isEnabled();});
        QTimer::singleShot(5000,&loop,&QEventLoop::quit);loop.exec();return answered;
    };
    bool ok=false;
    if(!runCheck(ok)||!ok||!widget.verified()||widget.checking()||!busyUsable)return 7;
    if(title->text()!=QStringLiteral("Проверка пройдена")||report->toPlainText()!=success||report->isVisible()||env->isVisible())return 8;
    auto *viewer=qobject_cast<QDialog *>(report->window());
    if(!viewer||viewer==widget.window()||viewer->minimumWidth()<520||viewer->minimumHeight()<320)return 9;
    const QString screenshots=qEnvironmentVariable("WHISPER_UI_SCREENSHOT_DIR");
    auto capture=[&](QWidget *window,const QString &name){
        if(screenshots.isEmpty())return;
        QDir().mkpath(screenshots);app.processEvents();window->grab().save(QDir(screenshots).filePath(name));
    };
    capture(&widget,QStringLiteral("npu-ready.png"));
    if(!screenshots.isEmpty()) {
        const QPalette original=app.palette();QPalette dark=original;
        dark.setColor(QPalette::Window,QColor(35,38,41));dark.setColor(QPalette::WindowText,Qt::white);
        dark.setColor(QPalette::Base,QColor(27,30,32));dark.setColor(QPalette::Text,Qt::white);
        dark.setColor(QPalette::Button,QColor(49,54,59));dark.setColor(QPalette::ButtonText,Qt::white);
        app.setPalette(dark);capture(&widget,QStringLiteral("npu-ready-dark.png"));app.setPalette(original);
    }
    details->click();app.processEvents();
    if(!viewer->isVisible()||!report->isVisible())return 10;
    capture(viewer,QStringLiteral("npu-report.png"));
    copy->click();if(QApplication::clipboard()->text()!=success)return 11;
    model->setText(dir.path());app.processEvents();
    if(widget.verified()||viewer->isVisible()||title->text()==QStringLiteral("Проверка пройдена"))return 12;
    const QString failure=QStringLiteral("Нет доступа к NPU.\n\nsudo usermod -aG render \"$USER\"\nПоследняя строка <подробности>.");
    if(!fixture(envDir,false,failure))return 13;
    if(!runCheck(ok)||ok||widget.verified()||report->toPlainText()!=failure)return 14;
    if(title->text()!=QStringLiteral("NPU пока недоступен"))return 15;
    details->click();copy->click();if(QApplication::clipboard()->text()!=failure)return 16;
    viewer->hide();env->setText(dir.filePath(QStringLiteral("missing-env")));
    if(!runCheck(ok)||ok||widget.verified()||!advanced->isChecked()||!prepare->isVisible())return 17;
    if(!report->toPlainText().contains(QStringLiteral("Окружение NPU не подготовлено")))return 18;
    widget.adjustSize();capture(&widget,QStringLiteral("npu-needs-setup.png"));
    env->clear();
    QEventLoop loop;bool answered=false;ok=true;
    QObject::connect(&widget,&NpuSettingsWidget::checkFinished,&loop,[&](bool value){answered=true;ok=value;loop.quit();});
    QTimer::singleShot(0,&loop,[&](){widget.prepare();});QTimer::singleShot(5000,&loop,&QEventLoop::quit);loop.exec();
    if(!answered||ok||widget.preparing())return 19;
    return 0;
}
