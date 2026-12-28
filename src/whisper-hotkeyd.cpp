// whisper-hotkeyd
//
// SPDX-License-Identifier: MIT
// Сторонние компоненты и атрибуции: см. THIRD_PARTY_NOTICES.md в корне проекта.
//
// Глобальная горячая клавиша для голосовой диктовки + оверлей статуса поверх окон.
//
// Демон владеет всем жизненным циклом диктовки:
//   - регистрирует глобальный ярлык через KGlobalAccel (по умолчанию Ctrl+E);
//   - по нажатию сам запускает/останавливает запись (parec | ffmpeg);
//   - передаёт WAV общему worker через libwhisper и публикует результат;
//   - держит состояние (запись/распознавание/покой) в памяти и переключает
//     оверлей напрямую — без промежуточного скрипта и state-файла.
//
// Модель по умолчанию загружается только на время распознавания; настройка
// может сохранять контекст в дочернем worker до выхода приложения.

#include <QApplication>
#include <QWidget>
#include <QCursor>
#include <QAction>
#include <QActionGroup>
#include <QKeySequence>
#include <QTimer>
#include <QProcess>
#include <QScreen>
#include <QPainter>
#include <QPainterPath>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QThread>
#include <QDateTime>
#include <QElapsedTimer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QScrollArea>
#include <QFileDialog>
#include <functional>
#include "file-transcription.h"
#include "file-transcription-dialog.h"
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QCheckBox>
#include <QComboBox>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QtMath>
#include <chrono>

#include <cstdio>
#include <csignal>
#include <sys/types.h>
#include <unistd.h>

#include <KGlobalAccel>
#include "dictation-output.h"
#include "recognizer-worker.h"
#include "recognizer-service.h"
#include "resource-monitor.h"
#include "npu-settings-widget.h"
#include "npu-engine.h"

static const int kPostRollMs = 800;      // добираем конец фразы после нажатия
static const int kFinishTimeoutMs = 6000; // сколько ждём ffmpeg после остановки

// --- пути и ресурсы ------------------------------------------------------

static QString dataDir()
{
    return QDir::homePath() + QStringLiteral("/.local/share/whisper");
}

static QString defaultModelPath()
{
    return dataDir() + QStringLiteral("/models/ggml-large-v3-turbo-q8_0.bin");
}

static QString modelPath()
{
    return QSettings(QStringLiteral("whisper-dictate"), QStringLiteral("whisper-hotkeyd"))
        .value(QStringLiteral("modelPath"), defaultModelPath())
        .toString();
}

static QString wavPath()
{
    return dataDir() + QStringLiteral("/tmp/record.wav");
}

static QString outPath()
{
    return dataDir() + QStringLiteral("/tmp/out");
}

static QString logPath()
{
    return dataDir() + QStringLiteral("/tmp/log");
}

static QString historyPath()
{
    return dataDir() + QStringLiteral("/tmp/history.txt");
}

