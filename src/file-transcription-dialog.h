#pragma once

#include <QDialog>
#include <functional>

class QLineEdit;
class QLabel;
class QPushButton;
class QProgressBar;

class FileTranscriptionDialog final : public QDialog
{
    Q_OBJECT
public:
    explicit FileTranscriptionDialog(QWidget *parent = nullptr);
    void setCallbacks(std::function<bool()> reserve,
                      std::function<void()> release,
                      std::function<bool(const QString &,const QString &,bool)> start,
                      std::function<void()> cancel);
    void setBusy(bool busy);
    void setAvailable(bool available);
    void setProgress(int percent,const QString &detail);
    void setResult(bool ok,bool empty,bool cancelled,const QString &message,
                   const QString &path,int committedPercent);
    bool isBusy() const { return m_busy; }

signals:
    void selectionChanged(const QString &source,const QString &destination);

protected:
    void closeEvent(QCloseEvent *event) override;
    void reject() override;

private:
    void chooseFile();
    void updateDestination();
    void requestStart();
    void requestClose();

    QLineEdit *m_source=nullptr,*m_destination=nullptr,*m_timedDestination=nullptr;
    QLabel *m_stage=nullptr,*m_result=nullptr;
    QProgressBar *m_progress=nullptr;
    QPushButton *m_choose=nullptr,*m_start=nullptr,*m_stop=nullptr;
    std::function<bool()> m_reserve;
    std::function<void()> m_release;
    std::function<bool(const QString &,const QString &,bool)> m_startCallback;
    std::function<void()> m_cancelCallback;
    bool m_busy=false,m_closePending=false,m_available=true;
};
