// SPDX-License-Identifier: MIT
#include "../dictation-output.h"
#include <QApplication>
#include <QDBusMessage>
#include <QDBusVirtualObject>
#include <QFile>
#include <QElapsedTimer>
#include <QDBusArgument>
#include <QSettings>
#include <QTemporaryDir>
#include <linux/input-event-codes.h>

#define CHECK(condition) do { if (!(condition)) qFatal("Сбой на строке %d: %s", __LINE__, #condition); } while (false)

static void waitUntil(std::function<bool()> done)
{
    QElapsedTimer time;
    time.start();
    while (!done() && time.elapsed() < 3000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    CHECK(done());
}

// На отдельной шине имитируем ответы KDE, включая Response до ответа на сам метод.
class Desktop : public QDBusVirtualObject
{
public:
    bool locked = false;
    bool deny = false;
    bool keyError = false;
    int sessions = 0;
    int closes = 0;
    QList<QPair<int, uint>> keys;
    QString session;

    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &msg, const QDBusConnection &bus) override
    {
        if (msg.type() != QDBusMessage::MethodCallMessage) return false;
        const auto method = msg.member();
        const auto args = msg.arguments();
        if (method == "GetActive") return bus.send(msg.createReply(locked));
        if (method == "Close") {
            ++closes;
            return bus.send(msg.createReply());
        }
        if (method == "NotifyKeyboardKeycode") {
            CHECK(msg.signature() == "oa{sv}iu");
            CHECK(args[0].value<QDBusObjectPath>().path() == session);
            keys.append({args[2].toInt(), args[3].toUInt()});
            if (keyError) return bus.send(msg.createErrorReply(QDBusError::AccessDenied, "denied"));
            return bus.send(msg.createReply());
        }
        CHECK(msg.interface() == "org.freedesktop.portal.RemoteDesktop");
        const auto options = qdbus_cast<QVariantMap>(args.last());
        const QString sender = msg.service().mid(1).replace('.', '_');
        const QString path = msg.path() + "/request/" + sender + "/" + options.value("handle_token").toString();
        QVariantMap result;
        uint code = 0;
        if (method == "CreateSession") {
            ++sessions;
            session = msg.path() + "/session/" + sender + "/" + options.value("session_handle_token").toString();
            result.insert("session_handle", session);
        } else {
            CHECK(args[0].value<QDBusObjectPath>().path() == session);
            if (method == "SelectDevices") {
                CHECK(options.value("types").toUInt() == 1u);
                CHECK(!options.contains("restore_token"));
            } else {
                CHECK(method == "Start" && msg.signature() == "osa{sv}");
                if (deny) code = 1;
                result.insert("devices", 1u);
                result.insert("restore_token", "test-token");
            }
        }
        auto signal = QDBusMessage::createSignal(path, "org.freedesktop.portal.Request", "Response");
        CHECK(bus.send(signal << code << result));
        return bus.send(msg.createReply(QVariant::fromValue(QDBusObjectPath(path))));
    }
};

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    CHECK(dir.isValid());
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    QApplication app(argc, argv);
    auto service = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "mock");
    Desktop desktop;
    CHECK(service.registerService("org.freedesktop.portal.Desktop"));
    CHECK(service.registerService("org.freedesktop.ScreenSaver"));
    CHECK(service.registerVirtualObject("/", &desktop, QDBusConnection::SubPath));

    auto script = [&](const QString &name, const QByteArray &body) {
        QFile file(dir.filePath(name));
        CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("#!/bin/sh\n" + body + "\n");
        CHECK(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    };
    qputenv("PATH", dir.path().toUtf8());
    script("wl-copy", "/usr/bin/cat > \"$XDG_CONFIG_HOME/clipboard\"");
    script("wl-paste", "/usr/bin/cat \"$XDG_CONFIG_HOME/clipboard\"");

    DictationOutput output;
    bool done = false;
    bool error = false;
    QObject::connect(&output, &DictationOutput::finished, [&](const QString &, const QString &, bool failed) {
        error = failed;
        done = true;
    });
    auto publish = [&](bool paste, bool expectError) {
        done = false;
        output.publish(QStringLiteral("Тест + Qt — $HOME"), paste);
        waitUntil([&] { return done; });
        CHECK(error == expectError);
    };
    publish(false, false);
    CHECK(desktop.sessions == 0 && desktop.keys.isEmpty());
    output.setAutoPaste(true);
    waitUntil([&] { return output.ready(); });
    const auto token = dir.filePath("whisper-dictate/paste-restore-token");
    CHECK(QFile::exists(token));
    CHECK(!(QFile::permissions(token) & (QFile::ReadGroup | QFile::ReadOther)));
    const QList<QPair<int, uint>> expected{{KEY_LEFTCTRL, 1}, {KEY_V, 1}, {KEY_V, 0}, {KEY_LEFTCTRL, 0}};
    publish(true, false);
    CHECK(desktop.keys == expected);
    desktop.keys.clear();
    desktop.keyError = true;
    publish(true, true);
    CHECK(desktop.keys == expected && desktop.sessions == 1);
    desktop.keys.clear();
    desktop.locked = true;
    publish(true, true);
    desktop.locked = false;
    script("wl-paste", "echo other");
    publish(true, true);
    script("wl-copy", "exit 1");
    publish(true, true);
    CHECK(QFile::remove(dir.filePath("wl-copy")));
    publish(false, true);
    CHECK(desktop.keys.isEmpty());

    auto closed = QDBusMessage::createSignal(desktop.session, "org.freedesktop.portal.Session", "Closed");
    CHECK(service.send(closed << QVariantMap{}));
    waitUntil([&] { return !output.ready() && desktop.closes == 1; });
    desktop.deny = true;
    output.setAutoPaste(true);
    waitUntil([&] { return desktop.closes == 2; });
    CHECK(!output.ready());
    desktop.deny = false;
    output.setAutoPaste(true);
    waitUntil([&] { return output.ready(); });
    output.setAutoPaste(false);
    waitUntil([&] { return desktop.closes == 3; });
    CHECK(!QFile::exists(token));
    CHECK(!QSettings("whisper-dictate", "whisper-hotkeyd").value("autoPaste").toBool());
    return 0;
}