static void logMsg(const QString &msg)
{
    QFile f(logPath());
    if (f.open(QIODevice::Append | QIODevice::Text)) {
        f.write(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")).toUtf8());
        f.write(" ");
        f.write(msg.toUtf8());
        f.write("\n");
    }
}

// Короткая фраза-подсказка: задаёт модели стиль вывода с пунктуацией.
static QString hotwordPrompt()
{
    return QStringLiteral(
        "Например, так: запятая, точка, тире — и вопрос: Как дела? Это пример пунктуации. "
        "функция метод класс переменная массив список цикл условие обработчик ошибка "
        "исключение каждого git merge branch main commit pull push async await debug "
        "define install update test");
}

// Внешний однострочный процесс без ожидания (beep, уведомления).
static void fireAndForget(const QString &program, const QStringList &args)
{
    QProcess *p = new QProcess();
    p->setProgram(program);
    p->setArguments(args);
    QObject::connect(p, &QProcess::finished, p, &QObject::deleteLater);
    p->start();
}

static void beep(const QString &name)
{
    fireAndForget(QStringLiteral("paplay"), {dataDir() + QLatin1Char('/') + name + QStringLiteral(".wav")});
}

static void notify(const QString &title, const QString &body)
{
    if (!QSettings(QStringLiteral("whisper-dictate"), QStringLiteral("whisper-hotkeyd"))
             .value(QStringLiteral("notifications"), true)
             .toBool()) {
        return;
    }
    fireAndForget(QStringLiteral("notify-send"),
                  {QStringLiteral("-a"), QStringLiteral("Whisper"), title, body});
}

static void setNotificationsEnabled(bool enabled)
{
    QSettings settings(QStringLiteral("whisper-dictate"),
                       QStringLiteral("whisper-hotkeyd"));
    settings.setValue(QStringLiteral("notifications"), enabled);
    settings.sync();
}

// --- оверлей ------------------------------------------------------------

class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(bool dictationBusy=false,QWidget *parent = nullptr)
        : QDialog(parent)
    {
        setWindowTitle(QStringLiteral("Настройки Whisper Dictation"));
        setMinimumSize(580,480);
        resize(680,740);

        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(20,20,20,16);outer->setSpacing(16);
        auto *scroll=new QScrollArea(this);scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *content=new QWidget(scroll);scroll->setWidget(content);outer->addWidget(scroll,1);
        QVBoxLayout *layout = new QVBoxLayout(content);
        layout->setContentsMargins(0,0,8,0);layout->setSpacing(16);
        QLabel *description = new QLabel(
            QStringLiteral("Изменения применятся к следующему распознаванию."), this);
        description->setWordWrap(true);
        layout->addWidget(description);
        if(dictationBusy){QLabel *deferred=new QLabel(QStringLiteral("Изменения применятся после завершения текущей операции."),this);deferred->setWordWrap(true);layout->addWidget(deferred);}

        auto *pauses = new QGroupBox(QStringLiteral("Сокращение пауз"), content);
        auto *vadForm = new QFormLayout(pauses);
        vadForm->setContentsMargins(16,20,16,16);vadForm->setSpacing(10);
        layout->addWidget(pauses);

        auto *recognition = new QGroupBox(QStringLiteral("Распознавание аудио"), content);
        QFormLayout *form = new QFormLayout(recognition);
        form->setContentsMargins(16,20,16,16);form->setSpacing(12);
        layout->addWidget(recognition);
        QWidget *modelRow = new QWidget(this);
        QHBoxLayout *modelLayout = new QHBoxLayout(modelRow);
        modelLayout->setContentsMargins(0, 0, 0, 0);
        m_model = new QLineEdit(modelPath(), modelRow);
        m_model->hide();
        auto *models=new QComboBox(modelRow);
        auto *browse=new QPushButton(QStringLiteral("Обзор…"),modelRow);
        modelLayout->addWidget(models,1);
        modelLayout->addWidget(browse);
        m_npu=new NpuSettingsWidget(this);
        form->addRow(m_npu);
        form->addRow(QStringLiteral("Модель:"),modelRow);
        const QSettings recognizerSettings(QStringLiteral("whisper-dictate"),QStringLiteral("whisper-hotkeyd"));
        const bool selectedGigaam=recognizerSettings.value(QStringLiteral("recognizerBackend")).toString().startsWith(QStringLiteral("gigaam-"));
        auto refreshModels=[this,models,browse,form,modelRow](bool preferGigaam){
            const QSignalBlocker blocker(models);
            const QString device=m_npu->backend();
            form->setRowVisible(modelRow,device!=QStringLiteral("npu"));
            models->clear();
            if(device!=QStringLiteral("npu")&&gigaamInstalled(device)) {
                const QString label=device==QStringLiteral("cpu")
                    ?QStringLiteral("GigaAM v4 RNN-T INT8"):QStringLiteral("GigaAM v4 RNN-T FP16");
                models->addItem(label,gigaamModelPath());
            }
            const QDir root(dataDir()+QStringLiteral("/models"));
            for(const auto &file:root.entryList({QStringLiteral("ggml-*.bin")},QDir::Files|QDir::Readable,QDir::Name)) {
                if(!file.startsWith(QStringLiteral("ggml-silero")))
                    models->addItem(file,root.filePath(file));
            }
            const QString path=m_model->text();
            if(models->findData(path)<0)models->addItem(QFileInfo(path).fileName(),path);
            const int gigaam=preferGigaam?models->findData(gigaamModelPath()):-1;
            models->setCurrentIndex(gigaam>=0?gigaam:models->findData(path));
            models->setToolTip(models->currentData().toString());
            browse->setEnabled(gigaam<0);
        };
        refreshModels(selectedGigaam);
        connect(m_npu,&NpuSettingsWidget::backendChanged,this,[refreshModels,models](bool){
            refreshModels(models->currentData().toString()==gigaamModelPath());
        });
        connect(models,&QComboBox::activated,this,[this,models,browse](int index){
            const QString path=models->itemData(index).toString();
            const bool gigaam=path==gigaamModelPath();
            if(!gigaam)m_model->setText(path);
            models->setToolTip(path);
            browse->setEnabled(!gigaam);
        });
        m_keep = new QCheckBox(QStringLiteral("Держать модель в памяти"), this);
        m_keep->setChecked(QSettings(QStringLiteral("whisper-dictate"), QStringLiteral("whisper-hotkeyd"))
                               .value(QStringLiteral("keepModelInMemory"), false).toBool());
        m_keepHint = new QLabel(QStringLiteral("Меньше ожидания между диктовками; модель занимает память до выхода из приложения."), this);
        m_keepHint->setWordWrap(true);
        form->addRow(m_keep);
        form->addRow(m_keepHint);
        m_vad = new QCheckBox(QStringLiteral("Сокращать длинные паузы в записи"), this);
        m_vad->setChecked(QSettings(QStringLiteral("whisper-dictate"), QStringLiteral("whisper-hotkeyd"))
                              .value(QStringLiteral("vadEnabled"), false).toBool());
        m_vadPath = new QLineEdit(QSettings(QStringLiteral("whisper-dictate"), QStringLiteral("whisper-hotkeyd"))
                                      .value(QStringLiteral("vadModelPath"), dataDir()+QStringLiteral("/models/ggml-silero-v6.2.0.bin")).toString(), this);
        m_vadModels=new QComboBox(this);
        const QString vad62=dataDir()+QStringLiteral("/models/ggml-silero-v6.2.0.bin");
        const QString vad51=dataDir()+QStringLiteral("/models/ggml-silero-v5.1.2.bin");
        for(const auto &entry:{qMakePair(QStringLiteral("Silero 6.2.0"),vad62),qMakePair(QStringLiteral("Silero 5.1.2"),vad51)})
            if(QFileInfo(entry.second).isFile()&&QFileInfo(entry.second).isReadable())m_vadModels->addItem(entry.first,entry.second);
        const QString savedVad=m_vadPath->text();
        bool foundSaved=false;for(int i=0;i<m_vadModels->count();++i)if(m_vadModels->itemData(i).toString()==savedVad)foundSaved=true;
        if(!savedVad.isEmpty()&&!foundSaved)m_vadModels->addItem(QStringLiteral("Сохранённый файл: ")+QFileInfo(savedVad).fileName(),savedVad);
        m_vadModels->addItem(QStringLiteral("Другой файл…"),QString());
        for(int i=0;i<m_vadModels->count();++i)if(m_vadModels->itemData(i).toString()==savedVad){m_vadModels->setCurrentIndex(i);break;}
        m_vadBrowse = new QPushButton(QStringLiteral("Обзор..."), this);
        QWidget *vadRow=new QWidget(this); QVBoxLayout *vadLayout=new QVBoxLayout(vadRow);vadLayout->setContentsMargins(0,0,0,0);QHBoxLayout *vadPick=new QHBoxLayout();vadPick->addWidget(m_vadModels,1);vadPick->addWidget(m_vadBrowse);vadLayout->addLayout(vadPick);m_vadPath->hide();m_vadModels->setToolTip(m_vadPath->text());
        connect(m_vadPath,&QLineEdit::textChanged,m_vadModels,&QComboBox::setToolTip);
        vadForm->addRow(m_vad);vadForm->addRow(QStringLiteral("Модель пауз:"),vadRow);
        m_vadHint=new QLabel(QStringLiteral("Убирает длинные участки тишины перед распознаванием, сохраняя границы фраз."),this);m_vadHint->setWordWrap(true);vadForm->addRow(m_vadHint);

        QLabel *hint = new QLabel(
            QStringLiteral("Аудио и текст остаются на этом компьютере."), this);
        hint->setWordWrap(true);
        layout->addWidget(hint);
        layout->addStretch();

        QDialogButtonBox *buttons = new QDialogButtonBox(
            QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
        buttons->button(QDialogButtonBox::Save)->setText(QStringLiteral("Сохранить"));
        buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("Отмена"));
        outer->addWidget(buttons);

        connect(browse, &QPushButton::clicked, this, [this,refreshModels]() {
            const QString selected = QFileDialog::getOpenFileName(
                this, QStringLiteral("Выберите модель Whisper"),
                QFileInfo(m_model->text()).absolutePath(),
                QStringLiteral("Модели Whisper (*.bin);;Все файлы (*)"));
            if (!selected.isEmpty()) {
                m_model->setText(selected);
                refreshModels(false);
            }
        });
        connect(m_vadBrowse,&QPushButton::clicked,this,[this](){
            const QString path=QFileDialog::getOpenFileName(this,QStringLiteral("Выберите модель VAD"),QFileInfo(m_vadPath->text()).absolutePath(),QStringLiteral("Модели GGML (*.bin);;Все файлы (*)"));
            if(!path.isEmpty()){m_vadPath->setText(path);const int idx=qMax(0,m_vadModels->count()-1);m_vadModels->insertItem(idx,QStringLiteral("Выбранный файл: ")+QFileInfo(path).fileName(),path);m_vadModels->setCurrentIndex(idx);}
        });
        connect(m_vadModels,qOverload<int>(&QComboBox::activated),this,[this](int index){
            const QString path=m_vadModels->itemData(index).toString();
            if(!path.isEmpty()){m_vadPath->setText(path);return;}
            const QString selected=QFileDialog::getOpenFileName(this,QStringLiteral("Выберите модель VAD"),QFileInfo(m_vadPath->text()).absolutePath(),QStringLiteral("Модели GGML (*.bin);;Все файлы (*)"));
            if(selected.isEmpty()){for(int i=0;i<m_vadModels->count();++i)if(m_vadModels->itemData(i).toString()==m_vadPath->text()){m_vadModels->setCurrentIndex(i);break;}return;}
            m_vadPath->setText(selected);const int idx=qMax(0,m_vadModels->count()-1);m_vadModels->insertItem(idx,QStringLiteral("Выбранный файл: ")+QFileInfo(selected).fileName(),selected);m_vadModels->setCurrentIndex(idx);
        });
        connect(m_vad,&QCheckBox::toggled,this,[this](bool on){m_vadPath->setEnabled(on);m_vadBrowse->setEnabled(on);m_vadModels->setEnabled(on);});
        m_vad->toggled(m_vad->isChecked());
        auto updateMemoryHint=[this](){
            m_keepHint->setText(m_keep->isChecked()?(m_vad->isChecked()?
                QStringLiteral("Whisper и модель пауз остаются в памяти до выхода из приложения."):
                QStringLiteral("Меньше ожидания между диктовками; модель занимает память до выхода из приложения.")):
                QStringLiteral("Модель освобождается после завершения операции."));
        };
        connect(m_keep,&QCheckBox::toggled,this,updateMemoryHint);
        connect(m_vad,&QCheckBox::toggled,this,updateMemoryHint);updateMemoryHint();
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(m_npu,&NpuSettingsWidget::checkingChanged,this,[buttons](bool checking){buttons->button(QDialogButtonBox::Save)->setEnabled(!checking);});
        connect(m_npu,&NpuSettingsWidget::checkFinished,this,[this,buttons](bool ok){
            const bool save=m_saveAfterCheck;m_saveAfterCheck=false;
            if(ok&&save)buttons->button(QDialogButtonBox::Save)->click();
        });
        connect(buttons, &QDialogButtonBox::accepted, this, [this,models]() {
            auto normalize=[](QString path){path=path.trimmed();if(path.startsWith(QStringLiteral("~/")))path=QDir::homePath()+path.mid(1);if(!QDir::isAbsolutePath(path))return QString();return QDir::cleanPath(path);};
            const QString path = normalize(m_model->text());
            const QString vadPath=normalize(m_vadPath->text());
            const QString device=m_npu->backend();
            const bool npu=device==QStringLiteral("npu");
            const bool gigaam=npu?m_npu->gigaamSelected():models->currentData().toString()==gigaamModelPath();
            const QString backend=gigaam?QStringLiteral("gigaam-")+device:device;
            if(gigaam&&!gigaamInstalled(device)){
                QMessageBox::warning(this,QStringLiteral("GigaAM недоступна"),QStringLiteral("Проверьте файлы модели и окружения GigaAM."));
                return;
            }
            if (!npu&&!gigaam&&(path.isEmpty() || !QFileInfo(path).isFile() || !QFileInfo(path).isReadable())) {
                QMessageBox::warning(this, QStringLiteral("Файл не найден"),
                                     QStringLiteral("Выберите читаемый файл модели с абсолютным путём."));
                return;
            }
            if(m_vad->isChecked()&&(vadPath.isEmpty()||!QFileInfo(vadPath).isFile()||!QFileInfo(vadPath).isReadable())){QMessageBox::warning(this,QStringLiteral("Файл VAD не найден"),QStringLiteral("Выберите читаемый файл модели VAD."));return;}
            if(npu&&!gigaam&&!m_npu->verified()){m_saveAfterCheck=true;m_npu->check();return;}
            QSettings settings(QStringLiteral("whisper-dictate"),
                               QStringLiteral("whisper-hotkeyd"));
            const QString oldModel=settings.value(QStringLiteral("modelPath"),modelPath()).toString();
            const QVariant oldKeep=settings.value(QStringLiteral("keepModelInMemory"),false);
            const QVariant oldVad=settings.value(QStringLiteral("vadEnabled"),false);
            const QVariant oldVadPath=settings.value(QStringLiteral("vadModelPath"),QString());
            const QVariant oldBackend=settings.value(QStringLiteral("recognizerBackend"),QStringLiteral("auto"));
            const QVariant oldNpuModel=settings.value(QStringLiteral("npuModelPath"),QString());
            const QVariant oldNpuEnv=settings.value(QStringLiteral("npuEnv"),defaultNpuEnv());
            settings.setValue(QStringLiteral("modelPath"),(npu||gigaam)?oldModel:path);
            settings.setValue(QStringLiteral("recognizerBackend"),backend);
            settings.setValue(QStringLiteral("npuModelPath"),m_npu->modelPath());
            settings.setValue(QStringLiteral("npuEnv"),m_npu->envPath());
            settings.remove(QStringLiteral("npuPython"));
            settings.setValue(QStringLiteral("keepModelInMemory"),m_keep->isChecked());
            settings.setValue(QStringLiteral("vadEnabled"),m_vad->isChecked());
            settings.setValue(QStringLiteral("vadModelPath"),vadPath.isEmpty()?m_vadPath->text().trimmed():vadPath);
            settings.sync();
            if(settings.status()!=QSettings::NoError){
                settings.setValue(QStringLiteral("modelPath"),oldModel);settings.setValue(QStringLiteral("keepModelInMemory"),oldKeep);
                settings.setValue(QStringLiteral("vadEnabled"),oldVad);settings.setValue(QStringLiteral("vadModelPath"),oldVadPath);
                settings.setValue(QStringLiteral("recognizerBackend"),oldBackend);settings.setValue(QStringLiteral("npuModelPath"),oldNpuModel);settings.setValue(QStringLiteral("npuEnv"),oldNpuEnv);settings.sync();
                QMessageBox::critical(this,QStringLiteral("Ошибка сохранения"),QStringLiteral("Не удалось сохранить настройки."));return;
            }
            emit settingsSaved(gigaam?gigaamModelPath():npu?oldModel:path,m_keep->isChecked(),m_vad->isChecked(),vadPath,backend,m_npu->modelPath(),m_npu->envPath());
            accept();
        });
    }

signals:
    void settingsSaved(const QString &modelPath,bool keep,bool vadEnabled,const QString &vadModelPath,const QString &backend,const QString &npuModel,const QString &npuEnv);

private:
    QLineEdit *m_model = nullptr;
    QCheckBox *m_keep=nullptr,*m_vad=nullptr;
    QLineEdit *m_vadPath=nullptr;
    QPushButton *m_vadBrowse=nullptr;
    QComboBox *m_vadModels=nullptr;
    QLabel *m_keepHint=nullptr,*m_vadHint=nullptr;
    NpuSettingsWidget *m_npu=nullptr;
    bool m_saveAfterCheck=false;
};

