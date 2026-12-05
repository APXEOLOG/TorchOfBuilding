#include "tob/Build.h"
#include "tob/Defence.h"
#include "LoadContext.h"

#include "tob/ModParser.h"
#include "tob/SkillDps.h"
#include "tob/Talents.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace tob {

// Helpers of loading a build that its steps share (LoadContext.h declares the ones the steps' files call).
namespace load {

void addLine(BuildState& b, const std::string& text, const std::string& source, const LineOptions& o) {
    ParseResult pr = parseModLine(text, source);
    b.lines.push_back({source, text, pr.ok, pr.inert, pr.error});
    if (!pr.ok) return;
    for (Mod m : pr.mods) {
        m.value *= o.multiplier;
        if (!o.condition.empty()) m.conditions.push_back({o.condition});
        // Enemy debuffs from a skill or support affect every hit, not only that skill. Enhanced Mark (Target
        // Projection on a Spirit Magus) is a debuff on the target, so the main skill's hits take it too.
        // Weakness Infiltration's "+30% Infiltration Effect taken by enemies" is one too, and a copy on another skill
        // (a Module's minions) stacks with the main skill's (owner, 2026-10-28).
        // Damage taken "from the supported skill" (Tendonslicer's debuff, owner 2026-11-22) stays the supported skill's.
        const bool fromSupported = normalizeText(text).find("from the supported skill") != std::string::npos;
        const bool enemyDebuff = ((m.stat == "DamageTaken" || m.stat == "HitDamageTaken" || m.stat == "DotDamageTaken") && !fromSupported) ||
                                 m.stat == "InflictEnhancedMark" ||
                                 (m.stat.ends_with("InfiltrationEffect") && text.find("taken by enemies") != std::string::npos);
        if (!o.scope.empty() && !enemyDebuff && !pr.playerBuff) m.skillScope = o.scope;
        if (pr.fixedEffect) {
            m.effectStat.clear();
        } else if (!pr.effectStat.empty()) {
            m.effectStat = pr.effectStat;
            m.effectScope = o.effectScope;
        } else if (!o.effectStat.empty()) {
            m.effectStat = o.effectStat;
            m.effectScope = o.effectScope;
        }
        // Game bug (owner, 2026-10-31): Weakness Infiltration on a Module applies its Infiltration Effect once per
        // minion, and the copies add up (Mia's 4 Ratlin Stormer Captains read her dummy's 3.86T). Config "weakness
        // infiltration minion bug", on by default, switches the extra copies off.
        if (o.minions > 1 && enemyDebuff && m.stat.ends_with("InfiltrationEffect")) {
            Mod extra = m;
            extra.value *= o.minions - 1;
            extra.source += std::format(" ({} more minions, game bug)", o.minions - 1);
            extra.conditions.push_back({"weakness infiltration minion bug"});
            b.mods.add(std::move(extra));
        }
        b.mods.add(std::move(m));
    }
}

// Stacks gained on defeat (owner, 2026-11-01): the dummy is never defeated, so each is a Config number of stacks held,
// 0 unless set, up to the line's cap. Eternity's stacks, as tlidb's hover texts give them (each "for each stack").
bool addOnDefeatStacks(BuildState& b, const std::string& text, const std::string& source, const LineOptions& o) {
    static const std::regex kLine(R"(^\+?[\d.]+% chance to gain \d+ stacks?(?:\(s\))? of (eternal \w+) (?:on defeat|upon defeating an elite))"
                                  R"((?:\. stacks up to (\d+) times?(?:\(s\))?|, up to (\d+) stacks?)$)",
                                  std::regex::icase);
    static const std::map<std::string, std::vector<std::string>> kEffects = {
        {"eternal guard", {"+0.4% Defense", "+0.4% Max Life", "+0.4% Max Mana"}},
        {"eternal morale", {"+4% damage", "+1% Attack and Cast Speed", "+0.2% Skill Effect Duration"}},
        {"eternal nightmare", {"+2% Critical Strike Rating", "+1% Critical Strike Damage", "+0.5% Reaping Recovery Speed"}},
        {"eternal reign", {"+10% additional damage (multiplies)", "+10% Physique"}},
        {"eternal shadow", {"+1% Skill Area", "+0.25% Movement Speed", "+1% Projectile Speed"}},
    };
    std::smatch m;
    if (!std::regex_match(text, m, kLine)) return false;
    const std::string name = normalizeText(m[1].str());
    const auto effects = kEffects.find(name);
    if (effects == kEffects.end()) return false;
    const std::string var = name + " stacks";
    const double cap = std::stod(m[2].matched ? m[2].str() : m[3].str());
    b.config.vars.try_emplace(var, 0.0);
    b.lines.push_back({source, text, true, false, ""});
    for (const std::string& effect : effects->second) {
        const ParseResult pr = parseModLine(effect, source);
        if (!pr.ok) {
            b.lines.push_back({source, text, false, false, "its stack effect \"" + effect + "\": " + pr.error});
            continue;
        }
        for (Mod mod : pr.mods) {
            mod.value *= o.multiplier;
            mod.per = PerStat{.var = var, .per = 1.0, .multiplies = pr.multiplies, .maxSteps = cap};
            b.mods.add(std::move(mod));
        }
    }
    return true;
}

void addLines(BuildState& b, const nlohmann::json& lines, const std::string& source, const LineOptions& o) {
    if (!lines.is_array()) return;
    // Rat King's Megagon Dice: "Randomly triggers one of the following effects every 5 s for 5 s", then the effects,
    // each its own line with no number ("Lucky Critical Strike"). Each is up 1/N of the time (owner, 2026-11-01), or
    // less when the effect lasts shorter than the interval; its lines count at that share.
    static const std::regex kRandom(R"(^randomly triggers one of the following effects every ([\d.]+) ?s for ([\d.]+) ?s$)",
                                    std::regex::icase);
    static const std::regex kNumbered(R"(^\s*[-+(\d])");
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string text = lines[i].get<std::string>();
        std::smatch m;
        // Illusory Chimera (owner, 2026-11-06): one affix, its buffs sharing the time equally. They follow the header in the one line,
        // as the game logs it, or on lines of their own.
        static const std::regex kTurns(R"(^gains the following buffs by turns\. each buff lasts for [\d.]+ ?s:(.*)$)", std::regex::icase);
        static const std::regex kTurnBuff(R"(^\+[\d.]+% additional \w+ damage$)", std::regex::icase);
        if (std::regex_match(text, m, kTurns)) {
            static const std::regex kOneBuff(R"(\+[^+]+)");
            const std::string joined = m[1].str();
            std::vector<std::string> buffs;
            for (std::sregex_iterator it(joined.begin(), joined.end(), kOneBuff), end; it != end; ++it) {
                std::string buff = it->str();
                while (!buff.empty() && (buff.back() == ' ' || buff.back() == '|')) buff.pop_back();
                buffs.push_back(std::move(buff));
            }
            if (buffs.empty())
                while (i + 1 < lines.size() && std::regex_match(lines[i + 1].get<std::string>(), kTurnBuff)) buffs.push_back(lines[++i].get<std::string>());
            addLine(b, text, source, o);
            LineOptions shared = o;
            if (!buffs.empty()) shared.multiplier *= 1.0 / static_cast<double>(buffs.size());
            for (const std::string& buff : buffs) addLine(b, buff, source, shared);
            continue;
        }
        if (!std::regex_match(text, m, kRandom)) {
            if (!addOnDefeatStacks(b, text, source, o)) addLine(b, text, source, o);
            continue;
        }
        std::size_t end = i + 1;
        while (end < lines.size() && !std::regex_search(lines[end].get<std::string>(), kNumbered)) ++end;
        const double effects = static_cast<double>(end - i - 1);
        const double every = std::stod(m[1].str()), lasts = std::stod(m[2].str());
        b.lines.push_back({source, text, true, true, ""});
        if (effects > 0.0) {
            LineOptions shared = o;
            shared.multiplier *= std::min(1.0, every > 0.0 ? lasts / every : 1.0) / effects;
            for (std::size_t j = i + 1; j < end; ++j) addLine(b, lines[j].get<std::string>(), source, shared);
        }
        i = end - 1;
    }
}

