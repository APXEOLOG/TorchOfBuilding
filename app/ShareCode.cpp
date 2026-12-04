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

// Rounded for the code's length: 0.1 below 1,000, whole numbers above (DPS is kept whole too).
double rounded(double v) {
    if (!std::isfinite(v)) return 0.0;
    return std::abs(v) >= 1000.0 ? std::round(v) : std::round(v * 10.0) / 10.0;
}

// A poe.ninja-style summary of one loadout (TLI Companion's request, 2026-12-04): the character, defences, recovery
// and the skills dealing its Full DPS, all numbers (percentages as 0-100). docs/share-code-format.md lists the fields.
nlohmann::json summary(const tob::BuildState& state, const tob::SkillDpsResult& main, const tob::FullDpsResult& full) {
    const tob::Defences& d = main.defences;
    auto res = [](const tob::Defences::Resistance& r) { return nlohmann::json{{"value", rounded(r.effective)}, {"total", rounded(r.total)}, {"max", rounded(r.max)}}; };
    auto hit = [](const tob::Defences::TypeEhp& t) { return rounded(t.maxHit); };
    nlohmann::json skills = nlohmann::json::array();
    for (const tob::FullDpsPart& p : full.parts) skills.push_back({{"name", p.skill}, {"dps", rounded(p.dps)}, {"main", p.main}});
    return {
        {"character", {{"level", state.characterLevel}, {"strength", rounded(d.strength)}, {"dexterity", rounded(d.dexterity)},
                       {"intelligence", rounded(d.intelligence)}, {"movement_speed", rounded(d.movementSpeed)}}},
        {"defence", {{"life", rounded(d.maxLife)}, {"unsealed_life", rounded(d.unsealedLife)}, {"mana", rounded(d.maxMana)},
                     {"unsealed_mana", rounded(d.unsealedMana)}, {"energy_shield", rounded(d.maxEnergyShield)},
                     {"armor", rounded(d.armor)}, {"armor_reduction", rounded(d.armorReduction * 100.0)},
                     {"evasion", rounded(d.evasion)}, {"evade_chance", rounded(d.evadeChance * 100.0)},
                     {"avoid_chance", rounded(d.avoidChance * 100.0)}, {"attack_block", rounded(d.attackBlock)},
                     {"spell_block", rounded(d.spellBlock)}, {"block_ratio", rounded(d.blockRatio)},
                     {"resistances", {{"fire", res(d.fire)}, {"cold", res(d.cold)}, {"lightning", res(d.lightning)}, {"erosion", res(d.erosion)}}},
                     {"ehp_pool", rounded(d.ehpPool)},
                     {"max_hit", {{"physical", hit(d.physicalEhp)}, {"fire", hit(d.fireEhp)}, {"cold", hit(d.coldEhp)},
                                  {"lightning", hit(d.lightningEhp)}, {"erosion", hit(d.erosionEhp)}}}}},
        {"recovery", {{"life_regen", rounded(d.lifeRegenPerSecond)}, {"life_regain", rounded(d.lifeRegain)},
                      {"energy_shield_regain", rounded(d.shieldRegain)}}},
        {"offence", {{"uses_per_second", rounded(main.actionsPerSecond > 0.0 ? main.actionsPerSecond : main.castsPerSecond)},
                     {"average_hit", rounded(main.averageHit)}, {"crit_chance", rounded(main.critChance * 100.0)},
                     {"crit_damage", rounded(main.critMultiplier * 100.0)}}},
        {"skills", std::move(skills)},
    };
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
                const tob::FullDpsResult parts = tob::calculateFullDps(data, one, &main);
                if (std::isfinite(parts.dps) && std::isfinite(main.dps)) {
                    entry["dps"] = rounded(parts.dps);
                    entry["main_skill_dps"] = rounded(main.dps);
                    entry["summary"] = summary(state, main, parts);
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