class OverlayWidget : public QWidget
{
public:
    OverlayWidget()
    {
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                       | Qt::Tool | Qt::WindowDoesNotAcceptFocus);
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setFixedSize(170, 35);

        QTimer *anim = new QTimer(this);
        anim->setInterval(33);
        connect(anim, &QTimer::timeout, this, [this]() {
            m_phase += 0.12;
            place();
            update();
        });
        anim->start();
    }

    // false — запись, true — распознавание
    void setDisplay(bool transcribing)
    {
        if (m_transcribing == transcribing) {
            return;
        }
        m_transcribing = transcribing;
        update();
    }

protected:
    void showEvent(QShowEvent *) override
    {
        place();
    }

    void place()
    {
        if (!isVisible()) {
            return;
        }
        QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen) {
            screen = QGuiApplication::primaryScreen();
        }
        if (!screen) {
            return;
        }
        const QRect g = screen->availableGeometry();
        move(g.center().x() - width() / 2,
             g.bottom() - height() - 12);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);

        QRectF pill(rect().adjusted(1, 1, -1, -1));
        p.setPen(QPen(QColor(0, 0, 0), 2));
        p.setBrush(QColor(255, 255, 255));
        p.drawRoundedRect(pill, 12, 12);

        const QPointF dot(20, height() / 2.0);

        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0));
        p.drawEllipse(dot, 13, 13);

        if (m_transcribing) {
            p.save();
            p.translate(dot);
            p.rotate(m_phase * 40.0);
            p.setPen(QPen(QColor(64, 130, 255), 3, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(QRectF(-8.5, -8.5, 17, 17), 90, 240 * 16);
            p.restore();
        } else {
            const qreal pulse = 0.5 - 0.5 * qCos(m_phase);
            p.setBrush(QColor(235, 50, 50, 150));
            p.drawEllipse(dot, 6 + pulse * 2.5, 6 + pulse * 2.5);
            p.setBrush(QColor(235, 50, 50));
            p.drawEllipse(dot, 4.5, 4.5);
        }

        auto rnd = [](qreal x) {
            const qreal v = qAbs(qSin(x * 127.1 + 311.7));
            return v - qFloor(v);
        };

        if (m_transcribing) {
            static const QString glyphs =
                QStringLiteral(
                    u"abcdefghijklmnopqrstuvwxyz"
                    u"абвгдежзиклмнопрстуфхцчшщъыьэюя"
                    u"АБВГДЕЖЗИКЛМНОПРСТУФХЦЧШЩ"
                    u"0123456789!?@#$%&*+=<>|()[]{};.,~^-_"
                    u"αβγδεζηθικλμνξοπρστυφχψω"
                    u"★☆◆◇■□▲△●○▬♥♦♣♠☺☻∞");
            const int n = glyphs.size();
            const qreal cw = 13.0;
            const int xEnd = 156;
            const int xStart = 47;
            const qreal drift = m_phase * 10.0;
            const int mHi = int(qFloor(drift / cw)) + 1;
            const int mLo = int(qCeil((drift + xStart - xEnd) / cw));

            QFont fnt = font();
            fnt.setPixelSize(11);
            fnt.setBold(true);
            p.setFont(fnt);
            p.setPen(QColor(0, 0, 0));
            const qreal cy = height() / 2.0;

            p.save();
            p.setClipRect(QRect(xStart, 0, xEnd - xStart, height()));

            for (int m = qMax(mLo, mHi - 200); m <= mHi; ++m) {
                const qreal x = xEnd + cw * m - drift;
                if (x < xStart - cw || x > xEnd + cw) continue;
                const QChar ch = glyphs.at(int(rnd(qreal(m)) * n) % n);
                p.drawText(QRectF(x, cy - 9, cw, 18),
                           Qt::AlignVCenter | Qt::AlignLeft, QString(ch));
            }
            p.restore();
            return;
        }

        const int bw = 5, gap = 3, nb = 14;
        const qreal maxH = height() - 10;
        const int x0 = 47;

        auto ampAt = [&](qreal pp) {
            const qreal kk = qFloor(pp);
            const qreal ff = pp - kk;
            return rnd(kk) + (rnd(kk + 1.0) - rnd(kk)) * ff;
        };
        auto smooth = [](qreal e, qreal a, qreal b) {
            qreal t = (e - a) / (b - a);
            t = qBound<qreal>(0.0, t, 1.0);
            return t * t * (3.0 - 2.0 * t);
        };

        const qreal offset = m_phase * 0.85;
        const qreal step = 0.5;
        for (int i = 0; i < nb; ++i) {
            const qreal pos = i * step + offset;
            const qreal coarse = ampAt(pos / 4.0);
            const qreal energy = 0.15 + 0.85 * smooth(coarse, 0.35, 0.7);
            const qreal h = 4 + maxH * energy * ampAt(pos);
            const QRectF r(x0 + i * (bw + gap), height() / 2.0 - h / 2, bw, h);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0));
            p.drawRoundedRect(r, 2, 2);
        }
    }

private:
    double m_phase = 0.0;
    bool m_transcribing = false;
};

