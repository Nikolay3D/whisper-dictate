#pragma once

#include <QWidget>
#include <QProcess>
#include <QTimer>

class QComboBox;
class QLineEdit;
class QPushButton;
class QPlainTextEdit;
class QDialog;
class QLabel;
class QProgressBar;
class QToolButton;

class NpuSettingsWidget : public QWidget
{
    Q_OBJECT
public:
    explicit NpuSettingsWidget(QWidget *parent=nullptr);
    ~NpuSettingsWidget() override;
    QString backend() const;
    QString modelPath() const;
    QString envPath() const;
    bool gigaamSelected() const {return m_gigaamSelected;}
    bool verified() const {return m_verified;}
    bool checking() const {return m_checking;}
    bool preparing() const {return m_preparing;}
    void check();
    void prepare();
signals:
    void backendChanged(bool npu);
    void checkFinished(bool ok);
    void checkingChanged(bool checking);
private:
    void finish(bool ok,const QString &message);
    void finishPrepare(bool ok,const QString &message);
    void setBusy(bool busy);
    void setStatus(const QString &title,const QString &description,int icon,bool busy=false);
    void showDetails();
    QComboBox *m_backend;
    QComboBox *m_models;
    QLineEdit *m_model,*m_env;
    QPushButton *m_check,*m_prepare,*m_chooseModel,*m_detailsButton;
    QPlainTextEdit *m_report;
    QLabel *m_title,*m_description,*m_icon;
    QProgressBar *m_progress;
    QToolButton *m_advancedToggle;
    QDialog *m_detailsDialog;
    QWidget *m_options,*m_advanced;
    QProcess m_probe,m_setup;
    QTimer m_timeout,m_setupTimeout;
    bool m_gigaamSelected=false;
    bool m_verified=false,m_checking=false,m_preparing=false;
};
