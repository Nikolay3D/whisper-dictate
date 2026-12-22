#include "npu-settings-widget.h"
#include "npu-engine.h"

#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QSignalBlocker>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

static QString absolutePath(QString path)
{
    path=path.trimmed();
    if(path.startsWith(QStringLiteral("~/")))path=QDir::homePath()+path.mid(1);
    return QDir::isAbsolutePath(path)?QDir::cleanPath(path):QString();
}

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
    auto *layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(12);layout->setAlignment(Qt::AlignTop);
    m_backend=new QComboBox(this);m_backend->setObjectName(QStringLiteral("recognizerBackend"));
    m_backend->addItem(QStringLiteral("Intel NPU"),QStringLiteral("npu"));
    m_backend->addItem(QStringLiteral("GPU"),QStringLiteral("gpu"));
    m_backend->addItem(QStringLiteral("CPU"),QStringLiteral("cpu"));
    const QString savedBackend=settings.value(QStringLiteral("recognizerBackend"),QStringLiteral("auto")).toString();
    const QString device=savedBackend.startsWith(QStringLiteral("gigaam-"))?savedBackend.mid(7):savedBackend;
    m_backend->setCurrentIndex(device==QStringLiteral("auto")?1:qMax(0,m_backend->findData(device)));
    auto *form=new QFormLayout();form->addRow(QStringLiteral("Устройство:"),m_backend);layout->addLayout(form);
    m_options=new QWidget(this);auto *options=new QVBoxLayout(m_options);options->setContentsMargins(0,0,0,0);options->setSpacing(12);options->setAlignment(Qt::AlignTop);

    m_env=new QLineEdit(storedEnv(settings),this);m_env->setObjectName(QStringLiteral("npuEnv"));
    m_model=new QLineEdit(settings.value(QStringLiteral("npuModelPath"),QString()).toString(),this);m_model->setObjectName(QStringLiteral("npuModelPath"));
    auto *modelRow=new QHBoxLayout();
    auto *modelLabel=new QLabel(QStringLiteral("Модель:"),this);modelRow->addWidget(modelLabel);
    m_gigaamSelected=savedBackend==QStringLiteral("gigaam-npu")&&gigaamInstalled(QStringLiteral("npu"));
    m_models=new QComboBox(this);
    m_models->setObjectName(QStringLiteral("npuModels"));
    auto *models=m_models;
    modelRow->addWidget(models,1);
    auto refreshModels=[this,models](){
        const QSignalBlocker blocker(models);
        models->clear();
        if(gigaamInstalled(QStringLiteral("npu")))
            models->addItem(QStringLiteral("GigaAM v4 RNN-T (энкодер NPU, декодер CPU)"),gigaamModelPath());
        const QDir root(QDir::home().filePath(QStringLiteral(".local/share/whisper/models")));
        for(const auto &name:root.entryList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name)) {
            const QString path=root.filePath(name);
            if(QFileInfo::exists(path+QStringLiteral("/openvino_encoder_model.xml"))&&
               QFileInfo::exists(path+QStringLiteral("/openvino_decoder_model.xml")))
                models->addItem(name,path);
        }
        const QString path=modelPath();
        if(models->findData(path)<0)models->insertItem(0,path.isEmpty()?QStringLiteral("Не выбрана"):QDir(path).dirName(),path);
        const QString selected=m_gigaamSelected?gigaamModelPath():path;
        models->setCurrentIndex(models->findData(selected));
        models->setToolTip(selected);
    };
    connect(m_model,&QLineEdit::textChanged,this,refreshModels);
    refreshModels();
    m_chooseModel=new QPushButton(QStringLiteral("Выбрать…"),this);m_chooseModel->setObjectName(QStringLiteral("chooseNpuModel"));modelRow->addWidget(m_chooseModel);options->addLayout(modelRow);
    auto *hint=new QLabel(QStringLiteral("Первый запуск модели может занять несколько минут. Затем используется сохранённый кэш."),this);
    hint->setWordWrap(true);options->addWidget(hint);

    auto *card=new QFrame(this);card->setFrameShape(QFrame::StyledPanel);card->setObjectName(QStringLiteral("npuStatusCard"));
    auto *cardLayout=new QVBoxLayout(card);cardLayout->setContentsMargins(16,16,16,14);cardLayout->setSpacing(12);
    auto *status=new QHBoxLayout();status->setSpacing(12);status->setAlignment(Qt::AlignTop);
    m_icon=new QLabel(card);m_icon->setFixedSize(24,24);status->addWidget(m_icon);
    auto *words=new QVBoxLayout();words->setSpacing(6);
    m_title=new QLabel(card);m_title->setObjectName(QStringLiteral("npuStatusTitle"));m_title->setWordWrap(true);m_title->setTextFormat(Qt::PlainText);
    QFont titleFont=m_title->font();titleFont.setBold(true);titleFont.setPointSizeF(titleFont.pointSizeF()+1);m_title->setFont(titleFont);
    m_description=new QLabel(card);m_description->setObjectName(QStringLiteral("npuStatusDescription"));m_description->setWordWrap(true);m_description->setTextFormat(Qt::PlainText);
    m_description->setTextInteractionFlags(Qt::TextSelectableByMouse);
    words->addWidget(m_title);words->addWidget(m_description);status->addLayout(words,1);cardLayout->addLayout(status);
    m_progress=new QProgressBar(card);m_progress->setRange(0,0);m_progress->setTextVisible(false);m_progress->setFixedHeight(5);m_progress->hide();cardLayout->addWidget(m_progress);
    auto *actions=new QHBoxLayout();
    m_check=new QPushButton(QStringLiteral("Проверить NPU"),card);m_check->setObjectName(QStringLiteral("checkNpu"));actions->addWidget(m_check);
    m_detailsButton=new QPushButton(QStringLiteral("Подробный отчёт…"),card);m_detailsButton->setObjectName(QStringLiteral("npuDetails"));m_detailsButton->setFlat(true);m_detailsButton->hide();actions->addWidget(m_detailsButton);actions->addStretch();cardLayout->addLayout(actions);
    options->addWidget(card);

    m_detailsDialog=new QDialog(this);m_detailsDialog->setWindowTitle(QStringLiteral("Проверка NPU — подробный отчёт"));m_detailsDialog->setMinimumSize(520,320);m_detailsDialog->resize(760,480);
    auto *details=new QVBoxLayout(m_detailsDialog);details->setContentsMargins(18,18,18,18);details->setSpacing(12);
    auto *detailHint=new QLabel(QStringLiteral("Причины ошибок, команды исправления и сообщения установки."),m_detailsDialog);detailHint->setWordWrap(true);details->addWidget(detailHint);
    m_report=new QPlainTextEdit(m_detailsDialog);m_report->setObjectName(QStringLiteral("npuReport"));m_report->setReadOnly(true);m_report->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));details->addWidget(m_report,1);
    auto *detailButtons=new QDialogButtonBox(QDialogButtonBox::Close,m_detailsDialog);detailButtons->button(QDialogButtonBox::Close)->setText(QStringLiteral("Закрыть"));
    auto *copy=detailButtons->addButton(QStringLiteral("Скопировать отчёт"),QDialogButtonBox::ActionRole);copy->setObjectName(QStringLiteral("copyNpuReport"));details->addWidget(detailButtons);
    connect(copy,&QPushButton::clicked,this,[this](){QGuiApplication::clipboard()->setText(m_report->toPlainText());});
    connect(detailButtons,&QDialogButtonBox::rejected,m_detailsDialog,&QDialog::hide);
    connect(m_detailsButton,&QPushButton::clicked,this,&NpuSettingsWidget::showDetails);

    m_advancedToggle=new QToolButton(this);m_advancedToggle->setObjectName(QStringLiteral("npuAdvanced"));m_advancedToggle->setText(QStringLiteral("Дополнительно"));m_advancedToggle->setCheckable(true);m_advancedToggle->setArrowType(Qt::RightArrow);m_advancedToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);options->addWidget(m_advancedToggle,0,Qt::AlignLeft);
    m_advanced=new QWidget(this);m_advanced->setObjectName(QStringLiteral("npuAdvancedOptions"));auto *advanced=new QVBoxLayout(m_advanced);advanced->setContentsMargins(0,0,0,0);advanced->setSpacing(10);
    auto *paths=new QFormLayout();
    for(const auto &entry:{qMakePair(m_env,QStringLiteral("Библиотеки NPU:")),qMakePair(m_model,QStringLiteral("Путь модели:"))}) {
        auto *row=new QWidget(this);auto *pick=new QHBoxLayout(row);pick->setContentsMargins(0,0,0,0);
        auto *browse=new QPushButton(QStringLiteral("Обзор…"),row);pick->addWidget(entry.first,1);pick->addWidget(browse);paths->addRow(entry.second,row);
        connect(browse,&QPushButton::clicked,this,[this,edit=entry.first](){
            const QString path=QFileDialog::getExistingDirectory(this,edit==m_env?QStringLiteral("Библиотеки NPU"):QStringLiteral("Модель OpenVINO Whisper"),edit->text());
            if(!path.isEmpty())edit->setText(path);
        });
        // Отключаем также кнопки обзора во время проверки, сохраняя доступ к отчёту.
        connect(this,&NpuSettingsWidget::checkingChanged,browse,[browse](bool busy){browse->setEnabled(!busy);});
    }
    advanced->addLayout(paths);
    m_prepare=new QPushButton(QStringLiteral("Установить компоненты NPU"),this);m_prepare->setObjectName(QStringLiteral("prepareNpu"));advanced->addWidget(m_prepare,0,Qt::AlignLeft);
    auto *downloadHint=new QLabel(QStringLiteral("Загрузка около 130 МБ, на диске — около 320 МБ. Требуется интернет."),this);downloadHint->setWordWrap(true);advanced->addWidget(downloadHint);
    auto *limits=new QLabel(QStringLiteral("В режиме NPU подсказка с кодовыми терминами пока не используется."),this);limits->setWordWrap(true);advanced->addWidget(limits);
    m_advanced->hide();options->addWidget(m_advanced);
    connect(m_advancedToggle,&QToolButton::toggled,this,[this](bool open){m_advanced->setVisible(open);m_advancedToggle->setArrowType(open?Qt::DownArrow:Qt::RightArrow);});
    layout->addWidget(m_options);m_options->setVisible(backend()==QStringLiteral("npu"));

    auto changed=[this](){
        m_verified=false;
        m_report->clear();m_detailsButton->hide();m_detailsDialog->hide();
        setStatus(QStringLiteral("Проверьте NPU"),QStringLiteral("Проверка покажет, готовы ли устройство и модель к запуску."),QStyle::SP_MessageBoxInformation);
    };
    connect(m_env,&QLineEdit::textChanged,this,changed);connect(m_model,&QLineEdit::textChanged,this,changed);changed();
    auto updateModelControls=[this,card,hint](){
        card->setVisible(!m_gigaamSelected);
        m_chooseModel->setEnabled(!m_gigaamSelected);
        m_advancedToggle->setVisible(!m_gigaamSelected);
        m_advanced->setVisible(!m_gigaamSelected&&m_advancedToggle->isChecked());
        hint->setVisible(!m_gigaamSelected);
    };
    updateModelControls();
    connect(models,&QComboBox::activated,this,[this,models,changed,updateModelControls](int index){
        const QString path=models->itemData(index).toString();
        m_gigaamSelected=path==gigaamModelPath();
        if(!m_gigaamSelected)m_model->setText(path);
        models->setToolTip(path);
        changed();
        updateModelControls();
    });
    connect(m_chooseModel,&QPushButton::clicked,this,[this](){
        const QString path=QFileDialog::getExistingDirectory(this,QStringLiteral("Модель OpenVINO Whisper"),m_model->text());if(!path.isEmpty())m_model->setText(path);
    });
    connect(m_backend,qOverload<int>(&QComboBox::currentIndexChanged),this,[this,changed](){changed();m_options->setVisible(backend()==QStringLiteral("npu"));if(backend()!=QStringLiteral("npu"))m_detailsDialog->hide();emit backendChanged(backend()==QStringLiteral("npu"));});
    connect(m_check,&QPushButton::clicked,this,&NpuSettingsWidget::check);
    connect(m_prepare,&QPushButton::clicked,this,&NpuSettingsWidget::prepare);
    m_timeout.setSingleShot(true);
    connect(&m_timeout,&QTimer::timeout,this,[this](){m_probe.kill();finish(false,QStringLiteral("Проверка NPU не ответила за 60 секунд. Проверьте библиотеки NPU и совместимость OpenVINO с драйвером. Повторите проверку."));});
    connect(&m_probe,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){if(e==QProcess::FailedToStart)finish(false,NpuEngine::envError(envPath()));});
    connect(&m_probe,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int,QProcess::ExitStatus status){
        if(!m_checking)return;
        QJsonParseError parse;const auto doc=QJsonDocument::fromJson(m_probe.readAllStandardOutput().trimmed(),&parse);
        if(status!=QProcess::NormalExit||parse.error!=QJsonParseError::NoError||!doc.isObject()||!doc.object().value("ok").isBool()||!doc.object().value("message").isString()) {
            finish(false,QStringLiteral("Проверка OpenVINO завершилась аварийно или вернула неверный ответ. Проверьте библиотеки NPU и драйвер.\n")+QString::fromUtf8(m_probe.readAllStandardError().right(8192)));return;
        }
        const auto report=doc.object();finish(report.value("ok").toBool(),report.value("message").toString());
    });
    m_setupTimeout.setSingleShot(true);
    connect(&m_setupTimeout,&QTimer::timeout,this,[this](){m_setup.kill();finishPrepare(false,QStringLiteral("Установка заняла слишком много времени и остановлена. Проверьте сеть и свободное место, затем повторите."));});
    auto append=[this](const QByteArray &bytes){
        const QString text=QString::fromUtf8(bytes).trimmed();if(text.isEmpty())return;
        if(m_report->toPlainText().size()>20000)m_report->setPlainText(m_report->toPlainText().right(12000));
        m_report->appendPlainText(text);
    };
    connect(&m_setup,&QProcess::readyReadStandardOutput,this,[this,append](){append(m_setup.readAllStandardOutput());});
    connect(&m_setup,&QProcess::readyReadStandardError,this,[this,append](){append(m_setup.readAllStandardError());});
    connect(&m_setup,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){if(e==QProcess::FailedToStart)finishPrepare(false,QStringLiteral("Не удалось запустить установку: нужен /bin/bash и curl."));});
    connect(&m_setup,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this,append](int code,QProcess::ExitStatus status){
        if(!m_preparing)return;
        append(m_setup.readAllStandardOutput()+m_setup.readAllStandardError());
        if(status==QProcess::NormalExit&&code==0){finishPrepare(true,QStringLiteral("Компоненты NPU установлены."));check();}
        else finishPrepare(false,QStringLiteral("Компоненты NPU не установлены (код %1). Проверьте сеть, свободное место и подробный отчёт.").arg(code));
    });
}