// Array member or an empty array (const json::operator[] must not be used on missing keys).
const nlohmann::json& arr(const nlohmann::json& j, const char* key) {
    static const nlohmann::json kEmpty = nlohmann::json::array();
    if (!j.is_object()) (void)j.value(key, nlohmann::json::array());   // throws, as value() always did
    const auto it = j.find(key);
    return it != j.end() ? *it : kEmpty;
}

const nlohmann::json& obj(const nlohmann::json& j, const char* key) {
    static const nlohmann::json kEmpty = nlohmann::json::object();
    if (!j.is_object()) (void)j.value(key, nlohmann::json::object());   // throws, as value() always did
    const auto it = j.find(key);
    return it != j.end() ? *it : kEmpty;
}

// A worn legendary's name: "craft" {"kind": "legendary", "legendary": {"name"}}, else the item's own name.
std::string wornLegendary(const nlohmann::json& item) {
    const nlohmann::json craft = item.value("craft", nlohmann::json::object());
    if (!craft.is_object() || craft.value("kind", "") != "legendary") return {};
    const nlohmann::json legendary = craft.value("legendary", nlohmann::json::object());
    return legendary.is_object() && !legendary.value("name", "").empty() ? legendary.value("name", "") : item.value("name", "");
}

TagMask cardTags(const nlohmann::json& card) {
    TagMask tags = 0;
    for (const auto& t : arr(card, "tags")) {
        if (auto tag = skillTagFromString(t.get<std::string>())) tags |= bit(*tag);
    }
    return tags;
}

