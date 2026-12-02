#include "Updater.h"

#include <QApplication>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDate>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>

#include <optional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifndef TOB_VERSION
#define TOB_VERSION "0.0.0-dev"
#endif

namespace updater {

namespace {

constexpr const char* kReleasesBase = "https://api.github.com/repos/tlidpscalc/TorchOfBuilding";

QNetworkAccessManager& network() {
    static QNetworkAccessManager* manager = new QNetworkAccessManager;   // lives as long as the app
    return *manager;
}

QNetworkRequest request(const QString& url) {
    QNetworkRequest r{QUrl(url)};
    r.setHeader(QNetworkRequest::UserAgentHeader, QString("TorchOfBuilding/" TOB_VERSION));
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    r.setTransferTimeout(60'000);
    return r;
}

QString releasesBase() {
    QString url = qEnvironmentVariable("TOB_UPDATE_URL");
    if (url.isEmpty()) url = kReleasesBase;
    while (url.endsWith('/')) url.chop(1);
    return url;
}

// "0.10.0-alpha.3" -> {0, 10, 0} and {"alpha", "3"}.
void splitVersion(QString v, QList<int>& core, QStringList& pre) {
    if (v.startsWith('v') || v.startsWith('V')) v.remove(0, 1);
    v = v.section('+', 0, 0);   // build metadata does not order
    const QString main = v.section('-', 0, 0), rest = v.section('-', 1);
    for (const QString& part : main.split('.')) core << part.toInt();
    while (core.size() < 3) core << 0;
    if (!rest.isEmpty()) pre = rest.split('.');
}

bool writable(const QString& dir) {
    QFile probe(QDir(dir).filePath(".update_probe"));
    if (!probe.open(QIODevice::WriteOnly)) return false;
    probe.close();
    probe.remove();
    return true;
}

// The folder in the unpacked zip that holds TorchOfBuilding.exe (package.ps1 zips one folder, TorchOfBuilding-<v>).
QString packageRoot(const QString& unpacked) {
    if (QFile::exists(QDir(unpacked).filePath("TorchOfBuilding.exe"))) return unpacked;
    for (const QFileInfo& sub : QDir(unpacked).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (QFile::exists(QDir(sub.filePath()).filePath("TorchOfBuilding.exe"))) return sub.filePath();
    return {};
}

std::optional<Release> newestOf(const nlohmann::json& list) {
    std::optional<Release> best;
    if (!list.is_array()) return best;
    for (const auto& r : list) {
        if (!r.is_object() || r.value("draft", false) || !r.contains("tag_name") || !r["tag_name"].is_string()) continue;
        Release rel;
        rel.version = QString::fromStdString(r["tag_name"].get<std::string>());
        if (rel.version.startsWith('v')) rel.version.remove(0, 1);
        if (r.contains("body") && r["body"].is_string()) rel.notes = QString::fromStdString(r["body"].get<std::string>());
        if (r.contains("html_url") && r["html_url"].is_string()) rel.page = QString::fromStdString(r["html_url"].get<std::string>());
        const QString zipName = "TorchOfBuilding-" + rel.version + ".zip";
        for (const auto& a : r.value("assets", nlohmann::json::array())) {
            if (!a.is_object() || !a.contains("name") || !a.contains("browser_download_url")) continue;
            const QString name = QString::fromStdString(a["name"].get<std::string>());
            const QString url = QString::fromStdString(a["browser_download_url"].get<std::string>());
            if (name == zipName) {
                rel.zipUrl = url;
                rel.zipSize = a.value("size", 0LL);
            } else if (name == zipName + ".sha256") {
                rel.sha256Url = url;
            }
        }
        if (rel.zipUrl.isEmpty() || rel.sha256Url.isEmpty()) continue;
        if (compareVersions(rel.version, currentVersion()) > 0 && (!best || compareVersions(rel.version, best->version) > 0))
            best = rel;
    }
    return best;
}

QString sha256Of(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&f);
    return QString::fromLatin1(hash.result().toHex());
}

// Unpacks with Windows' own tar (bsdtar reads zip), then checks the result and writes the hand-over script.
void unpack(QObject* context, const QString& zip, const QString& folder, const QString& install, Prepared done) {
    auto* tar = new QProcess(context);
    QObject::connect(tar, &QProcess::finished, context, [=](int code, QProcess::ExitStatus status) {
        tar->deleteLater();
        const QString root = packageRoot(folder);
        if (status != QProcess::NormalExit || code != 0 || root.isEmpty())
            return done(false, {}, "could not unpack the download (" + QString::fromLocal8Bit(tar->readAllStandardError()).trimmed() + ")");
        done(true, writeSwapScript(root, install, QCoreApplication::applicationPid(),
                                   QFileInfo(QCoreApplication::applicationFilePath()).fileName()), {});
    });
    const QString system = qEnvironmentVariable("SystemRoot", "C:\\Windows");
    tar->start(QDir(system).filePath("System32/tar.exe"), {"-xf", QDir::toNativeSeparators(zip), "-C", QDir::toNativeSeparators(folder)});
}

void startHidden(const QString& script) {
    QProcess process;
    process.setProgram(qEnvironmentVariable("ComSpec", "cmd.exe"));
    process.setArguments({"/c", QDir::toNativeSeparators(script)});
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= CREATE_NO_WINDOW; });
#endif
    process.startDetached();
}

void showUpdate(QWidget* window, const Release& release, std::function<bool()> closeForUpdate);

} // namespace

