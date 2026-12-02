// The window's part of the updates (Updater.h): the menus, the daily check, and the hand-over that reopens the build
// where the player was. Kept out of MainWindow.cpp so its constructor does not grow.
#include "MainWindow.h"

#include "Updater.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>

#include <fstream>

namespace {

// Next to the autosave: the app's data folder, or TOB_SETTINGS_DIR (dev runs and the window check).
QString resumePath() {
    const QString dev = qEnvironmentVariable("TOB_SETTINGS_DIR");
    const QString dir = dev.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : dev;
    QDir().mkpath(dir);
    return QDir(dir).filePath("resume_after_update.json");
}

} // namespace

void MainWindow::addUpdateMenus(QMenu* settingsMenu, QMenu* help) {
    settingsMenu->addSection("Updates");
    QAction* onStart = settingsMenu->addAction("Check for updates on start");
    onStart->setObjectName("settingCheckUpdates");
    onStart->setCheckable(true);
    onStart->setChecked(updater::checkOnStart());
    onStart->setToolTip("Once a day, look for a new version on GitHub when TorchOfBuilding starts");
    connect(onStart, &QAction::toggled, this, [](bool on) { updater::setCheckOnStart(on); });

    QAction* now = help->addAction("Check for updates...");
    now->setObjectName("checkUpdates");
    connect(now, &QAction::triggered, this, [this] { updater::run(this, true, [this] { return closeForUpdate(); }); });
}

void MainWindow::startUpdateCheck() {
    // Only a packaged copy looks by itself (a checkout updates through git); never for the dev hooks.
    if (!updater::isPackaged() || !qEnvironmentVariableIsEmpty("TOB_UITEST") || !qEnvironmentVariableIsEmpty("TOB_SHOT"))
        return;
    QTimer::singleShot(3000, this, [this] { updater::run(this, false, [this] { return closeForUpdate(); }); });
}

bool MainWindow::closeForUpdate() {
    if (!writeResume()) return false;   // nothing written: the window stays, nothing is lost
    closingForUpdate_ = true;
    if (close()) return true;
    closingForUpdate_ = false;
    QFile::remove(resumePath());
    return false;
}

bool MainWindow::writeResume() {
    commitEdit();   // an edit still waiting for the recalculation pause
    nlohmann::json resume = {
        {"build", loaded_ ? build_ : nlohmann::json()},
        {"saved", saved_},
        {"path", buildPath_.toStdString()},
        {"dirty", dirty_},
        {"from", TOB_VERSION},
    };
    if (auto* tabs = findChild<QTabWidget*>("editTabs")) resume["editTab"] = tabs->currentIndex();
    if (auto* tabs = findChild<QTabWidget*>("resultTabs")) resume["resultTab"] = tabs->currentIndex();
    std::ofstream out(std::filesystem::path(resumePath().toStdWString()));
    out << resume.dump();
    out.close();
    return static_cast<bool>(out);
}

bool MainWindow::resumeAfterUpdate() {
    QFile in(resumePath());
    if (!in.open(QIODevice::ReadOnly)) return false;
    const nlohmann::json resume = nlohmann::json::parse(in.readAll().toStdString(), nullptr, false);
    in.close();
    QFile::remove(resumePath());   // one try only: a file the new version cannot read must not come back every start
    if (!resume.is_object() || !resume.contains("build") || !resume["build"].is_object()) return false;
    setBuild(resume["build"]);
    buildPath_ = QString::fromStdString(resume.value("path", std::string()));
    if (resume.contains("saved") && resume["saved"].is_object()) saved_ = resume["saved"];
    setDirty(resume.value("dirty", false));
    removeAutosave();   // the same unsaved changes: no recovery offer on top
    if (auto* tabs = findChild<QTabWidget*>("editTabs")) tabs->setCurrentIndex(resume.value("editTab", tabs->currentIndex()));
    if (auto* tabs = findChild<QTabWidget*>("resultTabs")) tabs->setCurrentIndex(resume.value("resultTab", tabs->currentIndex()));
    statusBar()->showMessage(QString("Updated from %1 to " TOB_VERSION ": your build is back as you left it")
                                 .arg(QString::fromStdString(resume.value("from", std::string("an older version")))), 15000);
    return true;
}

QString MainWindow::buildsFolder(bool forOpening) const {
    const QString examples = QDir(dataDir_).filePath("builds");
    if (!updater::isPackaged()) return examples;
    const QString mine = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("TorchOfBuilding");
    QDir().mkpath(mine);
    if (forOpening && QDir(mine).entryList({"*.json"}, QDir::Files).isEmpty()) return examples;
    return mine;
}