// Level-table text for a skill at `level` (tables stop at 40; damaging skills repeat level 20 above 20).
nlohmann::json levelText(const nlohmann::json& card, int level) {
    // The card's table read in place (a copy of it was most of a build's load).
    const auto found = card.find("levels");
    if (found == card.end() || !found->is_array() || found->empty()) return nlohmann::json::array();
    const nlohmann::json& levels = *found;
    int idx = std::clamp(level, 1, static_cast<int>(levels.size())) - 1;
    nlohmann::json text = nlohmann::json::array();
    for (const auto& l : levels[idx]["text"]) text.push_back(l);
    // Electric Overload's buff on two lines ("The supported skill gains a buff on Critical Strike. The buff lasts 2 s." and
    // "Buffs grant +10% additional Lightning Damage to this skill"): one line in the form its other cards use,
    // "... gains a buff on Critical Strike: <effect> for 2 s".
    static const std::regex kCritBuff(R"(^(.*gains a buff on Critical Strike)\. The buff lasts ([\d.]+) ?s\.?$)");
    static const std::regex kGrant(R"(^Buffs grant (.+?)(?: to this skill)?$)");
    for (std::size_t i = 0; i + 1 < text.size(); ++i) {
        if (!text[i].is_string() || !text[i + 1].is_string()) continue;
        const std::string& line = text[i].get_ref<const std::string&>();
        if (line.find("gains a buff on Critical Strike. The buff lasts") == std::string::npos) continue;   // the regex only then
        const std::string next = text[i + 1].get<std::string>();
        std::smatch cm, gm;
        if (std::regex_match(line, cm, kCritBuff) && std::regex_match(next, gm, kGrant)) {
            text[i] = cm[1].str() + ": " + gm[1].str() + " for " + cm[2].str() + " s";
            text.erase(i + 1);
        }
    }
    return text;
}

// Core talents do not stack (owner, 2026-10-31): a second source of one already in effect (Bunch on the Magister page
// and again from a belt's Blending Ritual) is listed as inactive. ASSUMED: the first source loaded counts (talent
// pages, then gear, then slates); this matters only where two sources give different values.
bool firstCore(BuildState& b, const std::string& name, const std::string& source, bool report) {
    if (b.coreTalents.insert(looseKey(name)).second) return true;
    if (report) b.lines.push_back({source, name, true, true, "inactive: core talent already in effect (core talents do not stack)"});
    return false;
}

// "<Aura> gains an additional effect: <line>" (gear) and "<Aura> gains an additional base effect: <line>" (the Nether King
// slate's "Precise: Fearless gains an additional base effect: +3.5% chance to deal Double Damage"): the Aura's line, added
// with its own lines when it is in use, so Aura Effect scales it like them. ASSUMED for the base effect (2026-12-04).
bool auraExtra(BuildState& b, const GameData& data, const std::string& line, const std::string& source) {
    static const std::regex kAuraExtra(R"(^(.+?) gains an additional (?:base )?effect: (.+)$)", std::regex::icase);
    std::smatch am;
    if (!std::regex_match(line, am, kAuraExtra) || !data.skill(am[1].str())) return false;
    b.auraExtras.emplace(looseKey(am[1].str()), am[2].str());
    b.lines.push_back({source, line, true, false, "added to " + am[1].str() + "'s lines while it is in use"});
    return true;
}

} // namespace load

