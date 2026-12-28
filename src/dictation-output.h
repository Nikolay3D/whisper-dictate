// SPDX-License-Identifier: MIT
#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <functional>

class QDBusMessage;

// Один сеанс портала на всё время, пока включена автовставка.
class DictationOutput : public QObject
{
    Q_OBJECT
public:
    explicit DictationOutput(QObject *parent = nullptr);
    bool ready() const { return m_ready; }
    void setAutoPaste(bool enabled);
    void publish(const QString &text, bool autoPaste);

signals:
    void modeChanged(bool enabled, const QString &error);
    void finished(const QString &title, const QString &detail, bool error);

private slots:
    void response(uint code, const QVariantMap &results, const QDBusMessage &message);
    void closed(const QDBusMessage &message);

private:
    void request(const QString &method, QVariantList args, QVariantMap options = {});
    void reset(const QString &error = {});
    void verifyClipboard(const QByteArray &text);
    void paste();
    void clipboardCommand(const QString &program, const QStringList &args, const QByteArray &input,
                          std::function<void(bool, const QByteArray &)> done);

    QDBusConnection m_bus = QDBusConnection::sessionBus();
    QTimer m_timeout;
    QString m_request;
    QString m_session;
    QString m_method;
    bool m_ready = false;
};
