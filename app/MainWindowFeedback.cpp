// The window's part of the feedback features (Feedback.h): menus, the first-start question, the crash report offer and
// opted-in build uploads, and Help's link to the community Discord. Kept out of MainWindow.cpp so its constructor does not grow.
#include "MainWindow.h"

#include "Feedback.h"
#include "GameLog.h"

#include <QAction>
#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QStatusBar>
#include <QMenu>
#include <QMessageBox>
#include <QTimer>
#include <QUrl>

#include <tob/Build.h>

#ifndef TOB_DISCORD_URL
#define TOB_DISCORD_URL ""
#endif

namespace {

// "6.204T", as the DPS panel shows it, for the report's text.
QString dpsText(double dps) {
    if (dps <= 0) return {};
    static const std::pair<double, const char*> kUnits[] = {{1e12, "T"}, {1e9, "B"}, {1e6, "M"}, {1e3, "K"}};
    for (const auto& [scale, unit] : kUnits)
        if (dps >= scale) return QString::number(dps / scale, 'f', 3) + unit;
    return QString::number(dps, 'f', 0);
}

// The dev hooks (window check, screenshots) never see the question or the crash offer.
bool devRun() { return !qEnvironmentVariableIsEmpty("TOB_SHOT") || !qEnvironmentVariableIsEmpty("TOB_UITEST"); }

} // namespace

void MainWindow::addFeedbackMenus(QMenu* settingsMenu, QMenu* help) {
    // The invite link is compiled in (CMake TOB_DISCORD_URL); a build without one shows no entry.
    if (const QString discord = QString::fromUtf8(TOB_DISCORD_URL); !discord.isEmpty()) {
        help->addSeparator();
        QAction* join = help->addAction("Join the Discord...");
        join->setObjectName("joinDiscord");
        join->setToolTip("Questions, build talk, bug reports and new versions");
        connect(join, &QAction::triggered, this, [discord] { QDesktopServices::openUrl(QUrl(discord)); });
    }
    if (!feedback::enabled()) return;
    settingsMenu->addSection("Privacy");
    QAction* share = settingsMenu->addAction("Share builds to improve the calculator");
    share->setObjectName("settingShareBuilds");
    share->setCheckable(true);
    share->setChecked(feedback::consent() == feedback::Consent::Yes);
    share->setToolTip("When you save or import a build, send it with the affix lines the calculator left out (no game "
                      "log, no names)");
    connect(share, &QAction::toggled, this, [](bool on) { feedback::setConsent(on); });
    connect(settingsMenu, &QMenu::aboutToShow, share, [share] {
        const QSignalBlocker quiet(share);
        share->setChecked(feedback::consent() == feedback::Consent::Yes);
    });

    // The random id uploads carry: a player asking for their uploads to be deleted quotes it (PRIVACY.md).
    QAction* copyId = settingsMenu->addAction("Copy my install id");
    copyId->setToolTip("The random id your shared builds and reports carry; quote it to have them deleted");
    connect(copyId, &QAction::triggered, this, [this] {
        QGuiApplication::clipboard()->setText(feedback::installId());
        statusBar()->showMessage("Install id copied", 5000);
    });

    help->addSeparator();
    QAction* report = help->addAction("Report a bug...");
    report->setObjectName("reportBug");
    connect(report, &QAction::triggered, this, [this] {
        feedback::openReportDialog(this, this, loaded_ ? &build_ : nullptr, dpsText(headlineDps_), false);
    });
}

void MainWindow::startFeedback() {
    if (!feedback::enabled() || devRun()) return;
    const bool crashed = feedback::lastRunCrashed();
    feedback::markRunning(true);
    QTimer::singleShot(0, this, [this, crashed] {
        if (crashed) {
            const auto answer = QMessageBox::question(this, "TorchOfBuilding closed unexpectedly",
                                                      "TorchOfBuilding closed unexpectedly last time. Send a crash report?");
            if (answer == QMessageBox::Yes)
                feedback::openReportDialog(this, nullptr, loaded_ ? &build_ : nullptr, dpsText(headlineDps_), true);
        } else if (feedback::consent() == feedback::Consent::Unasked) {
            feedback::askConsent(this);
        }
    });
}

void MainWindow::shareCurrentBuild(const QStringList& logNotes, const std::string* logText) {
    if (!loaded_ || feedback::consent() != feedback::Consent::Yes) return;
    feedback::BuildUpload upload;
    upload.build = &build_;
    upload.dps = headlineDps_;
    if (build_.contains("hero") && build_["hero"].is_string()) upload.hero = QString::fromStdString(build_["hero"].get<std::string>());
    upload.skill = QString::fromStdString(state_.main.name);
    for (const tob::LineReport& l : state_.lines)
        if (!l.ok) upload.unsupported << QString::fromStdString(l.line);
    upload.logNotes = logNotes;
    // The game's own sheet from the log (the last one the game wrote for this character), to compare with the app's.
    nlohmann::json sheet = nlohmann::json::array();
    if (logText)
        for (const gamelog::SheetValue& v : gamelog::gameSheet(*logText))
            sheet.push_back({{"name", v.name}, {"id", v.id}, {"values", v.values}});
    upload.gameSheet = &sheet;
    feedback::shareBuild(this, upload);
}
