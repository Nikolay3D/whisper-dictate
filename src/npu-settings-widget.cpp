#include "npu-settings-widget.h"
#include "npu-engine.h"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSettings>
#include <QTextEdit>
#include <QVBoxLayout>

static QString absolutePath(QString path)
{
    path=path.trimmed();
    if(path.startsWith(QStringLiteral("~/")))path=QDir::homePath()+path.mid(1);
    return QDir::isAbsolutePath(path)?QDir::cleanPath(path):QString();
}

// Прежняя настройка хранила путь к интерпретатору; теперь хранится директория.
static QString storedEnv(const QSettings &settings)
{
    const QString env=settings.value(QStringLiteral("npuEnv")).toString();
    if(!env.isEmpty())return env;
    const QString migrated=npuEnvFromPythonPath(settings.value(QStringLiteral("npuPython")).toString());
    return migrated.isEmpty()?defaultNpuEnv():migrated;
}

NpuSettingsWidget::NpuSettingsWidget(QWidget *parent):QWidget(parent)
{
    QSettings settings(QStringLiteral("whisper-dictate"),QStringLiteral("whisper-hotkeyd"));
    auto *layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);
    m_backend=new QComboBox(this);m_backend->setObjectName(QStringLiteral("recognizerBackend"));
    m_backend->addItem(QStringLiteral("GPU автоматически, CPU при ошибке"),QStringLiteral("auto"));
    m_backend->addItem(QStringLiteral("Intel NPU — OpenVINO"),QStringLiteral("npu"));
    m_backend->setCurrentIndex(settings.value(QStringLiteral("recognizerBackend"),QStringLiteral("auto"))==QStringLiteral("npu")?1:0);
    auto *form=new QFormLayout();form->addRow(QStringLiteral("Распознавание:"),m_backend);layout->addLayout(form);
    m_options=new QWidget(this);auto *options=new QVBoxLayout(m_options);options->setContentsMargins(0,0,0,0);
    auto *hint=new QLabel(QStringLiteral("NPU использует отдельную модель OpenVINO и нативные библиотеки OpenVINO GenAI на C++. Python не нужен. Обработка пауз сохраняется, подсказка с кодовыми терминами в этом режиме не используется. Первый запуск компилирует модель и может занять несколько минут."),this);
    hint->setWordWrap(true);options->addWidget(hint);
    auto *paths=new QFormLayout();
    m_env=new QLineEdit(storedEnv(settings),this);
    m_env->setObjectName(QStringLiteral("npuEnv"));
    m_model=new QLineEdit(settings.value(QStringLiteral("npuModelPath"),QString()).toString(),this);
    m_model->setObjectName(QStringLiteral("npuModelPath"));
    for(const auto &entry:{qMakePair(m_env,QStringLiteral("Окружение NPU:")),qMakePair(m_model,QStringLiteral("Папка модели:"))}) {
        auto *row=new QWidget(this);auto *pick=new QHBoxLayout(row);pick->setContentsMargins(0,0,0,0);
        auto *browse=new QPushButton(QStringLiteral("Обзор…"),row);pick->addWidget(entry.first,1);pick->addWidget(browse);paths->addRow(entry.second,row);
        connect(browse,&QPushButton::clicked,this,[this,edit=entry.first](){
            const QString path=edit==m_env?QFileDialog::getExistingDirectory(this,QStringLiteral("Директория окружения NPU"),edit->text()):
                QFileDialog::getExistingDirectory(this,QStringLiteral("Модель OpenVINO Whisper"),edit->text());
            if(!path.isEmpty())edit->setText(path);
        });
        connect(entry.first,&QLineEdit::textChanged,this,[this](){m_verified=false;m_report->setPlainText(QStringLiteral("Параметры изменены. Проверьте NPU перед сохранением."));});
    }
    options->addLayout(paths);
    auto *actions=new QHBoxLayout();
    m_prepare=new QPushButton(QStringLiteral("Подготовить окружение"),this);m_prepare->setObjectName(QStringLiteral("prepareNpu"));
    m_check=new QPushButton(QStringLiteral("Проверить NPU"),this);m_check->setObjectName(QStringLiteral("checkNpu"));
    actions->addWidget(m_prepare);actions->addWidget(m_check);options->addLayout(actions);
    m_report=new QTextEdit(this);m_report->setObjectName(QStringLiteral("npuReport"));m_report->setReadOnly(true);m_report->setMinimumHeight(145);m_report->setMaximumHeight(220);
    m_report->setPlainText(QStringLiteral("«Подготовить окружение» создаст отдельную папку с нативными библиотеками OpenVINO GenAI (около 320 МБ, нужна сеть). «Проверить NPU» покажет недостающие компоненты и команды для исправления."));
    options->addWidget(m_report);layout->addWidget(m_options);m_options->setVisible(backend()==QStringLiteral("npu"));
    connect(m_backend,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](){m_verified=false;m_options->setVisible(backend()==QStringLiteral("npu"));emit backendChanged(backend()==QStringLiteral("npu"));});
    connect(m_check,&QPushButton::clicked,this,&NpuSettingsWidget::check);
    connect(m_prepare,&QPushButton::clicked,this,&NpuSettingsWidget::prepare);
    m_timeout.setSingleShot(true);
    connect(&m_timeout,&QTimer::timeout,this,[this](){m_probe.kill();finish(false,QStringLiteral("Проверка NPU не ответила за 60 секунд. Проверьте окружение NPU и совместимость OpenVINO с драйвером. Повторите проверку."));});
    connect(&m_probe,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){if(e==QProcess::FailedToStart)finish(false,NpuEngine::envError(envPath()));});
    connect(&m_probe,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int,QProcess::ExitStatus status){
        if(!m_checking)return;
        QJsonParseError parse;const auto doc=QJsonDocument::fromJson(m_probe.readAllStandardOutput().trimmed(),&parse);
        if(status!=QProcess::NormalExit||parse.error!=QJsonParseError::NoError||!doc.isObject()||!doc.object().value("ok").isBool()||!doc.object().value("message").isString()) {
            finish(false,QStringLiteral("Проверка OpenVINO завершилась аварийно или вернула неверный ответ. Проверьте окружение NPU, OpenVINO и NPU-драйвер.\n")+QString::fromUtf8(m_probe.readAllStandardError().right(8192)));return;
        }
        const auto report=doc.object();finish(report.value("ok").toBool(),report.value("message").toString());
    });
    m_setupTimeout.setSingleShot(true);
    connect(&m_setupTimeout,&QTimer::timeout,this,[this](){m_setup.kill();finishPrepare(false,QStringLiteral("Подготовка окружения заняла слишком много времени и остановлена. Проверьте сеть и свободное место, затем повторите."));});
    auto append=[](QTextEdit *report,const QByteArray &bytes){
        QString text=QString::fromUtf8(bytes).trimmed();
        if(text.isEmpty())return;
        if(report->toPlainText().size()>20000) {
            // Долгая установка не должна раздувать отчёт и память.
            QString kept=report->toPlainText().right(12000);
            report->setPlainText(kept);
        }
        report->append(text);
    };
    connect(&m_setup,&QProcess::readyReadStandardOutput,this,[this,append](){append(m_report,m_setup.readAllStandardOutput());});
    connect(&m_setup,&QProcess::readyReadStandardError,this,[this,append](){append(m_report,m_setup.readAllStandardError());});
    connect(&m_setup,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){if(e==QProcess::FailedToStart)finishPrepare(false,QStringLiteral("Не удалось запустить подготовку окружения: нужен /bin/bash и curl."));});
    connect(&m_setup,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
        if(!m_preparing)return;
        const QString tail=QString::fromUtf8(m_setup.readAllStandardOutput()+m_setup.readAllStandardError()).trimmed();
        if(status==QProcess::NormalExit&&code==0) {
            m_verified=false;finishPrepare(true,QStringLiteral("Окружение подготовлено.\n%1").arg(envPath()));
            check();
        } else finishPrepare(false,QStringLiteral("Окружение не подготовлено (код %1). Проверьте сеть, свободное место и вывод выше.\n%2").arg(code).arg(tail));
    });
}

