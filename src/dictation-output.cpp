// SPDX-License-Identifier: MIT
#include "dictation-output.h"

#include <QApplication>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QUuid>
#include <linux/input-event-codes.h>
#include <memory>

namespace {
const QString portal = QStringLiteral("org.freedesktop.portal.Desktop");
const QString desktop = QStringLiteral("/org/freedesktop/portal/desktop");
const QString remote = QStringLiteral("org.freedesktop.portal.RemoteDesktop");
const QString requestInterface = QStringLiteral("org.freedesktop.portal.Request");
const QString sessionInterface = QStringLiteral("org.freedesktop.portal.Session");
const QString unavailable = QStringLiteral("Автовставка недоступна. Выбран буфер обмена.");
const QString manual = QStringLiteral("Текст в буфере обмена — вставьте вручную");
constexpr uint keyboard = 1;

QString token()
{
    return QStringLiteral("whisper_") + QUuid::createUuid().toString(QUuid::Id128);
}

QDBusMessage remoteCall(const QString &method)
{
    return QDBusMessage::createMethodCall(portal, desktop, remote, method);
}

QString restorePath()
{
    const QSettings settings("whisper-dictate", "whisper-hotkeyd");
    return QFileInfo(settings.fileName()).absolutePath() + "/paste-restore-token";
}

void saveRestoreToken(const QByteArray &value)
{
    // У обычного файла QSettings могут быть права 0644. Токен храним отдельно.
    const auto path = restorePath();
    if (!value.isEmpty()) {
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly) &&
            file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) &&
            file.write(value) == value.size() && file.commit()) return;
    }
    QFile::remove(path);
}
}

DictationOutput::DictationOutput(QObject *parent) : QObject(parent)
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] { reset(unavailable); });
    auto *watcher = new QDBusServiceWatcher(portal, m_bus, QDBusServiceWatcher::WatchForUnregistration, this);
    connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this] {
        if (!m_session.isEmpty() || !m_request.isEmpty()) reset(unavailable);
    });
}

void DictationOutput::setAutoPaste(bool enabled)
{
    if (!enabled) {
        reset();
        return;
    }
    if (!m_session.isEmpty() || !m_request.isEmpty()) return;
    request(QStringLiteral("CreateSession"), {}, {{"session_handle_token", token()}});
}

void DictationOutput::request(const QString &method, QVariantList args, QVariantMap options)
{
    // Подписываемся до вызова, иначе быстрый Response может потеряться.
    const QString handle = token();
    const QString sender = m_bus.baseService().mid(1).replace('.', '_');
    m_request = desktop + "/request/" + sender + "/" + handle;
    m_method = method;
    if (!m_bus.connect(portal, m_request, requestInterface, "Response", this,
                       SLOT(response(uint,QVariantMap,QDBusMessage)))) {
        reset(unavailable);
        return;
    }
    options.insert("handle_token", handle);
    args.append(options);
    auto call = remoteCall(method);
    call.setArguments(args);
    m_timeout.start(120000);
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, path = m_request, watcher] {
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();
        if (path == m_request && (reply.isError() || reply.value().path() != path))
            reset(unavailable);
    });
}

void DictationOutput::response(uint code, const QVariantMap &results, const QDBusMessage &message)
{
    if (message.path() != m_request) return;
    m_timeout.stop();
    m_bus.disconnect(portal, m_request, requestInterface, "Response", this,
                     SLOT(response(uint,QVariantMap,QDBusMessage)));
    m_request.clear();
    if (code != 0) {
        reset(code == 1 ? QStringLiteral("Доступ к клавиатуре отменён. Выбран буфер обмена.") : unavailable);
        return;
    }
    QSettings settings("whisper-dictate", "whisper-hotkeyd");
    if (m_method == "CreateSession") {
        m_session = results.value("session_handle").toString();
        if (!m_session.startsWith(desktop + "/session/") ||
            !m_bus.connect(portal, m_session, sessionInterface, "Closed", this, SLOT(closed(QDBusMessage)))) {
            reset(unavailable);
            return;
        }
        QVariantMap options{{"types", keyboard}, {"persist_mode", 2u}};
        QFile restore(restorePath());
        if (restore.open(QIODevice::ReadOnly))
            options.insert("restore_token", QString::fromUtf8(restore.readAll()));
        request("SelectDevices", {QVariant::fromValue(QDBusObjectPath(m_session))}, options);
    } else if (m_method == "SelectDevices") {
        request("Start", {QVariant::fromValue(QDBusObjectPath(m_session)), QString()});
    } else if (results.value("devices").toUInt() & keyboard) {
        // Портал выдаёт новый одноразовый токен, если пользователь разрешил запомнить выбор.
        settings.setValue("autoPaste", true);
        settings.sync();
        saveRestoreToken(results.value("restore_token").toString().toUtf8());
        m_ready = true;
        emit modeChanged(true, {});
    } else {
        reset(unavailable);
    }
}