QString NpuSettingsWidget::backend()const{return m_backend->currentData().toString();}
QString NpuSettingsWidget::modelPath()const{return absolutePath(m_model->text());}
QString NpuSettingsWidget::envPath()const{return absolutePath(m_env->text());}

NpuSettingsWidget::~NpuSettingsWidget()
{
    m_checking=false;m_preparing=false;
    for(QProcess *process:{&m_probe,&m_setup})if(process->state()!=QProcess::NotRunning){process->kill();process->waitForFinished(1000);}
}

void NpuSettingsWidget::setStatus(const QString &title,const QString &description,int icon,bool busy)
{
    m_title->setText(title);m_description->setText(description);
    m_icon->setPixmap(style()->standardIcon(static_cast<QStyle::StandardPixmap>(icon)).pixmap(24,24));
    m_progress->setVisible(busy);m_check->setText(m_checking?QStringLiteral("Проверяю…"):QStringLiteral("Проверить NPU"));
}

void NpuSettingsWidget::setBusy(bool busy)
{
    const QList<QWidget *> fields{m_backend,m_models,m_model,m_env,m_chooseModel,m_check,m_prepare};
    for(QWidget *field:fields)field->setEnabled(!busy);
}

void NpuSettingsWidget::showDetails()
{
    m_detailsDialog->show();m_detailsDialog->raise();m_detailsDialog->activateWindow();
}