QString NpuSettingsWidget::backend()const{return m_backend->currentData().toString();}
QString NpuSettingsWidget::modelPath()const{return absolutePath(m_model->text());}
QString NpuSettingsWidget::envPath()const{return absolutePath(m_env->text());}

NpuSettingsWidget::~NpuSettingsWidget()
{
    m_checking=false;m_preparing=false;
    for(QProcess *process:{&m_probe,&m_setup})
        if(process->state()!=QProcess::NotRunning){process->kill();process->waitForFinished(1000);}
}

void NpuSettingsWidget::check()
{
    if(m_checking||m_preparing||m_probe.state()!=QProcess::NotRunning)return;
    const QString env=envPath();
    if(env.isEmpty()){finish(false,QStringLiteral("Укажите абсолютный путь к директории окружения NPU.\n")+NpuEngine::envError(m_env->text()));return;}
    if(!npuNativeRuntimeReady(env)){finish(false,NpuEngine::envError(env));return;}
    const QString helper=NpuEngine::helperPath();
    if(helper.isEmpty()){finish(false,QStringLiteral("Не найден whisper-npu-native. Соберите и установите нативный helper с C++ SDK OpenVINO GenAI."));return;}
    m_verified=false;m_checking=true;m_options->setEnabled(false);m_backend->setEnabled(false);
    m_report->setPlainText(QStringLiteral("Проверяю устройство, драйвер, права, OpenVINO и модель…"));emit checkingChanged(true);
    configureNpuProcess(m_probe,env);
    m_timeout.start(60000);m_probe.start(helper,{QStringLiteral("--check"),QStringLiteral("--model"),modelPath()});
}