int compareVersions(const QString& a, const QString& b) {
    QList<int> ca, cb;
    QStringList pa, pb;
    splitVersion(a, ca, pa);
    splitVersion(b, cb, pb);
    for (int i = 0; i < 3; ++i)
        if (ca[i] != cb[i]) return ca[i] < cb[i] ? -1 : 1;
    if (pa.isEmpty() || pb.isEmpty()) return pa.isEmpty() == pb.isEmpty() ? 0 : (pa.isEmpty() ? 1 : -1);
    for (qsizetype i = 0; i < std::min(pa.size(), pb.size()); ++i) {
        bool na = false, nb = false;
        const int ia = pa[i].toInt(&na), ib = pb[i].toInt(&nb);
        if (na && nb && ia != ib) return ia < ib ? -1 : 1;
        if (na != nb) return na ? -1 : 1;   // numbers order before words
        if (!na && pa[i] != pb[i]) return pa[i] < pb[i] ? -1 : 1;
    }
    return pa.size() == pb.size() ? 0 : (pa.size() < pb.size() ? -1 : 1);
}

QString currentVersion() { return QString(TOB_VERSION); }

QString installDir() { return QCoreApplication::applicationDirPath(); }

bool isPackaged() { return QFile::exists(QDir(installDir()).filePath("data/package.json")); }

void check(QObject* context, Found found) {
    QNetworkRequest r = request(releasesBase() + "/releases?per_page=20");
    r.setRawHeader("Accept", "application/vnd.github+json");
    QNetworkReply* reply = network().get(r);
    QPointer<QObject> alive(context);
    QObject::connect(reply, &QNetworkReply::finished, reply, [reply, alive, found] {
        reply->deleteLater();
        if (!alive) return;
        if (reply->error() != QNetworkReply::NoError) return found(false, nullptr, reply->errorString());
        const auto list = nlohmann::json::parse(reply->readAll().toStdString(), nullptr, false);
        if (list.is_discarded()) return found(false, nullptr, "the release list could not be read");
        const auto best = newestOf(list);
        found(true, best ? &*best : nullptr, {});
    });
}

void prepare(QObject* context, const Release& release, const QString& install, Prepared done,
             std::function<void(qint64, qint64)> progress) {
    const QString folder = QDir(QDir::tempPath()).filePath("TorchOfBuilding-update-" + release.version);
    QDir(folder).removeRecursively();
    QDir().mkpath(folder);
    const QString zip = QDir(folder).filePath("package.zip");
    QPointer<QObject> alive(context);
    // The checksum first (a few bytes), then the zip, written to disk as it arrives.
    QNetworkReply* sumReply = network().get(request(release.sha256Url));
    QObject::connect(sumReply, &QNetworkReply::finished, sumReply, [=] {
        sumReply->deleteLater();
        if (!alive) return;
        if (sumReply->error() != QNetworkReply::NoError) return done(false, {}, "checksum: " + sumReply->errorString());
        const QString expected = QString::fromLatin1(sumReply->readAll()).trimmed().section(QRegularExpression("\\s+"), 0, 0).toLower();
        auto* file = new QFile(zip);
        if (!file->open(QIODevice::WriteOnly)) {
            delete file;
            return done(false, {}, "cannot write " + zip);
        }
        QNetworkReply* zipReply = network().get(request(release.zipUrl));
        QObject::connect(zipReply, &QNetworkReply::readyRead, zipReply, [zipReply, file] { file->write(zipReply->readAll()); });
        if (progress) QObject::connect(zipReply, &QNetworkReply::downloadProgress, alive.data(), progress);
        QObject::connect(zipReply, &QNetworkReply::finished, zipReply, [=] {
            zipReply->deleteLater();
            file->write(zipReply->readAll());
            file->close();
            delete file;
            if (!alive) return;
            if (zipReply->error() != QNetworkReply::NoError) return done(false, {}, "download: " + zipReply->errorString());
            if (expected.isEmpty() || sha256Of(zip) != expected) return done(false, {}, "the download does not match its checksum");
            unpack(alive.data(), zip, folder, install, done);
        });
    });
}

