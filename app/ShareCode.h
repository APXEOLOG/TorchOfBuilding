#pragma once

#include <QString>

#include <nlohmann/json.hpp>

#include <optional>

// Build share codes, like Path of Building's: the build file, compressed and base64url-encoded behind a
// "TOB1:" tag, so a whole build fits in one chat message.
namespace sharecode {

QString encode(const nlohmann::json& build);
// The build in a code (whitespace and line breaks around or inside it are ignored); nullopt when it is not one,
// including a valid code whose JSON object has none of a build's fields, a code over 256K characters, and one whose
// declared length is over 16 MB or not the inflated JSON's.
std::optional<nlohmann::json> decode(const QString& code);

} // namespace sharecode