using load::kCanvasStarDamage;
using load::arr;
using load::obj;
using load::wornLegendary;

// Loading a build (LoadContext.h): its steps in order, each in its source's file under load/. A step sees every
// line and Config value the steps before it loaded (docs/engine/load-pipeline.md).
void load::LoadContext::run() {
    filledValues();   // Filled.cpp
    readConfig();   // Config.cpp
    weaponConditions();   // Gear.cpp
    enemyConfig();   // Config.cpp
    talentTrees();   // Talents.cpp
    heroTraits();   // Hero.cpp
    wornGear();   // Gear.cpp
    divinitySlates();   // Slates.cpp
    pactspiritLines();   // Pactspirits.cpp
    heroMemories();   // Hero.cpp
    followerLines();   // Follower.cpp
    extraLines();   // Config.cpp
    gearSlotDefence();   // Gear.cpp
    skillSlots();   // Skills.cpp
    realMainSkill();   // Skills.cpp
    gearCurses();   // Skills.cpp
    auraAllies();   // Skills.cpp
    ignitedSelf();   // Config.cpp
    realmBeyondReach();   // Gear.cpp
    triggeredSkills();   // Skills.cpp
    activeSkillCards();   // Skills.cpp
    mainSkillTags();   // Skills.cpp
    intervalMedium();   // Skills.cpp
    handMobilitySkill();   // Skills.cpp
    alternateSpacetime();   // Hero.cpp
    elixirSkills();   // Skills.cpp
    passiveSkills();   // Skills.cpp
    auraCount();   // Skills.cpp
    empowerUptime();   // Skills.cpp
    miraculousGainSkills();   // Skills.cpp
    bond();   // Minions.cpp
    syntheticTroops();   // Minions.cpp
    mergingStream();   // Minions.cpp
    situationFlags();   // Config.cpp
    specialAmmoSlots();   // Hero.cpp
    coldPulseTrait();   // Hero.cpp
    rehansAnger();   // Hero.cpp
    focusStrikeSkills();   // Skills.cpp
    spellBurstSkillUses();   // Skills.cpp
    fullDpsNumbed();   // Skills.cpp
    instructions();   // Skills.cpp
    recentlyLines();   // Config.cpp
    dualWielding();   // Config.cpp
    lifeAndManaStates();   // Config.cpp
    supportSlotEnergy();   // Config.cpp
}

// Skill levels are read at load, but Sealed Life is known only once the seals are worked out (Defence.cpp). A Skill Level
// line that counts it (Phantom: "For every 16% Life Sealed when at Full Mana, Main Skill's level +1", GRosa2_Mana
// 2026-12-04) gets a second load with the first load's Sealed Life, unless Config "life sealed" sets it. Its steps
// count whole levels: the total is truncated (skillLevel).
BuildState loadBuild(const GameData& data, const nlohmann::json& build) {
    BuildState b;
    load::LoadContext(data, build, b).run();
    const bool readsSealedLife = !b.config.var("life sealed") && std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
        return m.stat == "SkillLevel" && m.per && m.per->var == "life sealed";
    });
    if (!readsSealedLife) return b;
    const double sealed = calculateDefences(b).sealedLifePercent;
    BuildState again;
    again.config.vars["life sealed"] = sealed;
    load::LoadContext(data, build, again).run();
    return again;
}

