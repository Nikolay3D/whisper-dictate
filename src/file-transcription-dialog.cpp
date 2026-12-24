#include "file-transcription-dialog.h"
#include "transcription-paths.h"

#include <QCloseEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QProgressBar>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QHBoxLayout>

FileTranscriptionDialog::FileTranscriptionDialog(QWidget *parent):QDialog(parent)
{
    setWindowTitle(QStringLiteral("Распознать аудио"));resize(620,270);
    auto *layout=new QVBoxLayout(this);auto *form=new QFormLayout;
    m_source=new QLineEdit(this);m_source->setObjectName(QStringLiteral("audioPath"));
    m_destination=new QLineEdit(this);m_destination->setReadOnly(true);m_destination->setObjectName(QStringLiteral("textPath"));
    m_timedDestination=new QLineEdit(this);
    m_timedDestination->setReadOnly(true);
    m_timedDestination->setObjectName(QStringLiteral("timedTextPath"));
    auto *row=new QHBoxLayout;m_choose=new QPushButton(QStringLiteral("Выбрать файл…"),this);row->addWidget(m_source,1);row->addWidget(m_choose);
    form->addRow(QStringLiteral("Аудиофайл:"),row);form->addRow(QStringLiteral("Обычный TXT:"),m_destination);
    form->addRow(QStringLiteral("TXT с таймкодами:"),m_timedDestination);
    layout->addLayout(form);
    m_stage=new QLabel(QStringLiteral("Выберите аудиофайл"),this);m_progress=new QProgressBar(this);m_progress->setRange(0,100);m_progress->setValue(0);m_progress->setVisible(false);
    m_result=new QLabel(this);m_result->setTextFormat(Qt::PlainText);m_result->setTextInteractionFlags(Qt::TextSelectableByMouse);m_result->setWordWrap(true);layout->addWidget(m_stage);layout->addWidget(m_progress);layout->addWidget(m_result);
    auto *buttons=new QHBoxLayout;m_start=new QPushButton(QStringLiteral("Распознать"),this);m_stop=new QPushButton(QStringLiteral("Остановить"),this);auto *close=new QPushButton(QStringLiteral("Закрыть"),this);
    m_start->setObjectName(QStringLiteral("startTranscription"));m_stop->setObjectName(QStringLiteral("stopTranscription"));close->setObjectName(QStringLiteral("closeDialog"));buttons->addStretch();buttons->addWidget(m_start);buttons->addWidget(m_stop);buttons->addWidget(close);layout->addLayout(buttons);
    m_start->setEnabled(false);m_stop->setVisible(false);
    connect(m_choose,&QPushButton::clicked,this,&FileTranscriptionDialog::chooseFile);
    connect(m_source,&QLineEdit::textChanged,this,[this](){updateDestination();});
    connect(m_start,&QPushButton::clicked,this,&FileTranscriptionDialog::requestStart);
    connect(m_stop,&QPushButton::clicked,this,[this](){if(m_cancelCallback)m_cancelCallback();m_stage->setText(QStringLiteral("Останавливаю…"));m_stop->setEnabled(false);});
    connect(close,&QPushButton::clicked,this,&FileTranscriptionDialog::requestClose);
}

void FileTranscriptionDialog::setCallbacks(std::function<bool()> reserve,std::function<void()> release,
    std::function<bool(const QString &,const QString &,bool)> start,std::function<void()> cancel)
{m_reserve=std::move(reserve);m_release=std::move(release);m_startCallback=std::move(start);m_cancelCallback=std::move(cancel);}

void FileTranscriptionDialog::chooseFile()
{
    if(m_busy||!m_reserve||!m_reserve())return;
    const QString selected=QFileDialog::getOpenFileName(this,QStringLiteral("Выберите аудиофайл"),m_source->text(),QStringLiteral("Аудио (*.m4b *.mp3 *.wav *.flac *.ogg *.oga *.opus *.aac *.mp4 *.webm *.wma *.aiff *.aif *.amr *.mka *.ape);;Все файлы (*)"));
    if(m_release)m_release();
    if(selected.isEmpty())return;
    m_source->setText(selected);emit selectionChanged(selected,m_destination->text());
}

