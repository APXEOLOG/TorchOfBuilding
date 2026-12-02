#pragma once

#include <functional>

#include <QString>
#include <QStringList>

#include <nlohmann/json_fwd.hpp>

class QWidget;

// Talking to the feedback Worker (worker/ in the repo): bug and crash reports, and, only when the player opted in,
// their builds with the lines the calculator left out and what "Import from game" could not read. The raw game log
// never leaves the PC. The Worker's address is compiled in (CMake TOB_FEEDBACK_URL) or set by the environment variable
// of the same name (dev runs against `wrangler dev` or the window check's stand-in server); without one every feature
// here is hidden.
namespace feedback {

QString endpoint();   // "" when none is set
bool enabled();

// The random id uploads carry (a UUID made on first use, kept in the settings). Nothing else identifies a player.
QString installId();
void resetInstallId();

// Build sharing: asked once, changeable in Settings. Unasked counts as no.
enum class Consent { Unasked, Yes, No };
Consent consent();
void setConsent(bool yes);

// One finished request: ok with the Worker's reply, or the reason it failed (shown to the player for reports).
using Done = std::function<void(bool ok, const nlohmann::json& reply, const QString& error)>;
// POSTs `body` to endpoint() + path. `done` runs on the GUI thread, in `context`'s lifetime.
void post(QObject* context, const QString& path, const nlohmann::json& body, Done done);

struct Report {
    bool crash = false;
    QString title, description, expected, dps;
    const nlohmann::json* build = nullptr;   // attached when set
    QByteArray screenshotPng;                // attached when not empty
};
nlohmann::json reportPayload(const Report& report);

struct BuildUpload {
    const nlohmann::json* build = nullptr;
    double dps = 0.0;
    QString hero, skill;
    QStringList unsupported;   // affix lines the calculator could not read
    QStringList logNotes;      // what an "Import from game" could not read (empty when not imported)
    const nlohmann::json* gameSheet = nullptr;   // the in-game sheet that import found: [{name, id, values}]
};
nlohmann::json buildPayload(const BuildUpload& upload);

// Sends a build when the player opted in (silently: an upload that fails is dropped). Does nothing otherwise.
void shareBuild(QObject* context, const BuildUpload& upload);

// The first-start question (only when enabled() and still Unasked). Returns the answer.
bool askConsent(QWidget* parent);

// Help -> Report a bug (crash: the report a crash at the last run offers). `screenshotOf` is grabbed for the
// screenshot option; `dps` is the headline as shown.
void openReportDialog(QWidget* parent, QWidget* screenshotOf, const nlohmann::json* build, const QString& dps, bool crash);

// Crash detection: a marker set while the app runs and cleared on a clean exit. True when the last run left it set.
bool lastRunCrashed();
void markRunning(bool running);

} // namespace feedback