QString writeSwapScript(const QString& from, const QString& install, qint64 pid, const QString& image) {
    const QString script = QDir(QFileInfo(from).absolutePath()).filePath("apply_update.cmd");
    const QString src = QDir::toNativeSeparators(QDir(from).absolutePath());
    const QString dst = QDir::toNativeSeparators(QDir(install).absolutePath());
    const QString exe = dst + "\\TorchOfBuilding.exe";
    QString text = QString(
        "@echo off\r\n"
        "setlocal\r\n"
        "set \"LOG=%~dp0update.log\"\r\n"
        "echo Updating TorchOfBuilding in \"%2\" > \"%LOG%\"\r\n"
        // Wait for the app (process %3, %5) to close; ping as a one-second sleep (timeout needs a console).
        ":wait\r\n"
        "tasklist /FI \"PID eq %3\" /FI \"IMAGENAME eq %5\" /NH 2>nul | find \" %3 \" >nul\r\n"
        "if not errorlevel 1 (ping -n 2 127.0.0.1 >nul & goto wait)\r\n"
        // Copy the new files over the old ones; files the player made stay (no /MIR). /IS /IT: every file is copied, even
        // one robocopy would call the same (equal size and time) and skip. Below 8 is success.
        "robocopy \"%1\" \"%2\" /E /IS /IT /R:10 /W:1 /NP /NFL /NDL >> \"%LOG%\"\r\n"
        "if errorlevel 8 (echo FAILED >> \"%LOG%\" & goto end)\r\n"
        "echo OK >> \"%LOG%\"\r\n"
        "if exist \"%4\" start \"\" \"%4\"\r\n"
        ":end\r\n"
        "endlocal\r\n").arg(src, dst, QString::number(pid), exe, image);
    QFile f(script);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(text.toLocal8Bit());
    return script;
}

bool checkOnStart() { return QSettings().value("update/checkOnStart", true).toBool(); }

void setCheckOnStart(bool on) { QSettings().setValue("update/checkOnStart", on); }

void run(QWidget* window, bool manual, std::function<bool()> closeForUpdate) {
    if (!manual) {
        QSettings settings;
        const QString today = QDate::currentDate().toString(Qt::ISODate);
        if (!checkOnStart() || settings.value("update/lastCheck").toString() == today) return;
        settings.setValue("update/lastCheck", today);
    }
    check(window, [window, manual, closeForUpdate](bool ok, const Release* newer, const QString& error) {
        if (!ok) {
            if (manual) QMessageBox::warning(window, "Check for updates", "Could not check for updates: " + error);
            return;
        }
        if (!newer) {
            if (manual) QMessageBox::information(window, "Check for updates", "TorchOfBuilding " TOB_VERSION " is the newest version.");
            return;
        }
        if (!manual && QSettings().value("update/skip").toString() == newer->version) return;
        showUpdate(window, *newer, closeForUpdate);
    });
}

namespace {

// Downloads and applies `release` from the dialog, with a progress window; the app closes once it is ready.
void applyUpdate(QWidget* window, const Release& release, std::function<bool()> closeForUpdate) {
    auto* bar = new QProgressDialog("Downloading TorchOfBuilding " + release.version + "...", "Cancel", 0, 100, window);
    bar->setObjectName("updateProgress");
    bar->setWindowTitle("Update");
    bar->setAttribute(Qt::WA_DeleteOnClose);
    bar->setMinimumDuration(0);
    bar->setAutoClose(false);
    bar->setAutoReset(false);
    bar->show();
    QPointer<QProgressDialog> live(bar);
    prepare(bar, release, installDir(),
            [window, live, closeForUpdate](bool ok, const QString& script, const QString& error) {
                if (live) live->close();
                if (!ok) return void(QMessageBox::warning(window, "Update", "The update was not applied: " + error));
                // The window keeps the build to reopen and closes; the script starts only if it really closed.
                if (closeForUpdate()) startHidden(script);
            },
            [live](qint64 got, qint64 total) {
                if (live && total > 0) live->setValue(static_cast<int>(got * 100 / total));
            });
}

void showUpdate(QWidget* window, const Release& release, std::function<bool()> closeForUpdate) {
    auto* dialog = new QDialog(window);
    dialog->setObjectName("updateDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("Update available");
    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(new QLabel(QString("<b>TorchOfBuilding %1</b> is available (you have %2).").arg(release.version, TOB_VERSION)));
    auto* notes = new QTextBrowser;
    notes->setMarkdown(release.notes);
    notes->setOpenExternalLinks(true);
    layout->addWidget(notes);
    // A copy from a release zip in a folder it may write updates itself; anything else gets the download page.
    const bool inPlace = isPackaged() && writable(installDir());
    if (!inPlace)
        layout->addWidget(new QLabel(isPackaged() ? "This folder cannot be written to: download the new version from its page."
                                                  : "Download the new version from its page."));
    auto* buttons = new QDialogButtonBox;
    QPushButton* update = buttons->addButton(inPlace ? "Update now" : "Open download page", QDialogButtonBox::AcceptRole);
    update->setObjectName("updateNow");
    QPushButton* skip = buttons->addButton("Skip this version", QDialogButtonBox::DestructiveRole);
    buttons->addButton("Later", QDialogButtonBox::RejectRole);
    layout->addWidget(buttons);
    QObject::connect(skip, &QPushButton::clicked, dialog, [dialog, release] {
        QSettings().setValue("update/skip", release.version);
        dialog->close();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    QObject::connect(update, &QPushButton::clicked, dialog, [dialog, window, release, inPlace, closeForUpdate] {
        dialog->close();
        if (inPlace) applyUpdate(window, release, closeForUpdate);
        else QDesktopServices::openUrl(QUrl(release.page));
    });
    dialog->resize(560, 420);
    dialog->show();
}

} // namespace

} // namespace updater