void FileTranscriptionDialog::updateDestination()
{
    const QFileInfo src(m_source->text().trimmed());
    const QString dst=src.fileName().isEmpty()?QString():src.dir().absoluteFilePath(src.completeBaseName()+QStringLiteral(".txt"));
    m_timedDestination->setText(timedTextPath(dst));
    m_destination->setText(dst);m_start->setEnabled(!m_busy&&src.isAbsolute()&&!dst.isEmpty());
    emit selectionChanged(m_source->text().trimmed(),dst);
}

void FileTranscriptionDialog::requestStart()
{
    if(m_busy||!m_startCallback||m_source->text().trimmed().isEmpty())return;
    if(!m_reserve||!m_reserve()){m_result->setText(QStringLiteral("Приложение занято"));return;}
    const QString src=m_source->text().trimmed(),dst=m_destination->text();
    bool confirmed=false;
    QStringList existing;
    for(const auto &path:{dst,timedTextPath(dst)})
        if(QFileInfo::exists(path))existing<<path;
    if(!existing.isEmpty()){
        QMessageBox box(QMessageBox::Question,QStringLiteral("Заменить существующие файлы?"),existing.join(QLatin1Char('\n')),QMessageBox::NoButton,this);
        box.setTextFormat(Qt::PlainText);
        auto *replace=box.addButton(QStringLiteral("Заменить"),QMessageBox::AcceptRole);auto *cancel=box.addButton(QStringLiteral("Отмена"),QMessageBox::RejectRole);box.setDefaultButton(cancel);box.exec();
        if(box.clickedButton()!=replace){if(m_release)m_release();return;}confirmed=true;
    }
    if(!m_startCallback(src,dst,confirmed)){m_result->setText(QStringLiteral("Приложение занято"));if(m_release)m_release();}
}

void FileTranscriptionDialog::setBusy(bool busy)
{
    m_busy=busy;m_source->setEnabled(!busy&&m_available);m_choose->setEnabled(!busy&&m_available);m_start->setEnabled(!busy&&m_available&&!m_source->text().trimmed().isEmpty());
    if(busy){m_result->clear();m_progress->setRange(0,0);m_progress->setValue(0);}
    m_stop->setVisible(busy);m_stop->setEnabled(busy);m_progress->setVisible(busy||m_progress->value()>0);
    if(!busy&&m_closePending){m_closePending=false;QDialog::accept();}
}
void FileTranscriptionDialog::setAvailable(bool available){m_available=available;if(!m_busy){m_source->setEnabled(available);m_choose->setEnabled(available);m_start->setEnabled(available&&!m_source->text().trimmed().isEmpty());}}
void FileTranscriptionDialog::setProgress(int percent,const QString &detail)
{if(percent<0){m_progress->setRange(0,0);}else{m_progress->setRange(0,100);m_progress->setValue(qBound(0,percent,100));}m_stage->setText(detail);}
void FileTranscriptionDialog::setResult(bool ok,bool empty,bool cancelled,const QString &message,const QString &path,int committedPercent)
{
    setBusy(false);
    const QString paths=path+QLatin1Char('\n')+timedTextPath(path);
    if(ok&&empty){m_stage->setText(QStringLiteral("Ничего не распознано"));m_result->setText(QStringLiteral("Файлы результата не записаны."));}
    else if(ok){m_stage->setText(QStringLiteral("Сохранены два TXT"));m_result->setText(paths);}
    else if(cancelled){m_stage->setText(QStringLiteral("Распознавание отменено"));m_result->setText(committedPercent>0?QStringLiteral("Сохранена часть: %1%\n%2").arg(committedPercent).arg(paths):QString());}
    else {m_stage->setText(message);m_result->setText(committedPercent>0?QStringLiteral("Сохранена часть: %1%\n%2").arg(committedPercent).arg(paths):QString());}
}
void FileTranscriptionDialog::requestClose(){if(m_busy){m_closePending=true;if(m_cancelCallback)m_cancelCallback();m_stage->setText(QStringLiteral("Останавливаю…"));m_stop->setEnabled(false);}else QDialog::accept();}
void FileTranscriptionDialog::closeEvent(QCloseEvent *event){if(m_busy){event->ignore();requestClose();}else QDialog::closeEvent(event);}
void FileTranscriptionDialog::reject(){if(m_busy){requestClose();return;}QDialog::reject();}
