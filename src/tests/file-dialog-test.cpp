#include "../file-transcription-dialog.h"

#include <QApplication>
#include <QLineEdit>
#include <QPushButton>
#include <QProgressBar>
#include <QTemporaryDir>
#include <QFile>

int main(int argc,char **argv)
{
    QApplication app(argc,argv);QTemporaryDir temp;if(!temp.isValid())return 1;
    const QString source=temp.filePath(QStringLiteral("лекция.part1.mp3"));QFile file(source);if(!file.open(QIODevice::WriteOnly))return 2;file.write("fixture");file.close();
    FileTranscriptionDialog dialog;bool reserved=false,started=false,cancelled=false;
    dialog.setCallbacks([&](){reserved=true;return true;},[&](){reserved=false;},[&](const QString &,const QString &dst,bool confirmed){started=dst.endsWith(QStringLiteral("лекция.part1.txt"))&&!confirmed;reserved=false;return true;},[&](){cancelled=true;});
    auto *audio=dialog.findChild<QLineEdit *>(QStringLiteral("audioPath"));auto *dest=dialog.findChild<QLineEdit *>(QStringLiteral("textPath"));auto *start=dialog.findChild<QPushButton *>(QStringLiteral("startTranscription"));auto *stop=dialog.findChild<QPushButton *>(QStringLiteral("stopTranscription"));
    if(!audio||!dest||!start||!stop)return 3;
    if(dialog.windowTitle()!=QStringLiteral("Распознать аудио")||start->text()!=QStringLiteral("Распознать"))return 11;
    audio->setText(source);if(dest->text()!=temp.filePath(QStringLiteral("лекция.part1.txt"))||!start->isEnabled())return 4;
    dialog.setAvailable(false);if(start->isEnabled()||audio->isEnabled())return 12;dialog.setAvailable(true);
    start->click();if(!started||reserved)return 5;
    dialog.show();dialog.setBusy(true);if(start->isEnabled()||!stop->isVisible())return 6;
    dialog.close();if(!cancelled||!dialog.isVisible())return 7;
    dialog.setResult(false,false,true,QStringLiteral("Распознавание отменено"),dest->text(),0);
    return dialog.isBusy()?8:0;
}
