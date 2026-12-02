#pragma once

#include <functional>

#include <QString>

class QObject;
class QWidget;

// Updates from the GitHub releases (tools/release/publish.ps1 makes them): a check on start (at most once a day, can be
// switched off) and Help -> Check for updates. "Update now" downloads the release's zip, checks it against the
// .sha256 published with it, unpacks it, and hands over to a small .cmd that waits for the app to close, copies the new
// files over the old ones (files the player made stay) and starts it again. Only a packaged copy updates itself
// (data/package.json, written by package.ps1); elsewhere the release page opens instead.
// TOB_UPDATE_URL replaces the GitHub releases address (the window check's stand-in server).
namespace updater {

// Semantic-version order: "0.10.0-alpha" > "0.9.3-alpha", "0.1.0-alpha.14" > "0.1.0-alpha.9", "1.0.0" > "1.0.0-beta".
// -1, 0 or 1; a leading "v" is ignored.
int compareVersions(const QString& a, const QString& b);

QString currentVersion();
bool isPackaged();   // this copy came from a release zip (and so may update itself)
QString installDir();

struct Release {
    QString version, notes, page;   // "0.11.0-alpha", the release text (Markdown), its GitHub page
    QString zipUrl, sha256Url;      // the package and its checksum file
    qint64 zipSize = 0;
};

// The newest release newer than this copy (drafts left out; pre-releases count, as every alpha is one), or none.
using Found = std::function<void(bool ok, const Release* newer, const QString& error)>;
void check(QObject* context, Found found);

// Downloads, verifies and unpacks `release` into a fresh temp folder, then writes the hand-over script for `install`.
// `done` gets the script's path, or the reason it failed. The caller starts the script and quits.
using Prepared = std::function<void(bool ok, const QString& script, const QString& error)>;
void prepare(QObject* context, const Release& release, const QString& install, Prepared done,
             std::function<void(qint64 got, qint64 total)> progress = {});

// The hand-over script: waits for process `pid` running `image` (its exe's file name) to end, copies `from` over
// `install`, starts TorchOfBuilding.exe there if it has one, and leaves a log next to itself. Both the id and the name
// are matched: Windows reuses a process id as soon as it is free.
QString writeSwapScript(const QString& from, const QString& install, qint64 pid, const QString& image);

// Settings: the check on start, and a version the player chose to skip.
bool checkOnStart();
void setCheckOnStart(bool on);

// The start-up check (once a day, not for a version the player skipped) and Help -> Check for updates (`manual`: says
// so when there is nothing new). Shows the dialog; once "Update now" has the update ready, `closeForUpdate` closes the
// app (true) and the hand-over starts, or keeps it open (false) and nothing happens.
void run(QWidget* window, bool manual, std::function<bool()> closeForUpdate);

} // namespace updater