void NpuSettingsWidget::prepare()
{
    if(m_checking||m_preparing||m_setup.state()!=QProcess::NotRunning||m_probe.state()!=QProcess::NotRunning)return;
    const QString env=envPath();
    if(env.isEmpty()){finishPrepare(false,QStringLiteral("Укажите абсолютный путь к директории окружения NPU."));return;}
    const QString script=npuEnvScriptPath();
    if(script.isEmpty()){finishPrepare(false,QStringLiteral("Не удалось извлечь helper подготовки окружения. Проверьте свободное место и права на /tmp."));return;}
    m_verified=false;m_preparing=true;m_options->setEnabled(false);m_backend->setEnabled(false);
    m_report->setPlainText(QStringLiteral("Подготавливаю автономное окружение …\n%1\nСкачивается около 130 МБ; Python не устанавливается. Это может занять несколько минут.").arg(env));
    emit checkingChanged(true);
    m_setupTimeout.start(3600000);
    m_setup.start(QStringLiteral("/bin/bash"),{script,QStringLiteral("install"),QStringLiteral("--env"),env});
}

void NpuSettingsWidget::finish(bool ok,const QString &message)
{
    m_timeout.stop();m_checking=false;m_verified=ok;m_options->setEnabled(true);m_backend->setEnabled(true);
    m_report->setPlainText((ok?QStringLiteral("Проверка пройдена.\n\n"):QStringLiteral("NPU пока недоступен.\n\n"))+message);
    emit checkingChanged(false);emit checkFinished(ok);
}

void NpuSettingsWidget::finishPrepare(bool ok,const QString &message)
{
    m_setupTimeout.stop();m_preparing=false;m_options->setEnabled(true);m_backend->setEnabled(true);
    m_report->setPlainText(message);
    emit checkingChanged(false);
    if(!ok)emit checkFinished(false);
}
