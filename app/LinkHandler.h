#pragma once

#include <functional>
#include <optional>

#include <QString>

class QObject;

// torchofbuilding:// links (2026-12-04): websites' "Open in TorchOfBuilding" buttons, TLI Companion's build viewer
// first. Two forms, both opening a new, unsaved build as Import share code or link does:
//   torchofbuilding://import/<id>          an 8-character TLI Companion build id (fetched from buildlinks::base())
//   torchofbuilding://import/TOB1:<code>   a whole share code (Windows cuts command lines past ~32,000 characters,
//                                           so sites should use the id form)
// Windows starts the app with the link as its argument. The app registers the scheme for the current user (no admin,
// no installer: the package is a zip) on every start, so it follows the exe when the folder moves; Settings turns
// that off and removes it. A link arriving while the app is open goes to that window over a local socket instead of
// starting a second copy.
namespace linkhandler {

inline constexpr const char* kScheme = "torchofbuilding";

struct Target {
    QString id;     // a TLI Companion build id, or
    QString code;   // a TOB1 share code
};
// What a torchofbuilding:// link points at; nothing for anything else (another scheme, another action, a bad id).
std::optional<Target> parse(const QString& link);

// The torchofbuilding:// link the app was started with, if any.
QString startLink();

// Before the window exists: the dev settings folder (TOB_SETTINGS_DIR), then, when started with a link and a window
// is already open, hands the link to it. True when it did: this copy then exits.
bool beforeWindow();
// The open window's end: links handed over by later starts reach `open` (on the GUI thread).
void listen(QObject* owner, std::function<void(const QString& link)> open);
// Hands `link` to the open window (the second start's side). True when it was delivered.
bool forward(const QString& link);

// Registration (Windows, HKEY_CURRENT_USER\Software\Classes\torchofbuilding). Never with TOB_SETTINGS_DIR set: dev
// runs and the window check must not touch the user's registry.
bool registrationWanted();             // Settings -> Open torchofbuilding:// links (default on)
void setRegistrationWanted(bool on);   // and registers or removes it now
void registerScheme();                 // points the scheme at this exe (when wanted)
QString openCommand(const QString& exe);   // the registry's shell\open\command for `exe`

} // namespace linkhandler