void DictationOutput::closed(const QDBusMessage &message)
{
    if (message.path() == m_session) reset(unavailable);
}

void DictationOutput::reset(const QString &error)
{
    m_timeout.stop();
    if (!m_request.isEmpty()) {
        m_bus.disconnect(portal, m_request, requestInterface, "Response", this,
                         SLOT(response(uint,QVariantMap,QDBusMessage)));
        m_bus.send(QDBusMessage::createMethodCall(portal, m_request, requestInterface, "Close"));
        m_request.clear();
    }
    if (!m_session.isEmpty()) {
        m_bus.disconnect(portal, m_session, sessionInterface, "Closed", this, SLOT(closed(QDBusMessage)));
        m_bus.send(QDBusMessage::createMethodCall(portal, m_session, sessionInterface, "Close"));
        m_session.clear();
    }
    m_ready = false;
    QSettings settings("whisper-dictate", "whisper-hotkeyd");
    settings.setValue("autoPaste", false);
    saveRestoreToken({});
    emit modeChanged(false, error);
}

void DictationOutput::clipboardCommand(const QString &program, const QStringList &args, const QByteArray &input,
                                       std::function<void(bool, const QByteArray &)> done)
{
    auto *process = new QProcess(this);
    connect(process, &QProcess::errorOccurred, this, [process, done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            done(false, {});
        }
    });
    connect(process, &QProcess::finished, this, [process, done](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        done(status == QProcess::NormalExit && code == 0, process->readAllStandardOutput());
    });
    QTimer::singleShot(2000, process, &QProcess::kill);
    process->start(program, args);
    if (!input.isEmpty()) process->write(input);
    process->closeWriteChannel();
}

void DictationOutput::publish(const QString &text, bool autoPaste)
{
    const QByteArray utf8 = text.toUtf8();
    clipboardCommand("wl-copy", {"--type", "text/plain;charset=utf-8"}, utf8,
                     [this, text, utf8, autoPaste](bool ok, const QByteArray &) {
        if (!ok) {
            emit finished(QStringLiteral("Не удалось скопировать текст"),
                          QStringLiteral("Проверьте wl-copy. Текст сохранён в архиве диктовок."), true);
        } else if (!autoPaste) {
            emit finished(QStringLiteral("Готово — Ctrl+V"), text, false);
        } else {
            verifyClipboard(utf8);
        }
    });
}

void DictationOutput::verifyClipboard(const QByteArray &text)
{
    // Не посылаем Ctrl+V, если за время копирования буфер уже изменился.
    clipboardCommand("wl-paste", {"--no-newline", "--type", "text/plain;charset=utf-8"}, {},
                     [this, text](bool ok, const QByteArray &actual) {
        if (!ok || actual != text) {
            emit finished(QStringLiteral("Автовставка пропущена"),
                          QStringLiteral("Не удалось подтвердить содержимое буфера. Текст сохранён в архиве."), true);
            return;
        }
        const auto call = QDBusMessage::createMethodCall("org.freedesktop.ScreenSaver",
            "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver", "GetActive");
        auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, 500), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
            QDBusPendingReply<bool> locked = *watcher;
            watcher->deleteLater();
            if (locked.isError() || locked.value() || !m_ready || QApplication::activeWindow() ||
                QApplication::activePopupWidget()) {
                emit finished(QStringLiteral("Автовставка пропущена"), manual, true);
                return;
            }
            paste();
        });
    });
}

void DictationOutput::paste()
{
    // События идут по одному соединению в порядке отправки. Отпускаем обе
    // клавиши без ожидания ответов, даже если на одно из нажатий придёт ошибка.
    struct Batch { int remaining = 4; bool failed = false; };
    const auto batch = std::make_shared<Batch>();
    for (const auto &[key, state] : {std::pair{KEY_LEFTCTRL, 1u}, {KEY_V, 1u}, {KEY_V, 0u}, {KEY_LEFTCTRL, 0u}}) {
        auto call = remoteCall("NotifyKeyboardKeycode");
        call << QDBusObjectPath(m_session) << QVariantMap{} << key << state;
        auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, 1000), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, batch, watcher] {
            batch->failed |= watcher->isError();
            watcher->deleteLater();
            if (--batch->remaining) return;
            if (batch->failed) {
                emit finished(QStringLiteral("Не удалось отправить Ctrl+V"), manual, true);
            } else {
                emit finished(QStringLiteral("Готово — отправлено Ctrl+V"), {}, false);
            }
        });
    }
}