class TrayIndicator : public QObject
{
    Q_OBJECT
public:
    explicit TrayIndicator(DictationOutput *output, const QString &hotkey=QStringLiteral("Ctrl+E"),QObject *parent = nullptr)
        : QObject(parent), m_tray(new QSystemTrayIcon(this)), m_menu(new QMenu())
    {
        m_hotkeyText=hotkey+QStringLiteral(" — начать или остановить");
        m_status = new QAction(m_menu);
        m_status->setEnabled(false);
        m_menu->addAction(m_status);
        m_destination = m_menu->addMenu(QStringLiteral("Результат диктовки"));
        auto *group = new QActionGroup(m_destination);
        auto *clipboard = m_destination->addAction(QStringLiteral("Только в буфер обмена"));
        auto *paste = m_destination->addAction(QStringLiteral("Вставлять в активное поле (Ctrl+V)"));
        for (auto *action : {clipboard, paste}) {
            action->setCheckable(true);
            group->addAction(action);
        }
        clipboard->setChecked(true);
        connect(output, &DictationOutput::modeChanged, this, [this, clipboard, paste](bool enabled, const QString &error) {
            (enabled ? paste : clipboard)->setChecked(true);
            m_destination->setTitle(QStringLiteral("Результат диктовки"));
            m_autoPaste = enabled;
            refreshStatus();
            if (!error.isEmpty()) {
                logMsg(error);
                notify(QStringLiteral("Автовставка выключена"), error);
            }
        });
        auto selectMode = [this, output](bool enabled) {
            if (enabled && !output->ready())
                m_destination->setTitle(QStringLiteral("Результат диктовки — ждём разрешения KDE"));
            output->setAutoPaste(enabled);
        };
        connect(group, &QActionGroup::triggered, this, [selectMode, paste](QAction *action) {
            selectMode(action == paste);
        });
        if (QSettings("whisper-dictate", "whisper-hotkeyd").value("autoPaste", false).toBool())
            QTimer::singleShot(0, this, [selectMode] { selectMode(true); });

        m_notifications = m_menu->addAction(QStringLiteral("Показывать уведомления"));
        m_notifications->setCheckable(true);
        m_notifications->setChecked(QSettings(QStringLiteral("whisper-dictate"),
                                              QStringLiteral("whisper-hotkeyd"))
                                        .value(QStringLiteral("notifications"), true)
                                        .toBool());
        connect(m_notifications, &QAction::toggled, this, [](bool enabled) {
            setNotificationsEnabled(enabled);
        });
        m_menu->addSeparator();
        QAction *transcribeFile=m_menu->addAction(QStringLiteral("Распознать аудио"));
        connect(transcribeFile,&QAction::triggered,this,[this](){showFileDialog();});
        QAction *settings = m_menu->addAction(QStringLiteral("Настройки..."));
        connect(settings, &QAction::triggered, this, [this]() {
            showSettings();
        });
        QAction *quit = m_menu->addAction(QStringLiteral("Выйти"));
        connect(quit, &QAction::triggered, this, [this](){emit quitRequested();});
        m_tray->setContextMenu(m_menu);
        connect(m_tray, &QSystemTrayIcon::activated, this,
                [this](QSystemTrayIcon::ActivationReason reason) {
                    if (reason == QSystemTrayIcon::Trigger) {
                        showSettings();
                    }
                });
        m_pulseTimer=new QTimer(this);m_pulseTimer->setInterval(50);
        connect(m_pulseTimer,&QTimer::timeout,this,[this](){renderIcon();});
        setState(false, false);
        m_tray->show();
    }

    void setState(bool active, bool transcribing)
    {
        const bool changed=m_active!=active||m_transcribing!=transcribing;
        m_active=active;m_transcribing=transcribing;
        m_destination->setEnabled(!active);
        if(changed) { if(m_active||m_transcribing){m_pulseClock.restart();m_pulseTimer->start();}else m_pulseTimer->stop(); }
        refreshStatus();
    }

    void configureFileDialog(std::function<bool()> reserve,std::function<void()> release,
                             std::function<bool(const QString &,const QString &,bool)> start,
                             std::function<void()> cancel)
    {m_reserveFileSelection=[this,reserve](){if(m_settings)m_settings->reject();return reserve&&reserve();};m_releaseFileSelection=std::move(release);m_startFile=std::move(start);m_cancelFile=std::move(cancel);}
    void setFileState(bool allowed,bool busy,bool selectionBlocked=false){m_fileAllowed=allowed;m_fileOperation=busy;m_selectionBlocked=selectionBlocked;if(m_fileDialog){m_fileDialog->setAvailable(allowed);m_fileDialog->setBusy(busy);}refreshStatus();}
    void setFileProgress(int percent,const QString &detail){if(m_fileDialog)m_fileDialog->setProgress(percent,detail);}
    void setFileResult(bool ok,bool empty,bool cancelled,const QString &message,const QString &path,int saved){if(m_fileDialog)m_fileDialog->setResult(ok,empty,cancelled,message,path,saved);}

    void setRecognizerState(const QString &state,bool keep,const QString &path,const QString &error,bool pending=false)
    { m_modelState=state;m_keep=keep;m_modelName=path==gigaamModelPath()?QStringLiteral("GigaAM v4 RNN-T"):QFileInfo(path).completeBaseName();m_modelError=error;m_settingsPending=pending;refreshStatus(); }
    void setStage(const QString &stage){m_stage=stage;refreshStatus();}
    void setResourceMetrics(const QString &cpu,const QString &ram,const QStringList &gpu,const QStringList &npu)
    {m_resourceCpu=cpu;m_resourceRam=ram;m_resourceGpu=gpu;m_resourceNpu=npu;refreshStatus();}

private:
    void showFileDialog()
    {
        if(!m_fileAllowed)return;
        if(!m_fileDialog){m_fileDialog=new FileTranscriptionDialog();m_fileDialog->setAttribute(Qt::WA_DeleteOnClose);m_fileDialog->setCallbacks(m_reserveFileSelection,m_releaseFileSelection,m_startFile,m_cancelFile);connect(m_fileDialog,&QObject::destroyed,this,[this](){m_fileDialog=nullptr;});}
        m_fileDialog->setBusy(m_fileOperation);m_fileDialog->show();m_fileDialog->raise();m_fileDialog->activateWindow();
    }
    void showSettings()
    {
        if(m_selectionBlocked)return;
        if (m_settings) {
            m_settings->show();
            m_settings->raise();
            m_settings->activateWindow();
            return;
        }
        m_settings = new SettingsDialog(m_active||m_transcribing);
        m_settings->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_settings, &QObject::destroyed, this, [this]() {
            m_settings = nullptr;
        });
        connect(m_settings,&SettingsDialog::settingsSaved,this,[this](const QString &path,bool keep,bool vad,const QString &vadPath,const QString &backend,const QString &npuModel,const QString &npuEnv){emit settingsApplied(path,keep,vad,vadPath,backend,npuModel,npuEnv);});
        m_settings->show();
    }

    QColor symbolColor() const
    {
        if(m_transcribing)return QColor(QStringLiteral("#3B82F6"));
        if(m_active)return QColor(QStringLiteral("#EF4444"));
        if(m_keep&&m_modelState==QStringLiteral("Ready"))return QColor(QStringLiteral("#22C55E"));
        return QColor(Qt::white);
    }
    void refreshStatus()
    {
        QString label;
        if(m_transcribing)label=m_fileOperation?QStringLiteral("Whisper: распознавание файла"):QStringLiteral("Whisper: распознавание");
        else if(m_active)label=QStringLiteral("Whisper: запись");
        else if(m_keep&&m_modelState==QStringLiteral("Ready"))label=QStringLiteral("Распознаватель: модель готова — ")+m_modelName;
        else if(m_modelState==QStringLiteral("Loading"))label=QStringLiteral("Распознаватель: загрузка модели — ")+m_modelName;
        else if(m_modelState==QStringLiteral("Unloading"))label=QStringLiteral("Whisper: освобождение модели");
        else if(m_modelState==QStringLiteral("Error"))label=QStringLiteral("Whisper: ошибка распознавателя")+(m_modelError.isEmpty()?QString():QStringLiteral(" — ")+m_modelError);
        else label=QStringLiteral("Распознаватель: модель не загружена");
        m_status->setText(label);
        QString tooltip=label+QStringLiteral("\n")+m_hotkeyText;
        tooltip += m_autoPaste ? QStringLiteral("\nДиктовка → активное поле (Ctrl+V)")
                               : QStringLiteral("\nДиктовка → буфер обмена");
        if(m_transcribing&&!m_stage.isEmpty()){
            QString stageText=m_stage;
            if(m_stage==QStringLiteral("FinalizingAudio"))stageText=QStringLiteral("Подготовка аудио");
            else if(m_stage==QStringLiteral("WaitingModel"))stageText=QStringLiteral("Ожидание модели");
            else if(m_stage==QStringLiteral("PreparingSpeech"))stageText=QStringLiteral("Обработка пауз");
            else if(m_stage==QStringLiteral("Decoding"))stageText=QStringLiteral("Распознавание речи");
            tooltip+=QStringLiteral("\n")+stageText;
        }
        if(m_settingsPending)tooltip+=QStringLiteral("\nИзменения настроек применятся после завершения операции");
        tooltip+=QStringLiteral("\n────────\nCPU: ")+m_resourceCpu+
                 QStringLiteral("\nRAM: ")+m_resourceRam;
        for(const QString &row:m_resourceGpu)tooltip+=QStringLiteral("\n")+row;
        for(const QString &row:m_resourceNpu)tooltip+=QStringLiteral("\n")+row;
        if(tooltip!=m_lastTooltip){m_tray->setToolTip(tooltip);m_lastTooltip=tooltip;}
        renderIcon();
    }
    void renderIcon()
    {
        qreal alpha=1.0;
        if(m_active||m_transcribing){const qreal t=qreal(m_pulseClock.elapsed());alpha=0.725+0.275*qCos(2.0*M_PI*t/1200.0);}
        QIcon icon;
        for(int logical:{16,22,24,32,48}) for(int dpr:{1,2}){
            const int physical=logical*dpr;QPixmap pix(physical,physical);pix.fill(Qt::transparent);pix.setDevicePixelRatio(dpr);
            QPainter p(&pix);p.setRenderHint(QPainter::Antialiasing);p.scale(qreal(logical)/24.0,qreal(logical)/24.0);
            p.setPen(QPen(QColor(QStringLiteral("#AEB6C2")),1.0));p.setBrush(QColor(QStringLiteral("#232328")));p.drawEllipse(QRectF(1,1,22,22));
            QColor c=symbolColor();c.setAlphaF(alpha);p.setPen(QPen(c,1.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));p.setBrush(c);
            p.drawRoundedRect(QRectF(9,5,6,10),3,3);p.setBrush(Qt::NoBrush);QPainterPath holder;holder.moveTo(7,13);holder.cubicTo(7,18.5,17,18.5,17,13);p.drawPath(holder);p.drawLine(QPointF(12,18),QPointF(12,20));p.drawLine(QPointF(9,20),QPointF(15,20));p.end();icon.addPixmap(pix);
        }
        m_tray->setIcon(icon);
    }

