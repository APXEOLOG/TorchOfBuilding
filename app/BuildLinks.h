#pragma once

#include <functional>
#include <optional>

#include <QString>

#include <nlohmann/json_fwd.hpp>

class QObject;
class QWidget;

// Short build links on TLI Companion (tlicompanion.com/api#builds, 2026-12-04): a build's share code stored under an
// 8-character id, https://tlicompanion.com/b/<id>. Reading one is a plain GET of /b/<id>.tob1; making one uploads the
// share code, only when the player asks (Import / Share -> Share as link), never in the background. No API key: the app
// is public, and a key in it would be too (TLI Companion's limits without one, 20 links an hour per IP, are plenty).
// The address is compiled in (CMake TOB_BUILDLINK_URL) or set by the environment variable of the same name (the window
// check's stand-in server); an empty one hides both features.
namespace buildlinks {

QString base();   // "" when none is set
bool enabled();

// The link id in pasted text, as TLI Companion's API page reads it: a bare 8-letter-or-digit id, or a link ending
// in /b/<id> (with .tob1, a trailing /, ?query or #hash). "" when the text is not one. Only the id is used: the build
// is always fetched from base(), whatever site the pasted link names.
QString linkId(const QString& text);

// GETs base() + "/b/<id>.tob1": done(true, code) or done(false, reason). Runs in `context`'s lifetime.
void fetchCode(QObject* context, const QString& id, std::function<void(bool ok, const QString& codeOrError)> done);

struct Created {
    QString id, url, deleteKey;
    bool created = false;   // false: the same code, title and author were shared before (no delete key then)
};
// POSTs a share code to base() + "/api/public/v1/builds".
void createLink(QObject* context, const QString& code, const QString& title, const QString& author,
                std::function<void(bool ok, const Created& link, const QString& error)> done);
// Removes a link this install made (its delete key is kept in the settings).
void removeLink(QObject* context, const QString& id, std::function<void(bool ok, const QString& error)> done);
QString deleteKey(const QString& id);   // "" when this install did not make it

// Import / Share -> Import share code or link: a pasted code is read at once, a link is fetched first. The build,
// or nothing when cancelled.
std::optional<nlohmann::json> importDialog(QWidget* parent);
// Import / Share -> Share as link: says what is uploaded and where, then makes the link and offers Copy, Open and
// Remove.
void shareDialog(QWidget* parent, const nlohmann::json& build);

} // namespace buildlinks