void NpuSettingsWidget::check()
{
    if(m_checking||m_preparing||m_probe.state()!=QProcess::NotRunning)return;
    const QString env=envPath();
    if(env.isEmpty()){finish(false,QStringLiteral("Укажите абсолютный путь к директории библиотек NPU.\n")+NpuEngine::envError(m_env->text()));return;}
    if(!npuNativeRuntimeReady(env)){finish(false,NpuEngine::envError(env));return;}
    const QString helper=NpuEngine::helperPath();
    if(helper.isEmpty()){finish(false,QStringLiteral("Не найден whisper-npu-native. Соберите и установите модуль с C++ SDK OpenVINO GenAI."));return;}
    m_verified=false;m_checking=true;setBusy(true);
    m_report->setPlainText(QStringLiteral("Проверяю устройство, драйвер, права, библиотеки и модель…"));m_detailsButton->show();
    setStatus(QStringLiteral("Проверяю NPU…"),QStringLiteral("Обычно это занимает несколько секунд. Настройки пока не меняются."),QStyle::SP_MessageBoxInformation,true);
    emit checkingChanged(true);configureNpuProcess(m_probe,env);
    m_timeout.start(60000);m_probe.start(helper,{QStringLiteral("--check"),QStringLiteral("--model"),modelPath()});
}