signals:
    void settingsApplied(const QString &modelPath,bool keep,bool vadEnabled,const QString &vadModelPath,const QString &backend,const QString &npuModel,const QString &npuEnv);
    void quitRequested();

private:
    QSystemTrayIcon *m_tray;
    QMenu *m_menu;
    QAction *m_status;
    QAction *m_notifications;
    QMenu *m_destination;
    bool m_autoPaste = false;
    SettingsDialog *m_settings = nullptr;
    FileTranscriptionDialog *m_fileDialog=nullptr;
    std::function<bool()> m_reserveFileSelection;
    std::function<void()> m_releaseFileSelection;
    std::function<bool(const QString &,const QString &,bool)> m_startFile;
    std::function<void()> m_cancelFile;
    QTimer *m_pulseTimer=nullptr;
    QElapsedTimer m_pulseClock;
    bool m_active=false,m_transcribing=false,m_keep=false,m_settingsPending=false,m_fileAllowed=true,m_fileOperation=false,m_selectionBlocked=false;
    QString m_modelState=QStringLiteral("Unloaded"),m_modelName,m_modelError,m_hotkeyText,m_stage;
    QString m_resourceCpu=QStringLiteral("…"),m_resourceRam=QStringLiteral("н/д"),m_lastTooltip;
    QStringList m_resourceGpu{QStringLiteral("GPU: н/д")};
    QStringList m_resourceNpu{QStringLiteral("NPU: …")};
};

// --- контроллер диктовки ------------------------------------------------

