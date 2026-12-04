#pragma once

#include <QString>

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

namespace tob {
struct GameData;
}

// Build share codes, like Path of Building's: the build file, compressed and base64url-encoded behind a
// "TOB1:" tag, so a whole build fits in one chat message.
namespace sharecode {

QString encode(const nlohmann::json& build);
// The build in a code (whitespace and line breaks around or inside it are ignored); nullopt when it is not one,
// including a valid code whose JSON object has none of a build's fields, a code over 256K characters, and one whose
// declared length is over 16 MB or not the inflated JSON's.
// `keepReport`: keep "reported" (withReport), which the app drops.
std::optional<nlohmann::json> decode(const QString& code, bool keepReport = false);

// The build as it is shared (Copy share code, Share as link): with "reported", what the app showed for it then, so a
// site can show a shared build's DPS without an engine (TLI Companion's request, 2026-12-04): the app's version and,
// for each loadout in order, its name, main skill, Full DPS and main skill DPS (docs/share-code-format.md). A loadout
// whose calculation fails gets no numbers. decode drops "reported": it goes stale once the build is edited.
nlohmann::json withReport(const tob::GameData& data, const nlohmann::json& build, const std::string& appVersion);

} // namespace sharecode