void NpuSettingsWidget::prepare()
{
    if(m_checking||m_preparing||m_setup.state()!=QProcess::NotRunning||m_probe.state()!=QProcess::NotRunning)return;
    const QString env=envPath();
    if(env.isEmpty()){finishPrepare(false,QStringLiteral("Укажите абсолютный путь к директории библиотек NPU."));return;}
    const QString script=npuEnvScriptPath();
    if(script.isEmpty()){finishPrepare(false,QStringLiteral("Не удалось извлечь программу установки. Проверьте свободное место и права на /tmp."));return;}
    m_verified=false;m_preparing=true;setBusy(true);
    m_report->setPlainText(QStringLiteral("Установка компонентов NPU\n%1\nЗагрузка около 130 МБ; Python не устанавливается.").arg(env));m_detailsButton->show();
    setStatus(QStringLiteral("Устанавливаю компоненты NPU…"),QStringLiteral("Это может занять несколько минут. Ход установки доступен в подробном отчёте."),QStyle::SP_MessageBoxInformation,true);
    emit checkingChanged(true);m_setupTimeout.start(3600000);
    m_setup.start(QStringLiteral("/bin/bash"),{script,QStringLiteral("install"),QStringLiteral("--env"),env});
}

void NpuSettingsWidget::finish(bool ok,const QString &message)
{
    m_timeout.stop();m_checking=false;m_verified=ok;setBusy(false);
    m_report->setPlainText(message);m_detailsButton->show();
    QString description=QStringLiteral("Посмотрите подробный отчёт: в нём указаны причина и шаги исправления.");
    if(ok)description=QStringLiteral("Устройство, библиотеки и модель доступны. Можно сохранять настройки.");
    else if(!npuNativeRuntimeReady(envPath())){
        description=QStringLiteral("Нужны компоненты NPU. Откройте «Дополнительно» и установите их.");m_advancedToggle->setChecked(true);
    }else if(modelPath().isEmpty()||!QFileInfo(modelPath()).isDir())description=QStringLiteral("Выберите папку модели OpenVINO и повторите проверку.");
    else if(message.contains(QStringLiteral("Модель неполная")))description=QStringLiteral("В папке не хватает файлов модели. Выберите полную модель или посмотрите подробный отчёт.");
    else if(message.contains(QStringLiteral("whisper-npu-native")))description=QStringLiteral("Не найден модуль распознавания NPU. Установите сборку приложения с поддержкой NPU; инструкции есть в отчёте.");
    else {
        const QString first=message.section(QLatin1Char('\n'),0,0).trimmed();
        if(!first.isEmpty()&&first.size()<280)description=first;
    }
    setStatus(ok?QStringLiteral("Проверка пройдена"):QStringLiteral("NPU пока недоступен"),description,ok?QStyle::SP_DialogApplyButton:QStyle::SP_MessageBoxWarning);
    emit checkingChanged(false);emit checkFinished(ok);
}

void NpuSettingsWidget::finishPrepare(bool ok,const QString &message)
{
    if(!m_preparing)m_report->clear();
    m_setupTimeout.stop();m_preparing=false;setBusy(false);
    m_report->appendPlainText(message);m_detailsButton->show();
    setStatus(ok?QStringLiteral("Компоненты установлены"):QStringLiteral("Не удалось установить компоненты"),
        ok?QStringLiteral("Теперь можно проверить устройство и модель."):message,ok?QStyle::SP_DialogApplyButton:QStyle::SP_MessageBoxWarning);
    emit checkingChanged(false);if(!ok)emit checkFinished(false);
}