class DictationController : public QObject
{
    Q_OBJECT
public:
    explicit DictationController(OverlayWidget *overlay, DictationOutput *output, QObject *parent = nullptr)
        : QObject(parent), m_overlay(overlay), m_output(output)
    {
        connect(m_output, &DictationOutput::finished, this, [this](const QString &title, const QString &detail, bool error) {
            m_state = State::Idle;
            m_audioPath.clear();
            m_outputPath.clear();
            m_operationStage.clear();
            applyDesiredSettings();
            setOverlay();
            if (error) {
                logMsg(title);
                beep(QStringLiteral("beep_err"));
            }
            notify(title, detail);
        });
        m_recognizer = new RecognizerService(this);
        m_fileTranscription = new FileTranscription(m_recognizer,this);
        QSettings recognizerSettings(QStringLiteral("whisper-dictate"), QStringLiteral("whisper-hotkeyd"));
        m_desiredModel=QDir::cleanPath(QFileInfo(modelPath()).absoluteFilePath());
        m_desiredKeep=recognizerSettings.value(QStringLiteral("keepModelInMemory"),false).toBool();
        m_desiredVad=recognizerSettings.value(QStringLiteral("vadEnabled"),false).toBool();
        m_desiredVadPath=recognizerSettings.value(QStringLiteral("vadModelPath"),QString()).toString();
        m_desiredBackend=recognizerSettings.value(QStringLiteral("recognizerBackend"),QStringLiteral("auto")).toString();
        if(m_desiredBackend.startsWith(QStringLiteral("gigaam-")))m_desiredModel=gigaamModelPath();
        m_desiredNpuModel=recognizerSettings.value(QStringLiteral("npuModelPath"),QString()).toString();
        m_desiredNpuEnv=npuEnvFromPythonPath(recognizerSettings.value(QStringLiteral("npuPython")).toString());
        if(m_desiredNpuEnv.isEmpty())m_desiredNpuEnv=recognizerSettings.value(QStringLiteral("npuEnv"),defaultNpuEnv()).toString();
        m_appliedModel=m_desiredModel;
        m_appliedBackend=m_desiredBackend;m_appliedNpuModel=m_desiredNpuModel;m_appliedNpuEnv=m_desiredNpuEnv;
        m_appliedKeep=m_desiredKeep;m_appliedVad=m_desiredVad;m_appliedVadPath=m_desiredVadPath;
        connect(m_recognizer, &RecognizerService::completed, this,
                [this](bool ok, bool empty, const QString &, const QString &message) {
            if(m_state==State::FileTranscribing)return;
            if(m_state!=State::Transcribing)return;
            if (!ok) { const bool already=m_recognizerErrorNotified;m_recognizerErrorNotified=true;finishFailure(message,already); return; }
            if (empty) { finishEmpty(); return; }
            readResult();
        });
        connect(m_recognizer,&RecognizerService::stateChanged,this,[this](){
            const QString state=m_recognizer->modelState();
            if(m_state==State::Transcribing&&state==QStringLiteral("Ready"))m_operationStage=m_jobVad?QStringLiteral("PreparingSpeech"):QStringLiteral("Decoding");
            if(m_state==State::FileTranscribing&&state==QStringLiteral("Ready")){m_operationStage=m_jobVad?QStringLiteral("PreparingSpeech"):QStringLiteral("Decoding");emit operationStageChanged(m_operationStage);QString label=m_jobVad?QStringLiteral("Обработка пауз"):QStringLiteral("Распознавание речи");emit fileProgressChanged(-1,label);}
            if(state==QStringLiteral("Error")&&m_state==State::Recording)m_recordingRecognizerFailed=true;
            if(state==QStringLiteral("Error")&&m_state!=State::FileTranscribing&&!m_recognizerErrorNotified){
                m_recognizerErrorNotified=true;beep(QStringLiteral("beep_err"));notify(QStringLiteral("Ошибка распознавателя"),m_recognizer->errorMessage());
                if(m_appliedBackend==QStringLiteral("npu")) {
                    auto *problem=new QMessageBox(QMessageBox::Warning,QStringLiteral("NPU недоступен"),
                        m_recognizer->errorMessage().section(QLatin1Char('\n'),0,0),QMessageBox::Ok);
                    problem->setInformativeText(QStringLiteral("Откройте настройки → Проверить NPU. Для продолжения работы можно выбрать GPU."));
                    problem->setDetailedText(m_recognizer->errorMessage());problem->setAttribute(Qt::WA_DeleteOnClose);problem->open();
                }
            }
            else if(state!=QStringLiteral("Error"))m_recognizerErrorNotified=false;
            emit recognizerChanged(state,m_desiredKeep,m_desiredBackend==QStringLiteral("npu")?m_desiredNpuModel:m_desiredModel,m_recognizer->errorMessage(),m_settingsPending);
            emit operationStageChanged(m_operationStage);
        });
        connect(m_recognizer,&RecognizerService::processesChanged,this,[this](){publishProcessRoots();});
        connect(m_fileTranscription,&FileTranscription::processesChanged,this,[this](const QList<qint64> &pids){m_filePids=pids;publishProcessRoots();});
        connect(m_fileTranscription,&FileTranscription::processingStarted,this,[this](){if(m_state==State::FileTranscribing){beep(QStringLiteral("beep_start"));logMsg(QStringLiteral("началось распознавание аудиофайла"));notify(QStringLiteral("Распознавание файла…"),m_fileSource);}});
        connect(m_fileTranscription,&FileTranscription::stageChanged,this,[this](const QString &stage){if(m_state==State::FileTranscribing){m_operationStage=stage;emit operationStageChanged(stage);QString label=stage;if(stage==QStringLiteral("WaitingModel"))label=QStringLiteral("Ожидание модели");else if(stage==QStringLiteral("PreparingSpeech"))label=QStringLiteral("Обработка пауз");else if(stage==QStringLiteral("Decoding"))label=QStringLiteral("Распознавание речи");emit fileProgressChanged(-1,label);}});
        connect(m_fileTranscription,&FileTranscription::progressChanged,this,[this](int percent,const QString &detail){emit fileProgressChanged(percent,detail);});
        connect(m_fileTranscription,&FileTranscription::finished,this,[this](bool ok,bool empty,bool cancelled,const QString &message,const QString &path,int saved){
            if(m_state!=State::FileTranscribing)return;
            const QString finalMessage=message;
            m_state=State::Idle;m_operationStage.clear();m_fileSelectionActive=false;if(!m_quitting)applyDesiredSettings();setOverlay();
            emit fileStateChanged(true,false,false);emit fileFinished(ok,empty,cancelled,finalMessage,path,saved);
            if(ok&&empty){beep(QStringLiteral("beep_err"));notify(QStringLiteral("Ничего не распознано"),QStringLiteral("Исходный TXT оставлен без изменений"));}
            else if(ok){beep(QStringLiteral("beep_stop"));logMsg(QStringLiteral("файл распознан: ")+m_fileSource+QStringLiteral(" -> ")+path);notify(QStringLiteral("Готово"),path);}
            else if(cancelled){QString body=QStringLiteral("Распознавание отменено");if(saved>0)body+=QStringLiteral("\nСохранена часть: %1%\n%2").arg(saved).arg(path);notify(QStringLiteral("Распознавание отменено"),body);}
            else {beep(QStringLiteral("beep_err"));logMsg(QStringLiteral("ОШИБКА распознавания файла: ")+finalMessage);QString body=finalMessage;if(saved>0)body+=QStringLiteral("\nСохранена часть: %1%\n%2").arg(saved).arg(path);notify(QStringLiteral("Ошибка распознавания"),body);}
            if(m_quitting)emit quitReady();
        });
        connect(m_recognizer,&RecognizerService::progressReceived,this,[this](int){
            if(m_state==State::Transcribing&&m_jobVad){m_operationStage=QStringLiteral("Decoding");emit operationStageChanged(m_operationStage);}
        });
        m_recognizer->applySettings(m_desiredModel,m_desiredKeep,m_desiredVad,m_desiredVadPath,m_desiredBackend,m_desiredNpuModel,m_desiredNpuEnv);
        m_parec = new QProcess(this);
        m_ffmpeg = new QProcess(this);

        // ffmpeg финализирует файл при EOF — поэтому концовка не теряется
        m_ffmpeg->setProgram(QStringLiteral("ffmpeg"));
        m_ffmpeg->setArguments({QStringLiteral("-loglevel"), QStringLiteral("error"),
                                QStringLiteral("-f"),         QStringLiteral("s16le"),
                                QStringLiteral("-ar"),        QStringLiteral("16000"),
                                QStringLiteral("-ac"),        QStringLiteral("1"),
                                QStringLiteral("-i"),         QStringLiteral("pipe:0"),
                                QStringLiteral("-c:a"),       QStringLiteral("pcm_s16le"),
                                wavPath()});

        // Пересылаем поток parec в stdin ffmpeg вручную. Штатный
        // setStandardOutputProcess работал только первые циклы записи, затем НЕ
        // подключал пайп заново и WAV получался пустым (78 байт). Ручная
        // пересылка детерминирована при переиспользовании обоих процессов.
        m_parec->setProcessChannelMode(QProcess::SeparateChannels);
        connect(m_parec, &QProcess::readyReadStandardOutput, this, [this]() {
            m_ffmpeg->write(m_parec->readAllStandardOutput());
        });
        // EOF источника => закрываем stdin ffmpeg => ffmpeg дописывает WAV и выходит.
        // Закрываем НЕ сразу, а только когда Qt допишет в ffmpeg последний кусок
        // звука (иначе хвост фразы теряется).
        connect(m_parec, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
            publishProcessRoots();
            m_ffmpeg->write(m_parec->readAllStandardOutput());
            flushAndCloseFfmpegInput();
        });
        connect(m_ffmpeg, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
            publishProcessRoots();
            logMsg(QStringLiteral("[ffmpeg] finished code=%1 exit=%2")
                       .arg(code).arg(qint64(st)));
            onRecordingFinished();
        });
        connect(m_ffmpeg, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
            logMsg(QStringLiteral("[ffmpeg] errorOccurred=%1").arg(qint64(e)));
        });
        connect(m_parec, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
            logMsg(QStringLiteral("[parec] errorOccurred=%1").arg(qint64(e)));
        });
        connect(m_parec,&QProcess::started,this,[this](){publishProcessRoots();});
        connect(m_ffmpeg,&QProcess::started,this,[this](){publishProcessRoots();});

        // Страховка от зависания: если после стопа ffmpeg не завершится сам,
        // форсируем переход к распознаванию (не блокируя GUI waitForFinished'ом).
        m_stopDeadline = new QTimer(this);
        m_stopDeadline->setInterval(kFinishTimeoutMs);
        m_stopDeadline->setSingleShot(true);
        connect(m_stopDeadline, &QTimer::timeout, this, [this]() {
            onStopDeadline();
        });
    }

    void applySettings(const QString &model,bool keep,bool vad,const QString &vadPath,const QString &backend,const QString &npuModel,const QString &npuEnv)
    {
        m_desiredModel=model;m_desiredKeep=keep;m_desiredVad=vad;m_desiredVadPath=vadPath;
        m_desiredBackend=backend;m_desiredNpuModel=npuModel;m_desiredNpuEnv=npuEnv;
        if(m_state==State::Idle&&!m_fileSelectionActive){m_settingsPending=true;applyDesiredSettings();}
        else m_settingsPending=true;
        emit busyChanged(m_state!=State::Idle,m_state==State::Transcribing);
        emit recognizerChanged(m_recognizer->modelState(),m_desiredKeep,m_desiredBackend==QStringLiteral("npu")?m_desiredNpuModel:m_desiredModel,m_recognizer->errorMessage(),m_settingsPending);
        emit operationStageChanged(m_operationStage);
        publishProcessRoots();
    }

    void publishCurrentState()
    { emit recognizerChanged(m_recognizer->modelState(),m_desiredKeep,m_desiredBackend==QStringLiteral("npu")?m_desiredNpuModel:m_desiredModel,m_recognizer->errorMessage(),m_settingsPending);publishProcessRoots(); }

    // Вызывается по нажатию горячей клавиши: начать/остановить диктовку.
    void toggle()
    {
        if(m_fileSelectionActive||m_state==State::FileTranscribing)return;
        switch (m_state) {
        case State::Idle:
            startRecording();
            break;
        case State::Recording:
            stopRecording();
            break;
        case State::Transcribing:
            // распознавание уже идёт — игнорируем повторное нажатие
            break;
        case State::FileTranscribing:
            break;
        }
    }

    bool beginFileSelection(){if(m_state!=State::Idle||m_fileSelectionActive)return false;m_fileSelectionActive=true;emit fileStateChanged(true,false,true);return true;}
    void endFileSelection(){if(!m_fileSelectionActive)return;m_fileSelectionActive=false;if(m_state==State::Idle)applyDesiredSettings();emit fileStateChanged(m_state==State::Idle,false,false);}
    bool startFileTranscription(const QString &source,const QString &destination,bool overwriteConfirmed)
    {
        if(m_state!=State::Idle||!m_fileSelectionActive||m_recognizer->requestActive())return false;
        m_fileSource=source;m_jobModel=m_appliedBackend==QStringLiteral("npu")?m_appliedNpuModel:m_appliedModel;m_jobKeep=m_appliedKeep;m_jobVad=m_appliedVad;
        m_fileSelectionActive=false;m_state=State::FileTranscribing;m_operationStage=QStringLiteral("Проверка файла");
        emit fileStateChanged(true,true,false);setOverlay();
        const bool started=m_fileTranscription->start(source,destination,m_jobKeep,hotwordPrompt(),overwriteConfirmed);
        if(!started&&m_state==State::FileTranscribing){m_state=State::Idle;m_operationStage.clear();applyDesiredSettings();setOverlay();emit fileStateChanged(true,false,false);}
        return started||m_state==State::Idle;
    }
    void cancelFileTranscription(){if(m_state==State::FileTranscribing)m_fileTranscription->cancel();}
    void requestQuit(){if(m_fileSelectionActive)return;if(m_state==State::FileTranscribing){m_quitting=true;m_fileTranscription->cancel();return;}emit quitReady();}

signals:
    // Оверлей слушает напрямую через состояние.
    void busyChanged(bool active, bool transcribing);
    void recognizerChanged(const QString &state,bool keep,const QString &model,const QString &error,bool settingsPending);
    void operationStageChanged(const QString &stage);
    void processRootsChanged(const QList<qint64> &pids);
    void fileStateChanged(bool allowed,bool busy,bool selectionBlocked);
    void fileProgressChanged(int percent,const QString &detail);
    void fileFinished(bool ok,bool empty,bool cancelled,const QString &message,const QString &path,int committedPercent);
    void quitReady();