// A Vorax limb's grafted legendary affixes are inactive while that legendary is worn (owner, 2026-11-01; the game's card:
// "Howling Wind:Gale(Inactive)"); two worn copies of one legendary both work. Pantheon's Elegy is the exception: a
// grafted Dirge works beside a worn Pantheon's Elegy with another god's Dirge.
std::vector<bool> inactiveGrafts(const nlohmann::json& items, const nlohmann::json& item) {
    const nlohmann::json craft = item.value("craft", nlohmann::json::object());
    const nlohmann::json organ = craft.is_object() ? craft.value("organ", nlohmann::json::object()) : nlohmann::json::object();
    if (!organ.is_object() || !organ.contains("lines")) return {};
    const std::string from = organ.value("legendary", "");
    bool worn = false;
    std::set<std::string> wornDirges;
    for (const auto& other : items) {
        if (wornLegendary(other) != from) continue;
        worn = true;
        for (const auto& l : arr(other, "lines"))
            if (l.is_string() && l.get<std::string>().ends_with("'s Dirge")) wornDirges.insert(l.get<std::string>());
    }
    // ASSUMED (owner unsure, 2026-11-01: let them work for now): Pantheon's Elegy's other grafted lines (Movement Speed,
    // Skill Cost, All Stats) work beside a worn Pantheon's Elegy; only its own god's Dirge is inactive.
    std::vector<bool> out;
    for (const auto& graft : arr(organ, "lines")) {
        const std::string text = graft.value("text", "");
        const bool sameDirge = text.ends_with("'s Dirge") && wornDirges.contains(text);
        out.push_back(worn && (from != "Pantheon's Elegy" || sameDirge));
    }
    return out;
}

BuildState loadBuildFile(const GameData& data, const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    return loadBuild(data, nlohmann::json::parse(in));
}

namespace {

// A medium line with its numbers, ranges and signs blanked: the same line at every tier ("every 8 s", "every
// (6–7) s"; "(-25–-15)% additional", "+(7–11)% additional").
// Kept by line (cards' lines, a few hundred): the regex ran on every medium line of every load.
std::string mediumLineShape(const std::string& line) {
    static const std::regex kNumber(R"([+-]?\(\s*[+-]?[\d.]+\s*(?:–|-)\s*[+-]?[\d.]+\s*\)|[+-]?[\d.]+)");
    static std::mutex mutex;
    static std::unordered_map<std::string, std::string> shapes;
    {
        const std::lock_guard lock(mutex);
        if (const auto it = shapes.find(line); it != shapes.end()) return it->second;
    }
    std::string shape = std::regex_replace(line, kNumber, "#");
    const std::lock_guard lock(mutex);
    return shapes.try_emplace(line, std::move(shape)).first->second;
}

bool isBonusLine(const std::string& line) {
    return line.find("Cooldown Recovery Speed") != std::string::npos || line.find("Duration") != std::string::npos;
}

// A tier's lines, multi-line effects split at " | ".
std::vector<std::string> splitLines(const nlohmann::json& tier) {
    std::vector<std::string> out;
    for (const auto& l : tier["lines"]) {
        const std::string line = l.get<std::string>();
        std::size_t start = 0;
        for (std::size_t bar; (bar = line.find(" | ", start)) != std::string::npos; start = bar + 3)
            out.push_back(line.substr(start, bar - start));
        out.push_back(line.substr(start));
    }
    return out;
}

std::string groupKey(const nlohmann::json& card, const std::string& line) {
    return card.value("bonus_choice", false) && isBonusLine(line) ? std::string("bonus") : mediumLineShape(line);
}

} // namespace

std::vector<MediumGroup> mediumGroups(const nlohmann::json& card) {
    std::vector<MediumGroup> groups;
    for (const auto& t : arr(card, "tiers"))
        for (const std::string& line : splitLines(t)) {
            const std::string key = groupKey(card, line);
            auto g = std::find_if(groups.begin(), groups.end(), [&](const MediumGroup& x) { return x.key == key; });
            if (g == groups.end()) {
                groups.push_back({key, line, {}});
                g = groups.end() - 1;
            }
            if (g->tiers.empty() || g->tiers.back() != t.value("tier", "")) g->tiers.push_back(t.value("tier", ""));
        }
    return groups;
}

