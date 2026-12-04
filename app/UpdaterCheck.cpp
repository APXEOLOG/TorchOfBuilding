// The window check's updater part: version order, a stand-in GitHub serving a release (its list, zip and checksum),
// the download and unpacking, the hand-over script on a scratch folder, and the build reopened where it was.
#include "FeedbackCheck.h"
#include "MainWindow.h"
#include "Updater.h"

#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <map>

#include <nlohmann/json.hpp>

namespace {

// GETs only: each path answers with fixed bytes.
struct Files : QTcpServer {
    std::map<QString, QByteArray> files;
    Files() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    const QByteArray head = socket->readAll();
                    const QString path = QString::fromLatin1(head.split(' ').value(1));
                    const auto it = files.find(path);
                    const QByteArray body = it == files.end() ? QByteArray("not found") : it->second;
                    socket->write((it == files.end() ? "HTTP/1.1 404 Not Found" : "HTTP/1.1 200 OK") +
                                  QByteArray("\r\nConnection: close\r\nContent-Length: ") + QByteArray::number(body.size()) +
                                  "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
};

bool waitUntil(const std::function<bool()>& done, int ms) {
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

void writeFile(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(bytes);
}

QByteArray readFile(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

int runCmd(const QString& program, const QStringList& args, int ms = 60000) {
    QProcess p;
    p.start(program, args);
    if (!p.waitForFinished(ms)) return -1;
    return p.exitCode();
}

QString tarExe() { return QDir(qEnvironmentVariable("SystemRoot", "C:\\Windows")).filePath("System32/tar.exe"); }

void checkVersions(const std::function<void(bool, const QString&)>& check) {
    using updater::compareVersions;
    check(compareVersions("0.10.0-alpha", "0.9.3-alpha") > 0 && compareVersions("v0.10.0-alpha", "0.10.0-alpha") == 0 &&
              compareVersions("0.1.0-alpha.14", "0.1.0-alpha.9") > 0 && compareVersions("1.0.0", "1.0.0-beta") > 0 &&
              compareVersions("1.0.0-alpha", "1.0.0-beta") < 0 && compareVersions("0.10.1-alpha", "0.10.0") > 0,
          "versions order as releases do (0.10.0 after 0.9.3, alpha.14 after alpha.9, a release after its betas)");
}

// The download through the stand-in: the newest release found, fetched, checked and unpacked, the script written.
void checkDownload(QWidget& w, const std::function<void(bool, const QString&)>& check, const QString& scratch) {
    // A package as package.ps1 zips it: one folder with the exe and data.
    const QString pkg = QDir(scratch).filePath("pkg/TorchOfBuilding-99.0.0");
    writeFile(pkg + "/TorchOfBuilding.exe", "new exe");
    writeFile(pkg + "/data/new.txt", "new");
    const QString zip = QDir(scratch).filePath("pkg.zip");
    runCmd(tarExe(), {"-a", "-c", "-f", QDir::toNativeSeparators(zip), "-C", QDir::toNativeSeparators(QDir(scratch).filePath("pkg")),
                      "TorchOfBuilding-99.0.0"});
    const QByteArray bytes = readFile(zip);
    check(!bytes.isEmpty(), "the stand-in package is zipped");

    Files server;
    server.listen(QHostAddress::LocalHost);
    const QString base = QString("http://127.0.0.1:%1").arg(server.serverPort());
    auto release = [&](const char* tag, bool draft, bool withSum) {
        nlohmann::json assets = nlohmann::json::array({{{"name", std::string("TorchOfBuilding-") + (tag + 1) + ".zip"},
                                                        {"browser_download_url", (base + "/zip").toStdString()},
                                                        {"size", bytes.size()}}});
        if (withSum)
            assets.push_back({{"name", std::string("TorchOfBuilding-") + (tag + 1) + ".zip.sha256"},
                              {"browser_download_url", (base + "/sha").toStdString()}});
        return nlohmann::json{{"tag_name", tag}, {"draft", draft}, {"body", "## New\n- things"},
                              {"html_url", "https://example.invalid/release"}, {"assets", assets}};
    };
    // A draft (never offered), a newer one with no checksum (skipped), an older one, and the one to take.
    const nlohmann::json list = {release("v100.0.0", true, true), release("v101.0.0", false, false),
                                 release("v0.0.1", false, true), release("v99.0.0", false, true)};
    server.files["/releases?per_page=20"] = QByteArray::fromStdString(list.dump());
    server.files["/zip"] = bytes;
    server.files["/sha"] = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() + "  pkg.zip\n";
    qputenv("TOB_UPDATE_URL", base.toUtf8());

    bool answered = false;
    std::optional<updater::Release> found;
    updater::check(&w, [&](bool ok, const updater::Release* newer, const QString&) {
        answered = ok;
        if (newer) found = *newer;
    });
    waitUntil([&] { return answered; }, 10000);
    check(found && found->version == "99.0.0" && found->zipUrl == base + "/zip" && found->notes.contains("things"),
          "the check finds the newest published release with a checksum, past drafts");
    if (!found) return;

    const QString install = QDir(scratch).filePath("install");
    QDir().mkpath(install);
    bool done = false, ok = false;
    QString script;
    updater::prepare(&w, *found, install, [&](bool good, const QString& s, const QString&) {
        done = true;
        ok = good;
        script = s;
    });
    waitUntil([&] { return done; }, 30000);
    const QString unpacked = QDir(QDir::tempPath()).filePath("TorchOfBuilding-update-99.0.0/TorchOfBuilding-99.0.0/data/new.txt");
    check(ok && QFile::exists(script) && QFile::exists(unpacked), "the update downloads, matches its checksum and unpacks");

    // A wrong checksum stops it before anything is unpacked.
    server.files["/sha"] = QByteArray(64, '0');
    done = ok = false;
    QString error;
    updater::prepare(&w, *found, install, [&](bool good, const QString&, const QString& e) {
        done = true;
        ok = good;
        error = e;
    });
    waitUntil([&] { return done; }, 30000);
    check(done && !ok && error.contains("checksum"), "a download that does not match its checksum is refused");
    qunsetenv("TOB_UPDATE_URL");
    QDir(QDir(QDir::tempPath()).filePath("TorchOfBuilding-update-99.0.0")).removeRecursively();
}

// The hand-over script on a scratch install: waits for a process that has ended, copies, keeps the player's files.
void checkSwap(const std::function<void(bool, const QString&)>& check, const QString& scratch, QStringList& lines) {
    const QString from = QDir(scratch).filePath("swap/new"), install = QDir(scratch).filePath("swap/install");
    writeFile(from + "/data/new.txt", "new");
    writeFile(from + "/data/builds/example.json", "new example");
    writeFile(install + "/data/builds/example.json", "old example");
    writeFile(install + "/data/builds/mine.json", "the player's own");
    // A program the script itself never runs (it runs cmd, tasklist, find, ping and robocopy).
    QProcess ended;
    ended.start(QDir(qEnvironmentVariable("SystemRoot", "C:/Windows")).filePath("System32/hostname.exe"));
    ended.waitForStarted();
    const qint64 pid = ended.processId();
    ended.waitForFinished();
    const QString script = updater::writeSwapScript(from, install, pid, "hostname.exe");
    const int code = runCmd(qEnvironmentVariable("ComSpec", "cmd.exe"), {"/c", QDir::toNativeSeparators(script)});
    const QByteArray log = readFile(QDir(QFileInfo(script).absolutePath()).filePath("update.log"));
    check(code == 0 && log.contains("OK") && readFile(install + "/data/new.txt") == "new" &&
              readFile(install + "/data/builds/example.json") == "new example" &&
              readFile(install + "/data/builds/mine.json") == "the player's own",
          "the hand-over copies the new files over the old ones and keeps the player's own");
    if (code != 0 || !log.contains("OK"))
        lines << QString("     hand-over exit %1, log: %2").arg(code).arg(QString::fromLocal8Bit(log).simplified().left(400));
}

} // namespace

// The build as the player left it, reopened by the next version: unsaved edits, the file and the open tabs.
void checkUpdates(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines) {
    check(w.findChild<QAction*>("checkUpdates") && w.findChild<QAction*>("settingCheckUpdates"),
          "Help has Check for updates and Settings has Check for updates on start");
    checkVersions(check);
    QTemporaryDir scratch;
    checkDownload(w, check, scratch.path());
    checkSwap(check, scratch.path(), lines);

    auto* mw = qobject_cast<MainWindow*>(&w);
    auto* edit = w.findChild<QTabWidget*>("editTabs");
    auto* result = w.findChild<QTabWidget*>("resultTabs");
    if (!mw || !edit || !result) return check(false, "the window and its tabs are found");
    const nlohmann::json before = mw->build_, savedBefore = mw->saved_;
    const QString pathBefore = mw->buildPath_;
    const bool dirtyBefore = mw->dirty_;
    const int editBefore = edit->currentIndex(), resultBefore = result->currentIndex();
    mw->build_["_comment"] = "resume check";
    mw->setDirty(true);
    edit->setCurrentIndex(2);
    result->setCurrentIndex(1);
    const bool written = mw->writeResume();
    mw->setBuild(before);   // as a fresh start would open
    edit->setCurrentIndex(0);
    result->setCurrentIndex(0);
    const bool resumed = mw->resumeAfterUpdate();
    check(written && resumed && mw->build_.value("_comment", "") == "resume check" && mw->dirty_ &&
              w.windowTitle().contains('*') && mw->buildPath_ == pathBefore && edit->currentIndex() == 2 &&
              result->currentIndex() == 1,
          "after an update the build reopens as it was left: unsaved edits, its file and the open tabs");
    check(!mw->resumeAfterUpdate(), "and only once");
    lines << "     update hand-over left the build at " + QString::fromStdString(mw->build_.value("_comment", ""));
    // Back to the build the rest of the check expects.
    mw->setBuild(before);
    mw->saved_ = savedBefore;
    mw->buildPath_ = pathBefore;
    mw->setDirty(dirtyBefore);
    edit->setCurrentIndex(editBefore);
    result->setCurrentIndex(resultBefore);
}