private:
    enum class State { Idle, Recording, Transcribing, FileTranscribing };

    void applyDesiredSettings()
    {
        if(m_settingsPending){
            m_appliedModel=m_desiredModel;m_appliedKeep=m_desiredKeep;m_appliedVad=m_desiredVad;m_appliedVadPath=m_desiredVadPath;
            m_appliedBackend=m_desiredBackend;m_appliedNpuModel=m_desiredNpuModel;m_appliedNpuEnv=m_desiredNpuEnv;
            m_jobModel=m_appliedBackend==QStringLiteral("npu")?m_appliedNpuModel:m_appliedModel;m_jobKeep=m_appliedKeep;m_jobVad=m_appliedVad;
            m_recognizer->applySettings(m_appliedModel,m_appliedKeep,m_appliedVad,m_appliedVadPath,m_appliedBackend,m_appliedNpuModel,m_appliedNpuEnv);
            m_settingsPending=false;
        }
    }

    void setOverlay()
    {
        const bool active = m_state != State::Idle;
        const bool tr = m_state == State::Transcribing || m_state == State::FileTranscribing;
        m_overlay->setDisplay(tr);
        m_overlay->setVisible(active);
        emit busyChanged(active, tr);
        emit recognizerChanged(m_recognizer->modelState(),m_desiredKeep,m_desiredBackend==QStringLiteral("npu")?m_desiredNpuModel:m_desiredModel,m_recognizer->errorMessage(),m_settingsPending);
        emit operationStageChanged(m_operationStage);
        publishProcessRoots();
    }

    void publishProcessRoots()
    {
        QList<qint64> pids;
        const qint64 worker=m_recognizer?m_recognizer->workerPid():0;
        const qint64 ffmpeg=m_ffmpeg?m_ffmpeg->processId():0;
        const qint64 parec=m_parec?m_parec->processId():0;
        for(qint64 pid:{worker,ffmpeg,parec})if(pid>0&&!pids.contains(pid))pids.append(pid);
        for(qint64 pid:m_filePids)if(pid>0&&!pids.contains(pid))pids.append(pid);
        emit processRootsChanged(pids);
    }

    void startRecording()
    {
        if (m_ffmpeg->state() != QProcess::NotRunning ||
            m_parec->state() != QProcess::NotRunning) {
            logMsg(QStringLiteral("ОШИБКА записи: предыдущий процесс ещё работает"));
            beep(QStringLiteral("beep_err"));
            notify(QStringLiteral("Ошибка записи"), QStringLiteral("Предыдущая запись ещё завершается"));
            return;
        }
        m_jobModel=m_appliedBackend==QStringLiteral("npu")?m_appliedNpuModel:m_appliedModel;m_jobVad=m_appliedVad;m_jobKeep=m_appliedKeep;
        m_jobPaste = m_output->ready();
        m_state = State::Recording;
        setOverlay();
        beep(QStringLiteral("beep_start"));
        notify(QStringLiteral("Запись началась"),
               QStringLiteral("Говори. Повторное нажатие — распознать текст"));

        QDir().mkpath(QDir(dataDir() + QStringLiteral("/tmp")).path());
        QFile::remove(wavPath());
        QFile::remove(outPath() + QStringLiteral(".txt"));
        logMsg(QStringLiteral("запись началась"));

        m_stopDeadline->stop();
        m_transcribeStarted = false;
        m_ffmpegClosing = false;
        // Аргументы ffmpeg заданы в конструкторе: стартуем через start() без списка.
        // Перезапись аргументов пустым списком (start("ffmpeg", {})) роняла ffmpeg
        // с code=1 сразу после старта — запись не шла, индикатор вис навсегда.
        m_ffmpeg->start();
        // Без явной задержки PipeWire может отдавать PCM порциями по 2 секунды.
        // При остановке parec недоставленная порция теряется.
        m_parec->start(QStringLiteral("parec"),
                       {QStringLiteral("--raw"), QStringLiteral("--format=s16le"),
                        QStringLiteral("--rate=16000"), QStringLiteral("--channels=1"),
                        QStringLiteral("--latency-msec=50"), QStringLiteral("--process-time-msec=20")});
        if (!m_ffmpeg->waitForStarted(1000) || !m_parec->waitForStarted(1000)) {
            logMsg(QStringLiteral("ОШИБКА записи: не удалось запустить parec/ffmpeg"));
            m_ffmpeg->kill();
            m_parec->kill();
            m_state = State::Idle;
            applyDesiredSettings();
            setOverlay();
            beep(QStringLiteral("beep_err"));
            notify(QStringLiteral("Ошибка записи"), QStringLiteral("Проверь parec, ffmpeg и микрофон"));
        }
    }

    void stopRecording()
    {
        // Добираем хвост последних слов, потом останавливаем parec.
        m_state = State::Transcribing;
        m_operationStage=QStringLiteral("FinalizingAudio");
        setOverlay();
        notify(QStringLiteral("Распознаю..."), QString());
        logMsg(QStringLiteral("запись остановлена, распознаю..."));

        // Страховка: если ffmpeg не завершится сам по EOF (или уже стоит),
        // deadline принудительно переведёт нас в распознавание.
        m_stopDeadline->start();
        QTimer::singleShot(kPostRollMs, Qt::PreciseTimer, this, [this]() {
            // закрываем источник: parec завершается, ffmpeg дочитает пайп до EOF
            // и корректно допишет WAV (концовка не теряется).
            if (m_parec->state() != QProcess::NotRunning) {
                m_parec->terminate();
            }
        });
    }

    void onRecordingFinished()
    {
        if (m_state == State::Recording) {
            // запись оборвалась сразу (микрофон недоступен, parec/ffmpeg не
            // поднялись) — не виснуть в Recording, корректно вернуться в покой.
            m_stopDeadline->stop();
            beep(QStringLiteral("beep_err"));
            logMsg(QStringLiteral("ОШИБКА записи: ffmpeg завершился при старте"));
            m_state = State::Idle;
            applyDesiredSettings();
            setOverlay();
            notify(QStringLiteral("Ошибка записи"), QStringLiteral("Проверь микрофон"));
            return;
        }
        if (m_state != State::Transcribing) {
            return;
        }
        startTranscribing();
    }

    // Страховочный путь: ffmpeg не доложил EOF вовремя — добиваем и распознаём.
    void onStopDeadline()
    {
        if (m_state != State::Transcribing) {
            return;
        }
        if (m_ffmpeg->state() != QProcess::NotRunning) {
            m_ffmpeg->kill(); // finished от kill тоже ведёт сюда через onRecordingFinished
        }
        startTranscribing();
    }

    // Дождаться, пока Qt перепишет из своего буфера весь звук в stdin ffmpeg,
    // и только потом закрыть канал (EOF), чтобы не обрезать хвост фразы.
    void flushAndCloseFfmpegInput()
    {
        if (m_ffmpeg == nullptr || m_ffmpeg->state() == QProcess::NotRunning) {
            return; // ffmpeg уже завершился — канал закрывать некому
        }
        if (m_ffmpegClosing) {
            return;
        }
        if (m_ffmpeg->bytesToWrite() > 0) {
            m_ffmpegClosing = true;
            QTimer::singleShot(3, this, [this]() {
                m_ffmpegClosing = false;
                flushAndCloseFfmpegInput();
            });
            return;
        }
        m_ffmpeg->closeWriteChannel();
    }

    void startTranscribing()
    {
        if (m_transcribeStarted) {
            return;
        }
        m_transcribeStarted = true;
        m_stopDeadline->stop();
        // Сигнал остановки звучит уже после записи и не попадает в конец фразы.
        beep(QStringLiteral("beep_stop"));
        archiveStart();
        if (m_audioPath.isEmpty()) {
            finishFailure();
            return;
        }
        m_outputPath = m_audioPath.left(m_audioPath.size() - QStringLiteral(".wav").size());
        if(m_recordingRecognizerFailed){
            m_recordingRecognizerFailed=false;
            finishFailure(m_recognizer->errorMessage(),true);
            return;
        }
        m_operationStage=m_recognizer->ready()?(m_jobVad?QStringLiteral("PreparingSpeech"):QStringLiteral("Decoding")):QStringLiteral("WaitingModel");
        emit operationStageChanged(m_operationStage);
        transcribe();
    }

    // Архивный цикл: папка на каждую запись с аудио и текстом распознавания.
    // Нужен, чтобы при повторении проблем («обрезается конец фразы») можно было
    // сравнить WAV и TXT одного цикла и понять, где теряется звук.
    void archiveStart()
    {
        const QString base = dataDir() + QStringLiteral("/dictations");
        QDir().mkpath(base);
        m_runDir = base + QLatin1Char('/')
                   + QDateTime::currentDateTime().toString(
                       QStringLiteral("yyyyMMdd-HHmmss-zzz"));
        QDir().mkpath(m_runDir);
        m_audioPath = m_runDir + QStringLiteral("/audio.wav");
        if (!QFile::copy(wavPath(), m_audioPath)) {
            m_audioPath.clear();
        }
        logMsg(QStringLiteral("архив записи: ") + m_runDir);
    }

    void archiveText(const QString &fallback)
    {
        if (m_runDir.isEmpty()) {
            return;
        }
        QString content = fallback;
        QFile fi(m_outputPath + QStringLiteral(".txt"));
        if (fi.open(QIODevice::ReadOnly | QIODevice::Text)) {
            content = QString::fromUtf8(fi.readAll());
            fi.close();
        }
        if (content.trimmed().isEmpty() && !fallback.trimmed().isEmpty()) {
            content = fallback;
        }
        QFile fo(m_runDir + QStringLiteral("/text.txt"));
        if (fo.open(QIODevice::WriteOnly | QIODevice::Text)) {
            fo.write(content.toUtf8());
            fo.close();
        }
        m_runDir.clear();
    }

    void transcribe()
    {
        const QString selectedModel = m_jobModel;
        if (m_appliedBackend!=QStringLiteral("npu")&&!m_appliedBackend.startsWith(QStringLiteral("gigaam-"))&&(!QFileInfo(selectedModel).isFile() || !QFileInfo(selectedModel).isReadable())) {
            logMsg(QStringLiteral("ОШИБКА: файл модели не найден/не читается: ") + selectedModel);
            finishFailure(QStringLiteral("Выбранный файл модели не найден или не читается"));
            return;
        }
        logMsg(QStringLiteral("запуск recognizer worker, модель: ") + selectedModel);
        notify(QStringLiteral("Распознаю..."), QString());
        m_recognizer->transcribe(m_audioPath, m_outputPath, hotwordPrompt());
    }

    void readResult()
    {
        QFile f(m_outputPath + QStringLiteral(".txt"));
        QString text;
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            text = QString::fromUtf8(f.readAll());
            text.replace(QLatin1Char('\n'), QLatin1Char(' '));
            text = text.simplified();
        }

        if (text.isEmpty()) {
            finishEmpty();
            return;
        }
        archiveText(QString());

        QFile h(historyPath());
        if (h.open(QIODevice::Append | QIODevice::Text)) {
            h.write(text.toUtf8());
            h.write("\n");
        }

        logMsg(QStringLiteral("готово: ") + text);
        m_operationStage = QStringLiteral("Копирование текста");
        emit operationStageChanged(m_operationStage);
        // KWin может активировать даже Tool с WindowDoesNotAcceptFocus.
        // Скрываем его до запуска wl-copy, чтобы фокус вернулся редактору.
        m_overlay->hide();
        m_output->publish(text, m_jobPaste);
    }

    void finishFailure(const QString &message = QStringLiteral("Повтори попытку"),bool notificationAlreadyShown=false)
    {
        if(!notificationAlreadyShown)beep(QStringLiteral("beep_err"));
        logMsg(QStringLiteral("ОШИБКА распознавания"));
        archiveText(QStringLiteral("ОШИБКА распознавания"));
        m_state = State::Idle;
        m_audioPath.clear();
        m_outputPath.clear();
        m_operationStage.clear();
        applyDesiredSettings();
        setOverlay();
        if(!notificationAlreadyShown)notify(QStringLiteral("Ошибка распознавания"), message);
    }

    void finishEmpty()
    {
        archiveText(QStringLiteral("ничего не распознано"));
        m_state = State::Idle;
        m_audioPath.clear();
        m_outputPath.clear();
        m_operationStage.clear();
        applyDesiredSettings();
        setOverlay();
        logMsg(QStringLiteral("ничего не распознано"));
        notify(QStringLiteral("Ничего не распознано"),
               QStringLiteral("Повтори: нажми клавишу, говори, нажми ещё раз"));
    }

    OverlayWidget *m_overlay = nullptr;
    DictationOutput *m_output;
    bool m_jobPaste = false;
    RecognizerService *m_recognizer = nullptr;
    FileTranscription *m_fileTranscription=nullptr;
    QString m_desiredModel,m_desiredVadPath;
    QString m_desiredBackend,m_desiredNpuModel,m_desiredNpuEnv;
    QString m_appliedBackend,m_appliedNpuModel,m_appliedNpuEnv;
    QString m_appliedModel,m_jobModel;
    QString m_appliedVadPath;
    bool m_desiredKeep=false,m_desiredVad=false,m_settingsPending=false,m_fileSelectionActive=false,m_quitting=false;
    bool m_appliedKeep=false,m_appliedVad=false;
    bool m_jobKeep=false,m_jobVad=false;
    bool m_recognizerErrorNotified=false;
    bool m_recordingRecognizerFailed=false;
    QString m_operationStage;
    QProcess *m_parec = nullptr;
    QProcess *m_ffmpeg = nullptr;
    QTimer *m_stopDeadline = nullptr;
    State m_state = State::Idle;
    bool m_transcribeStarted = false;
    bool m_ffmpegClosing = false;
    QString m_runDir;
    QString m_audioPath;
    QString m_outputPath;
    QString m_fileSource;
    QList<qint64> m_filePids;
};