// Activation Medium supports have tiers instead of levels, and each line rolls its own tier (owner): the build
// entry's "line_tiers" holds one tier per line group (mediumGroups order; a missing or unknown one: the group's
// best). Entries with one "tier" (default: the best), as saved before, take that tier's lines only. Mediums with
// "<Cooldown Recovery Speed or Duration Bonus>" keep one "bonus" ("cooldown" or "duration", default cooldown).
std::vector<MediumLine> mediumTemplate(const nlohmann::json& card, const nlohmann::json& sup) {
    std::vector<MediumLine> out;
    const auto& tiers = arr(card, "tiers");
    if (tiers.empty()) {
        const auto& description = arr(card, "description");
        for (std::size_t i = 1; i < description.size(); ++i)
            for (const auto& l : description[i]) out.push_back({-1, l.get<std::string>()});
        return out;
    }
    const std::vector<MediumGroup> groups = mediumGroups(card);
    auto groupOf = [&](const std::string& line) {
        const std::string key = groupKey(card, line);
        for (std::size_t g = 0; g < groups.size(); ++g)
            if (groups[g].key == key) return static_cast<int>(g);
        return -1;
    };
    const bool choice = card.value("bonus_choice", false);
    const std::string bonus = sup.value("bonus", "cooldown");
    auto keep = [&](const std::string& line) {
        if (!choice) return true;
        const bool cooldown = line.find("Cooldown Recovery Speed") != std::string::npos;
        const bool duration = line.find("Duration") != std::string::npos;
        return !((cooldown && bonus != "cooldown") || (duration && !cooldown && bonus != "duration"));
    };
    const auto lineTiers = sup.value("line_tiers", nlohmann::json::array());
    if (lineTiers.is_array() && !lineTiers.empty()) {
        for (std::size_t g = 0; g < groups.size(); ++g) {
            std::string tier = g < lineTiers.size() && lineTiers[g].is_string() ? lineTiers[g].get<std::string>() : "";
            if (std::find(groups[g].tiers.begin(), groups[g].tiers.end(), tier) == groups[g].tiers.end())
                tier = groups[g].tiers.back();
            for (const auto& t : tiers)
                if (t.value("tier", "") == tier)
                    for (const std::string& line : splitLines(t))
                        if (groupOf(line) == static_cast<int>(g) && keep(line)) out.push_back({static_cast<int>(g), line});
        }
        return out;
    }
    const std::string wanted = sup.value("tier", tiers.back().value("tier", ""));
    const nlohmann::json* tier = &tiers.back();
    for (const auto& t : tiers)
        if (t.value("tier", "") == wanted) tier = &t;
    std::vector<bool> present(groups.size(), false);
    for (const auto& l : (*tier)["lines"]) {
        if (!keep(l.get<std::string>())) continue;   // the bonus picks whole lines, as saved before
        for (const std::string& line : splitLines(nlohmann::json{{"lines", {l}}})) {
            const int g = groupOf(line);
            if (g >= 0) present[static_cast<std::size_t>(g)] = true;
            out.push_back({g, line});
        }
    }
    // A tier tlidb lists without some line (Rhythm's T0 has no "every N s" trigger) takes that line from the line's best
    // tier, as line_tiers does. Added after the tier's own lines so saved "values" keep their order.
    for (std::size_t g = 0; g < groups.size(); ++g) {
        if (present[g] || groups[g].tiers.empty()) continue;
        for (const auto& t : tiers)
            if (t.value("tier", "") == groups[g].tiers.back())
                for (const std::string& line : splitLines(t))
                    if (groupOf(line) == static_cast<int>(g) && keep(line)) out.push_back({static_cast<int>(g), line});
    }
    return out;
}

// The template with its rolled ranges "(12–19)" taking "values" in order, else the top.
double canvasStarDamage(int stars) { return kCanvasStarDamage[std::clamp(stars, 1, 5)]; }

std::vector<std::string> activationMediumLines(const nlohmann::json& card, const nlohmann::json& sup) {
    static const std::regex kRange(R"(\(\s*(-?[\d.]+)\s*(?:–|-)\s*(-?[\d.]+)\s*\))");
    const auto values = sup.value("values", nlohmann::json::array());
    std::size_t next = 0;
    std::vector<std::string> lines;
    for (const MediumLine& ml : mediumTemplate(card, sup)) {
        const std::string& line = ml.text;
        std::string out;
        std::size_t last = 0;
        for (auto it = std::sregex_iterator(line.begin(), line.end(), kRange); it != std::sregex_iterator(); ++it) {
            const std::smatch& m = *it;
            const double lo = std::stod(m[1].str()), hi = std::stod(m[2].str());
            const double v = next < values.size() ? values[next].get<double>() : std::max(lo, hi);
            ++next;
            std::ostringstream num;
            num << v;
            out += line.substr(last, m.position(0) - last) + num.str();
            last = m.position(0) + m.length(0);
        }
        lines.push_back(out + line.substr(last));
    }
    return lines;
}

} // namespace tob
