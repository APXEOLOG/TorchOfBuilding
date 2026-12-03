#include "LinkHandler.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>

namespace linkhandler {

namespace {

// A link handed over by a later start is at most a share code's 256K characters plus the scheme.
constexpr qint64 kMaxLink = 300 * 1024;

bool devRun() { return !qEnvironmentVariableIsEmpty("TOB_SETTINGS_DIR"); }

// One server per user (and per dev settings folder, so a window check never talks to the user's own open window).
QString serverName() {
    const QString who = devRun() ? qEnvironmentVariable("TOB_SETTINGS_DIR") : QDir::homePath();
    return "TorchOfBuilding-links-" +
           QString::fromLatin1(QCryptographicHash::hash(who.toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
}

} // namespace

std::optional<Target> parse(const QString& link) {
    const QUrl url(link.trimmed());
    if (!url.isValid() || url.scheme().compare(kScheme, Qt::CaseInsensitive) != 0 ||
        url.host().compare("import", Qt::CaseInsensitive) != 0)
        return std::nullopt;
    QString what = url.path(QUrl::FullyDecoded);
    while (what.startsWith('/')) what.remove(0, 1);
    while (what.endsWith('/')) what.chop(1);
    if (what.startsWith("TOB1:")) return Target{{}, what};
    static const QRegularExpression id("^[A-Za-z0-9]{8}$");
    if (id.match(what).hasMatch()) return Target{what, {}};
    return std::nullopt;
}

QString startLink() {
    const QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i)
        if (args[i].startsWith(QString(kScheme) + ":", Qt::CaseInsensitive)) return args[i];
    return {};
}

bool forward(const QString& link) {
    QLocalSocket socket;
    socket.connectToServer(serverName());
    if (!socket.waitForConnected(1500)) return false;
    socket.write(link.toUtf8() + '\n');
    socket.flush();
    const bool sent = socket.waitForBytesWritten(3000);
    socket.disconnectFromServer();
    return sent;
}

bool beforeWindow() {
    // Dev: TOB_SETTINGS_DIR=<folder> keeps settings (and the autosave) there instead of the user's own.
    if (const QString dir = qEnvironmentVariable("TOB_SETTINGS_DIR"); !dir.isEmpty()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);
    }
    const QString link = startLink();
    return !link.isEmpty() && forward(link);
}

void listen(QObject* owner, std::function<void(const QString& link)> open) {
    auto* server = new QLocalServer(owner);
    server->setSocketOptions(QLocalServer::UserAccessOption);   // this Windows user only
    if (!server->listen(serverName())) {
        QLocalServer::removeServer(serverName());   // a crashed run's leftover
        server->listen(serverName());
    }
    QObject::connect(server, &QLocalServer::newConnection, server, [server, open] {
        while (QLocalSocket* socket = server->nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket, open] {
                if (socket->bytesAvailable() > kMaxLink) return socket->abort();
                if (!socket->canReadLine()) return;
                open(QString::fromUtf8(socket->readLine()).trimmed());
            });
        }
    });
}

QString openCommand(const QString& exe) { return "\"" + QDir::toNativeSeparators(exe) + "\" \"%1\""; }

bool registrationWanted() { return QSettings().value("links/registerScheme", true).toBool(); }

void setRegistrationWanted(bool on) {
    QSettings().setValue("links/registerScheme", on);
#ifdef Q_OS_WIN
    if (devRun()) return;
    if (on) return registerScheme();
    QSettings("HKEY_CURRENT_USER\\Software\\Classes", QSettings::NativeFormat).remove(kScheme);
#endif
}

void registerScheme() {
#ifdef Q_OS_WIN
    if (devRun() || !registrationWanted()) return;
    const QString exe = QCoreApplication::applicationFilePath();
    QSettings key(QString("HKEY_CURRENT_USER\\Software\\Classes\\") + kScheme, QSettings::NativeFormat);
    if (key.value("shell/open/command/Default").toString() == openCommand(exe)) return;   // already this exe
    key.setValue("Default", "URL:TorchOfBuilding");
    key.setValue("URL Protocol", "");
    key.setValue("DefaultIcon/Default", "\"" + QDir::toNativeSeparators(exe) + "\",0");
    key.setValue("shell/open/command/Default", openCommand(exe));
#endif
}

} // namespace linkhandler