// --- main ---------------------------------------------------------------

int main(int argc, char **argv)
{
    if (argc > 1 && QByteArray(argv[1]) == QByteArrayLiteral("--recognizer-worker")) {
        QCoreApplication worker(argc, argv);
        return runRecognizerWorker();
    }
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setApplicationName(QStringLiteral("whisper-hotkeyd"));
    app.setApplicationDisplayName(QStringLiteral("Whisper Dictation"));
    app.setApplicationVersion(QStringLiteral("0.2.0"));

    QKeySequence hotkey(QStringLiteral("Ctrl+E"));
    if (qEnvironmentVariableIsSet("WHISPER_HOTKEY")) {
        hotkey = QKeySequence(QString::fromLocal8Bit(qgetenv("WHISPER_HOTKEY")));
    }

    QAction *action = new QAction(&app);
    action->setObjectName(QStringLiteral("whisper-dictate"));
    action->setText(QStringLiteral("Whisper Dictation"));

    KGlobalAccel::self()->setDefaultShortcut(action, QList<QKeySequence>{hotkey});
    KGlobalAccel::self()->setShortcut(action, QList<QKeySequence>{hotkey});

    OverlayWidget overlay;
    DictationOutput output;
    TrayIndicator tray(&output, hotkey.toString());
    DictationController controller(&overlay, &output);

    QObject::connect(action, &QAction::triggered, &controller, &DictationController::toggle);
    QObject::connect(&tray,&TrayIndicator::quitRequested,&controller,&DictationController::requestQuit);
    QObject::connect(&controller,&DictationController::quitReady,&app,&QCoreApplication::quit);
    tray.configureFileDialog([&controller](){return controller.beginFileSelection();},
                             [&controller](){controller.endFileSelection();},
                             [&controller](const QString &src,const QString &dst,bool confirmed){return controller.startFileTranscription(src,dst,confirmed);},
                             [&controller](){controller.cancelFileTranscription();});
    QObject::connect(&tray,&TrayIndicator::settingsApplied,&controller,&DictationController::applySettings);
    QObject::connect(&controller, &DictationController::busyChanged,
                     &tray, [&tray](bool active, bool transcribing) {
                         tray.setState(active, transcribing);
                         if(active&&!transcribing)tray.setFileState(false,false,false);
                         else if(!active)tray.setFileState(true,false,false);
                     });
    QObject::connect(&controller,&DictationController::recognizerChanged,&tray,&TrayIndicator::setRecognizerState);
    QObject::connect(&controller,&DictationController::operationStageChanged,&tray,&TrayIndicator::setStage);
    QObject::connect(&controller,&DictationController::fileStateChanged,&tray,&TrayIndicator::setFileState);
    QObject::connect(&controller,&DictationController::fileProgressChanged,&tray,&TrayIndicator::setFileProgress);
    QObject::connect(&controller,&DictationController::fileFinished,&tray,&TrayIndicator::setFileResult);
    ResourceMonitor resources;
    QObject::connect(&controller,&DictationController::processRootsChanged,&resources,&ResourceMonitor::setProcesses);
    QObject::connect(&controller,&DictationController::busyChanged,&resources,&ResourceMonitor::setBusy);
    QObject::connect(&resources,&ResourceMonitor::metricsChanged,&tray,&TrayIndicator::setResourceMetrics);
    controller.publishCurrentState();
    resources.setProcesses({});resources.setBusy(false);resources.start();

    std::fprintf(stderr, "whisper-hotkeyd %s: hotkey=%s model=%s (idle: ~few MB RAM)\n",
                 app.applicationVersion().toUtf8().constData(),
                 hotkey.toString().toUtf8().constData(),
                 modelPath().toUtf8().constData());
    std::fflush(stderr);

    return app.exec();
}

#include "whisper-hotkeyd.moc"
