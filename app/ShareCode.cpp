#include "ShareCode.h"

#include "tob/Build.h"
#include "tob/GameData.h"
#include "tob/Loadouts.h"
#include "tob/SkillDps.h"

#include <QByteArray>
#include <QRegularExpression>

#include <cmath>

namespace sharecode {

namespace {
constexpr char kTag[] = "TOB1:";
// Limits, so a hostile code cannot make the app inflate gigabytes: the JSON's declared length (the 4-byte prefix) at
// most 16 MB and equal to what inflates, and the code at most 256K characters before inflating (qUncompress cannot
// stop part way; a deflate stream inflates at most ~1,032x, so ~200 MB at worst). The longest of the 32 saved builds
// made an 11,261-character code on 2026-12-03 (a 223 KB file).
constexpr quint32 kMaxJsonBytes = 16u * 1024 * 1024;
constexpr qsizetype kMaxCodeChars = 256 * 1024;

// A build has at least one of the fields every build file holds (a new build: skills, items and config). Any other
// JSON object in a valid envelope (another tool's own build, say) is refused rather than opened as an empty character.
bool isBuild(const nlohmann::json& j) {
    static const char* kFields[] = {"skills",      "items",         "inventory", "equipped",      "traits",
                                    "hero",        "talents",       "pactspirits", "slates",      "hero_memories",
                                    "config",      "character_level", "follower",  "loadouts"};
    for (const char* f : kFields)
        if (j.contains(f)) return true;
    return false;
}
} // namespace

QString encode(const nlohmann::json& build) {
    const std::string text = build.dump();
    const QByteArray packed = qCompress(QByteArray::fromStdString(text), 9);
    return QString(kTag) + QString::fromLatin1(packed.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

std::optional<nlohmann::json> decode(const QString& code, bool keepReport) {
    QString c = code;
    c.remove(QRegularExpression("\\s"));
    if (!c.startsWith(kTag) || c.size() > kMaxCodeChars) return std::nullopt;
    const auto bytes = QByteArray::fromBase64Encoding(c.mid(static_cast<qsizetype>(sizeof(kTag) - 1)).toLatin1(),
                                                      QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!bytes || bytes.decoded.size() < 4) return std::nullopt;
    const auto* head = reinterpret_cast<const uchar*>(bytes.decoded.constData());
    const quint32 declared = (quint32(head[0]) << 24) | (quint32(head[1]) << 16) | (quint32(head[2]) << 8) | quint32(head[3]);
    if (declared == 0 || declared > kMaxJsonBytes) return std::nullopt;
    const QByteArray text = qUncompress(bytes.decoded);
    if (text.size() != static_cast<qsizetype>(declared)) return std::nullopt;
    try {
        nlohmann::json build = nlohmann::json::parse(text.toStdString());
        if (!build.is_object() || !isBuild(build)) return std::nullopt;
        if (!keepReport) build.erase("reported");   // the sharer's numbers then, not this build's once edited
        return build;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

nlohmann::json withReport(const tob::GameData& data, const nlohmann::json& build, const std::string& appVersion) {
    nlohmann::json shared = build;
    shared.erase("reported");
    nlohmann::json loadouts = nlohmann::json::array();
    const std::vector<std::string> names = tob::loadoutNames(build);
    for (int i = 0; i < static_cast<int>(names.size()); ++i) {
        const nlohmann::json one = tob::loadoutBuild(build, i);
        nlohmann::json entry = {{"name", names[static_cast<std::size_t>(i)]}};
        const auto& skills = one.value("skills", nlohmann::json::object());
        if (skills.is_object() && skills.value("main", nlohmann::json()).is_string()) entry["main_skill"] = skills["main"];
        try {
            const tob::BuildState state = tob::loadBuild(data, one);
            if (!state.main.name.empty()) {
                const tob::SkillDpsResult main = tob::calculateMainSkillDps(state);
                const double full = tob::calculateFullDps(data, one, &main).dps;
                if (std::isfinite(full) && std::isfinite(main.dps)) {
                    entry["dps"] = full;
                    entry["main_skill_dps"] = main.dps;
                }
            }
        } catch (const std::exception&) {   // no numbers for this loadout
        }
        loadouts.push_back(std::move(entry));
    }
    shared["reported"] = {{"app", appVersion}, {"active", tob::activeLoadout(build)}, {"loadouts", std::move(loadouts)}};
    return shared;
}

} // namespace sharecode
