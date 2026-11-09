#include "tob/Build.h"

#include "tob/ModParser.h"
#include "tob/SkillDps.h"
#include "tob/Talents.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

// Keeps a block out of its caller: MSVC's optimizer is superlinear in a function's size, and loadBuild inlined whole
// would take long to compile in Release.
#if defined(_MSC_VER)
#define TOB_NOINLINE __declspec(noinline)
#else
#define TOB_NOINLINE __attribute__((noinline))
#endif

namespace tob {

namespace {

constexpr int kBaseSkillLevel = 20;
// Canvas (Noble/Magnificent) supports: separate additional damage by star level 1..5 (confirmed).
constexpr double kCanvasStarDamage[] = {0.0, 0.0, 4.0, 8.0, 14.0, 20.0};
// Low Life and Low Mana: under 35% of the max (tlidb, owner 2026-11-02). Full Life, Mana or Energy Shield: at least 95%.
constexpr double kLowPercent = 35.0;
constexpr double kFullPercent = 95.0;

struct LineOptions {
    std::string scope;          // skill the mods are limited to (empty = global)
    double multiplier = 1.0;    // talent points
    std::string effectStat;     // e.g. AuraEffect, CurseEffect
    std::string effectScope;
    std::string condition;      // a flag every mod also needs (a skill triggered "while standing still")
    int minions = 1;            // a Module's max minions, for Weakness Infiltration's per-minion debuff (game bug)
};

void addLine(BuildState& b, const std::string& text, const std::string& source, const LineOptions& o = {}) {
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
        const bool enemyDebuff = m.stat == "DamageTaken" || m.stat == "HitDamageTaken" || m.stat == "InflictEnhancedMark" ||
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

void addLines(BuildState& b, const nlohmann::json& lines, const std::string& source, const LineOptions& o = {}) {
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

bool isWeaponSlot(const std::string& slot) {
    const std::string k = looseKey(slot);
    return k == "mainhand" || k == "offhand" || k == "mainhandweapon" || k == "offhandweapon" || k == "weapon";
}

// Weapon items: local ("gear") modifiers build the weapon; everything else is global.
void loadWeaponItem(BuildState& b, const nlohmann::json& lines, const std::string& slot, const std::string& source) {
    DamageByType base{}, added{};
    std::array<double, kDamageTypeCount> damageInc{};
    double speedBase = 0.0, speedInc = 0.0, critBase = 0.0, critInc = 0.0;
    // "Weapon Attack Speed is fixed at 1.35" (Demons' Touch), "The Critical Strike Rating is fixed at 500 for the Weapon"
    // (Death's Touch): the weapon's base, still scaled by its bonuses (owner, 2026-11-03).
    std::optional<double> fixedSpeed, fixedCrit;
    // The weapon's implicit crit is written without a sign ("500 Critical Strike Rating"); global
    // crit rating on the same item always has one ("+55 Spell Critical Strike Rating").
    static const std::regex kBaseCrit(R"(^\s*(\d+(?:\.\d+)?) critical strike rating\s*$)", std::regex::icase);

    for (const auto& l : lines) {
        const std::string line = l.get<std::string>();
        std::smatch m;
        if (std::regex_match(line, m, kBaseCrit)) {
            critBase += std::stod(m[1].str());
            b.lines.push_back({source, line, true, false, ""});
            continue;
        }
        ParseResult pr = parseModLine(line, source);
        b.lines.push_back({source, line, pr.ok, pr.inert, pr.error});
        if (!pr.ok) continue;
        for (const Mod& mod : pr.mods) {
            if (mod.stat.rfind("Weapon", 0) != 0) {
                b.mods.add(mod);
                continue;
            }
            if (mod.stat == "WeaponAttackSpeed") (mod.type == ModType::Base ? speedBase : speedInc) += mod.value;
            if (mod.stat == "WeaponCritRating") (mod.type == ModType::Base ? critBase : critInc) += mod.value;
            if (mod.stat == "WeaponFixedAttackSpeed") fixedSpeed = mod.value;
            if (mod.stat == "WeaponFixedCritRating") fixedCrit = mod.value;
            // "Elemental" adds the same roll to each of fire, cold and lightning (confirmed).
            for (DamageType t : kAllDamageTypeList) {
                if (!(mod.damageTypes & bit(t))) continue;
                const std::size_t i = index(t);
                if (mod.stat == "WeaponBaseMin") base[i].min += mod.value;
                if (mod.stat == "WeaponBaseMax") base[i].max += mod.value;
                if (mod.stat == "WeaponAddedMin") added[i].min += mod.value;
                if (mod.stat == "WeaponAddedMax") added[i].max += mod.value;
                if (mod.stat == "WeaponDamage") damageInc[i] += mod.value;   // "% Gear <type> Damage" (confirmed)
            }
        }
    }
    if (speedBase <= 0.0) return;   // not a weapon base (e.g. only modifiers were entered)
    if (fixedSpeed) speedBase = *fixedSpeed;
    if (fixedCrit) critBase = *fixedCrit;

    WeaponStats w;
    w.slot = slot;
    for (std::size_t i = 0; i < kDamageTypeCount; ++i) {
        const double f = std::max(0.0, 1.0 + damageInc[i] / 100.0);   // "-100% gear physical damage" removes it
        w.damage[i] = {(base[i].min + added[i].min) * f, (base[i].max + added[i].max) * f};
        w.gearDamageScale[i] = f;
    }
    w.attackSpeed = speedBase * (1.0 + speedInc / 100.0);
    w.baseAttackSpeed = speedBase;
    w.gearAttackSpeedInc = speedInc;
    w.critRating = critBase * (1.0 + critInc / 100.0);
    b.weapons.push_back(w);
}

// Array member or an empty array (const json::operator[] must not be used on missing keys).
nlohmann::json arr(const nlohmann::json& j, const char* key) {
    return j.value(key, nlohmann::json::array());
}

// A worn legendary's name: "craft" {"kind": "legendary", "legendary": {"name"}}, else the item's own name.
std::string wornLegendary(const nlohmann::json& item) {
    const nlohmann::json craft = item.value("craft", nlohmann::json::object());
    if (!craft.is_object() || craft.value("kind", "") != "legendary") return {};
    const nlohmann::json legendary = craft.value("legendary", nlohmann::json::object());
    return legendary.is_object() && !legendary.value("name", "").empty() ? legendary.value("name", "") : item.value("name", "");
}

// The item lines each of a Vorax limb's grafts put there, by graft: its saved "resolved" lines, or for older saves its
// range text ("+1% additional damage per (2–3) Fervor Rating") with any number in each range.
std::vector<std::vector<std::size_t>> graftLines(const nlohmann::json& item) {
    std::vector<std::vector<std::size_t>> out;
    const nlohmann::json organ = item.value("craft", nlohmann::json::object()).value("organ", nlohmann::json::object());
    if (!organ.is_object()) return out;
    const nlohmann::json lines = arr(item, "lines");
    std::vector<bool> taken(lines.size(), false);
    static const std::regex kRange(R"(\(([+-]?[\d.]+)(?:–|-)([+-]?[\d.]+)\))");
    static const std::regex kSpecial(R"([.^$|()\[\]{}*+?\\])");
    for (const auto& graft : arr(organ, "lines")) {
        std::vector<std::regex> wanted;
        if (graft.contains("resolved"))
            for (const auto& r : graft["resolved"]) wanted.emplace_back(std::regex_replace(r.get<std::string>(), kSpecial, "\\$&"));
        else {
            std::string text = graft.value("text", "");
            for (std::size_t bar; !text.empty();) {
                bar = text.find(" | ");
                const std::string part = text.substr(0, bar);
                std::string pattern;
                std::sregex_iterator it(part.begin(), part.end(), kRange), end;
                std::size_t last = 0;
                for (; it != end; ++it) {
                    pattern += std::regex_replace(part.substr(last, it->position() - last), kSpecial, "\\$&") + R"([+-]?[\d.]+)";
                    last = it->position() + it->length();
                }
                wanted.emplace_back(pattern + std::regex_replace(part.substr(last), kSpecial, "\\$&"));
                text = bar == std::string::npos ? std::string() : text.substr(bar + 3);
            }
        }
        std::vector<std::size_t> found;
        for (const std::regex& w : wanted)
            for (std::size_t i = 0; i < lines.size(); ++i)
                if (!taken[i] && lines[i].is_string() && std::regex_match(lines[i].get<std::string>(), w)) {
                    taken[i] = true;
                    found.push_back(i);
                    break;
                }
        out.push_back(found);
    }
    return out;
}

TagMask cardTags(const nlohmann::json& card) {
    TagMask tags = 0;
    for (const auto& t : card.value("tags", nlohmann::json::array())) {
        if (auto tag = skillTagFromString(t.get<std::string>())) tags |= bit(*tag);
    }
    return tags;
}

// `base` is the gem's own level (20 unless the build says otherwise), before "+X Skill Level" mods.
// "+N Minion Skill Level" is the level of skills that summon Minions (tlidb /cn/: 召唤召唤物的技能等级), so a Summon skill
// takes the Minion lines too. Not a Summon skill that summons nothing: Dark Gate, Machine Army and Radical Order stay at
// their own level in game with +3 Minion Skill Level (owner, 2026-11-04).
int skillLevel(const BuildState& b, TagMask tags, int base = kBaseSkillLevel) {
    constexpr TagMask kSummonsNothing = bit(SkillTag::Support) | bit(SkillTag::Empower) | bit(SkillTag::Aura);
    if ((tags & bit(SkillTag::Summon)) && !(tags & kSummonsNothing)) tags |= bit(SkillTag::Minion);
    EvalContext ctx{tags, 0, &b.config};
    double levels = b.mods.sum(ModType::Base, {"SkillLevel"}, ctx);
    // The Three Saints: "Cold, Lightning, and Fire Skill Levels no longer provide Skill Level bonuses".
    if (b.mods.flag("ElementalLevelsNoBonus", ctx)) {
        constexpr TagMask kElements = bit(SkillTag::Fire) | bit(SkillTag::Cold) | bit(SkillTag::Lightning);
        for (const Mod& m : b.mods.mods())
            if (m.stat == "SkillLevel" && m.type == ModType::Base && ((m.requiredTags | m.anyTags) & kElements) && b.mods.applies(m, ctx))
                levels -= b.mods.effectiveValue(m, ctx);
    }
    return base + static_cast<int>(levels);
}

// Level-table text for a skill at `level` (tables stop at 40; damaging skills repeat level 20 above 20).
nlohmann::json levelText(const nlohmann::json& card, int level) {
    const auto& levels = card.value("levels", nlohmann::json::array());
    if (levels.empty()) return nlohmann::json::array();
    int idx = std::clamp(level, 1, static_cast<int>(levels.size())) - 1;
    nlohmann::json text = nlohmann::json::array();
    for (const auto& l : levels[idx]["text"]) text.push_back(l);
    return text;
}

// Synthetic Troops a troop skill summons (owner, 2026-11-03): the "summons up to N" of its level, plus "+N to Max
// Summonable Synthetic Troops", or the "fixed at N"; at most 6 in a map (tlidb Synthetic Troop manual). Mechanical
// Modification halves the count once, rounding up, after the map's cap (owner, 2026-11-03: 6 becomes 3). ASSUMED: never
// fewer than 1.
constexpr int kMaxSyntheticTroopsInMap = 6;
constexpr double kMaxChestEnergy = 122.0;
constexpr int kSupportSlots = 5;
// A troop skill's lines at its level; Summon Grim Phantom has no level table on tlidb, only its card's last block.
nlohmann::json troopText(const nlohmann::json& card, int level) {
    nlohmann::json text = levelText(card, level);
    const auto& description = card.value("description", nlohmann::json::array());
    if (text.empty() && !description.empty() && description.back().is_array()) text = description.back();
    return text;
}
int troopCount(const BuildState& b, const nlohmann::json& card, int level) {
    static const std::regex kUpTo(R"(summons up to (\d+) minions)", std::regex::icase);
    int count = 1;
    for (const auto& l : troopText(card, level)) {
        std::smatch m;
        const std::string text = l.is_string() ? l.get<std::string>() : "";
        if (std::regex_search(text, m, kUpTo)) count = std::max(count, std::stoi(m[1].str()));
    }
    const EvalContext character{0, 0, &b.config, "", nullptr};
    if (const double fixed = b.mods.sum(ModType::Base, {"SyntheticTroopsFixed"}, character); fixed > 0.0)
        count = static_cast<int>(fixed);
    else count = std::max(1, count + static_cast<int>(b.mods.sum(ModType::Base, {"MaxSyntheticTroops"}, character)));
    count = std::min(count, kMaxSyntheticTroopsInMap);
    // Mechanical Modification's line is on whichever troop skill it supports, and halves all of them.
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) { return m.stat == "HalveSyntheticTroops"; })) count = (count + 1) / 2;
    if (b.mods.flag("OneMinionPerTroopSkill", character)) count = 1;   // Contained Mind
    return count;
}

// Command (tlidb Synthetic Troop manual; owner, 2026-11-03: worked out from its sources): from -100 to 100, it returns
// toward 0 by 13 a second, +7 for every whole 10 points. Measured frame by frame from the owner's recording (2026-11-04):
// it moves in 0.1 s ticks, each taking off a tenth of the return, then adding a tenth of the gain, so a gain of 38 flickers
// 40, 36, 39, 36 with a 7-tick cycle. Within a tick it shows the lower value for two thirds of the time. ASSUMED: hits see
// that time average. A gain of 13 or less holds nothing. Bursts ("Gains 19.5 Command", Dark Gate's Euphoria) come once per
// their skill's cooldown (owner).
constexpr double kCommandReturn = 13.0, kCommandReturnPerTen = 7.0;
constexpr double kCommandTick = 0.1, kCommandShareAfterGain = 1.0 / 3.0;
struct CommandBurst {
    double amount, interval;
};
double averageCommand(double gainPerSecond, double cap, const std::vector<CommandBurst>& bursts) {
    if (cap <= 0.0 || (bursts.empty() && gainPerSecond <= kCommandReturn)) return 0.0;
    constexpr int kSettleTicks = 1200, kTicks = 2400;
    double command = 0.0, total = 0.0;
    std::vector<double> next(bursts.size(), 0.0);
    for (int tick = 0; tick < kSettleTicks + kTicks; ++tick) {
        const double t = tick * kCommandTick;
        for (std::size_t i = 0; i < bursts.size(); ++i)
            if (bursts[i].interval > 0.0 && t >= next[i]) {
                command += bursts[i].amount;
                next[i] += bursts[i].interval;
            }
        command = std::min(command, cap);
        const double back = command > 0.0 ? kCommandReturn + kCommandReturnPerTen * std::floor(command / 10.0) : 0.0;
        const double low = std::max(command - back * kCommandTick, 0.0);
        command = std::min(low + gainPerSecond * kCommandTick, cap);
        if (tick >= kSettleTicks) total += low + (command - low) * kCommandShareAfterGain;
    }
    return total / kTicks;
}

// A troop skill's minions (minions.json) on the main skill: their skills, the table's damage at the skill's level and
// crit, and the troop count. A minion skill cast when you cast the troop skill (Grim Phantom's "cast Destructive Light
// Cannon") counts at your recasts (owner, 2026-11-03; SkillDps). A gap closer is left out, used only when far from the
// enemy, never on the dummy (owner, 2026-11-03: Machine Guards only use Overpower): by the owner's rule of thumb, a
// cooldown under 1 s. Skills with a long cooldown are cast when ready, the other skill in between, gap closer or not.
// The card's own conversion and ailment lines count for that skill (Frostclaw's 99% Cold to Fire, Sin of the Fallen's
// Wilt).
void loadMinionSupports(BuildState& b, const GameData& data) {
    MainSkill& s = b.main;
    static const std::regex kSupports(R"(^supports (\w+) skills\.?$)");
    for (const Mod& mod : b.mods.mods()) {
        if (!mod.source.starts_with("Support: ") || mod.skillScope != s.name || s.troopSupportTags.contains(mod.source)) continue;
        const std::string name = mod.source.substr(9, mod.source.rfind(" (") - 9);
        TagMask tag = 0;
        if (const nlohmann::json* support = data.skill(name))
            for (const auto& block : support->value("description", nlohmann::json::array()))
                for (const auto& l : block)
                    if (const std::string text = l.is_string() ? normalizeText(l.get<std::string>()) : ""; !text.empty())
                        if (std::smatch sm; std::regex_match(text, sm, kSupports))
                            if (const auto t = skillTagFromString(sm[1].str())) tag = bit(*t);
        s.troopSupportTags[mod.source] = tag;
    }
}

void loadTroops(BuildState& b, const GameData& data, const nlohmann::json& card) {
    MainSkill& s = b.main;
    const nlohmann::json& minions = data.minions;
    const nlohmann::json troops = minions.value("troops", nlohmann::json::object());
    const auto troop = troops.find(card.value("name", ""));
    if (troop == troops.end()) return;
    const nlohmann::json table = minions.value("synthetic_troop", nlohmann::json::object());
    const nlohmann::json fixed = table.value("fixed", nlohmann::json::object());
    s.minionCritRating = fixed.value("Critical strike rating", 0.0);
    s.minionCritDamage = fixed.value("Critical strike damage", 150.0);
    for (const auto& row : table.value("levels", nlohmann::json::array()))
        if (row.value("level", 0) == std::clamp(s.level, 1, kBaseSkillLevel)) s.minionBaseDamage = row.value("damage", 0.0);
    std::string cardText;
    for (const auto& block : card.value("description", nlohmann::json::array()))
        for (const auto& l : block.is_array() ? block : nlohmann::json::array({block}))
            if (l.is_string()) cardText += normalizeText(l.get<std::string>()) + " | ";
    static const std::regex kDeals(R"(deals (?:attack |spell |persistent )?(physical|fire|cold|lightning|erosion) damage equal to ([\d.]+)% (?:of )?base damage)",
                                   std::regex::icase);
    const nlohmann::json skills = minions.value("skills", nlohmann::json::object());
    for (const auto& n : troop->value("minion_skills", nlohmann::json::array())) {
        const std::string name = n.get<std::string>();
        const auto it = skills.find(name);
        if (it == skills.end()) continue;
        MainSkill::MinionSkill m{name, cardTags(*it)};
        m.withSummon = cardText.find("and cast " + normalizeText(name)) != std::string::npos;
        static const std::regex kPersistent(R"(deals persistent \w+ damage equal to)");
        const nlohmann::json stats = it->value("stats", nlohmann::json::object());
        if (stats.contains("Cast Speed")) m.castSpeed = std::stod(stats["Cast Speed"].get<std::string>());
        if (stats.contains("Main Stat")) {
            static const std::regex kStat(R"([A-Za-z]+)");
            const std::string text = stats["Main Stat"].get<std::string>();
            for (std::sregex_iterator i(text.begin(), text.end(), kStat), end; i != end; ++i) m.mainStats.push_back(i->str());
        }
        if (stats.contains("Cooldown")) m.cooldown = std::atof(stats["Cooldown"].get<std::string>().c_str());
        m.addedDamageEffectiveness = it->value("added_damage_effectiveness", 100.0) / 100.0;
        static const std::regex kCount(R"((\d+) (?:consecutive )?(?:waves|projectiles?|beams?)(?![a-z]))");
        static const std::regex kFalloff(R"(shotgun effect falloff coefficient is ([\d.]+)%)");
        static const std::regex kBuffLasts(R"(\. lasts (?:for )?([\d.]+) ?s$)");
        static const std::regex kDealt(" damage dealt");
        static const std::regex kNext(R"(^\+([\d.]+)% additional damage for the next (.+?) cast after casting this skill$)");
        double count = 1.0, falloff = -1.0;
        for (const auto& block : it->value("description", nlohmann::json::array()))
            for (const auto& l : block) {
                std::smatch dm;
                const std::string text = l.is_string() ? l.get<std::string>() : "";
                const std::string n = normalizeText(text);
                if (std::regex_search(n, dm, kFalloff)) falloff = std::stod(dm[1].str());
                if (count <= 1.0 && std::regex_search(n, dm, kCount)) count = std::stod(dm[1].str());
                if (std::regex_match(n, dm, kNext)) {
                    m.nextBonusPct = std::stod(dm[1].str());
                    m.nextSkill = dm[2].str();
                }
                // "Gains a buff when casting this skill: +50% additional damage dealt. Lasts 5 s": on the troop for its
                // share of the time (owner, 2026-11-03). Its damage and crit lines; Skill Area and Max Damage do nothing.
                if (n.starts_with("gains a buff when casting this skill:")) {
                    std::string buff = std::regex_replace(n, kBuffLasts, " for $1 s");
                    buff = std::regex_replace(buff, kDealt, " damage");
                    for (const Mod& mod : parseModLine(buff, "Minion skill: " + name).mods)
                        if (mod.castBuffSeconds > 0.0 && (mod.stat == "Damage" || mod.stat == "HitDamage" ||
                                                          mod.stat == "CritRating" || mod.stat == "CritDamage"))
                            m.buffs.push_back(mod);
                }
                // Its own lines: "+100% Wilt Chance for this skill and adds 5 - 5 Base Wilt Damage" is two.
                static const std::regex kAndAdds(R"( and (adds .+)$)");
                if (!n.ends_with(":") && !n.starts_with("gains a buff") && !std::regex_search(text, kDeals)) {
                    std::vector<std::string> parts{n};
                    if (std::regex_search(n, dm, kAndAdds)) parts = {n.substr(0, dm.position(0)), dm[1].str()};
                    for (const std::string& part : parts)
                        for (const Mod& mod : parseModLine(part, "Minion skill: " + name).mods)
                            if (mod.stat == "ConvertDamage" || mod.stat == "AilmentChance" || mod.stat == "AilmentBaseMin" ||
                                mod.stat == "AilmentBaseMax" || mod.stat == "CannotInflictWilt" ||
                                // Destructive Light Cannon: "For every 1 Beam(s), this skill +21.5% additional damage".
                                (mod.stat == "Damage" && mod.per && mod.per->var == "additional beams"))
                                m.own.push_back(mod);
                }
                if (std::regex_search(n, kPersistent)) m.persistent = true;
                if (m.baseDamagePct <= 0.0 && std::regex_search(text, dm, kDeals)) {
                    if (const auto t = damageTypeMaskFromString(normalizeText(dm[1].str())))
                        for (DamageType d : kAllDamageTypeList)
                            if (*t == bit(d)) m.damageType = d;
                    m.baseDamagePct = std::stod(dm[2].str());
                }
            }
        if (falloff >= 0.0 && count > 1.0) {
            m.hits = 1.0 + (count - 1.0) * (1.0 - falloff / 100.0);
            m.rolls = count;
        }
        constexpr double kGapCloserCooldown = 1.0;
        if (m.baseDamagePct > 0.0 && !(m.cooldown > 0.0 && m.cooldown < kGapCloserCooldown)) s.minionSkills.push_back(m);
    }
    loadMinionSupports(b, data);
    s.troops = troopCount(b, card, s.level);
    s.troopsAutoSummon = cardText.find("automatically summons") != std::string::npos;
    if (levelText(card, s.level).empty()) addLines(b, troopText(card, s.level), "Skill: " + s.name, {.scope = s.name});
}

// A Spirit Magus on the main skill (tlidb Spirit Magus manual; owner, 2026-11-04: the same rules as Synthetic Troops): its
// Base, Enhanced and Empower Skills from their cards at the Summon skill's level (as troops; Spirit Magus and Minion Skill
// Level lines raise it, owner), the Spirit Magus table's Base Damage. Growth starts at 100 and items and Empower Skills add
// to it (owner, 2026-11-04), at most 1000; Config "spirit magus growth" sets it. It sets the Stage, 1 at 100 up to 5 at 500;
// "When at Stage N" card lines count from that Stage. An Empower Skill's Growth (Nourishment of Life) lasts as long as the
// skill and drops after it (owner): `empowerDown` works the build out without it (BuildState::magusEmpowerDown). The
// card's strikes and a spike's explosion all land, and Elemental Duo adds a second Magus (owner, 2026-11-04). ASSUMED: at
// most 2 in a map; Empower Effect scales the Growth, as the Euphoria's other lines; the Ultimate stays out until Iris's
// Full Bloom is modelled. An Enhanced proc lands its hits across one use's time (dummy clips, 2026-11-04, ASSUMED): twice
// the card's hits, three for Thunderlight Arrow; SkillDps takes off the use that back-to-back procs share. Left out until
// ruled: Savage Growth's buff, Permafrost Cast's Frostbite, Frost Release's Stage 4 trigger, Blazing Spin's Crit Damage stacks, Gold Rush's boss bonus, Withering Payback's triggers, Permafrost
// Cast's Frostbite Rating bonus, Bleak Grass's Erosion taken, Thunderlight Arrow's Projectile Quantity bonus.
constexpr double kBaseMagusGrowth = 100.0, kMaxMagusGrowth = 1000.0;
constexpr int kMaxSpiritMagiInMap = 2;
// How many Magi a summon skill can have out: 1, +1 per "Max Summonable" line (Socialite, its own Elemental Duo).
int magusSummonable(const BuildState& b, const std::string& skill) {
    const EvalContext ctx{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus), 0, &b.config, skill, nullptr};
    double extra = b.mods.sum(ModType::Base, {"MagusSummonable"}, ctx);
    for (const Mod& m : b.mods.mods())
        if (m.stat == "MaxSummonableMinions" && m.skillScope == skill) extra += m.value;
    return std::max(1, 1 + static_cast<int>(extra));
}
// The map's cap on Spirit Magi, across every summon skill (owner, 2026-11-07): 2, +1 per "Max Spirit Magi In Map" line.
int magiMapCap(const BuildState& b) {
    const EvalContext ctx{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus), 0, &b.config, "", nullptr};
    return std::max(1, kMaxSpiritMagiInMap + static_cast<int>(b.mods.sum(ModType::Base, {"MaxSpiritMagi"}, ctx)));
}
void loadMagus(BuildState& b, const GameData& data, const nlohmann::json& card, bool empowerDown) {
    MainSkill& s = b.main;
    const nlohmann::json table = data.minions.value("spirit_magus", nlohmann::json::object());
    const nlohmann::json fixed = table.value("fixed", nlohmann::json::object());
    s.minionCritRating = fixed.value("Critical strike rating", 0.0);
    s.minionCritDamage = fixed.value("Critical strike damage", 150.0);
    double hp = 0.0;
    for (const auto& row : table.value("levels", nlohmann::json::array()))
        if (row.value("level", 0) == std::clamp(s.level, 1, kBaseSkillLevel)) {
            s.minionBaseDamage = row.value("damage", 0.0);
            hp = row.value("hp", 0.0);
        }
    {
        const EvalContext lifeCtx{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | s.tags, 0, &b.config, s.name, nullptr};
        double inc = 0.0, more = 1.0;
        for (const Mod& m : b.mods.mods()) {
            if (m.stat != "MaxLife" || !(m.requiredTags & bit(SkillTag::Minion)) || !b.mods.applies(m, lifeCtx)) continue;
            if (m.type == ModType::Increased) inc += b.mods.effectiveValue(m, lifeCtx);
            else if (m.type == ModType::Additional) more *= 1.0 + b.mods.effectiveValue(m, lifeCtx) / 100.0;
        }
        b.magusMaxLife = hp * (1.0 + inc / 100.0) * more;
    }
    double fromLines = kBaseMagusGrowth + b.mods.sum(ModType::Base, {"MagusGrowth"},
                                                     EvalContext{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus), 0, &b.config, s.name, nullptr});
    static const std::regex kEmpowerGrowth(R"(^while the skill lasts, spirit magi within range \+?([\d.]+) initial growth$)");
    for (const BuildState::BuffUptime& buff : b.buffUptimes) {
        const nlohmann::json* other = data.skill(buff.name);
        if (!other || !(cardTags(*other) & bit(SkillTag::Empower)) || buff.uptime <= 0.0) continue;
        const EvalContext ctx{cardTags(*other), 0, &b.config, buff.name, nullptr};
        const double effect = (1.0 + b.mods.sum(ModType::Increased, {"EmpowerEffect"}, ctx) / 100.0) * b.mods.more({"EmpowerEffect"}, ctx);
        for (const auto& l : levelText(*other, b.skillLevels.contains(buff.name) ? b.skillLevels[buff.name] : kBaseSkillLevel)) {
            const std::string n = l.is_string() ? normalizeText(l.get<std::string>()) : "";
            if (std::smatch sm; std::regex_match(n, sm, kEmpowerGrowth)) {
                b.magusEmpowerUptime = buff.uptime;
                if (!empowerDown) fromLines += std::stod(sm[1].str()) * effect;
            }
        }
    }
    // Artificial Moon (Vigilant Breeze, owner 2026-11-07): +6 Growth for every stack of Breeze, added to the initial Growth.
    // Past Stage 5 it counts for "per Growth" lines only, up to 1000.
    for (const Mod& m : b.mods.mods())
        if (m.stat == "MagusGrowth" && m.per && m.per->var == "breeze stacks") b.magusGrowthPerBreeze += m.value;
    b.magusGrowthSet = b.config.var("spirit magus growth").has_value();
    // A Stage state's extra Growth (SkillDps averages Breeze and Savage Growth's buff over the time).
    fromLines += b.config.var("extra magus growth").value_or(0.0);
    b.magusGrowthBase = b.magusGrowthSet ? *b.config.var("spirit magus growth")
                                         : fromLines - b.magusGrowthPerBreeze * b.config.var("breeze stacks").value_or(0.0) -
                                               b.config.var("extra magus growth").value_or(0.0);
    const double growth = std::clamp(b.config.var("spirit magus growth").value_or(fromLines), kBaseMagusGrowth, kMaxMagusGrowth);
    b.config.vars["spirit magus growth"] = growth;
    s.magusStage = std::min(5, static_cast<int>(growth / 100.0));
    b.config.vars["spirit magus stage"] = s.magusStage;
    s.troopsAutoSummon = true;
    // Socialite: +1 Summonable and +1 to the map's cap (owner, 2026-11-04). The cap is the map's, shared by every summon skill
    // (owner, 2026-11-07): BuildState::magiInMap.
    const EvalContext magusCtx{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus), 0, &b.config, s.name, nullptr};
    const auto out = std::ranges::find(b.magiInMap, s.name, &std::pair<std::string, int>::first);
    s.troops = out != b.magiInMap.end() ? out->second : std::clamp(magusSummonable(b, s.name), 1, magiMapCap(b));
    int total = 0;
    for (const auto& [name, n] : b.magiInMap) total += n;
    b.config.vars.try_emplace("spirit magi", b.magiInMap.empty() ? s.troops : total);

    static const std::regex kNamed(R"(^(Base Skill|Enhanced Skill|Empower Skill|Ultimate): (.+?)\.?$)");
    static const std::regex kConverts(R"(^converts 100% of (?:spirit magi's )?physical damage to (\w+) damage(?: for spirit magi)?\.?$)");
    static const std::regex kDeals(R"(deals (?:attack |spell |persistent )?(physical|fire|cold|lightning|erosion) damage equal to ([\d.]+)% (?:of )?base damage)");
    static const std::regex kStage(R"(^(?:while the skill lasts, )?when at stage (\d) or higher, (.+)$)");
    static const std::regex kLasts(R"(^lasts (?:for )?([\d.]+) ?s\.?$)");
    static const std::regex kStrikes(R"(launches (\d+) strike)");
    static const std::regex kFalloff(R"(shotgun effect falloff coefficient of this skill is ([\d.]+)%)");
    static const std::regex kBaseProjectile(R"(^\+(\d+) base projectile quantity for this skill$)");
    static const std::regex kPerEnemy(R"(^(?:for each enemy within [\d.]+ ?m, )?\+?([\d.]+)% additional damage(?: for each enemy affected\. stacks up to \d+ times?| and .+)$)");
    std::vector<Mod> converts;
    std::vector<std::pair<std::string, std::string>> named;
    for (const auto& block : card.value("description", nlohmann::json::array()))
        for (const auto& l : block) {
            const std::string raw = l.is_string() ? l.get<std::string>() : "";
            const std::string n = normalizeText(raw);
            std::smatch sm;
            if (std::regex_match(raw, sm, kNamed)) named.emplace_back(normalizeText(sm[1].str()), sm[2].str());
            if (std::regex_match(n, sm, kConverts) && converts.empty())
                converts = parseModLine("Converts 100% of Physical Damage to " + sm[1].str() + " Damage", "Minion skill: " + s.name).mods;
        }
    // Only Full Bloom unlocks the Ultimate, and only Gentle Zephyr gives Full Bloom (owner, 2026-11-04). On the dummy it stays up:
    // the count of 10 stacks does not reset and keeps building.
    const bool fullBloom = b.mods.sum(ModType::Base, {"FullBloom"}, magusCtx) > 0.0;
    // Vigilant (owner, 2026-11-07): you control a Merged Magus, and its Ultimate unlocks. You choose whether to use its Empower Skill
    // and Ultimate on cooldown (Config "merged magus uses empower" / "... ultimate", on by default). Soft Storm's triggered Ultimate
    // needs no choice.
    b.vigilant = b.mods.sum(ModType::Base, {"VigilantBreeze"}, magusCtx) > 0.0 && b.config.flag("in vigilant") &&
                 !b.config.flag("magus not merged") &&
                 (b.mergedMagus.empty() || b.mergedMagus == s.name || b.mods.sum(ModType::Base, {"AllMerged"}, magusCtx) > 0.0);
    const bool softStorm = b.vigilant && b.mods.sum(ModType::Base, {"SoftStormEvery"}, magusCtx) > 0.0;
    for (const auto& [kind, name] : named) {
        if (kind == "ultimate" && !fullBloom && !(b.vigilant && (b.config.flag("merged magus uses ultimate") || softStorm))) continue;
        if (kind == "empower skill" && b.vigilant && !b.config.flag("merged magus uses empower")) continue;
        // The Fire Magus card says "Rising Molten", its own card "Molten Rising".
        const nlohmann::json* skill = data.skill(name == "Rising Molten" ? "Molten Rising" : name);
        if (!skill) continue;
        MainSkill::MinionSkill m{skill->value("name", name), cardTags(*skill)};
        m.enhanced = kind == "enhanced skill";
        m.ultimate = kind == "ultimate";
        const bool empower = kind == "empower skill";
        m.empower = empower;
        const nlohmann::json stats = skill->value("stats", nlohmann::json::object());
        if (stats.contains("Cast Speed")) m.castSpeed = std::stod(stats["Cast Speed"].get<std::string>());
        if (stats.contains("Cooldown")) m.cooldown = std::atof(stats["Cooldown"].get<std::string>().c_str());
        if (stats.contains("Main Stat")) {
            static const std::regex kStat(R"([A-Za-z]+)");
            const std::string text = stats["Main Stat"].get<std::string>();
            for (std::sregex_iterator i(text.begin(), text.end(), kStat), end; i != end; ++i) m.mainStats.push_back(i->str());
        }
        m.addedDamageEffectiveness = 1.0;
        nlohmann::json text = levelText(*skill, s.level);
        if (text.empty())   // an Empower Skill with no level table: its card's blocks after the summary
            for (std::size_t i = 1; i < skill->value("description", nlohmann::json::array()).size(); ++i)
                for (const auto& l : (*skill)["description"][i]) text.push_back(l);
        double count = 1.0, falloff = -1.0, duration = 0.0;
        bool repeats = false;   // Thunderlight Arrow: "The Projectiles fired by this skill can hit the same enemy."
        std::vector<Mod> lines;
        for (const auto& l : text) {
            if (!l.is_string()) continue;
            std::string n = normalizeText(l.get<std::string>());
            std::smatch sm;
            if (std::regex_search(n, sm, kDeals)) {
                const double pct = std::stod(sm[2].str());
                if (m.baseDamagePct <= 0.0) {
                    if (const auto t = damageTypeMaskFromString(sm[1].str()))
                        for (DamageType d : kAllDamageTypeList)
                            if (*t == bit(d)) m.damageType = d;
                    m.baseDamagePct = pct;
                } else {
                    m.hits += pct / m.baseDamagePct;   // Bleak Grass's Spike Explosion
                    m.rolls += 1.0;
                }
                if (n.find("persistent") != std::string::npos) m.persistent = true;
                continue;
            }
            if (std::regex_match(n, sm, kLasts)) {
                duration = std::stod(sm[1].str());
                continue;
            }
            if (std::regex_search(n, sm, kStrikes)) count = std::stod(sm[1].str());
            static const std::regex kEuphoria(R"(^the next (\d+) use\(s\) of other non-channeled skills deal \+([\d.]+)% additional hit damage while the skill lasts\. -([\d.]+)% to this damage bonus after casting another skill$)");
            if (std::regex_match(n, sm, kEuphoria)) {
                m.euphoriaUses = std::stoi(sm[1].str());
                m.euphoriaPct = std::stod(sm[2].str());
                m.euphoriaStep = std::stod(sm[3].str());
                continue;
            }
            if (n.find("can hit the same enemy") != std::string::npos) repeats = true;
            if (std::regex_search(n, sm, kFalloff)) falloff = std::stod(sm[1].str());
            if (std::regex_match(n, sm, kStage)) {
                if (s.magusStage < std::stoi(sm[1].str())) continue;
                n = sm[2].str();
            }
            if (std::regex_match(n, sm, kBaseProjectile)) count += std::stod(sm[1].str());
            if (n.starts_with("each stack of the buff")) continue;
            // Gold Rush: "+6% additional damage for each enemy affected. Stacks up to 10 time(s)": the Elite dummy counts as
            // 5 (owner's clip, 2026-11-04: x1.31 while it is up).
            static const std::regex kPerAffected(R"(^(?:when this skill deals damage, )?\+?([\d.]+)% additional damage for each enemy (?:affected|in the area of effect)\. stacks up to (\d+) time(?:\(s\)|s)?$)");
            // Withering Payback at Stage 4: "+50% additional Ultimate Damage".
            static const std::regex kUltimateBuff(R"(^\+?([\d.]+)% additional ultimate damage$)");
            if (std::regex_match(n, sm, kUltimateBuff)) {
                for (Mod mod : parseModLine("+" + sm[1].str() + "% additional damage", "Minion skill: " + m.name).mods) {
                    mod.requiredTags |= bit(SkillTag::Ultimate);
                    lines.push_back(std::move(mod));
                }
                continue;
            }
            if (std::regex_match(n, sm, kPerAffected)) {
                const double enemies = b.config.var("enemy count").value_or(b.config.flag("not fighting an elite") ? 1.0 : constants::kEliteEnemyCount);
                n = std::format("+{:g}% additional damage", std::stod(sm[1].str()) * std::min(enemies, std::stod(sm[2].str())));
            }
            if (std::regex_match(n, sm, kPerEnemy)) n = "+" + sm[1].str() + "% additional damage";   // one dummy
            static const std::regex kLasting(R"( while the skill lasts$)");
            static const std::regex kThisSkill(R"( for this skill$)");
            n = std::regex_replace(std::regex_replace(n, kLasting, ""), kThisSkill, "");
            for (const Mod& mod : parseModLine(n, "Minion skill: " + m.name).mods) {
                // Towering Mountains' "0.2% additional damage for this skill for every +1% Attack Speed" (owner, 2026-11-07): SkillDps
                // counts the Magus' Attack Speed.
                const bool perSpeed = mod.per && mod.per->var == "attack speed";
                const bool damage = (mod.stat == "Damage" || mod.stat == "HitDamage") && (!mod.per || perSpeed) && mod.conditions.empty();
                const bool buff = mod.stat == "CritRating" || mod.stat == "AttackSpeed" || mod.stat == "CastSpeed" ||
                                  mod.stat == "Speed" || mod.stat == "Penetration";
                if (damage || (empower && buff)) lines.push_back(mod);
            }
        }
        if (m.ultimate) {
            // Hits on the dummy (owner, 2026-11-04): Molten Rising's 4 pillars, Towering Mountains 2, Lightning Surge about 8 Chains
            // a cast (his clip, ASSUMED), World of Thorns one number a cast (his clip, ASSUMED), Ice Earthshaker 1.
            if (m.baseDamagePct <= 0.0)   // "Deals 637% of Base Damage as Spell Fire Damage", Lightning Surge's Chains
                for (const auto& row : skill->value("levels", nlohmann::json::array()))
                    if (row.value("level", 0) == s.level) m.baseDamagePct = row.value("added_damage_effectiveness", 0.0);
            if (m.tags & bit(SkillTag::Fire)) m.damageType = DamageType::Fire;
            if (m.name == "Molten Rising") m.hits = m.rolls = 4.0;
            if (m.name == "Towering Mountains") m.hits = m.rolls = 2.0;
            if (m.name == "Lightning Surge") m.hits = m.rolls = 8.0;
            count = 1.0;
            falloff = -1.0;
        }
        if (falloff >= 0.0 && count > 1.0) {
            m.hits = 1.0 + (count - 1.0) * (1.0 - falloff / 100.0);
            m.rolls = count;
        } else if (count > 1.0) {
            // Rock Blast: a use lands its strikes twice and takes twice the card's cast time (owner's clip, 2026-11-04: 6
            // hits 0.133 s apart over 0.8 s, never 3 alone).
            m.sharedHits = count;
            m.hits = m.rolls = 2.0 * count;
            m.castSpeed /= 2.0;
        } else if (m.enhanced && !repeats) {
            m.sharedHits = m.hits;
            m.hits *= 2.0;      // Permafrost Cast, Blazing Incineration: a hit at each end of the use; Bleak Grass a spike and its explosion
            m.rolls *= 2.0;
        }
        if (repeats) {          // Thunderlight Arrow: 3 full hits, half a use apart
            m.sharedHits = m.hits;
            m.hits *= m.enhanced ? 3.0 : 1.0;
            m.rolls *= m.enhanced ? 3.0 : 1.0;
        }
        for (Mod& mod : lines) {
            if (!empower) {
                m.own.push_back(std::move(mod));
                continue;
            }
            mod.castBuffSeconds = duration;
            m.buffs.push_back(std::move(mod));
        }
        if (empower) {
            if (m.persistent) m.persistentSeconds = duration;
            m.euphoriaSeconds = duration;
            // Harvest Time: "When ... at Stage 3 or higher and Empowered, 15.6% additional damage for them".
            for (Mod mod : b.mods.mods())
                if (mod.stat == "MagusEmpoweredDamage" && mod.skillScope == s.name && s.magusStage >= 3) {
                    mod.stat = "Damage";
                    mod.castBuffSeconds = duration;
                    m.buffs.push_back(std::move(mod));
                }
        }
        m.own.insert(m.own.end(), converts.begin(), converts.end());
        // A buff-only Empower Skill (Thundercloud Surge) deals nothing; its cast still takes its time.
        s.minionSkills.push_back(std::move(m));
    }
    loadMinionSupports(b, data);
}

// Talent pages. Each allocated node adds its lines times its points. An Ethereal Prism replaces the
// talent in its slot and adds (owner):
//   "core_add" lines to the page's core talent, or "core_replace" lines instead of it (the replacement is then
//     the page's only core talent option); either only while the page has a core talent selected;
//   slot 2 "All <type> Talent within the area also gain: X", once per allocated point of that type in its
//     area. A prism with "+75% to the effects of Random Affixes" ("amplify") rolls its values already boosted, so
//     the line is cosmetic (owner, 2026-10-29);
//   slot 3 "When activating N Legendary Medium Talent within the area, X" once N of them are allocated, a
//     core mutation's penalty line, or allocation rules that only matter while editing;
//   "lines": extra lines as written in older build files (e.g. an uncrafted prism).
// An Inverse Image replaces the talent in its slot; talents in the mirror of its 3x3 show the mirrored
// source talent, at (1 + Tempered effect / 100) of its value.
// A "(Max Active Divinity: 1)" slate talent with its numbers taken out, and the copy's size (the sum of its numbers),
// so a copy Judgment boosted is still the same talent.
std::pair<std::string, double> divinityTalent(const std::string& line) {
    static const std::regex kNumber(R"([+-]?\d+(?:\.\d+)?)");
    double size = 0.0;
    for (std::sregex_iterator it(line.begin(), line.end(), kNumber), end; it != end; ++it) size += std::abs(std::stod(it->str()));
    return {std::regex_replace(line, kNumber, "#"), size};
}

// Core talents do not stack (owner, 2026-10-31): a second source of one already in effect (Bunch on the Magister page
// and again from a belt's Blending Ritual) is listed as inactive. ASSUMED: the first source loaded counts (talent
// pages, then gear, then slates); this matters only where two sources give different values.
bool firstCore(BuildState& b, const std::string& name, const std::string& source, bool report = true) {
    if (b.coreTalents.insert(looseKey(name)).second) return true;
    if (report) b.lines.push_back({source, name, true, true, "inactive: core talent already in effect (core talents do not stack)"});
    return false;
}

void loadTalents(BuildState& b, const GameData& data, const nlohmann::json& talents) {
    static const std::regex kWithinArea(R"(^All (Micro|Medium|Legendary Medium) Talent within the area also gain: (.*)$)");
    static const std::regex kActivating(R"(^When activating (\d+) Legendary Medium Talent within the area, (.*)$)");
    for (const auto& panel : talents) {
        const std::string slug = panel.value("board", "");
        if (slug.empty()) continue;   // empty panel row
        const nlohmann::json* board = data.board(slug);
        if (!board) {
            b.lines.push_back({"Talent board", slug, false, false, "unknown talent board"});
            continue;
        }
        const std::string source = "Talents: " + slug;
        const auto prism = prismSlot(panel);
        const auto inverse = inverseSlot(panel);
        auto nodeAt = [&](Cell cell) -> const nlohmann::json* {
            for (const auto& node : (*board)["nodes"])
                if (node["col"] == cell.first && node["row"] == cell.second) return &node;
            return nullptr;
        };

        // Points per talent type inside the prism's area, for slot 2 and slot 3.
        std::vector<Cell> area;
        if (prism) area = prismAreaCells(*prism, panel["prism"].value("area", ""));
        int areaPoints[5] = {};
        int areaLegendaryActive = 0;

        for (const auto& n : panel.value("nodes", nlohmann::json::array())) {
            const Cell cell{n[0].get<int>(), n[1].get<int>()};
            const int points = n[2];
            if (cell == prism || cell == inverse) continue;
            // In an Inverse Image's mirrored area the talent shown is the mirrored source.
            const auto mirrored = inverseSource(panel, cell);
            const nlohmann::json* node = nodeAt(mirrored ? *mirrored : cell);
            if (!node) {
                b.lines.push_back({source, "node " + std::to_string(cell.first) + "," + std::to_string(cell.second), false,
                                   false, "no node at this position"});
                continue;
            }
            const double scale = mirrored ? inverseEffect(panel, talentType(*node)) : 1.0;
            if (scale != 0.0) addLines(b, (*node)["mods"], source, {.multiplier = points * scale});
            if (std::find(area.begin(), area.end(), cell) != area.end()) {
                areaPoints[std::clamp(talentType(*node), 0, 4)] += points;
                if (talentType(*node) == 4 && points > 0) ++areaLegendaryActive;
            }
        }

        const nlohmann::json p = panel.value("prism", nlohmann::json::object());
        const bool replaced = p.contains("core_replace");
        for (const auto& core : panel.value("core", nlohmann::json::array())) {
            const std::string name = core.get<std::string>();
            if (replaced) continue;   // the prism's core talent takes its place
            if (!firstCore(b, name, "Core talent: " + name)) continue;
            if (const nlohmann::json* c = data.coreTalent(name)) addLines(b, (*c)["mods"], "Core talent: " + name);
            else b.lines.push_back({"Core talent", name, false, false, "unknown core talent"});
        }
        if (panel.contains("prism")) {
            const std::string prismSource = "Prism: " + p.value("name", "");
            addLines(b, p.value("lines", nlohmann::json::array()), prismSource);
            if (!panel.value("core", nlohmann::json::array()).empty()) {   // the core talent needs its points too
                addLines(b, p.value("core_add", nlohmann::json::array()), prismSource);
                addLines(b, p.value("core_replace", nlohmann::json::array()), prismSource);
            }
            std::smatch m;
            const std::string slot2 = p.value("slot2", "");
            if (std::regex_match(slot2, m, kWithinArea)) {
                const std::string kind = m[1].str();
                const int points = areaPoints[kind == "Micro" ? 1 : kind == "Medium" ? 3 : 4];
                const double scale = points;
                if (points > 0) {
                    nlohmann::json lines = nlohmann::json::array();
                    std::string rest = m[2].str();
                    for (std::size_t bar; (bar = rest.find(" | ")) != std::string::npos; rest = rest.substr(bar + 3))
                        lines.push_back(rest.substr(0, bar));
                    lines.push_back(rest);
                    addLines(b, lines, prismSource, {.multiplier = scale});
                }
            }
            const std::string slot3 = p.value("slot3", "");
            if (std::regex_match(slot3, m, kActivating)) {
                if (areaLegendaryActive >= std::stoi(m[1].str())) addLine(b, m[2].str(), prismSource);
            } else if (slot3.find("Mutated Core Talents") != std::string::npos) {
                addLine(b, slot3.substr(0, slot3.find(" | ")), prismSource);   // the mutation's penalty
            }
        }
    }
}

void loadTraits(BuildState& b, const GameData& data, const nlohmann::json& traits) {
    const std::string slug = traits.value("tree", "");
    const nlohmann::json* tree = data.traitTree(slug);
    if (!tree) {
        b.lines.push_back({"Hero trait", slug, false, false, "unknown trait tree"});
        return;
    }
    for (const auto& want : traits.value("nodes", nlohmann::json::array())) {
        const std::string name = want.value("name", "");
        const int level = want.value("level", 1);
        auto node = std::find_if((*tree)["nodes"].begin(), (*tree)["nodes"].end(),
                                 [&](const nlohmann::json& n) { return n.value("name", "") == name; });
        if (node == (*tree)["nodes"].end()) {
            b.lines.push_back({"Hero trait", name, false, false, "unknown trait"});
            continue;
        }
        for (const auto& lv : (*node)["levels"]) {
            if (lv.value("level", 0) != level) continue;
            // A base trait's "Artificial Moon:" affixes are listed only at level 5, which needs a Base Trait
            // memory slot (Memory Revival) with an Ultimate memory and "+2 Hero Trait Level" (owner).
            addLines(b, lv["affix"], "Trait: " + name);
            addLines(b, lv["server_affix"], "Trait: " + name);
        }
        if (name == "I Am the Ultimate One") b.tanglesAlwaysAttach = true;
    }
    // Vendetta's Sting replaces the third active skill with Vendetta (tlidb; owner, 2026-11-08), fixed at level 20. Its
    // card: a cooldown, and "+30% additional Attack Damage for the triggered skill".
    // Swift Stalk: "Replace Vendetta with Endless Vendetta" (tlidb). Its card: a cooldown, "Starts with -30% additional
    // Attack Speed, +5% additional Attack Speed per repeat cast. Repeat limit: 30 times" (the casts in all; owner).
    bool swiftStalk = false;
    for (const auto& want : traits.value("nodes", nlohmann::json::array())) swiftStalk = swiftStalk || want.value("name", "") == "Swift Stalk";
    if (slug == "Vendettas_Sting" && swiftStalk)
        if (const nlohmann::json* card = data.skill("Endless Vendetta")) {
            static const std::regex kSeconds(R"(([\d.]+) ?s)");
            static const std::regex kRamp(
                R"(starts with ([+-]?[\d.]+)% additional attack speed, \+?([\d.]+)% additional attack speed per repeat cast\. repeat limit: (\d+))");
            std::smatch m;
            const std::string cooldown = card->value("stats", nlohmann::json::object()).value("Cooldown", "");
            b.endlessCooldown = std::regex_search(cooldown, m, kSeconds) ? std::stod(m[1].str()) : 10.0;
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& line : block)
                    if (line.is_string()) {
                        const std::string text = normalizeText(line.get<std::string>());
                        if (std::regex_search(text, m, kRamp)) {
                            b.endlessStart = std::stod(m[1].str());
                            b.endlessStep = std::stod(m[2].str());
                            b.endlessRepeats = std::stoi(m[3].str());
                        }
                    }
        }
    if (slug == "Vendettas_Sting")
        if (const nlohmann::json* card = data.skill("Vendetta")) {
            static const std::regex kSeconds(R"(([\d.]+) ?s)");
            std::smatch m;
            const std::string cooldown = card->value("stats", nlohmann::json::object()).value("Cooldown", "");
            b.vendettaCooldown = std::regex_search(cooldown, m, kSeconds) ? std::stod(m[1].str()) : 3.0;
            static const std::regex kBonus(R"(\+(\d+)% additional attack damage for the triggered skill)");
            static const std::regex kRadius(R"(within ([\d.]+) ?m\b)");
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& line : block)
                    if (line.is_string()) {
                        const std::string text = normalizeText(line.get<std::string>());
                        if (b.vendettaRadius <= 0.0 && std::regex_search(text, m, kRadius)) b.vendettaRadius = std::stod(m[1].str());
                        if (std::regex_search(text, m, kBonus))
                            addLine(b, "+" + m[1].str() + "% additional Attack Damage for skills triggered by Vendetta", "Skill: Vendetta");
                    }
        }
}

// "Cooldown cannot be reduced below 0.2s" (Supreme Descent) / "Cooldown cannot be increased above 24s" (Selves of All
// Realms), anywhere on the card: the cooldown after Cooldown Recovery Speed stays within them (owner, 2026-11-03).
std::pair<double, double> cooldownLimits(const nlohmann::json& card) {
    static const std::regex kFloor(R"(cooldown cannot be reduced below (\d+(?:\.\d+)?) ?s)");
    static const std::regex kCeiling(R"(cooldown cannot be increased above (\d+(?:\.\d+)?) ?s)");
    double floor = 0.0, ceiling = 0.0;
    auto scan = [&](const nlohmann::json& lines) {
        for (const auto& l : lines) {
            if (!l.is_string()) continue;
            const std::string text = normalizeText(l.get<std::string>());
            std::smatch m;
            if (std::regex_search(text, m, kFloor)) floor = std::stod(m[1].str());
            if (std::regex_search(text, m, kCeiling)) ceiling = std::stod(m[1].str());
        }
    };
    for (const auto& block : card.value("description", nlohmann::json::array()))
        if (block.is_array()) scan(block);
    return {floor, ceiling};
}

double limitCooldown(double cooldown, double floor, double ceiling) {
    if (floor > 0.0) cooldown = std::max(cooldown, floor);
    if (ceiling > 0.0) cooldown = std::min(cooldown, ceiling);
    return cooldown;
}

void loadMainSkillCard(BuildState& b, const nlohmann::json& card) {
    MainSkill& s = b.main;
    const auto& stats = card.value("stats", nlohmann::json::object());
    if (stats.contains("Cast Speed")) s.baseCastSpeed = std::stod(stats["Cast Speed"].get<std::string>());
    if (stats.contains("Main Stat")) {
        std::string ms = stats["Main Stat"].get<std::string>();
        static const std::regex kWord(R"([A-Za-z]+)");
        for (auto it = std::sregex_iterator(ms.begin(), ms.end(), kWord); it != std::sregex_iterator(); ++it)
            s.mainStats.push_back(it->str());
    }

    // Facts read from the skill's own row up to level 20; damaging skills repeat the level-20 row above 20 and
    // scale with the per-level multiplier instead.
    const int row = std::clamp(s.level, 1, kBaseSkillLevel);
    if (card.contains("level_damage_step") && card["level_damage_step"].is_number())
        s.levelDamageStep = card["level_damage_step"].get<double>() / 100.0;
    const auto& levels = card.value("levels", nlohmann::json::array());
    if (static_cast<int>(levels.size()) >= row && levels[row - 1].contains("added_damage_effectiveness") &&
        levels[row - 1]["added_damage_effectiveness"].is_number())
        s.addedDamageEffectiveness = levels[row - 1]["added_damage_effectiveness"].get<double>() / 100.0;
    std::string text;
    for (const auto& l : levelText(card, row)) text += normalizeText(l.get<std::string>()) + "\n";
    std::smatch m;
    static const std::regex kDeals(R"(deals (\d+(?:\.\d+)?)-(\d+(?:\.\d+)?) (?:spell |attack |hit )?(\w+) damage)");
    {
        std::string part;
        for (const auto& l : levelText(card, row)) {
            const std::string line = normalizeText(l.get<std::string>());
            std::smatch pm;
            if (!line.empty() && line.back() == ':') part = line.substr(0, line.size() - 1);
            else if (std::regex_search(line, pm, kDeals))
                s.spellParts.push_back({part.empty() ? "hit" : part, std::stod(pm[1].str()), std::stod(pm[2].str())});
        }
    }
    // Damage over time skills: "Deals 932 Persistent Fire Damage every second", "Deals 981 Spell Erosion Damage every
    // second", "... every second for 2s".
    static const std::regex kDot(R"(deals (\d+(?:\.\d+)?) (?:persistent |spell |attack )*(\w+) damage (?:every|per) second)");
    if (std::regex_search(text, m, kDot)) {
        s.dotPerSecond = std::stod(m[1].str());
        if (auto mask = damageTypeMaskFromString(m[2].str())) {
            for (DamageType t : kAllDamageTypeList)
                if (*mask == bit(t)) s.damageType = t;
        }
    }
    if (std::regex_search(text, m, kDeals)) {
        s.baseMin = std::stod(m[1].str());
        s.baseMax = std::stod(m[2].str());
        if (auto mask = damageTypeMaskFromString(m[3].str())) {
            for (DamageType t : kAllDamageTypeList)
                if (*mask == bit(t)) s.damageType = t;
        }
    }
    // Attack hit components: a "Name:" line names the component whose "Deals X% Weapon Attack Damage" follows; some
    // cards leave out "Deals" (Berserking Blade's "Sweep Slash:" / "Steep Strike:" then "421% Weapon Attack Damage").
    static const std::regex kWeaponPct(R"((?:^|deals )(\d+(?:\.\d+)?)% weapon attack damage)");
    // Combo stages (owner): "Deals 6 hit(s) of damage in total"; the Finisher deals one more hit per Combo Point
    // consumed, up to a cap (Crescent Slash), or one more Clone per point with its own falloff (Spectral Slash).
    static const std::regex kHits(R"(deals (\d+) hit(?:\(s\)|s)? of damage in total)");
    static const std::regex kPerPoint(R"(deals an additional hit of damage for every combo point consumed, up to (\d+))");
    // Spectral Slash (owner's test): the Finisher always makes 1 Clone, and 2 points made 2 more; each Clone hit
    // showed 30% of the Finisher's own hit. "Up to 4 Clone(s)" caps the Clones from points, not the base one.
    static const std::regex kPerPointClone(R"(generates 1 additional clone for every combo point consumed, up to (\d+))");
    static const std::regex kCloneFalloff(R"(falloff coefficient of the clones' shotgun effect is (\d+(?:\.\d+)?)%)");
    std::string component;
    for (const auto& l : levelText(card, row)) {
        const std::string line = normalizeText(l.get<std::string>());
        std::smatch pm;
        if (!line.empty() && line.back() == ':') component = line.substr(0, line.size() - 1);
        else if (std::regex_search(line, pm, kWeaponPct))
            s.attackComponents.push_back({component.empty() ? "hit" : component, std::stod(pm[1].str())});
        else if (s.attackComponents.empty()) continue;
        else if (line.starts_with("fires ") && line.find("in its base state") != std::string::npos)
            s.projectileComponent = s.attackComponents.back().name;
        else if (std::regex_search(line, pm, kHits)) s.attackComponents.back().hits = std::stod(pm[1].str());
        else if (std::regex_search(line, pm, kPerPoint)) s.attackComponents.back().hitsPerPointCap = std::stoi(pm[1].str());
        else if (line.starts_with("on hit, inflicts mark")) s.attackComponents.back().inflictsMark = true;
        else if (std::regex_search(line, pm, kPerPointClone)) {
            s.attackComponents.back().hitsPerPointCap = std::stoi(pm[1].str());
            s.attackComponents.back().baseExtraHits = 1;
        }
        else if (std::regex_search(line, pm, kCloneFalloff)) s.attackComponents.back().extraHitFalloffPct = std::stod(pm[1].str());
    }
    // Double Thrusts (its description: "thrusts forward twice"): each thrust is a hit.
    for (const auto& block : card.value("description", nlohmann::json::array()))
        for (const auto& l : block)
            if (l.is_string() && normalizeText(l.get<std::string>()).find("thrusts forward twice") != std::string::npos)
                for (auto& c : s.attackComponents)
                    if (c.name == "thrust") c.hits = 2.0;
    static const std::regex kExtra(R"(generates 1 additional .*? for every \+(\d+) projectile quantity, up to \+(\d+))");
    if (std::regex_search(text, m, kExtra)) {
        s.extraProjectilePer = std::stod(m[1].str());
        s.extraProjectileCap = std::stoi(m[2].str());
    }
    // Terra (tlidb manual, owner 2026-10-28): "Frost Terra lasts for 6s", "The maximum stacks of Terra Charge are 1",
    // "Gain 1 stack of Terra Charge per 0.5s"; eruptions "Rains down a wave of Comets every 0.8s. This interval is
    // affected by Cast Speed" with "Each wave rains down 3 Comet(s)". Haunting Abomination's interval also takes
    // additional Cast Speed ("Bonuses and additional bonuses for Cast Speed are also applied to the Interval").
    static const std::regex kTerraLasts(R"((?:^|\n)(?:[\w ]*? )?(?:terra|thornfield) lasts (?:for )?(\d+(?:\.\d+)?) ?s)");
    static const std::regex kTerraMax(R"(the maximum stacks? of terra charge (?:are|is) (\d+))");
    static const std::regex kTerraRestore(R"(gain 1 stack of terra charge (?:per|every) (\d+(?:\.\d+)?) ?s)");
    static const std::regex kEruption(
        R"((?:rains down a wave of \w+ every|erupts every|currents generation interval:) (\d+(?:\.\d+)?) ?s\.? (?:this interval is affected by cast speed|\(affected by cast speed\)))");
    static const std::regex kEruptionMore(
        R"(every (\d+(?:\.\d+)?) ?s\. bonuses and additional bonuses for cast speed are also applied to the interval)");
    static const std::regex kEruptionHits(R"(each (?:wave rains down|eruption fires) (\d+) \w+)");
    if (std::regex_search(text, m, kTerraLasts)) s.terraDuration = std::stod(m[1].str());
    if (std::regex_search(text, m, kTerraMax)) s.terraChargeMax = std::stod(m[1].str());
    if (std::regex_search(text, m, kTerraRestore)) s.terraChargeRestore = std::stod(m[1].str());
    if (std::regex_search(text, m, kEruption)) s.eruptionInterval = std::stod(m[1].str());
    if (std::regex_search(text, m, kEruptionMore)) {
        s.eruptionInterval = std::stod(m[1].str());
        s.eruptionMoreCastSpeed = true;
    }
    if (std::regex_search(text, m, kEruptionHits)) s.eruptionHits = std::stod(m[1].str());
    static const std::regex kWaveToHit(R"((\d+(?:\.\d+)?)% of the damage increase per barrage wave of this skill is also applied to \w+'s hit damage)");
    if (std::regex_search(text, m, kWaveToHit)) s.barrageWaveToHit = std::stod(m[1].str()) / 100.0;
    // Sentries: "Deals damage once every 1s" / "deals damage 1 time every 1s", "Base Sentry Cast Frequency is 100% of
    // average Weapon Attack Speed", "Skill's max base Sentry quantity is 1".
    if (s.tags & bit(SkillTag::Sentry)) {
        static const std::regex kSentryInterval(R"(deals damage (?:once|1 time) every (\d+(?:\.\d+)?) ?s)");
        static const std::regex kSentryWeapon(R"(base sentry cast frequency is (?:equal to )?100% of average weapon attack speed)");
        static const std::regex kSentryQuantity(R"(max base sentry quantity is (\d+))");
        if (std::regex_search(text, m, kSentryInterval)) s.sentryInterval = std::stod(m[1].str());
        s.sentryWeaponSpeed = std::regex_search(text, kSentryWeapon);
        if (std::regex_search(text, m, kSentryQuantity)) s.sentryBaseQuantity = std::stod(m[1].str());
    }
    if (static const std::regex kJumpsRepeat(R"(can jump at the same enemy repetitively)"); std::regex_search(text, kJumpsRepeat))
        s.jumpsRepeat = true;
    // Ghost Blade Einherjar: "Upon reaching the max Multistrike Count, this attack causes an explosion": its Explosion
    // part comes on each attack at the max count (owner, 2026-10-30: the max count is wherever the chain ends, so the
    // last attack, and with an initial count every attack that starts there).
    // (The card's summary, not its level rows.)
    if (card.contains("description") && !card["description"].empty() && card["description"][0].is_array()) {
        static const std::regex kChainEnd(R"(upon reaching the max multistrike count, this attack causes an? (\w+))");
        for (const auto& l : card["description"][0]) {
            const std::string summary = normalizeText(l.get<std::string>());
            if (std::regex_search(summary, m, kChainEnd)) s.chainEndComponent = m[1].str();
        }
    }
    // Forking Thunder (owner, 2026-10-30): "Electric spear forks up to 2 time(s)", "Forks into 2 projectile(s) by
    // default", "Bonuses to Projectile Quantity apply to the number of Secondary Projectiles for each fork, up to +6".
    {
        static const std::regex kForks(R"(forks up to (\d+) times?)");
        static const std::regex kForkInto(R"(forks into (\d+) projectiles?(?:\(s\))? by default)");
        static const std::regex kForkCap(R"(secondary projectiles for each fork, up to \+(\d+))");
        if (std::regex_search(text, m, kForkInto)) {
            s.forkProjectiles = std::stod(m[1].str());
            if (std::regex_search(text, m, kForks)) s.forks = std::stoi(m[1].str());
            if (std::regex_search(text, m, kForkCap)) s.forkQuantityCap = std::stod(m[1].str());
        }
    }
    if (stats.contains("Cooldown")) {
        static const std::regex kNumber(R"((\d+(?:\.\d+)?))");
        const std::string cd = stats["Cooldown"].get<std::string>();
        if (std::smatch cm; std::regex_search(cd, cm, kNumber)) s.cardCooldown = std::stod(cm[1].str());
    }
    std::tie(s.cooldownFloor, s.cooldownCeiling) = cooldownLimits(card);
    // Flame Jet (owner): each eruption fires 2 Fire Bombs and both hit the dummy; ASSUMED the eruption's own hit lands
    // too. Storm Field: a Thunderstrike when the Currents hit 3 or more targets. Nether Grasp: a hit every 0.5 s that
    // Cast Speed does not shorten (owner). Voltaic Ripple: its damage rolls 50%-150% (average 100%, Lucky 116.7%).
    auto part = [&](const std::string& name) -> const MainSkill::SpellPart* {
        for (const auto& p : s.spellParts)
            if (p.name == name) return &p;
        return nullptr;
    };
    static const std::regex kFireBombs(R"(erupts (\d+) fire bomb(?:\(s\)|s)? every (\d+(?:\.\d+)?) ?s\. this interval is affected by cast speed)");
    if (std::regex_search(text, m, kFireBombs)) {
        s.eruptionInterval = std::stod(m[2].str());
        if (const auto* bomb = part("fire bomb"))
            s.extraHits.push_back({"Fire Bomb", bomb->min, bomb->max, std::stod(m[1].str()), 0.0});
    }
    if (const auto* strike = part("thunderstrike"); strike && s.spellParts.size() >= 2)
        s.extraHits.push_back({"Thunderstrike", strike->min, strike->max, 1.0, 3.0});
    static const std::regex kGrasp(
        R"(creates a nether grasp to hit enemies every (\d+(?:\.\d+)?) ?s, dealing (\d+(?:\.\d+)?)-(\d+(?:\.\d+)?) spell)");
    if (std::regex_search(text, m, kGrasp)) {
        s.eruptionInterval = std::stod(m[1].str());
        s.eruptionFixed = true;
        s.baseMin = std::stod(m[2].str());
        s.baseMax = std::stod(m[3].str());
    }
    if (text.find("this damage changes randomly between 50% and 150%") != std::string::npos) s.dotRandomRoll = true;
    // True Flame Immolation (in-game tooltip, owner 2026-10-28): 233 per Focus or Tenacity Blessing stack consumed, and
    // "For every 1% Cooldown Recovery Speed, grants Focus Blessing and Tenacity Blessing with 2.5% Max Stacks after this
    // skill is cast", which makes the skill a source of both.
    if (text.find("for each stack of focus blessing or tenacity blessing consumed") != std::string::npos)
        s.damagePerBlessingConsumed = true;
    static const std::regex kRefill(
        R"(for every (\d+(?:\.\d+)?)% cooldown recovery speed, grants focus blessing and tenacity blessing with (\d+(?:\.\d+)?)% max stacks)");
    if (std::regex_search(text, m, kRefill)) {
        s.blessingRefillPerRecovery = std::stod(m[2].str()) / std::stod(m[1].str());
        for (const char* stat : {"FocusBlessingSource", "TenacityBlessingSource"}) {
            Mod source;
            source.stat = stat;
            source.type = ModType::Flag;
            source.value = 1.0;
            source.source = "Skill: " + s.name;
            b.mods.add(source);
        }
    }
    static const std::regex kFalloff(
        R"((?:shotgun effect falloff coefficient|shotgun effect falloff coefficient of this skill) is (\d+(?:\.\d+)?)%)");
    if (std::regex_search(text, m, kFalloff)) {
        s.shotgunFalloffPct = std::stod(m[1].str());
        s.hasShotgun = true;
    }
    // Projectile count (owner): the card's base, +1 per +1 Projectile Quantity unless the card rules it out. Skills that
    // count their own projectiles are left alone: Homing Frost Bolt (bolts per 2 Quantity), Ring of Blades (blades
    // per round), Icebound Beam (Icy Blades at max), Inexhaustible Barrage (per wave), Forking Thunder and Moon's
    // Dawn (forks).
    static const std::regex kBaseProjectiles(R"(fires (\d+) projectile(?:s|\(s\))? (?:in its base state|in a row))");
    if (std::regex_search(text, m, kBaseProjectiles)) s.baseProjectiles = std::stod(m[1].str());
    static const std::regex kCannotReturn(
        R"((?:projectiles|projectiles fired by this skill|projectiles of this skill) cannot (?:penetrate, jump, (?:or )?)?return|)"
        R"(projectiles launched by this skill are not affected by penetrate, jump, or return effects|)"
        R"(the projectiles fired by this skill cannot return|projectiles from this skill cannot return)");
    s.cannotReturn = std::regex_search(text, kCannotReturn);
    static const std::regex kBeamsHitSame(R"(the beams fired (?:and explosions caused )?by the skill can hit the same enemy)");
    static const std::regex kBaseBeams(R"(fires (\d+) beams? in its base state)");
    if (std::regex_search(text, kBeamsHitSame)) {
        s.beamsHitSame = true;
        if (std::regex_search(text, m, kBaseBeams)) s.baseProjectiles = std::stod(m[1].str());
    }
    static const std::regex kNoQuantity(
        R"(not affected by projectile quantity bonuses|projectile quantity is not affected by bonuses|)"
        R"(projectile quantity of this skill is not affected|projectile quantity does not increase)");
    // Corrosion Focus: "Orb Quantity is not affected by Projectile Quantity" (its summary).
    static const std::set<std::string> kOwnCount = {"Ring of Blades", "Icebound Beam", "Inexhaustible Barrage",
                                                    "Forking Thunder", "Moon's Dawn", "Corrosion Focus",
                                                    "Precise: Corrosion Focus"};
    s.projectileQuantityApplies = (s.tags & bit(SkillTag::Projectile)) && !std::regex_search(text, kNoQuantity) &&
                                  !kOwnCount.contains(s.name);
    static const std::regex kCondense(R"(base condensation time: (\d+(?:\.\d+)?)s)");
    if (std::regex_search(text, m, kCondense)) s.condensationTime = std::stod(m[1].str());
    static const std::regex kEfficiency(R"(cast speed affects .*?condensation time at (\d+(?:\.\d+)?)% efficiency)");
    if (std::regex_search(text, m, kEfficiency)) s.condensationCastSpeedEfficiency = std::stod(m[1].str()) / 100.0;
}


void loadSupports(BuildState& b, const GameData& data, const nlohmann::json& supports, const std::string& skill,
                  int minions = 1) {
    // A support gains the levels of every tag on its card, besides Support Skill Level and All Skills' levels: "+1
    // Fire Skill Level" raises Fire Explosion, "+1 Spell Skill Level" Overload (owner, 2026-10-29), and so does gear's
    // "Main Skill is supported by Lv. 39 Cataclysm" (owner, 2026-11-03). A support marked fixed_level keeps its level.
    auto levelOf = [&](const nlohmann::json& sup) {
        const nlohmann::json* card = data.skill(sup.value("name", ""));
        return sup.value("fixed_level", false) ? sup.value("level", kBaseSkillLevel)
                                               : skillLevel(b, bit(SkillTag::Support) | (card ? cardTags(*card) : 0),
                                                            sup.value("level", kBaseSkillLevel));
    };
    // The same support twice on one skill (a socketed gem and gear's "Main Skill is supported by"): only the copy with
    // the higher level applies (owner, 2026-11-01); the first one on a tie.
    std::map<std::string, std::size_t> kept;
    for (std::size_t i = 0; i < supports.size(); ++i) {
        const auto& sup = supports[i];
        if (!sup.is_object() || sup.value("name", "").empty() || sup.contains("stars")) continue;
        auto [at, fresh] = kept.try_emplace(sup.value("name", ""), i);
        if (!fresh && levelOf(sup) > levelOf(supports[at->second])) at->second = i;
    }
    for (std::size_t i = 0; i < supports.size(); ++i) {
        const auto& sup = supports[i];
        if (!sup.is_object() || sup.value("name", "").empty()) continue;   // empty support slot
        const std::string name = sup.value("name", "");
        if (auto at = kept.find(name); at != kept.end() && at->second != i) {
            b.lines.push_back({"Support: " + name + " (" + skill + ")", "Lv. " + std::to_string(levelOf(sup)) + " " + name,
                               true, true, "inactive: a higher-level copy of this support is on the skill (only one applies)"});
            continue;
        }
        const nlohmann::json* card = data.skill(name);
        const int supportLevel = levelOf(sup);
        b.skillLevels[skill + "|" + name] = supportLevel;
        b.skillLevelMakeup[skill + "|" + name] = {sup.value("level", kBaseSkillLevel),
                                                 bit(SkillTag::Support) | (card ? cardTags(*card) : 0), sup.value("fixed_level", false)};
        const std::string source = "Support: " + name + " (" + skill + ")";
        // Activation Media cast the skill for the player, except Still Attack and Motionless, which attack while the
        // player stands still (owner).
        if (skill == b.main.name && name.starts_with("Activation Medium:") && name != "Activation Medium: Still Attack" &&
            name != "Activation Medium: Motionless")
            b.main.autoCast = true;
        // Triggered skills cannot activate Spell Burst, except through Burst Activation, which "attempts to trigger the
        // supported skill's Spell Burst" (owner, 2026-10-30).
        if (skill == b.main.name && name == "Activation Medium: Burst Activation") b.main.triggerCanBurst = true;
        // A main skill a support triggers counts as a Triggered Skill (owner, 2026-11-01: anything that mentions
        // trigger), for "when this skill is triggered" and "for Triggered Skills".
        if (skill == b.main.name && card && card->contains("description")) {
            std::string text = (*card)["description"].dump();
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (text.find("trigger") != std::string::npos) b.config.flags["skill triggered"] = true;
        }
        // Spell Tangle: "The supported skill is cast as a Spell Tangle" (owner, 2026-11-01): 2 Tangles at base, each
        // casting at your Cast Speed, + Max Tangle Quantity up to 4. Its "+25% additional damage" is read below.
        // A skill whose card says "cannot_tangle" (owner, 2026-11-08: True Flame Immolation) is never cast as a
        // Tangle; only Spell Tangle's additional damage line works on it.
        const nlohmann::json* skillCard = data.skill(skill);
        const bool canTangle = !(skillCard && skillCard->value("cannot_tangle", false));
        if (name == "Spell Tangle" && skill == b.main.name && canTangle) {
            b.main.spellTangle = true;
            b.main.tags |= bit(SkillTag::Tangle);
        }
        if (name == "Clockwork Core") {
            if (skill == b.main.name) {
                b.main.clockworkCore = true;
                b.main.tags |= bit(SkillTag::Tangle) | bit(SkillTag::ClockworkCore);
            }
            continue;
        }
        if (sup.contains("stars")) {
            int stars = std::clamp(sup.value("stars", 1), 1, 5);
            if (kCanvasStarDamage[stars] > 0)
                addLine(b, "+" + std::to_string(static_cast<int>(kCanvasStarDamage[stars])) +
                               "% additional damage for the supported skill",
                        source, {.scope = skill});
            addLines(b, arr(sup, "lines"), source, {.scope = skill, .minions = minions});
            continue;
        }
        // Canvas supports (Noble, Magnificent) have tiers too, but keep their lines in the build ("stars" above).
        if (card && card->contains("tiers") && !name.ends_with("(Noble)") && !name.ends_with("(Magnificent)")) {
            for (const std::string& line : activationMediumLines(*card, sup)) addLine(b, line, source, {.scope = skill});
            continue;
        }
        // A support with fixed lines and no level table on tlidb (Thrive in Adversity): its card's lines, the second
        // block of its description.
        if (card && card->value("levels", nlohmann::json::array()).empty() && card->contains("description") &&
            (*card)["description"].is_array() && (*card)["description"].size() >= 2) {
            addLines(b, (*card)["description"][1], source, {.scope = skill, .minions = minions});
            continue;
        }
        if (!card || card->value("levels", nlohmann::json::array()).empty()) {
            b.lines.push_back({source, name, false, false, "no level table for this support"});
            continue;
        }
        // Periodic Burst: "Gains a stack of buff when using the supported skill every 6s: +30% Attack and Cast Speed
        // after using a Mobility Skill" and "The buff lasts 2s": not always up (owner, 2026-11-02). ASSUMED: up for its
        // duration once per interval (2 s of every 6 s), Skill Effect Duration and Cooldown Recovery Speed not counted.
        static const std::regex kStackEvery(R"(gains a stack of buff when using the supported skill every ([\d.]+) ?s)",
                                            std::regex::icase);
        static const std::regex kBuffLasts(R"(^the buff lasts ([\d.]+) ?s$)", std::regex::icase);
        double stackUptime = 1.0;
        {
            double every = 0.0, lasts = 0.0;
            std::smatch m;
            for (const auto& l : levelText(*card, supportLevel)) {
                const std::string line = l.get<std::string>();
                if (std::regex_search(line, m, kStackEvery)) every = std::stod(m[1].str());
                if (std::regex_match(line, m, kBuffLasts)) lasts = std::stod(m[1].str());
            }
            if (every > 0.0 && lasts > 0.0) stackUptime = std::min(1.0, lasts / every);
        }
        for (const auto& l : levelText(*card, supportLevel)) {
            std::string line = l.get<std::string>();
            if (stackUptime < 1.0 && std::regex_search(line, kStackEvery)) {
                addLine(b, line, source, {.scope = skill, .multiplier = stackUptime, .minions = minions});
                continue;
            }
            // "while the supported skill lasts" buffs everything while that skill is active.
            static const std::regex kLasts(R"(while the supported skill lasts)", std::regex::icase);
            if (std::regex_search(line, kLasts)) {
                addLine(b, std::regex_replace(line, kLasts, "while " + skill + " is active"), source);
                continue;
            }
            addLine(b, line, source, {.scope = skill, .minions = minions});
        }
    }
}

// Returns whether the skill is an Aura (for "when affected by 5 or more Auras").
bool loadAura(BuildState& b, const GameData& data, const std::string& name, int level, const std::string& source) {
    const nlohmann::json* card = data.skill(name);
    if (!card) {
        b.lines.push_back({source, name, false, false, "unknown aura skill"});
        return false;
    }
    const std::string auraName = card->value("name", name);
    // Precise: Cruelty's "+2.5% additional Aura Effect per stack of the buff ... (Not affected by Aura Effects)" raises only
    // Cruelty's own buff (owner, 2026-10-31), so it is scoped to the aura.
    static const std::regex kOwnAuraEffect(R"(additional aura effect per stack of the buff)", std::regex::icase);
    nlohmann::json shared = nlohmann::json::array();
    for (const auto& l : levelText(*card, level)) {
        if (l.is_string() && std::regex_search(l.get<std::string>(), kOwnAuraEffect)) addLine(b, l.get<std::string>(), source, {.scope = auraName});
        else shared.push_back(l);
    }
    for (auto [it, end] = b.auraExtras.equal_range(looseKey(auraName)); it != end; ++it) shared.push_back(it->second);
    addLines(b, shared, source, {.effectStat = "AuraEffect", .effectScope = auraName});
    return (cardTags(*card) & bit(SkillTag::Aura)) != 0;
}

// A Focus skill's card (tlidb Focus manual): "Activates Focus and gains a buff:" heads the buff's lines, which Focus
// Effect scales; they end at the first line about Focus Pts or a "Name:" heading. The card's other lines ("+4% additional
// damage for this skill", Thunder Focus's conversion) are the skill's own. The Focus Pts lines are read by focusStrike.
void loadFocus(BuildState& b, const nlohmann::json& card, int level, const std::string& source, bool buffOnly = false) {
    const std::string name = card.value("name", "");
    nlohmann::json buff = nlohmann::json::array(), own = nlohmann::json::array();
    bool inBuff = false;
    for (const auto& l : levelText(card, level)) {
        const std::string norm = normalizeText(l.get<std::string>());
        if (norm == "activates focus and gains a buff:") {
            inBuff = true;
            continue;
        }
        if ((!norm.empty() && norm.back() == ':') || norm.find("focus pts") != std::string::npos) inBuff = false;
        (inBuff ? buff : own).push_back(l);
    }
    addLines(b, buff, source, {.effectStat = "FocusEffect", .effectScope = name});
    if (!buffOnly) addLines(b, own, source, {.scope = name});
    b.config.flags.try_emplace("affected by focus", true);
}

// A Spirit Magus summon's Origin: the lines under "Origin of Spirit Magus:" up to the next heading (the parser scales them
// by Origin of Spirit Magus Effect when worded "Gains Origin of ..."; the others get it here).
void loadOrigin(BuildState& b, const nlohmann::json& card, int level, const std::string& source) {
    nlohmann::json origin = nlohmann::json::array();
    bool in = false;
    for (const auto& l : levelText(card, level)) {
        const std::string norm = normalizeText(l.get<std::string>());
        if (norm == "origin of spirit magus:") {
            in = true;
            continue;
        }
        if (!norm.empty() && norm.back() == ':') in = false;
        if (in) origin.push_back(l);
    }
    addLines(b, origin, source, {.effectStat = "OriginEffect"});
    b.config.flags.try_emplace("affected by origin of spirit magus", true);
}

// How a Focus skill gains and spends its Focus Pts, from its card (owner, 2026-11-03, from the cards):
// Acuteness: 25 Pts per Melee hit at most every 0.2 s; the next Melee hit at 100 Pts strikes.
// Ice: 30 Pts every 0.4 s while hitting a Frostbitten enemy; at 100 Pts its storm spends 45 every 0.5 s on Glacial Spikes.
// Corrosion: 6.5 Pts every 0.1 s; at 100 Pts each cast of another skill spends 50 on an orb explosion, at most every 0.15 s.
// Thunder: 5 Pts per 2 m moved; at 100 Pts a non-Mobility Attack spends 100 on a Thunderstrike.
// Flame: only a defeat sets it off, so it never strikes the dummy (none returned).
std::optional<BuildState::FocusStrike> focusStrike(const nlohmann::json& card, int level) {
    std::string text;
    for (const auto& l : levelText(card, level)) text += normalizeText(l.get<std::string>()) + "\n";
    BuildState::FocusStrike f;
    f.name = card.value("name", "");
    std::smatch m;
    static const std::regex kMelee(R"(gains ([\d.]+) focus pts on melee hits\. interval: ([\d.]+) ?s)");
    static const std::regex kFrostbitten(R"(gains ([\d.]+) focus pts when dealing damage to frostbitten enemies\. interval: ([\d.]+) ?s)");
    static const std::regex kStorm(R"(consumes ([\d.]+) focus pts every ([\d.]+) ?s)");
    static const std::regex kCap(R"(for every 1% focus speed, \+1% focus pts gained, up to \+([\d.]+)%)");
    static const std::regex kTime(R"(every ([\d.]+) ?s, the skill gains ([\d.]+) focus pts)");
    static const std::regex kOrb(R"(casting other skills will consume ([\d.]+) focus pts.*?interval: ([\d.]+) ?s)");
    static const std::regex kMoving(R"(for every ([\d.]+) ?m moved, the skill gains ([\d.]+) focus pts)");
    static const std::regex kIgnite(R"(gains ([\d.]+) focus pts when inflicting ignite)");
    static const std::regex kTriggerCap(R"(can be triggered up to (\d+) time(?:\(s\))? every ([\d.]+) ?s)");
    if (std::regex_search(text, m, kMelee)) {
        f.gain = f.trigger = "melee hit";
        f.pts = std::stod(m[1].str());
        f.per = std::stod(m[2].str());
    } else if (std::regex_search(text, m, kFrostbitten)) {
        f.gain = "frostbitten hit";
        f.pts = std::stod(m[1].str());
        f.per = std::stod(m[2].str());
        if (!std::regex_search(text, m, kStorm)) return std::nullopt;
        f.trigger = "storm";
        f.cost = std::stod(m[1].str());
        f.minInterval = std::stod(m[2].str());
        if (std::regex_search(text, m, kCap)) f.gainCap = std::stod(m[1].str()) / 100.0;
    } else if (std::regex_search(text, m, kTime)) {
        f.gain = "time";
        f.per = std::stod(m[1].str());
        f.pts = std::stod(m[2].str());
        if (!std::regex_search(text, m, kOrb)) return std::nullopt;
        f.trigger = "cast";
        f.cost = std::stod(m[1].str());
        f.minInterval = std::stod(m[2].str());
    } else if (std::regex_search(text, m, kMoving)) {
        f.gain = "moving";
        f.per = std::stod(m[1].str());
        f.pts = std::stod(m[2].str());
        f.trigger = "attack";
    } else if (std::regex_search(text, m, kIgnite)) {
        // Flame Focus: a defeat sets it off, which the dummy never gives (Flint's "on hit" changes it, loadBuild).
        f.gain = "ignite";
        f.pts = std::stod(m[1].str());
        f.trigger = "defeat";
        if (std::regex_search(text, m, kTriggerCap)) f.minInterval = std::stod(m[2].str()) / std::stod(m[1].str());
    } else {
        return std::nullopt;
    }
    return f;
}

} // namespace

BuildState loadBuild(const GameData& data, const nlohmann::json& build) {
    BuildState b;

    // Config first: conditions the user sets for the scenario being calculated.
    const nlohmann::json cfg = build.value("config", nlohmann::json::object());
    for (const auto& f : arr(cfg, "flags")) b.config.flags[f.get<std::string>()] = true;
    const nlohmann::json vars = cfg.value("vars", nlohmann::json::object());
    [&]() TOB_NOINLINE {
    for (auto it = vars.begin(); it != vars.end(); ++it) b.config.vars[it.key()] = it.value().get<double>();
    // "When holding a one-handed weapon / a two-handed weapon / a shield" from the worn weapons' types (a crafted item's
    // "craft.type", e.g. "One-Handed Sword", "STR Shield"); without a type the Config switches stay as set.
    bool offHandWorn = false;
    std::set<std::string> weaponTypes;   // Bladerunner's Dirge: "each unique type of weapon equipped" (owner, 2026-11-07)
    std::vector<std::string> handTypes;  // Feline Fury: both hands' weapon types (shields left out)
    for (const auto& item : build.value("items", nlohmann::json::array())) {
        const std::string slot = item.value("slot", "");
        if (slot != "Main Hand" && slot != "Off Hand") continue;
        offHandWorn = offHandWorn || slot == "Off Hand";
        std::string type = item.value("type", "");
        if (type.empty() && item.contains("craft") && item["craft"].is_object()) type = item["craft"].value("type", "");
        if (!type.empty() && !type.ends_with("Shield")) {
            weaponTypes.insert(type);
            handTypes.push_back(type);
        }
        static const std::set<std::string> kOneHanded = {"Claw", "Dagger", "Wand", "Rod", "Scepter", "Cane", "Pistol"};
        static const std::set<std::string> kTwoHanded = {"Tin Staff", "Bow", "Crossbow", "Musket", "Fire Cannon"};
        if (type.starts_with("One-Handed") || kOneHanded.contains(type)) b.config.flags["holding a one-handed weapon"] = true;
        else if (type.starts_with("Two-Handed") || kTwoHanded.contains(type)) b.config.flags["holding a two-handed weapon"] = true;
        else if (type.ends_with("Shield")) b.config.flags["holding a shield"] = true;
        // "... while wielding a Sword / an Axe / a Hammer / a Dagger / Claws" (Bladerunner's Dirge): the weapon's kind.
        for (const auto& [kind, flag] : {std::pair{"Sword", "wielding a sword"}, {"Axe", "wielding an axe"},
                                         {"Hammer", "wielding a hammer"}, {"Dagger", "wielding a dagger"}, {"Claw", "wielding claws"}})
            if (type.ends_with(kind)) b.config.flags[flag] = true;
        if (type.ends_with("Wand") || type.ends_with("Tin Staff")) b.config.flags["wielding a wand or tin staff"] = true;
    }
    b.config.vars.try_emplace("unique type of weapon equipped", static_cast<double>(weaponTypes.size()));
    // "When Dual Wielding the same type of weapons" / "different types" (Feline Fury; owner, 2026-11-08): from the two
    // hands' types when both are known; otherwise the Config switches stay as set.
    if (handTypes.size() == 2) b.config.flags[handTypes[0] == handTypes[1] ? "dual wielding the same type of weapons"
                                                                              : "dual wielding different types of weapons"] = true;
    if (!offHandWorn) b.config.flags["off-hand slot empty"] = true;   // "when your off-hand weapon slot is empty"
    // Lonesome: "If only 1 Ring is equipped".
    if (std::ranges::count_if(build.value("items", nlohmann::json::array()), [](const nlohmann::json& item) {
            return item.value("slot", "").starts_with("Ring");
        }) == 1)
        b.config.flags["only 1 ring equipped"] = true;
    if (cfg.contains("enemy")) {
        b.enemyResistance = cfg["enemy"].value("resistance", 30.0);
        b.enemyArmorPhysical = cfg["enemy"].value("armor_physical", 50.0);
        b.enemyArmorNonPhysical = cfg["enemy"].value("armor_non_physical", 30.0);
    }

    loadTalents(b, data, build.value("talents", nlohmann::json::array()));
    if (build.contains("traits")) loadTraits(b, data, build["traits"]);

    // Energy (owner's character sheet): +1 per character level plus each worn item's Energy (up to 61, 122 on
    // chests and two-handed weapons, rolled by Gear Empowerment), plus "Max Energy" mods added at the end.
    // The level is the Config tab's, else the build's own (the Talents tab and the game-log import set that one).
    }();
    double energy = b.config.var("character level").value_or(build.value("character_level", 0.0));
    b.characterLevel = static_cast<int>(b.config.var("character level").value_or(build.value("character_level", 100.0)));
    const nlohmann::json wornItems = build.value("items", nlohmann::json::array());
    [&]() TOB_NOINLINE {
    int plainRings = 0;
    for (const auto& item : wornItems) {
        // Almighty ("Own massive Energy"): the chest's Energy at its max (owner, 2026-11-05).
        const nlohmann::json itemLines = item.value("lines", nlohmann::json::array());
        const bool almighty = std::ranges::any_of(itemLines, [](const nlohmann::json& l) { return l.is_string() && l.get<std::string>() == "Almighty"; });
        energy += almighty ? kMaxChestEnergy : item.value("energy", 0.0);
        const std::string slot = item.value("slot", "");
        const int ringSlotSide = slot == "Ring 1" ? 1 : slot == "Ring 2" ? 2 : slot == "Ring" ? ++plainRings : 0;
        const std::string source = "Gear: " + slot + ": " + item.value("name", "");   // "Gear: Main Hand: Headless Cleric Wand"
        // A line that is just a named effect (a Vorax graft's "Wield My Sword") stands for that effect's lines.
        // A belt's Blending Ritual named after a core talent ("[Bunch] +1 to Max Focus Blessing Stacks | +3% ...") is
        // that core talent: its lines (the labelled one and the parts after it) drop out when it is already in effect.
        std::size_t skipFrom = 0, skipCount = 0;
        const std::string blend = item.value("craft", nlohmann::json::object())
                                      .value("blending", nlohmann::json::object())
                                      .value("text", "");
        if (blend.starts_with("[") && blend.find(']') != std::string::npos) {
            const std::string core = blend.substr(1, blend.find(']') - 1);
            const auto& all = arr(item, "lines");
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].get<std::string>().starts_with("[" + core + "]") && data.coreTalent(core) &&
                    !firstCore(b, core, source, false)) {
                    skipFrom = i;
                    skipCount = 1;
                    for (std::size_t at = blend.find(" | "); at != std::string::npos; at = blend.find(" | ", at + 3)) ++skipCount;
                    for (std::size_t k = i; k < i + skipCount && k < all.size(); ++k)
                        b.lines.push_back({source, all[k].get<std::string>(), true, true,
                                           "inactive: core talent " + core + " already in effect (core talents do not stack)"});
                }
        }
        // A Vorax limb's grafts whose legendary is worn add nothing (see inactiveGrafts).
        std::set<std::size_t> deadGrafts;
        if (const auto inactive = inactiveGrafts(wornItems, item); !inactive.empty()) {
            const std::string from = item["craft"]["organ"].value("legendary", "");
            const auto placed = graftLines(item);
            for (std::size_t g = 0; g < placed.size() && g < inactive.size(); ++g) {
                if (!inactive[g]) continue;
                for (const std::size_t i : placed[g]) {
                    deadGrafts.insert(i);
                    b.lines.push_back({source, arr(item, "lines")[i].get<std::string>(), true, true,
                                       "inactive: grafted from " + from + ", which is worn"});
                }
            }
        }
        nlohmann::json lines = nlohmann::json::array();
        std::size_t index = 0;
        for (const auto& l : arr(item, "lines")) {
            if ((skipCount > 0 && index >= skipFrom && index < skipFrom + skipCount) || deadGrafts.contains(index)) {
                ++index;
                continue;
            }
            ++index;
            // A Corroded Pantheon's Elegy names its Dirge and adds a line after it ("God of War's Dirge +18% additional
            // damage on Critical Strike", as the game log has it): the Dirge's lines, then that line.
            static const std::regex kDirgeAndLine(R"(^(.+?'s Dirge) (.+)$)");
            const std::string text = l.get<std::string>();
            std::smatch dm;
            nlohmann::json expanded = nlohmann::json::array();
            if (const nlohmann::json* k = data.keystone(text)) {
                expanded = *k;
            } else if (std::regex_match(text, dm, kDirgeAndLine) && data.keystone(dm[1].str())) {
                expanded = *data.keystone(dm[1].str());
                expanded.push_back(dm[2].str());
            } else if (const std::size_t bar = text.find(" | "); bar != std::string::npos && data.keystone(text.substr(0, bar))) {
                // A named effect with a line joined on ("Stray Bird | +50% additional Returning Projectile Damage").
                expanded = *data.keystone(text.substr(0, bar));
                expanded.push_back(text.substr(bar + 3));
            } else {
                expanded.push_back(l);
            }
            // "<Aura> gains an additional effect: <line>": the Aura's line, added with its own when it is in use.
            static const std::regex kAuraExtra(R"(^(.+?) gains an additional effect: (.+)$)", std::regex::icase);
            // "... when equipped in the right Ring slot" (Folklore of Locking Fingers): only in that slot. ASSUMED: Ring 1
            // is the left ring and Ring 2 the right (two plain "Ring" slots: the first is the left).
            static const std::regex kRingSide(R"(^(.+?) when equipped in the (left|right) ring slot$)", std::regex::icase);
            // Legless Bird's Lament: "... when equipped with Boots" counts only with Boots worn.
            static const std::regex kWithBoots(R"(^(.+?) when equipped with boots$)", std::regex::icase);
            for (const auto& e : expanded) {
                const std::string line = e.get<std::string>();
                if (std::smatch rm; std::regex_match(line, rm, kWithBoots)) {
                    const bool boots = std::ranges::any_of(wornItems, [](const nlohmann::json& w) { return w.value("slot", "") == "Boots"; });
                    if (boots) lines.push_back(rm[1].str());
                    else b.lines.push_back({source, line, true, true, "inactive: only with Boots equipped"});
                    continue;
                }
                if (std::smatch rm; std::regex_match(line, rm, kRingSide)) {
                    const bool right = normalizeText(rm[2].str()) == "right";
                    if (ringSlotSide != (right ? 2 : 1)) {
                        b.lines.push_back({source, line, true, true, std::format("inactive: only in the {} ring slot", rm[2].str())});
                        continue;
                    }
                    lines.push_back(rm[1].str());
                    continue;
                }
                if (std::smatch am; std::regex_match(line, am, kAuraExtra) && data.skill(am[1].str())) {
                    b.auraExtras.emplace(looseKey(am[1].str()), am[2].str());
                    b.lines.push_back({source, line, true, false, "added to " + am[1].str() + "'s lines while it is in use"});
                } else {
                    lines.push_back(e);
                }
            }
        }
        if (isWeaponSlot(slot)) loadWeaponItem(b, lines, slot, source);
        else {
            addLines(b, lines, source);
            // "+120 gear Energy Shield" lines are local (owner): the item's Energy Shield is their sum x (1 + its own
            // "+X% gear Energy Shield"), added to Max Energy Shield like a flat line.
            double flat = 0.0, pct = 0.0;
            for (const auto& l : lines)
                for (const Mod& m : parseModLine(l.get<std::string>(), source).mods)
                    if (m.stat == "GearEnergyShield" && m.conditions.empty())
                        (m.type == ModType::Base ? flat : pct) += m.value;
            if (flat > 0.0) {
                Mod es{};
                es.stat = "MaxEnergyShield";
                es.type = ModType::Base;
                es.value = flat * (1.0 + pct / 100.0);
                es.source = source;
                b.mods.add(es);
            }
        }
        for (const auto& core : arr(item, "blend_core")) {
            if (!firstCore(b, core.get<std::string>(), source)) continue;
            if (const nlohmann::json* c = data.coreTalent(core.get<std::string>())) addLines(b, (*c)["mods"], source);
            else b.lines.push_back({source, core.get<std::string>(), false, false, "unknown core talent"});
        }
    }
    std::stable_sort(b.weapons.begin(), b.weapons.end(), [](const WeaponStats& a, const WeaponStats& c) {
        return looseKey(a.slot).rfind("main", 0) == 0 && looseKey(c.slot).rfind("main", 0) != 0;
    });
    // Divinity Slates. A line marked "(Max Active Divinity: 1)" applies once for the whole board: a second
    // copy on another slate is reported as inactive (owner). The slate editor writes "effective_lines" when
    // the board changes a slate's talents (Nether King: Judgment's boost, Contamination's projections), and
    // "core_talent_effect" for a Judgment-boosted Pedigree of Gods' core talents.
    // Only slates placed on the board count; one in the slate list but not on the board is listed as inactive, and so
    // is one the slate editor marks "unsettled" (owner, 2026-11-02: dropped where it overlaps a counted slate, hangs off
    // the board or is over its kind's cap; it counts once moved to a free spot).
    // Copies are the same talent at any values (Judgment or a projection scales one copy's numbers, which must not
    // let both apply): the strongest copy applies (owner, 2026-11-02), the first of equal ones.
    }();
    const nlohmann::json& boardSlates = build.value("slates", nlohmann::json::array());
    auto slateLines = [](const nlohmann::json& slate) { return arr(slate, slate.contains("effective_lines") ? "effective_lines" : "lines"); };
    [&]() TOB_NOINLINE {
    std::map<std::string, std::pair<double, std::string>> activeDivinity;   // talent -> strongest copy (size, text)
    for (const auto& slate : boardSlates)
        if (slate.contains("cell") && !slate.contains("unsettled"))
            for (const auto& l : slateLines(slate)) {
                const std::string line = l.get<std::string>();
                if (line.find("Max Active Divinity: 1") == std::string::npos) continue;
                const auto [key, size] = divinityTalent(line);
                auto [it, fresh] = activeDivinity.try_emplace(key, size, line);
                if (!fresh && size > it->second.first) it->second = {size, line};
            }
    std::set<std::string> usedDivinity;
    for (const auto& slate : boardSlates) {
        const std::string source = "Slate: " + slate.value("name", "");
        if (!slate.contains("cell") || slate.contains("unsettled")) {
            const std::string why = slate.contains("cell") ? "inactive: not counted on the board (" + slate.value("unsettled", "") + ")"
                                                           : "inactive: not on the board";
            for (const auto& l : arr(slate, "lines")) b.lines.push_back({source, l.get<std::string>(), true, true, why});
            for (const auto& core : arr(slate, "core_talents")) b.lines.push_back({source, core.get<std::string>(), true, true, why});
            continue;
        }
        nlohmann::json lines = nlohmann::json::array();
        for (const auto& l : slateLines(slate)) {
            const std::string line = l.get<std::string>();
            const std::string key = line.find("Max Active Divinity: 1") != std::string::npos ? divinityTalent(line).first : "";
            if (!key.empty() && (activeDivinity.at(key).second != line || !usedDivinity.insert(key).second)) {
                b.lines.push_back({source, line, true, true, "inactive: Max Active Divinity 1 already applies"});
                continue;
            }
            lines.push_back(line);
        }
        addLines(b, lines, source);
        const double coreEffect = slate.value("core_talent_effect", 1.0);
        for (const auto& core : arr(slate, "core_talents")) {
            if (!firstCore(b, core.get<std::string>(), source)) continue;
            if (const nlohmann::json* c = data.coreTalent(core.get<std::string>()))
                addLines(b, (*c)["mods"], source, {.multiplier = coreEffect});
            else b.lines.push_back({source, core.get<std::string>(), false, false, "unknown core talent"});
        }
    }
    // A Pactspirit's "Cooldown: 10s" line belongs to the effect line above it (Ice Cage, Burning Heart): read as one.
    static const std::regex kCooldownLine(R"(^\s*cooldown: ?[\d.]+ ?s\.?\s*$)", std::regex::icase);
    for (const auto& p : arr(build, "pactspirits")) {
        nlohmann::json lines = nlohmann::json::array();
        for (const auto& l : arr(p, "lines")) {
            const std::string line = l.get<std::string>();
            if (std::regex_match(line, kCooldownLine) && !lines.empty())
                lines.back() = lines.back().get<std::string>() + " " + line;
            else lines.push_back(line);
        }
        addLines(b, lines, "Pactspirit: " + p.value("name", ""));
    }
    for (const auto& mem : arr(build, "hero_memories"))
        addLines(b, arr(mem, "lines"), "Hero Memory: " + mem.value("name", ""));

    if (build.contains("follower")) {
        const auto& f = build["follower"];
        // A line with an uptime (a follower skill's buff or debuff that is not always up, owner) counts at that
        // share of its value: the time-averaged effect of an independent multiplier.
        for (const auto& l : f.value("player_lines", nlohmann::json::array())) {
            if (l.is_string()) addLine(b, l.get<std::string>(), "Follower: " + f.value("name", ""));
            else if (l.is_object())
                addLine(b, l.value("text", ""), "Follower: " + f.value("name", ""), {.multiplier = l.value("uptime", 1.0)});
        }
        if (f.contains("projectile_amplification_stacks"))
            b.config.vars["projectile amplification"] = f["projectile_amplification_stacks"].get<double>();
        // The follower's Steep Strikes and Sweep Slashes in the last 4 s (its editor, owner 2026-11-01); Config overrides.
        if (f.contains("steep_strikes_recently"))
            b.config.vars.try_emplace("follower steep strikes recently", f["steep_strikes_recently"].get<double>());
        if (f.contains("sweep_slashes_recently"))
            b.config.vars.try_emplace("follower sweep slashes recently", f["sweep_slashes_recently"].get<double>());
        if (f.contains("max_spell_burst") && !b.config.var("follower max spell burst"))
            b.config.vars["follower max spell burst"] = f["max_spell_burst"].get<double>();
        for (const auto& a : f.value("ailments", nlohmann::json::array())) b.externalAilments.push_back(a.get<std::string>());
    }
    // Lines typed in the Config tab's Extra modifiers box: anything no other editor produces yet.
    addLines(b, arr(build, "extra_lines"), "Extra modifiers");

    // Skills last: their levels depend on every "+X Skill Level" mod loaded above.
    }();
    nlohmann::json skills = build.value("skills", nlohmann::json::object());
    // Necklace of Inverse: 5 active and 4 passive skill slots, less the ones with a skill in them.
    [&]() TOB_NOINLINE {
    for (const auto& [part, slots] : {std::pair{"active", 5}, {"passive", 4}}) {
        int filled = 0;
        for (const auto& s : skills.value(part, nlohmann::json::array())) filled += s.is_object() && !s.value("name", "").empty() ? 1 : 0;
        b.config.vars.try_emplace(std::string("empty ") + part + " skill slot", static_cast<double>(std::max(0, slots - filled)));
    }
    // Immolating World: "Replaces the Main Skill with Lv. 23 True Flame Immolation". That skill takes the main skill's
    // slot (slot 1 when there is none) at that level, keeping the slot's supports; level mods add to it as usual.
    for (const Mod& m : b.mods.mods()) {
        if (m.stat != "ReplaceMainSkill") continue;
        const nlohmann::json* card = data.skill(m.group);
        if (!card || !skills.contains("active") || !skills["active"].is_array() || skills["active"].empty()) break;
        auto& active = skills["active"];
        const std::string replaced = skills.value("real_main", skills.value("main", ""));
        std::size_t slot = 0;
        for (std::size_t i = 0; i < active.size(); ++i)
            if (active[i].is_object() && !replaced.empty() && active[i].value("name", "") == replaced) slot = i;
        if (!active[slot].is_object()) active[slot] = {{"supports", nlohmann::json::array()}};
        const std::string name = card->value("name", m.group);
        active[slot]["name"] = name;
        active[slot]["level"] = static_cast<int>(m.value);
        if (skills.value("main", "") == replaced) skills["main"] = name;
        if (skills.contains("real_main")) skills["real_main"] = name;
        break;
    }
    b.main.name = skills.value("main", "");
    // Full DPS works out other skills in the main skill's place; "Main Skill" lines stay with the build's own main skill
    // (owner, 2026-11-01): its Main tag, gear supports and triggers.
    }();
    const std::string realMain = skills.value("real_main", b.main.name);
    struct EmpowerBuff {
        std::string name;
        TagMask tags;
        nlohmann::json lines;
        double duration, cooldown;
        std::string condition;   // a gear trigger's ("while standing still")
        bool warcry = false;     // a Warcry's buff ("Casts the skill and lets out a Warcry:")
        double minInterval = 0.0;   // a gear trigger's cooldown or interval: the buff comes back no sooner
        double cooldownFloor = 0.0, cooldownCeiling = 0.0;   // the card's limits (cooldownLimits)
        // Harmonious Field: "+33% additional Empower Effect for this skill for every 1 channeled stack" and "+3s
        // duration" when channelled to max (owner, 2026-10-30: always to max, 5 + Max Channeled Stacks).
        double effectPerStack = 0.0, durationAtMax = 0.0;
    };
    std::vector<EmpowerBuff> empowerBuffs;
    // Empower Skills (tlidb Empower manual): "Casts the skill and gains Euphoria:" and the lines up to the next label are
    // a buff on the caster, scaled by the skill's Empower Effect. Applied at the end, once the build's Cooldown Recovery
    // Speed and Skill Effect Duration are known.
    auto readEmpower = [&](const nlohmann::json& card, int level, const std::string& name, TagMask tags) {
        // Other Euphoria labels (owner, 2026-11-02): Ice Bond's "The Ice Sentry grants Euphoria to the character:",
        // Arcane Circle's "Gains Euphoria when an enemy enters the Arcane Circle for the first time:", Speed Phantom's
        // "Euphoria:".
        static const std::regex kGains(
            R"(^(?:casts (?:the|this) skill and (?:gains? [^:]+|lets out a warcry)|at the end of the skill channeling, .* gain euphoria|)"
            R"(the [^:]+ grants euphoria to the character|gains euphoria when [^:]+|euphoria):$)",
            std::regex::icase);
        // Speed Phantom: its buff's own "lasting for 1.2s", not the Remnant's "lasts 0.65s" before it.
        static const std::regex kLasting(R"(lasting for (\d+(?:\.\d+)?) ?s)", std::regex::icase);
        static const std::regex kPerStack(R"(^\+?([\d.]+)% additional empower effect for this skill for every 1 channeled stack$)");
        static const std::regex kAtMax(R"(stops at max channeled stacks, \+([\d.]+) ?s duration)");
        static const std::regex kLabel(R"(^[^:]+:$)");
        static const std::regex kLasts(R"(lasts (?:for )?(\d+(?:\.\d+)?) ?s)", std::regex::icase);
        EmpowerBuff buff{name, tags, nlohmann::json::array(), 0.0, 0.0, ""};
        bool inBuff = false;
        for (const auto& l : levelText(card, level)) {
            const std::string line = l.get<std::string>();
            std::smatch m;
            if (std::regex_search(line, m, kLasts) && buff.duration == 0.0) buff.duration = std::stod(m[1].str());
            const std::string lower = normalizeText(line);
            if (std::regex_match(lower, m, kPerStack)) buff.effectPerStack = std::stod(m[1].str());
            else if (std::regex_search(lower, m, kAtMax)) buff.durationAtMax = std::stod(m[1].str());
            else if (std::regex_match(line, kGains)) inBuff = true;
            else if (std::regex_match(line, kLabel)) inBuff = false;
            else if (inBuff) {
                if (std::regex_search(line, m, kLasting)) buff.duration = std::stod(m[1].str());
                buff.lines.push_back(line);
            }
            // Fixate: "Casts the skill and Marks enemies within 10m" (a Mark source, owner: always up).
            else if (normalizeText(line).starts_with("casts the skill and marks enemies")) addLine(b, line, "Skill: " + name);
        }
        // Dark Gate: its "Lasts 3s" is only on the card's summary, "Casts this skill and gains Euphoria: ... Lasts 3s".
        if (buff.duration == 0.0)
            for (const auto& block : card.value("description", nlohmann::json::array()))
                for (const auto& l : block)
                    if (const std::string line = l.is_string() ? l.get<std::string>() : ""; line.find("Euphoria") != std::string::npos)
                        if (std::smatch m; std::regex_search(line, m, kLasts)) buff.duration = std::stod(m[1].str());
        // Nourishment of Life: "Casts the skill and creates an area that follows the caster for 6s."
        static const std::regex kAreaFor(R"(creates an area that follows the caster for ([\d.]+) ?s)");
        if (buff.duration == 0.0)
            for (const auto& l : levelText(card, level))
                if (const std::string line = l.is_string() ? l.get<std::string>() : ""; !line.empty())
                    if (std::smatch m; std::regex_search(line, m, kAreaFor)) buff.duration = std::stod(m[1].str());
        static const std::regex kNumber(R"((\d+(?:\.\d+)?))");
        const std::string cd = card.value("stats", nlohmann::json::object()).value("Cooldown", "");
        if (std::smatch m; std::regex_search(cd, m, kNumber)) buff.cooldown = std::stod(m[1].str());
        std::tie(buff.cooldownFloor, buff.cooldownCeiling) = cooldownLimits(card);
        return buff;
    };
    // Gear-triggered curses ("Triggers Lv. 20 Timid Curse upon dealing damage to enemies"): the curse at that level
    // (owner, 2026-10-31: Skill Level mods such as +2 to All Skills' Levels do not raise gear-given skills), scaled
    // by Curse Effect. Gear-triggered Empower skills ("Triggers
    // Lv. 20 Aim while standing still. Interval: 1 s"): the skill's own cooldown still holds the buff back, shortened by
    // Cooldown Recovery Speed and lengthened by Skill Effect Duration like a slotted one (owner, 2026-10-29), and only
    // while the trigger's condition holds. Other triggered skills are not modelled yet.
    // Other gear-triggered skills (owner, 2026-11-01): a Warcry's buff like a slotted Warcry's; Defensive skills and
    // skills that only deal damage add nothing (their own damage is not counted). A trigger's cooldown or interval holds
    // the buff back no sooner than that.
    // "when Minions deal damage" triggers (a curse from gear): the build has Minions while it has a Summon skill.
    // "The nearest Synthetic Troop Minion" lines need a Synthetic Troop skill (its card's "Synthetic Troop" tag).
    for (const auto& s : skills.value("active", nlohmann::json::array()))
        if (const nlohmann::json* card = s.is_object() ? data.skill(s.value("name", "")) : nullptr;
            card && (cardTags(*card) & bit(SkillTag::Summon))) {
            b.config.flags.try_emplace("has minions", true);
            for (const auto& tag : card->value("tags", nlohmann::json::array()))
                if (tag.is_string() && tag.get<std::string>() == "Synthetic Troop")
                    b.config.flags.try_emplace("has synthetic troops", true);
        }
    // Synthetic Troops (owner, 2026-11-03): "+2 to Max Summonable Synthetic Troops" adds to a Synthetic Troop skill's
    // "summons up to N", and "The number of Max Synthetic Troops In Map is fixed at 1" holds it at 1. ASSUMED: never
    // fewer than 1.
    auto troops = [&](const nlohmann::json& card, int count) {
        if (!(cardTags(card) & bit(SkillTag::SyntheticTroop))) return count;
        const EvalContext character{0, 0, &b.config, "", nullptr};
        if (b.mods.flag("OneMinionPerTroopSkill", character)) return 1;   // Contained Mind
        if (const double fixed = b.mods.sum(ModType::Base, {"SyntheticTroopsFixed"}, character); fixed > 0.0)
            return static_cast<int>(fixed);
        return std::max(1, count + static_cast<int>(b.mods.sum(ModType::Base, {"MaxSyntheticTroops"}, character)));
    };
    // Allies an aura affects ("+5% Aura Effect for each ally affected", Precise: Safety in Numbers): your minions and
    // your follower (owner, 2026-11-02). A Summon skill's "summons up to N Minions" or "Summons N ...", else 1.
    // Config "allies affected" sets it.
    [&]() TOB_NOINLINE {
    {
        double allies = build.contains("follower") && !build["follower"].value("name", "").empty() ? 1.0 : 0.0;
        static const std::regex kSummons(R"(summons (?:up to )?(\d+) )", std::regex::icase);
        for (const auto& s : skills.value("active", nlohmann::json::array())) {
            const nlohmann::json* card = s.is_object() ? data.skill(s.value("name", "")) : nullptr;
            if (!card || !(cardTags(*card) & bit(SkillTag::Summon))) continue;
            int count = 1;
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& l : block.is_array() ? block : nlohmann::json::array({block})) {
                    std::smatch sm;
                    const std::string text = l.is_string() ? l.get<std::string>() : "";
                    if (std::regex_search(text, sm, kSummons)) count = std::max(count, std::stoi(sm[1].str()));
                }
            allies += troops(*card, count);
        }
        b.config.vars.try_emplace("allies affected", allies);
    }
    // "Triggers ... while standing still": the player stops now and then to trigger it (owner, 2026-11-02).
    b.config.flags.try_emplace("stands still to trigger gear skills", true);
    // Flags the gear triggers and Blur sources read (owner, 2026-11-03): a Terra skill in the build ("chance to gain Blur
    // when casting a Terra Skill"), a way to gain Tenacity Blessing ("Gaining Tenacity Blessing triggers Lv. 25 Scorch"),
    // being Ignited yourself (Dragon Breath Armor), and moving: "moved recently" is on when a line reads it, as below.
    for (const auto& s : skills.value("active", nlohmann::json::array()))
        if (const nlohmann::json* card = s.is_object() ? data.skill(s.value("name", "")) : nullptr;
            card && (cardTags(*card) & bit(SkillTag::Terra)))
            b.config.flags.try_emplace("has terra skill", true);
    for (const Mod& m : b.mods.mods()) {
        if (m.stat.starts_with("TenacityBlessingSource") && !m.stat.ends_with("OffDummy"))
            b.config.flags.try_emplace("gains tenacity blessing", true);
        if (m.stat == "SelfIgnited") b.config.flags.try_emplace("you are ignited", true);
        if (m.stat == "TriggeredSkill" &&
            std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "moved recently"; }))
            b.config.flags.try_emplace("moved recently", true);
    }
    // A line reading "you are Ignited" gets the Config switch (owner, 2026-11-05), off unless a line Ignites you.
    }();
    for (const Mod& m : b.mods.mods())
        if (std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "you are ignited"; }))
            b.config.flags.try_emplace("you are ignited", false);
    // Realm Beyond Reach (tlidb hovers; owner, 2026-11-05): a stack for each Corrosion affix, the purple lines of the Legendary Gear
    // worn, up to 10. Config "corrosion affixes" sets the count. At its threshold a Flash triggers every Lv. 20 skill of its kind in
    // the game. ASSUMED: the player's own, not the followers' Tartarus ones; a Dew is up for its duration in each Interval;
    // Scutum and Defensive Skills change no damage; each stack's "additional" Elixir Skill Effect adds.
    [&]() TOB_NOINLINE {
    std::vector<std::pair<std::string, double>> constellations;
    for (const Mod& m : b.mods.mods())
        if (m.stat == "Constellation") constellations.emplace_back(m.group, m.value);
    if (!constellations.empty()) {
        constexpr double kMaxConstellationStacks = 10.0, kFlashLevel = 20.0;
        double purple = 0.0;
        for (const auto& item : wornItems) {
            const nlohmann::json legendary = item.value("craft", nlohmann::json::object()).value("legendary", nlohmann::json::object());
            for (const char* part : {"lines", "choices"})
                for (const auto& line : legendary.value(part, nlohmann::json::array()))
                    if (line.is_object() && line.value("corroded", false)) purple += 1.0;
        }
        b.config.vars.try_emplace("corrosion affixes", purple);
        const double stacks = std::min(kMaxConstellationStacks, b.config.var("corrosion affixes").value_or(0.0));
        auto flash = [&](const char* tag, double interval) {
            for (const auto& [key, card] : data.skills.items()) {
                const std::string name = card.value("name", key);
                const nlohmann::json cardTagNames = card.value("tags", nlohmann::json::array());
                if (std::ranges::find(cardTagNames, nlohmann::json(tag)) == cardTagNames.end() || (cardTags(card) & bit(SkillTag::Support)) ||
                    name.find("Tartarus") != std::string::npos)
                    continue;
                Mod trigger;
                trigger.stat = "TriggeredSkill";
                trigger.value = kFlashLevel;
                trigger.group = name;
                trigger.source = "Flash";
                b.mods.add(trigger);
                trigger.stat = "TriggeredSkillInterval";
                trigger.value = interval;
                b.mods.add(trigger);
            }
        };
        for (const auto& [name, threshold] : constellations) {
            if (name == "aquarius") {
                addLine(b, "+10% Elixir Skill Duration", "Aquarius", {.multiplier = stacks});
                addLine(b, "-7% additional Elixir Skill Effect", "Aquarius", {.multiplier = stacks});
                if (stacks < threshold) continue;
                constexpr double kDewInterval = 6.0;
                static const std::regex kLasts(R"(^Lasts for ([\d.]+) ?s\.?$)");
                const EvalContext elixir{bit(SkillTag::Elixir), 0, &b.config};
                const double longer = (1.0 + b.mods.sum(ModType::Increased, {"SkillEffectDuration"}, elixir) / 100.0) *
                                      b.mods.more({"SkillEffectDuration"}, elixir);
                const double effect = (1.0 + b.mods.sum(ModType::Increased, {"ElixirEffect"}, elixir) / 100.0) * b.mods.more({"ElixirEffect"}, elixir);
                for (const auto& [key, card] : data.skills.items()) {
                    const std::string skill = card.value("name", key);
                    if (!skill.ends_with(" Dew") || !(cardTags(card) & bit(SkillTag::Elixir))) continue;
                    const nlohmann::json text = levelText(card, static_cast<int>(kFlashLevel));
                    double lasts = 0.0;
                    std::smatch dm;
                    for (const auto& l : text)
                        if (const std::string line = l.is_string() ? l.get<std::string>() : ""; std::regex_match(line, dm, kLasts)) lasts = std::stod(dm[1].str());
                    const double up = std::min(1.0, lasts * longer / kDewInterval);
                    for (const auto& l : text) {
                        // The Elixir Effect's lines: those of its "+N" or "-N" form.
                        const std::string line = l.is_string() ? l.get<std::string>() : "";
                        if (line.starts_with("+") || line.starts_with("-")) addLine(b, line, "Aquarius Flash: " + skill, {.multiplier = up * effect});
                    }
                }
            } else if (name == "hercules") {
                addLine(b, "+10% Empower Skill Duration", "Hercules", {.multiplier = stacks});
                addLine(b, "-2 to Empower Skill Level", "Hercules", {.multiplier = stacks});
                if (stacks >= threshold) flash("Empower", 12.0);
            } else if (stacks >= threshold) {
                flash("Defensive", 10.0);
            }
        }
    }
    std::vector<std::tuple<std::string, int, std::string>> triggered;
    std::map<std::string, double> triggerInterval;
    for (const Mod& m : b.mods.mods()) {
        if (m.stat == "TriggeredSkill")
            triggered.emplace_back(m.group, static_cast<int>(m.value), m.conditions.empty() ? "" : m.conditions.front().flag);
        if (m.stat == "TriggeredSkillInterval") triggerInterval[m.group] = std::max(triggerInterval[m.group], m.value);
    }
    for (const auto& [skill, level, condition] : triggered) {
        const nlohmann::json* card = data.skill(skill);
        const std::string name = card ? card->value("name", skill) : skill;
        const TagMask tags = card ? cardTags(*card) : 0;
        const double interval = triggerInterval.contains(skill) ? triggerInterval[skill] : 0.0;
        if (card && (tags & (bit(SkillTag::Empower) | bit(SkillTag::Warcry)))) {
            EmpowerBuff buff = readEmpower(*card, level, name, tags);
            buff.condition = condition;
            buff.minInterval = interval;
            if (tags & bit(SkillTag::Warcry)) {
                buff.warcry = true;
                static const std::regex kEach(R"(\b((?:for each|per) enemy affected)\b)", std::regex::icase);
                for (auto& l : buff.lines) l = std::regex_replace(l.get<std::string>(), kEach, "$1 by warcry");
            }
            if (!buff.lines.empty()) empowerBuffs.push_back(std::move(buff));
            continue;
        }
        if (card && !(tags & bit(SkillTag::Curse))) {
            b.lines.push_back({"Triggered: " + name, "Triggers " + name, true, true, ""});   // its own damage is not counted
            continue;
        }
        if (!card) {
            b.lines.push_back({"Triggered: " + name, "Triggers " + name, false, false, "no skill card for " + name});
            continue;
        }
        // Only while its condition holds (Onslaughter's Dirge: "while you are wielding a Two-Handed weapon").
        // The Config's switched-off flags are applied at the end, so they are checked here too.
        const bool switchedOff = std::ranges::any_of(arr(cfg, "flags_off"), [&](const nlohmann::json& f) { return f == condition; });
        if (!condition.empty() && (!b.config.flag(condition) || switchedOff)) {
            b.lines.push_back({"Triggered curse: " + name, "Curses enemies with " + name, true, true, "inactive: needs " + condition});
            continue;
        }
        addLines(b, levelText(*card, level), "Triggered curse: " + name, {.scope = name, .effectStat = "CurseEffect", .effectScope = name});
        b.config.flags["cursed"] = true;
        if (std::ranges::find(b.curses, name) == b.curses.end()) b.curses.push_back(name);
    }
    // "When an Attack Skill is equipped in the second slot": the active skill slots in order (owner, 2026-11-01).
    {
        static const char* kOrdinals[] = {"first", "second", "third", "fourth", "fifth"};
        const nlohmann::json active = skills.value("active", nlohmann::json::array());
        for (std::size_t i = 0; i < active.size() && i < std::size(kOrdinals); ++i) {
            if (!active[i].is_object()) continue;
            const nlohmann::json* card = data.skill(active[i].value("name", ""));
            const TagMask tags = card ? cardTags(*card) : 0;
            for (const auto& [tag, kind] : {std::pair{SkillTag::Attack, "attack"}, std::pair{SkillTag::Spell, "spell"},
                                            std::pair{SkillTag::Empower, "empower"}})
                if (tags & bit(tag)) b.config.flags[std::string(kind) + " skill in " + kOrdinals[i] + " slot"] = true;
        }
    }
    }();
    [&]() TOB_NOINLINE {
    for (const auto& s : skills.value("active", nlohmann::json::array())) {
        if (!s.is_object() || s.value("name", "").empty()) continue;   // empty skill slot
        const std::string name = s.value("name", "");
        b.activeSkills.push_back(name);
        const nlohmann::json* card = data.skill(name);
        // A Focus skill worked out for its strike stays a Passive skill. So does a Spirit Magus in an Active slot (Iris's
        // base traits): the game's tooltip counts "+1 Passive Skill Level" for it there (owner, 2026-11-07: Lv. 13+5).
        const bool passiveMagus = card && card->value("category", "") == "passive" &&
                                  (cardTags(*card) & bit(SkillTag::SpiritMagus)) && (cardTags(*card) & bit(SkillTag::Summon));
        TagMask tags = (card ? cardTags(*card) : 0) |
                       bit(s.value("passive", false) || passiveMagus ? SkillTag::Passive : SkillTag::Active);
        if (name == realMain) tags |= bit(SkillTag::Main);
        if ((tags & bit(SkillTag::Focus)) && !s.value("passive", false)) b.config.flags.try_emplace("focus skill in active slot", true);
        // Iris puts a Spirit Magus in an Active slot (her base traits): its Origin counts there as in a Passive slot.
        if (card && (tags & bit(SkillTag::SpiritMagus)) && (tags & bit(SkillTag::Summon)) && !s.value("passive", false))
            loadOrigin(b, *card, skillLevel(b, tags, s.value("level", kBaseSkillLevel)), "Origin: " + name);
        // "The supported skill gains the Cold Tag" (Chromatic Shot: Condensed Cold and its Fire, Lightning and Erosion
        // forms): on the support's card only, not in its rolled lines, so read from there. The tag counts for the
        // skill's level ("+3 Cold Skill Level") and every "Cold Skill" line.
        static const std::regex kGainsTag(R"(^the supported skill gains the (\w+) tag$)", std::regex::icase);
        for (const auto& sup : s.value("supports", nlohmann::json::array())) {
            const nlohmann::json* supCard = sup.is_object() ? data.skill(sup.value("name", "")) : nullptr;
            if (!supCard) continue;
            for (const auto& block : supCard->value("description", nlohmann::json::array()))
                for (const auto& l : block) {
                    std::smatch tm;
                    const std::string text = l.is_string() ? l.get<std::string>() : "";
                    if (std::regex_match(text, tm, kGainsTag))
                        if (const auto tag = skillTagFromString(tm[1].str())) tags |= bit(*tag);
                }
        }
        const int level = s.value("fixed_level", false) ? s.value("level", kBaseSkillLevel)
                                                        : skillLevel(b, tags, s.value("level", kBaseSkillLevel));
        b.skillLevels[name] = level;
        b.skillLevelMakeup[name] = {s.value("level", kBaseSkillLevel), tags, false};
        if (name != b.main.name && (tags & bit(SkillTag::Mobility)) &&
            (!b.mobility || ((tags & bit(SkillTag::Attack)) && !(b.mobility->tags & bit(SkillTag::Attack))))) {
            BuildState::MobilitySkill m{name, tags, 1.0};
            const auto stats = card ? card->value("stats", nlohmann::json::object()) : nlohmann::json::object();
            if (stats.contains("Cast Speed")) m.castSpeed = std::stod(stats["Cast Speed"].get<std::string>());
            b.mobility = m;
        }

        if (name == b.main.name) {
            b.main.tags = tags;
            b.main.level = level;
            if (card) loadMainSkillCard(b, *card);
        }
        nlohmann::json supports = s.value("supports", nlohmann::json::array());
        // Gear: "Main Skill is supported by Lv. 39 Cataclysm" adds that support to the main skill. It gains level bonuses
        // as a socketed support does (owner, 2026-11-03, tested in game; granted auras do not).
        // "Demolisher Skills are supported by Lv. 35 Quick Return": every skill with that tag (owner, 2026-11-03: with
        // level bonuses). Lonesome's line holds only with one Ring worn.
        for (const Mod& m : b.mods.mods()) {
            const bool forMain = m.stat == "SupportMainSkill" && name == realMain;
            const bool forTag = m.stat == "SupportTaggedSkills" && (tags & m.requiredTags) == m.requiredTags;
            if (!(forMain || forTag) || !b.mods.applies(m, EvalContext{tags, 0, &b.config, name, nullptr})) continue;
            if (const nlohmann::json* sup = data.skill(m.group))
                supports.push_back({{"name", sup->value("name", m.group)}, {"level", static_cast<int>(m.value)}});
        }
        // A Module's card: "This skill summons up to 4 Minions".
        int minions = 1;
        if (card && (tags & bit(SkillTag::Summon))) {
            static const std::regex kUpTo(R"(summons up to (\d+) minions)", std::regex::icase);
            std::smatch mm;
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& l : block) {
                    const std::string text = l.is_string() ? l.get<std::string>() : "";
                    if (std::regex_search(text, mm, kUpTo)) minions = std::max(minions, std::stoi(mm[1].str()));
                }
            minions = troops(*card, minions);
        }
        loadSupports(b, data, supports, name, name.starts_with("Module:") ? minions : 1);
        // A Synthetic Troop Module's affixes (set in the Skills tab; tlidb hover text in module_affixes.json): what its
        // minions give you and their Infiltration on the enemy count for you, and the minions' own stats count for this
        // skill's troops (SkillDps).
        nlohmann::json moduleAffixes = s.value("module_affixes", nlohmann::json::array());
        if (moduleAffixes.empty() && data.moduleAffixes.is_object())   // straight from a game import: the log's ids
            for (const auto& id : s.value("module_affix_ids", nlohmann::json::array()))
                for (auto it = data.moduleAffixes.begin(); it != data.moduleAffixes.end(); ++it)
                    if (it->is_object() && id.is_number() && it->value("id", 0LL) == id.get<long long>())
                        moduleAffixes.push_back(it.key());
        for (const auto& affix : moduleAffixes) {
            const std::string affixName = affix.is_string() ? affix.get<std::string>() : std::string();
            if (affixName.empty()) continue;
            const auto it = data.moduleAffixes.is_object() ? data.moduleAffixes.find(affixName) : data.moduleAffixes.end();
            if (!data.moduleAffixes.is_object() || it == data.moduleAffixes.end()) {
                b.lines.push_back({"Module: " + affixName, affixName, false, false, "unknown Module affix"});
                continue;
            }
            for (const auto& l : it->value("lines", nlohmann::json::array())) {
                const std::string line = l.get<std::string>(), n = normalizeText(line);
                const bool forYou = n.find("you and allies") != std::string::npos || n.find("the summoner") != std::string::npos ||
                                    n.find("infiltration") != std::string::npos;
                // The minions' own stats count for this skill's minions (owner, 2026-11-03).
                addLine(b, line, "Module: " + affixName, forYou ? LineOptions{} : LineOptions{.scope = name});
            }
        }

        if (!card) continue;
        const std::string source = "Skill: " + name;
        // Another active skill's ailments stay on the dummy for the skill being worked out (owner, 2026-10-31: Thunder
        // Spike's Numbed and its Glacial Freeze's Frostbite count for Berserking Blade), from its card and its supports.
        // As for a main skill, Numbed needs Lightning hits (a Lightning card) and Frostbite is taken as inflicted. Its
        // other debuffs count too (owner, 2026-11-01: every source of an enemy debuff, not only the main skill's), and its
        // Ignite, Wilt and Trauma when it has the chance and base damage for them (its own, or the build's).
        if (name != b.main.name && !(tags & bit(SkillTag::Curse))) {
            bool numbs = false, frosts = false, noElemental = false;
            std::set<std::string> chance, baseDamage;
            auto note = [&](const Mod& m) {
                numbs = numbs || m.stat == "InflictNumbedOnLightningHit";
                frosts = frosts || m.stat == "InflictFrostbite";
                noElemental = noElemental || m.stat == "CannotInflictElementalAilments" || m.stat == "CannotInflictFrostbite";
                if (m.stat.starts_with("Inflict") && m.value > 0.0 && m.stat != "InflictFrostbite" &&
                    !m.stat.starts_with("InflictNumbed"))
                    b.externalDebuffs.insert(m.stat);
                if (m.stat == "AilmentChance" && m.value > 0.0) chance.insert(m.group);
                if ((m.stat == "AilmentBaseMin" || m.stat == "AilmentFromFlatMin") && m.value > 0.0) baseDamage.insert(m.group);
            };
            for (const auto& l : levelText(*card, level))
                for (const Mod& m : parseModLine(l.get<std::string>(), source).mods) note(m);
            for (const Mod& m : b.mods.mods()) {
                if (m.skillScope == name) note(m);
                else if (m.skillScope.empty() && (m.stat == "AilmentBaseMin" || m.stat == "AilmentFromFlatMin") && m.value > 0.0)
                    baseDamage.insert(m.group);
            }
            if (!noElemental && numbs && (tags & bit(SkillTag::Lightning))) b.externalAilments.push_back("Numbed");
            if (!noElemental && frosts) b.externalAilments.push_back("Frostbite");
            for (const auto& [ailment, label] : {std::pair{"ignite", "Ignite"}, {"wilt", "Wilt"}, {"trauma", "Trauma"}})
                if (chance.contains(ailment) && baseDamage.contains(ailment) && !(noElemental && label == std::string("Ignite")))
                    b.externalAilments.push_back(label);
        }
        if (name == b.main.name) {
            // "Gains a buff when casting this skill:" heads the next line (the buff): read them as one. Wilting Beam's
            // "Cooldown: 1.25s." belongs to its "Reaps ..." line above it.
            static const std::regex kCardCooldown(R"(^\s*cooldown: ?[\d.]+ ?s\.?\s*$)", std::regex::icase);
            nlohmann::json text = nlohmann::json::array();
            for (const auto& l : levelText(*card, level)) {
                const std::string line = l.get<std::string>();
                if (!text.empty() && (normalizeText(text.back().get<std::string>()) == "gains a buff when casting this skill:" ||
                                      (std::regex_match(line, kCardCooldown) &&
                                       normalizeText(text.back().get<std::string>()).starts_with("reaps "))))
                    text.back() = text.back().get<std::string>() + " " + line;
                else text.push_back(line);
            }
            addLines(b, text, source, {.scope = name});
        } else if (tags & bit(SkillTag::Curse)) {
            // Curses: their enemy debuff scales with Curse Effect.
            addLines(b, levelText(*card, level), source,
                     {.scope = name, .effectStat = "CurseEffect", .effectScope = name});
            b.config.flags["cursed"] = true;
            b.installedCurses.push_back(name);
            {
                static const std::regex kLasts(R"(lasts ([\d.]+) ?s)", std::regex::icase);
                BuildState::CurseTiming timing{name, tags};
                std::smatch m;
                for (const auto& l : levelText(*card, level)) {
                    const std::string line = l.get<std::string>();
                    if (std::regex_search(line, m, kLasts)) timing.duration = std::stod(m[1].str());
                }
                if (card->contains("stats") && (*card)["stats"].contains("Cooldown"))
                    timing.cooldown = std::atof((*card)["stats"]["Cooldown"].get<std::string>().c_str());
                b.curseTimings.push_back(std::move(timing));
            }
            if (std::ranges::find(b.curses, name) == b.curses.end()) b.curses.push_back(name);
        } else if (tags & bit(SkillTag::Empower)) {
            EmpowerBuff buff = readEmpower(*card, level, name, tags);
            if (!buff.lines.empty()) empowerBuffs.push_back(std::move(buff));
            b.installedEmpowers.push_back(name);
        } else if ((tags & bit(SkillTag::Warcry)) && name != b.main.name) {
            // A Warcry's buff: its stacks count the enemies it affects, the dummy's 5 plus "+N to the minimum number
            // of enemies affected by Warcry" (owner, 2026-10-30).
            EmpowerBuff buff = readEmpower(*card, level, name, tags);
            buff.warcry = true;
            static const std::regex kEach(R"(\b((?:for each|per) enemy affected)\b)", std::regex::icase);
            for (auto& l : buff.lines) l = std::regex_replace(l.get<std::string>(), kEach, "$1 by warcry");
            if (!buff.lines.empty()) empowerBuffs.push_back(std::move(buff));
        }
    }
    {
        // Kragol's Roar counts each different Warcry; Mad Doctor's Silver-Plated Lung (owner, 2026-11-06) averages its effect,
        // which falls evenly to 0, over the Defensive Skill's cooldown. ASSUMED: the shortest one, cast whenever ready.
        std::set<std::string> warcries;
        double defensiveCooldown = 0.0;
        for (const auto& s : skills.value("active", nlohmann::json::array())) {
            if (!s.is_object()) continue;
            const std::string name = s.value("name", "");
            const nlohmann::json* card = data.skill(name);
            if (!card || !s.value("enabled", true)) continue;
            const TagMask tags = cardTags(*card);
            if (tags & bit(SkillTag::Warcry)) warcries.insert(name);
            const nlohmann::json tagNames = card->value("tags", nlohmann::json::array());
            // Enamor: "For every Attack Skill equipped in a non-Main Skill slot".
            if (name != b.main.name)
                for (const char* kind : {"Attack", "Spell", "Mobility", "Defensive", "Restoration"})
                    if (std::ranges::find(tagNames, nlohmann::json(kind)) != tagNames.end())
                        b.config.vars[normalizeText(kind) + " skill equipped in a non-main skill slot"] += 1.0;
            if (std::ranges::find(tagNames, nlohmann::json("Defensive")) == tagNames.end()) continue;
            const EvalContext own{tags, 0, &b.config, name, nullptr};
            const nlohmann::json stats = card->value("stats", nlohmann::json::object());
            const double cooldown = (stats.contains("Cooldown") ? std::atof(stats["Cooldown"].get<std::string>().c_str()) : 0.0) /
                                    ((1.0 + b.mods.sum(ModType::Increased, {"CooldownRecoverySpeed"}, own) / 100.0) *
                                     b.mods.more({"CooldownRecoverySpeed"}, own));
            if (cooldown > 0.0 && (defensiveCooldown <= 0.0 || cooldown < defensiveCooldown)) defensiveCooldown = cooldown;
        }
        b.config.vars.try_emplace("different warcries cast", static_cast<double>(warcries.size()));
        if (defensiveCooldown > 0.0) {
            std::vector<Mod> falling;
            for (const Mod& line : b.mods.mods()) {
                if (line.stat != "DefensiveCastEffect") continue;
                const double fades = std::stod(line.group);
                const double average = defensiveCooldown >= fades ? fades / (2.0 * defensiveCooldown) : 1.0 - defensiveCooldown / (2.0 * fades);
                for (const char* stat : {"EmpowerEffect", "ElixirEffect"}) {
                    Mod m;
                    m.stat = stat;
                    m.type = ModType::Increased;
                    m.value = line.value * average;
                    m.source = line.source;
                    falling.push_back(std::move(m));
                }
            }
            for (Mod& m : falling) b.mods.add(std::move(m));
        }
    }
    if (b.main.clockworkCore) b.main.tags |= bit(SkillTag::Tangle) | bit(SkillTag::ClockworkCore);
    if (b.main.spellTangle) b.main.tags |= bit(SkillTag::Tangle);

    // Alternate Spacetime Youga: per-skill bonuses while Selves of All Realms is active, scaled by
    // Selves effect (evaluated with Selves' own supports).
    if (build.contains("traits") && build["traits"].value("tree", "") == "The_Ultimate_One" &&
        data.alternateYouga.contains(b.main.name)) {
        // tlidb runs some entries together ("...(unaffected by effects)While Selves of All Realms is active, ...",
        // "...up to 200%While Selves ..."): one line per "While Selves".
        // Lines marked "(unaffected by effects)" are not scaled by Selves effect.
        nlohmann::json lines = nlohmann::json::array(), fixed = nlohmann::json::array();
        auto add = [&](std::string text) {
            static const std::string kFixed = " (unaffected by effects)";
            if (const std::size_t at = text.find(kFixed); at != std::string::npos) {
                fixed.push_back(text.erase(at, kFixed.size()));
                return;
            }
            lines.push_back(text);
        };
        for (const auto& l : data.alternateYouga[b.main.name]) {
            std::string text = l.get<std::string>();
            static const std::string kWhile = "While Selves of All Realms is active";
            for (std::size_t at; (at = text.find(kWhile, 1)) != std::string::npos; text = text.substr(at))
                add(text.substr(0, at));
            add(text);
        }
        addLines(b, lines, "Alternate Spacetime Youga",
                 {.scope = b.main.name, .effectStat = "SelvesEffect", .effectScope = "Selves of All Realms"});
        addLines(b, fixed, "Alternate Spacetime Youga", {.scope = b.main.name});
    }

    // "110.0%" -> 1.1, "50%" -> 50.
    }();
    auto percentStat = [](const nlohmann::json* card, const char* key, double fallback) {
        if (!card || !card->contains("stats") || !(*card)["stats"].contains(key)) return fallback;
        try { return std::stod((*card)["stats"][key].get<std::string>()); } catch (...) { return fallback; }
    };
    // Elixir skills (Sage, owner 2026-10-28): the Elixir Effect's lines and, for the Basic Scent Bottle's skill, its
    // Ingredients (kept in the build: the game log does not record them), read at the trait levels the build has.
    [&]() TOB_NOINLINE {
    {
        const nlohmann::json traits = build.value("traits", nlohmann::json::object());
        const nlohmann::json* tree = data.traitTree(traits.value("tree", ""));
        auto ingredientText = [&](const std::string& ingredient) -> std::string {
            if (!tree) return {};
            for (const auto& node : (*tree)["nodes"]) {
                int level = 0;
                for (const auto& want : traits.value("nodes", nlohmann::json::array()))
                    if (want.value("name", "") == node.value("name", "")) level = want.value("level", 1);
                if (level == 0) continue;
                for (const auto& lv : node["levels"])
                    if (lv.value("level", 0) == level)
                        for (const auto& ing : lv.value("ingredients", nlohmann::json::array()))
                            if (looseKey(ing.value("name", "")) == looseKey(ingredient)) return ing.value("text", "");
            }
            return {};
        };
        int bottleSlot = 0;
        for (const Mod& m : b.mods.mods())
            if (m.stat == "ScentBottleSlot") bottleSlot = static_cast<int>(m.value);
        static const std::regex kLasts(R"(^lasts(?: for)? \+?(\d+(?:\.\d+)?) ?s$)");
        static const std::regex kSpore(
            R"(^\+?(\d+(?:\.\d+)?)% additional damage taken by enemies within [\d.]+ ?m when casting this skill\. stacks up to (\d+) times?\. lasts for (\d+(?:\.\d+)?) ?s$)");
        static const std::regex kHusk(R"(^this skill gains (\d+(?:\.\d+)?) charging progress on critical strike\. interval: (\d+(?:\.\d+)?) ?s.*$)");
        const auto& active = skills.value("active", nlohmann::json::array());
        for (std::size_t i = 0; i < active.size(); ++i) {
            const auto& entry = active[i];
            if (!entry.is_object()) continue;
            const std::string name = entry.value("name", "");
            const nlohmann::json* card = data.skill(name);
            if (!card || !(cardTags(*card) & bit(SkillTag::Elixir))) continue;
            BuildState::ElixirSkill e;
            e.name = name;
            e.tags = cardTags(*card);
            e.scentBottle = bottleSlot == static_cast<int>(i) + 1;
            if (const auto stats = card->value("stats", nlohmann::json::object()); stats.contains("Cooldown")) {
                static const std::regex kNumber(R"((\d+(?:\.\d+)?))");
                const std::string cd = stats["Cooldown"].get<std::string>();
                if (std::smatch cm; std::regex_search(cd, cm, kNumber)) e.cooldown = std::stod(cm[1].str());
            }
            const std::string source = "Elixir: " + name;
            auto addEffect = [&](const std::string& line) {
                ParseResult pr = parseModLine(line, source);
                b.lines.push_back({source, line, pr.ok, pr.inert, pr.error});
                if (pr.ok) e.effects.insert(e.effects.end(), pr.mods.begin(), pr.mods.end());
            };
            bool inEffect = false;
            // At the gem's level plus "+X Skill Level" lines that reach it (Mia's Fallen Starlight, "+2 to All Skills' Levels": level 22, owner).
            for (const auto& l : levelText(*card, skillLevel(b, e.tags, entry.value("level", kBaseSkillLevel)))) {
                const std::string line = normalizeText(l.get<std::string>());
                std::smatch m;
                if (line == "casts this skill and gains an elixir effect:") inEffect = true;
                else if (std::regex_match(line, m, kLasts)) {
                    e.duration = std::stod(m[1].str());
                    inEffect = false;
                } else if (inEffect) addEffect(l.get<std::string>());
            }
            if (e.scentBottle)
                for (const auto& ing : entry.value("ingredients", nlohmann::json::array())) {
                    const std::string ingName = ing.is_string() ? ing.get<std::string>() : std::string();
                    if (ingName.empty()) continue;   // an empty Ingredient slot
                    std::string text = ingredientText(ingName);
                    if (text.empty()) {
                        b.lines.push_back({source, "Ingredient: " + ingName, false, false, "not an Ingredient of the build's traits"});
                        continue;
                    }
                    static const std::string kBase = "this skill gains an additional base effect: ";
                    std::string norm = normalizeText(text);
                    const std::string rest = norm.starts_with(kBase) ? norm.substr(kBase.size()) : std::string();
                    std::smatch m;
                    if (std::regex_match(norm, m, kHusk)) {
                        e.huskProgress = std::stod(m[1].str());
                        e.huskInterval = std::stod(m[2].str());
                        b.lines.push_back({source + " (" + ingName + ")", text, true, false, ""});
                    } else if (!rest.empty() && std::regex_match(rest, m, kSpore)) {
                        e.sporeValue = std::stod(m[1].str());
                        e.sporeStacks = std::stod(m[2].str());
                        e.sporeDuration = std::stod(m[3].str());
                        b.lines.push_back({source + " (" + ingName + ")", text, true, false, ""});
                    } else if (norm.starts_with(kBase) && norm.find("not affected by the effects of elixir skills") == std::string::npos) {
                        // Any other base effect is part of the Elixir Effect.
                        addEffect(text.substr(text.find(':') + 2));
                    } else {
                        b.lines.push_back({source + " (" + ingName + ")", text, false, false, "this Ingredient is not modelled yet"});
                    }
                }
            b.elixirs.push_back(std::move(e));
        }
    }
    }();
    int auras = 0;
    struct FocusPassive {
        nlohmann::json slot;
        int level;
        BuildState::FocusStrike strike;
    };
    std::vector<FocusPassive> focusPassives;
    // Headless Crown (owner, 2026-11-03): "The first 2 / last 2 / All Passive Skill slots are supported by Lv. 40
    // Precise: Restrain", by the Skills tab's slot order, with level bonuses.
    [&]() TOB_NOINLINE {
    const nlohmann::json passiveSlots = skills.value("passive", nlohmann::json::array());
    std::vector<nlohmann::json> slotSupports(passiveSlots.size(), nlohmann::json::array());
    for (const Mod& m : b.mods.mods()) {
        if (m.stat != "SupportPassiveSlots") continue;
        const auto bar = m.group.find('|');
        const std::string which = m.group.substr(0, bar);
        const nlohmann::json* sup = data.skill(m.group.substr(bar + 1));
        if (!sup) continue;
        const std::size_t n = passiveSlots.size();
        std::size_t from = 0, to = n;
        if (which.starts_with("first ")) to = std::min<std::size_t>(n, std::stoul(which.substr(6)));
        else if (which.starts_with("last ")) from = n - std::min<std::size_t>(n, std::stoul(which.substr(5)));
        for (std::size_t i = from; i < to; ++i)
            slotSupports[i].push_back({{"name", sup->value("name", m.group)}, {"level", static_cast<int>(m.value)}});
    }
    std::size_t passiveIndex = 0;
    for (nlohmann::json p : passiveSlots) {
        const std::size_t slot = passiveIndex++;
        if (!p.is_object() || p.value("name", "").empty()) continue;   // empty skill slot
        if (!slotSupports[slot].empty()) {
            if (!p["supports"].is_array()) p["supports"] = nlohmann::json::array();
            for (const auto& sup : slotSupports[slot]) p["supports"].push_back(sup);
        }
        const std::string name = p.value("name", "");
        const nlohmann::json* card = data.skill(name);
        // Passive skills are tagged Passive, not Active: "+X Active Skill Level" does not reach them (owner).
        TagMask tags = (card ? cardTags(*card) : 0) | bit(SkillTag::Passive);
        b.skillLevels[name] = skillLevel(b, tags, p.value("level", kBaseSkillLevel));
        b.skillLevelMakeup[name] = {p.value("level", kBaseSkillLevel), tags, false};
        if (!p.value("enabled", true)) continue;
        if (const double sealed = percentStat(card, "Sealed Mana", 0.0); sealed > 0.0) {
            std::vector<double> multipliers;
            for (const auto& sup : p.value("supports", nlohmann::json::array()))
                if (sup.is_object() && !sup.value("name", "").empty())
                    multipliers.push_back(percentStat(data.skill(sup.value("name", "")), "Mana Cost Multiplier", 100.0) / 100.0);
            b.sealedSkills.push_back({card ? card->value("name", name) : name, tags, sealed, multipliers});
        }
        const int level = skillLevel(b, tags, p.value("level", kBaseSkillLevel));
        if (card && (tags & bit(SkillTag::Focus))) {
            b.config.flags.try_emplace("focus skill in passive slot", true);
            loadFocus(b, *card, level, "Focus: " + name);
            if (auto strike = focusStrike(*card, level)) focusPassives.push_back({p, level, *strike});
            // Worked out for its strike (below), its supports come with it as the skill's.
            if (card->value("name", name) == b.main.name) continue;
        } else if (loadAura(b, data, name, level, "Aura: " + name)) {
            ++auras;
        }
        if (card && card->value("tags", nlohmann::json::array()).dump().find("Spirit Magus") != std::string::npos) {
            b.config.flags.try_emplace("affected by origin of spirit magus", true);
            // Worked out for its damage (Full DPS), its supports come with it as the skill's.
            if (card->value("name", name) == b.main.name) continue;
        }
        loadSupports(b, data, p.value("supports", nlohmann::json::array()), card ? card->value("name", name) : name);
    }
    // Granted Focus buffs and Spirit Magus Origins (owner, 2026-11-03): the card's buff (no strikes) or Origin lines at
    // the line's level, which stays fixed like a granted skill's.
    std::vector<std::pair<std::string, int>> grantedFocus, grantedOrigins;
    for (const Mod& m : b.mods.mods()) {
        if (m.stat == "GrantFocusBuff") grantedFocus.emplace_back(m.group, static_cast<int>(m.value));
        else if (m.stat == "GrantOrigin") grantedOrigins.emplace_back(m.group, static_cast<int>(m.value));
    }
    for (const auto& [name, level] : grantedFocus) {
        if (const nlohmann::json* card = data.skill(name)) loadFocus(b, *card, level, "Granted: " + name + " Buff", true);
        else b.lines.push_back({"Granted", name + " Buff", false, false, "unknown Focus skill"});
    }
    for (const auto& [name, level] : grantedOrigins) {
        if (const nlohmann::json* card = data.skill(name)) loadOrigin(b, *card, level, "Granted: " + card->value("name", name) + " Origin");
        else b.lines.push_back({"Granted", name, false, false, "unknown Spirit Magus"});
    }
    // Skills granted by items ("You have a Lv. 20 Precise Spell Amplification") keep their fixed level (owner,
    // 2026-11-03, tested in game: level bonuses do not reach them, unlike gear-granted supports).
    // "You have a Lv. 22 Spell Amplification when at Full Mana": the aura's lines keep the condition. ASSUMED: it still
    // counts toward "affected by N Auras".
    std::vector<std::tuple<std::string, int, std::vector<Condition>>> granted;
    for (const Mod& m : b.mods.mods())
        if (m.stat == "GrantSkill") granted.emplace_back(m.group, static_cast<int>(m.value), m.conditions);
    for (const auto& [name, level, conditions] : granted) {
        const std::size_t first = b.mods.mods().size();
        if (loadAura(b, data, name, level, "Granted: " + name)) ++auras;
        for (std::size_t i = first; i < b.mods.mods().size(); ++i)
            b.mods.mutableMods()[i].conditions.insert(b.mods.mutableMods()[i].conditions.end(), conditions.begin(), conditions.end());
    }
    // Multi-Coupling Equation (owner, 2026-11-07): Empower and Defensive skills affecting you, those in the skill slots
    // and those items and other sources grant. Config "empower or defensive skills affecting you" sets the count.
    if (!b.config.var("empower or defensive skills affecting you")) {
        auto empowerOrDefensive = [&](const std::string& name) {
            const nlohmann::json* card = data.skill(name);
            if (!card) return false;
            const nlohmann::json tagNames = card->value("tags", nlohmann::json::array());
            return std::ranges::find(tagNames, nlohmann::json("Empower")) != tagNames.end() ||
                   std::ranges::find(tagNames, nlohmann::json("Defensive")) != tagNames.end();
        };
        std::set<std::string> affecting;
        for (const auto& s : skills.value("active", nlohmann::json::array()))
            if (s.is_object() && s.value("enabled", true) && empowerOrDefensive(s.value("name", "")))
                affecting.insert(s.value("name", ""));
        for (const auto& [name, level, conditions] : granted)
            if (empowerOrDefensive(name)) affecting.insert(name);
        b.config.vars["empower or defensive skills affecting you"] = static_cast<double>(affecting.size());
    }
    // "When affected by 5 or more Auras" counts all Auras (owner, 2026-11-05): those of the passive slots and items here,
    // Precise: Rejuvenation once the Config's flags are in (below). No follower's skill pool has an Aura; one a follower's
    // line grants counts as an item's. Config "auras" sets the count.
    }();
    const bool aurasSet = b.config.var("auras").has_value();
    if (!aurasSet) b.config.vars["auras"] = auras;

    // Empower buffs are up for duration / (cooldown / recovery) of the time, with the character's own Cooldown
    // Recovery Speed and Skill Effect Duration (owner), as the Follower tab works out follower skills. Each line
    // counts at that share of its value (the time-averaged effect). Config var "<skill> uptime" overrides it.
    double warcriesRecently = 0.0;
    std::vector<CommandBurst> commandBursts;   // "Gains 19.5 Command" in a Euphoria: once per cycle (owner, 2026-11-03)
    // "Unable to use Empower Skills" / "Unable to trigger Empower Skills" (Tyrant's Smoldering Hold): no Empower buffs
    // (owner, 2026-11-03: a restriction removes what it names). Warcries are not Empower skills.
    [&]() TOB_NOINLINE {
    const bool noEmpower = b.mods.flag("NoEmpowerSkills", EvalContext{0, 0, &b.config, "", nullptr});
    for (const EmpowerBuff& buff : empowerBuffs) {
        const EvalContext ctx{buff.tags, 0, &b.config, buff.name, nullptr};
        if (noEmpower && !buff.warcry) {
            b.lines.push_back({"Empower: " + buff.name, buff.name, true, true, "inactive: unable to use Empower Skills"});
            continue;
        }
        if (buff.effectPerStack > 0.0) {
            const double stacks = 5.0 + b.mods.sum(ModType::Base, {"MaxChanneledStacks"}, ctx);
            addLines(b, nlohmann::json::array({std::format("+{:g}% additional Empower Effect", buff.effectPerStack * stacks)}),
                     "Empower: " + buff.name, {.scope = buff.name});
        }
        double duration = (buff.duration + buff.durationAtMax) *
                          (1.0 + b.mods.sum(ModType::Increased, {"SkillEffectDuration"}, ctx) / 100.0) *
                          b.mods.more({"SkillEffectDuration"}, ctx);
        // "+1% additional duration for the current Warcry for each enemy affected by Warcry" (owner, 2026-11-01): the
        // enemies it affects as SkillDps counts them (an Elite dummy is 5, plus the minimum), or the Config's.
        if (buff.warcry)
            if (const double perEnemy = b.mods.sum(ModType::Base, {"WarcryDurationPerEnemy"}, ctx); perEnemy != 0.0) {
                const double enemies = b.config.var("enemies affected by warcry")
                                           .value_or(b.config.var("enemy count")
                                                         .value_or(b.config.flag("not fighting an elite") ? 1.0 : constants::kEliteEnemyCount) +
                                                     b.mods.sum(ModType::Base, {"WarcryMinEnemies"}, ctx));
                duration *= std::max(0.0, 1.0 + perEnemy / 100.0 * enemies);
            }
        // A Warcry also takes Warcry Cooldown Recovery Speed (ASSUMED: in the same sum).
        const double recovery =
            (1.0 + b.mods.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx) / 100.0 +
             (buff.warcry ? b.mods.sum(ModType::Increased, {"WarcryCooldownRecoverySpeed"}, ctx) / 100.0 : 0.0)) *
            b.mods.more({"CooldownRecoverySpeed"}, ctx);
        double uptime = 1.0;
        const double cycle = std::max(
            recovery > 0.0 ? limitCooldown(buff.cooldown / recovery, buff.cooldownFloor, buff.cooldownCeiling) : 0.0, buff.minInterval);
        if (duration > 0.0 && cycle > 0.0) uptime = std::clamp(duration / cycle, 0.0, 1.0);
        uptime = std::clamp(b.config.var(normalizeText(buff.name) + " uptime").value_or(uptime), 0.0, 1.0);
        b.buffUptimes.push_back({buff.name, uptime, duration, cycle});
        // ASSUMED: Empower Effect scales the Command gained, as it does the Euphoria's other lines.
        if (!buff.warcry && cycle > 0.0) {
            static const std::regex kGainsCommand(R"(^gains ([\d.]+) command$)");
            const double effect = (1.0 + b.mods.sum(ModType::Increased, {"EmpowerEffect"}, ctx) / 100.0) * b.mods.more({"EmpowerEffect"}, ctx);
            for (const auto& l : buff.lines) {
                const std::string text = l.is_string() ? normalizeText(l.get<std::string>()) : "";
                if (std::smatch cm; std::regex_match(text, cm, kGainsCommand)) commandBursts.push_back({std::stod(cm[1].str()) * effect, cycle});
            }
        }
        // A Summon skill cast on its cooldown (Dark Gate, Machine Army) gives Moto's Order Calling Overload (owner,
        // 2026-11-04: any minion skill's cast, SkillDps).
        if (!buff.warcry && cycle > 0.0 && (buff.tags & bit(SkillTag::Summon))) b.summonCycles.push_back(cycle);
        // "For each time Warcry has been cast recently" (owner, 2026-11-01): each Warcry's casts of the last 4 s.
        if (buff.warcry && cycle > 0.0) warcriesRecently += constants::kRecentlySeconds / cycle;
        if (buff.warcry)
            addLines(b, buff.lines, "Warcry: " + buff.name,
                     {.multiplier = uptime, .effectStat = "WarcryEffect", .effectScope = buff.name, .condition = buff.condition});
        else
            addLines(b, buff.lines, "Empower: " + buff.name,
                     {.multiplier = uptime, .effectStat = "EmpowerEffect", .effectScope = buff.name, .condition = buff.condition});
    }

    b.config.vars.try_emplace("warcries cast recently", warcriesRecently);

    // The main skill's Mana Cost, for "consumed ... of Max Life recently" (Awakening Skull).
    for (const auto& s : skills.value("active", nlohmann::json::array())) {
        const nlohmann::json* card = s.is_object() ? data.skill(s.value("name", "")) : nullptr;
        if (!card || card->value("name", "") != b.main.name) continue;
        const nlohmann::json stats = card->value("stats", nlohmann::json::object());
        double cost = stats.contains("Mana Cost") ? std::atof(stats["Mana Cost"].get<std::string>().c_str()) : 0.0;
        for (const auto& sup : s.value("supports", nlohmann::json::array()))
            if (sup.is_object() && !sup.value("name", "").empty())
                cost *= percentStat(data.skill(sup.value("name", "")), "Mana Cost Multiplier", 100.0) / 100.0;
        b.main.manaCost = cost;
    }

    // Selena (owner, 2026-10-28). Silencing Severance: the Main Terra Skill is supported by Activation Medium: Terra
    // (+30% additional damage, seals 20% Mana, or Life with Drenched Hem). The Terra follows you, so the dummy is always
    // in it: Crimson Tide is up and The Paradise I Curse's Ominous curses it.
    if (b.main.tags & bit(SkillTag::Terra)) {
        const EvalContext mainCtx{b.main.tags, 0, &b.config, b.main.name, nullptr};
        if (b.mods.flag("TerraMedium", mainCtx)) {
            addLine(b, "+30% additional damage for the supported skill", "Activation Medium: Terra", {.scope = b.main.name});
            b.sealedSkills.push_back({"Activation Medium: Terra", b.main.tags, 20.0, {}});
        }
        if (b.mods.flag("CrimsonTide", mainCtx)) b.config.flags["crimson tide"] = true;
        if (b.mods.flag("TerraCurse", mainCtx)) b.config.flags["cursed"] = true;
    }

    // Boss's "Can obtain Bond": Bond is up on the dummy (owner, 2026-11-04).
    }();
    if (std::ranges::any_of(b.lines, [](const auto& l) { return normalizeText(l.line) == "can obtain bond"; }))
        b.config.flags.try_emplace("having bond", true);
    // Uros's Bond: Bond sits at its max on the dummy, as Alloy Covenant (owner, 2026-11-05), 3 stacks by tlidb's hover.
    [&]() TOB_NOINLINE {
    b.config.vars.try_emplace("stack of bond", b.config.flag("having bond") ? 3.0 : 0.0);

    // Synthetic Troops (owner, 2026-11-03). Command is the build's, from its gains a second (Config "command" sets it).
    // The troops' Max Life is the table's hp x increased x additional Minion Life, as any Life; the nearest troop's (Spell
    // Tangle) is the main skill's, else the first troop skill's (Config "synthetic troop max life" sets it).
    if (b.config.flag("has synthetic troops")) {
        const EvalContext character{0, 0, &b.config, "", nullptr};
        // Contained Mind: the troops out, one for each troop skill (owner, 2026-11-05), up to the map's max.
        int troopSkills = 0;
        for (const std::string& name : b.activeSkills)
            if (const nlohmann::json* card = data.skill(name); card && (cardTags(*card) & bit(SkillTag::SyntheticTroop))) ++troopSkills;
        int inMap = kMaxSyntheticTroopsInMap;
        if (const double fixed = b.mods.sum(ModType::Base, {"SyntheticTroopsFixed"}, character); fixed > 0.0) inMap = static_cast<int>(fixed);
        b.config.vars.try_emplace("synthetic troop minions", std::min(troopSkills, inMap));
        // Contained Mind: a troop skill that is not the main skill, worked out for Full DPS, by its empty Support slots.
        if (const double perSlot = b.mods.sum(ModType::Base, {"NonMainTroopEmptySlotDamage"}, character);
            perSlot > 0.0 && (b.main.tags & bit(SkillTag::SyntheticTroop)) && !(b.main.tags & bit(SkillTag::Main))) {
            int empty = kSupportSlots;
            for (const auto& s : skills.value("active", nlohmann::json::array()))
                if (s.is_object() && s.value("name", "") == b.main.name)
                    for (const auto& sup : s.value("supports", nlohmann::json::array()))
                        if (sup.is_object() && !sup.value("name", "").empty()) --empty;
            if (empty > 0) {
                Mod m;
                m.stat = "Damage";
                m.type = ModType::Additional;
                m.value = perSlot * empty;
                m.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SyntheticTroop);
                m.source = "Contained Mind: empty Support slots";
                b.mods.add(std::move(m));
            }
        }
        // A support's gain (Maniacal Army) is scoped to its skill, and counts all the same.
        double commandGain = 0.0;
        for (const Mod& m : b.mods.mods())
            if (const EvalContext own{m.requiredTags, 0, &b.config, m.skillScope, nullptr};
                m.stat == "CommandPerSecond" && b.mods.applies(m, own))
                commandGain += b.mods.effectiveValue(m, own);
        b.config.vars.try_emplace("command", averageCommand(commandGain,
                                                             100.0 + b.mods.sum(ModType::Base, {"MaxCommand"}, character), commandBursts));
        std::string troopName = (b.main.tags & bit(SkillTag::SyntheticTroop)) ? b.main.name : "";
        for (const std::string& name : b.activeSkills)
            if (const nlohmann::json* card = data.skill(name); troopName.empty() && card && (cardTags(*card) & bit(SkillTag::SyntheticTroop)))
                troopName = name;
        const nlohmann::json* troopCard = data.skill(troopName);
        if (troopCard && data.minions.is_object()) {
            const int level = std::clamp(b.skillLevels.contains(troopName) ? b.skillLevels[troopName] : kBaseSkillLevel, 1, kBaseSkillLevel);
            double hp = 0.0;
            for (const auto& row : data.minions.value("synthetic_troop", nlohmann::json::object()).value("levels", nlohmann::json::array()))
                if (row.value("level", 0) == level) hp = row.value("hp", 0.0);
            const EvalContext troopCtx{cardTags(*troopCard) | bit(SkillTag::Minion), 0, &b.config, troopName, nullptr};
            double inc = 0.0, more = 1.0;
            for (const Mod& m : b.mods.mods()) {
                if (m.stat != "MaxLife" || !(m.requiredTags & bit(SkillTag::Minion)) || !b.mods.applies(m, troopCtx)) continue;
                if (m.type == ModType::Increased) inc += b.mods.effectiveValue(m, troopCtx);
                else if (m.type == ModType::Additional) more *= 1.0 + b.mods.effectiveValue(m, troopCtx) / 100.0;
            }
            if (hp > 0.0) b.config.vars.try_emplace("synthetic troop max life", hp * (1.0 + inc / 100.0) * more);
        }
        if ((b.main.tags & bit(SkillTag::SyntheticTroop)) && data.minions.is_object())
            if (const nlohmann::json* card = data.skill(b.main.name)) loadTroops(b, data, *card);
    }

    // Merging Stream (Vigilant Breeze, owner 2026-11-07): the basic Origin effects go to every Spirit Magus and not to Iris, at
    // the Magus' Origin Effect (its "for every 2 Growth" line too). The main skill's own card lines ("Skill: ") are not its Origin.
    }();
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) { return m.stat == "MergingStream"; }))
        for (Mod& m : b.mods.mutableMods())
            if (m.effectStat == "OriginEffect" && !m.source.starts_with("Skill: ")) m.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);

    [&]() TOB_NOINLINE {
    if ((b.main.tags & bit(SkillTag::SpiritMagus)) && (b.main.tags & bit(SkillTag::Summon)) && data.minions.is_object())
        if (const nlohmann::json* card = data.skill(b.main.name)) {
            const bool empowerDown = skills.value("magus_empower_down", false);
            const bool growthSet = b.config.var("spirit magus growth").has_value();
            // Spirit Magi in the map (owner, 2026-11-07): one cap across the summon skills; each has the count you chose, else
            // all it can summon, in Skill Slot order until the cap is reached.
            b.magiCap = magiMapCap(b);
            int used = 0;
            for (const char* kind : {"active", "passive"})
                for (const auto& slot : skills.value(kind, nlohmann::json::array())) {
                    const std::string name = slot.is_object() ? slot.value("name", "") : "";
                    const nlohmann::json* other = name.empty() ? nullptr : data.skill(name);
                    if (!other || !(cardTags(*other) & bit(SkillTag::SpiritMagus)) || !(cardTags(*other) & bit(SkillTag::Summon))) continue;
                    if (std::string_view(kind) == "passive" && !slot.value("enabled", true)) continue;
                    if (std::ranges::find(b.magiInMap, name, &std::pair<std::string, int>::first) != b.magiInMap.end()) continue;
                    int n = magusSummonable(b, name);
                    if (slot.contains("magi_out") && slot["magi_out"].is_number()) n = std::clamp(slot["magi_out"].get<int>(), 0, n);
                    n = std::clamp(n, 0, b.magiCap - used);
                    used += n;
                    b.magiInMap.emplace_back(name, n);
                }
            // The Magus you are Merged with (owner, 2026-11-07): your choice, else the first in Skill Slot order with one out.
            for (const auto& [name, n] : b.magiInMap)
                if (n > 0 && (b.mergedMagus.empty() || name == skills.value("merged", ""))) b.mergedMagus = name;
            // Vigilant's choices (owner, 2026-11-07), on unless switched off: they are read while loading.
            const nlohmann::json off = arr(cfg, "flags_off");
            if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) { return m.stat == "VigilantBreeze"; }))
                for (const char* f : {"in vigilant", "merged magus uses empower", "merged magus uses ultimate"})
                    if (std::ranges::find(off, nlohmann::json(f)) != off.end()) b.config.flags[f] = false;
                    else b.config.flags.try_emplace(f, true);
            loadMagus(b, data, *card, empowerDown);
            if (!empowerDown && !growthSet && b.magusEmpowerUptime < 1.0) {
                nlohmann::json down = build;
                down["skills"] = skills;
                down["skills"]["magus_empower_down"] = true;
                b.magusEmpowerDown = std::make_shared<BuildState>(loadBuild(data, down));
            }
            // Growth that comes and goes (owner, 2026-11-07): a state per Stage that Breeze (Vigilant) and Savage Growth's buff reach.
            const EvalContext magusCtx{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus), 0, &b.config, b.main.name, nullptr};
            const auto magusStat = [&](const char* stat) { return b.mods.sum(ModType::Base, {stat}, magusCtx); };
            auto variant = [&](const char* pass, const std::function<void(nlohmann::json&)>& change) {
                nlohmann::json v = build;
                v["skills"] = skills;
                v["skills"][pass] = true;
                if (!v.contains("config")) v["config"] = nlohmann::json::object();
                change(v["config"]);
                return std::make_shared<BuildState>(loadBuild(data, v));
            };
            if (!empowerDown && !growthSet && !skills.value("growth_pass", false)) {
                double most = magusStat("SavageGrowthUses") > 0.0 ? magusStat("SavageGrowthFrom") : 0.0;
                if (b.vigilant && !b.config.var("breeze stacks"))
                    most += b.magusGrowthPerBreeze * (magusStat("BreezeGainCap") + magusStat("WhisperCap") + magusStat("WarmestPerCap") +
                                                      magusStat("BlowingPerCap"));
                else if (b.vigilant) most += b.magusGrowthPerBreeze * *b.config.var("breeze stacks");
                auto stage = [&](double extra) {
                    return std::min(5, static_cast<int>(std::clamp(b.magusGrowthBase + extra, kBaseMagusGrowth, kMaxMagusGrowth) / 100.0));
                };
                if (most > 0.0 || b.vigilant)
                    for (int e = 0, last = -1; e <= static_cast<int>(std::ceil(most)); ++e)
                        if (const int k = stage(e); k != last) {
                            last = k;
                            b.magusGrowthStages.emplace_back(e, variant("growth_pass", [e](nlohmann::json& c) {
                                c["vars"]["extra magus growth"] = e;
                                c["vars"]["breeze stacks"] = 0;   // its Growth is in the extra; SkillDps sets the stacks
                            }));
                        }
            }
            if (b.vigilant && !empowerDown && !skills.value("vigilant_pass", false) && !skills.value("growth_pass", false)) {
                if (magusStat("AllMerged") <= 0.0 && b.main.troops > 1)
                    b.vigilantPlain = variant("vigilant_pass", [](nlohmann::json& c) {
                        if (!c.contains("flags")) c["flags"] = nlohmann::json::array();
                        c["flags"].push_back("magus not merged");
                    });
            }
        }

    // Flags the user switched off, applied last so they also override flags set while loading (e.g. "cursed").
    // Movement (owner, 2026-10-27): "standing still while attacking" is on by default; "moved recently" is on when the
    // build has lines that read it (players with on-move effects move). The Config turns either off.
    b.config.flags.try_emplace("standing still while attacking", true);
    if (b.main.tags & bit(SkillTag::Terra)) b.config.flags.try_emplace("cast terra at full charges", false);
    // Legendary Soldier Spectacles (tlidb hovers; owner, 2026-11-05): with a Mobility Skill the build is inside the Arena all the
    // time. The dummy, an Elite, has 1 stack of Notoriety, not Low-Life, so no doubling. Renown sits at its 3 stacks plus the
    // Arena's 1, Config "renown stacks" sets it. Both are Aura Statuses. ASSUMED: neither counts as an Aura affecting you.
    const auto hasStat = [&](std::string_view stat) {
        return std::ranges::any_of(b.mods.mods(), [&](const Mod& m) { return m.stat == stat; });
    };
    if (b.mobility && hasStat("ArenaSource")) {
        for (const char* line : {"+2000 Critical Strike Rating", "+100% Critical Strike Damage", "+20% Attack and Cast Speed"})
            addLine(b, line, "Notoriety", {.effectStat = "AuraEffect"});
        if (hasStat("RenownSource")) {
            b.config.vars.try_emplace("renown stacks", 4.0);
            const std::size_t first = b.mods.mods().size();
            for (const char* line : {"+20 Attack Critical Strike Rating", "+24% Critical Strike Damage", "+7% additional damage"})
                addLine(b, line, "Renown", {.effectStat = "AuraEffect"});
            for (std::size_t i = first; i < b.mods.mods().size(); ++i) {
                PerStat per;
                per.var = "renown stacks";
                b.mods.mutableMods()[i].per = per;
            }
        }
    }
    // "if you haven't used any Restoration Skills recently" holds unless the build has one (owner, 2026-11-05).
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
            return std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "used restoration skill recently"; });
        })) {
        bool restoration = false;
        for (const auto& s : skills.value("active", nlohmann::json::array()))
            if (const nlohmann::json* card = s.is_object() && s.value("enabled", true) ? data.skill(s.value("name", "")) : nullptr;
                card && (cardTags(*card) & bit(SkillTag::Restoration)))
                restoration = true;
        b.config.flags.try_emplace("used restoration skill recently", restoration);
    }
    // Sentry builds keep casting their Sentry skill (owner, 2026-10-30): on unless switched off, shown when a line reads it.
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
            return std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "sentry skill cast recently"; });
        }))
        b.config.flags.try_emplace("sentry skill cast recently", true);
    // Curses on the dummy (Clinging Curse's "for each Curse affecting them"): every Curse the build puts on it.
    b.config.vars.try_emplace("curses on enemy", static_cast<double>(b.curses.size()));
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
            return std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "weakness infiltration minion bug"; });
        }))
        b.config.flags.try_emplace("weakness infiltration minion bug", true);
    // Wind Stalker's Stalker is up at max stacks (owner, 2026-10-30): on unless switched off.
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
            return m.stat == "StalkerSource" ||
                   std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "stalker active"; });
        }))
        b.config.flags.try_emplace("stalker active", true);
    const bool readsMoving = std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
        return (m.per && m.per->var == "metres moved recently") ||
               std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "moved recently"; });
    });
    if (readsMoving) b.config.flags.try_emplace("moved recently", true);
    // Ranger of Glory's Special Ammo (owner, 2026-11-08; docs/review/divineshot-questions.md 6-10). Each filled slot holds
    // a support; a shot that consumes special ammo gets the supports they carry, once each, and one already linked to the
    // skill adds nothing. One build per set of supports, with "special ammo consumed" on (Landslide's count at 1).
    const nlohmann::json ammoSlots = build.contains("traits") && build["traits"].is_object()
                                         ? build["traits"].value("special_ammo", nlohmann::json::array())
                                         : nlohmann::json::array();
    if (!skills.value("ammo_pass", false) && !skills.contains("real_main") && ammoSlots.is_array() && !ammoSlots.empty()) {
        nlohmann::json linked = nlohmann::json::array();
        const nlohmann::json active = skills.value("active", nlohmann::json::array());
        int mainSlot = -1;
        for (std::size_t i = 0; i < active.size(); ++i)
            if (active[i].is_object() && active[i].value("name", "") == b.main.name) {
                mainSlot = static_cast<int>(i);
                linked = active[i].value("supports", nlohmann::json::array());
            }
        BuildState::SpecialAmmo ammo;
        std::vector<nlohmann::json> entries;   // per entry in `supports`
        // Only the slots the picked traits open count (owner, 2026-11-08): Ammo Expert's 1-2 and Well Prepared's 3, in the
        // Ranger of Glory tree. A slot whose trait is unpicked keeps its support in the file but gives nothing.
        std::set<std::string> pickedTraits;
        if (build["traits"].value("tree", "") == "Ranger_of_Glory")
            for (const auto& n : build["traits"].value("nodes", nlohmann::json::array()))
                if (n.is_object()) pickedTraits.insert(n.value("name", ""));
        int slotIndex = -1;
        for (const auto& slot : ammoSlots) {
            ++slotIndex;
            const bool open = slotIndex < 2 ? pickedTraits.contains("Ammo Expert") : slotIndex == 2 && pickedTraits.contains("Well Prepared");
            if (!open) continue;
            nlohmann::json entry = slot.is_string() ? nlohmann::json{{"name", slot.get<std::string>()}} : slot;
            if (!entry.is_object() || entry.value("name", "").empty()) continue;
            const std::string name = entry.value("name", "");
            const bool onSkill = std::ranges::any_of(linked, [&](const nlohmann::json& s) { return s.is_object() && s.value("name", "") == name; });
            int index = -1;
            if (!onSkill) {
                const auto at = std::ranges::find(ammo.supports, name);
                index = static_cast<int>(at - ammo.supports.begin());
                if (at == ammo.supports.end()) {
                    ammo.supports.push_back(name);
                    entries.push_back(entry);
                }
            }
            ammo.slotSupport.push_back(index);
        }
        if (mainSlot >= 0 && !ammo.slotSupport.empty() && ammo.supports.size() <= 3) {
            for (unsigned mask = 0; mask < (1u << ammo.supports.size()); ++mask) {
                nlohmann::json v = build;
                v["skills"] = skills;
                v["skills"]["ammo_pass"] = true;
                nlohmann::json& list = v["skills"]["active"][mainSlot]["supports"];
                if (!list.is_array()) list = nlohmann::json::array();
                for (std::size_t k = 0; k < entries.size(); ++k)
                    if (mask & (1u << k)) list.push_back(entries[k]);
                nlohmann::json& config = v["config"];
                if (!config.is_object()) config = nlohmann::json::object();
                if (!config["flags"].is_array()) config["flags"] = nlohmann::json::array();
                config["flags"].push_back("special ammo consumed");
                if (!config["vars"].is_object()) config["vars"] = nlohmann::json::object();
                config["vars"]["special ammo consumed"] = 1;
                ammo.states.push_back(std::make_shared<BuildState>(loadBuild(data, v)));
            }
            // Each support's level with its "+X Skill Level" modifiers, for the Skills tab ("Special Ammo|<support>"): from the
            // pass carrying them all.
            for (const std::string& name : ammo.supports)
                if (const auto it = ammo.states.back()->skillLevels.find(b.main.name + "|" + name); it != ammo.states.back()->skillLevels.end())
                    b.skillLevels["Special Ammo|" + name] = it->second;
            b.specialAmmo = std::make_shared<const BuildState::SpecialAmmo>(std::move(ammo));
        }
    }
    // Gemma's Cold Pulse (owner, 2026-11-01). Frostbitten Heart casts it every 4 s when you deal Cold Damage (Dance of
    // Frost: -2 s; intervals never scale with Cooldown Recovery Speed), Blooming Frost Flower once more per Frostbite on
    // the same target every 2 s; its hits Frostbite the dummy. ASSUMED: the two triggers run apart, and the main skill
    // keeps the dummy Frostbitten so Blooming Frost Flower fires every 2 s. Dance of Frost's stacks count the pulse hits
    // of their 8 s. The pulse is a fixed-level Spell (+1 Cold Skill Level changed nothing, owner) worked out like a Full
    // DPS skill: the rest of the build as it is, no supports, no Spell Burst (a triggered skill).
    {
        const EvalContext character{0, 0, &b.config, "", nullptr};
        const double interval = b.mods.sum(ModType::Base, {"ColdPulseInterval"}, character);
        if (interval > 0.0) {
            const double frostbiteInterval = b.mods.sum(ModType::Base, {"ColdPulseFrostbiteInterval"}, character);
            const double rate = 1.0 / interval + (frostbiteInterval > 0.0 ? 1.0 / frostbiteInterval : 0.0);
            if (b.mods.flag("ColdPulseFrostbite", character)) b.externalAilments.push_back("Frostbite");
            b.config.vars.try_emplace("cold pulse hits recently", 8.0 * rate);
            if (!skills.contains("real_main")) {
                nlohmann::json pulse = build;
                pulse["skills"] = skills;
                pulse["skills"]["main"] = "Cold Pulse";
                pulse["skills"]["real_main"] = realMain;
                if (!pulse["skills"]["active"].is_array()) pulse["skills"]["active"] = nlohmann::json::array();
                pulse["skills"]["active"].push_back(
                    {{"name", "Cold Pulse"}, {"level", kBaseSkillLevel}, {"fixed_level", true}, {"supports", nlohmann::json::array()}});
                pulse["config"]["vars"]["triggered casts per second"] = rate;
                auto state = std::make_shared<BuildState>(loadBuild(data, pulse));
                state->main.autoCast = true;
                state->config.flags["skill triggered"] = true;
                b.coldPulse = std::move(state);
            }
        }
    }
    // Rehan's Anger (owner, 2026-11-09; docs/review/anger-questions.md): Burst, worked out like Cold Pulse: its card
    // (skills_owner.json, from tlidb's hover), level 20 with your level lines (each +10% additional, multiplying), no
    // supports, a triggered skill, and the trait's "Burst" lines ("burst skill"). SkillDps times it and adds it.
    {
        const EvalContext character{0, 0, &b.config, "", nullptr};
        if (b.mods.flag("BerserkSource", character) && b.mods.sum(ModType::Base, {"BurstCooldown"}, character) > 0.0 &&
            !skills.contains("real_main") && data.skill("Burst")) {
            nlohmann::json burst = build;
            burst["skills"] = skills;
            burst["skills"]["main"] = "Burst";
            burst["skills"]["real_main"] = realMain;
            burst["skills"]["full_dps"] = nlohmann::json::array();
            if (!burst["skills"]["active"].is_array()) burst["skills"]["active"] = nlohmann::json::array();
            burst["skills"]["active"].push_back({{"name", "Burst"}, {"level", kBaseSkillLevel}, {"supports", nlohmann::json::array()}});
            auto state = std::make_shared<BuildState>(loadBuild(data, burst));
            state->main.autoCast = true;
            state->config.flags["skill triggered"] = true;
            state->config.flags["burst skill"] = true;
            state->config.flags["berserk"] = true;
            b.burst = std::move(state);
            std::vector<std::string> others;
            if (!realMain.empty() && realMain != b.main.name) others.push_back(realMain);
            for (const auto& slot : skills.value("active", nlohmann::json::array())) {
                if (!slot.is_object() || !slot.value("full_dps", false)) continue;
                const std::string name = slot.value("name", "");
                const nlohmann::json* card = data.skill(name);
                if (!name.empty() && name != b.main.name && card && (cardTags(*card) & bit(SkillTag::Attack)) &&
                    std::ranges::find(others, name) == others.end())
                    others.push_back(name);
            }
            for (const std::string& name : others) {
                nlohmann::json other = build;
                other["skills"] = skills;
                other["skills"]["main"] = name;
                other["skills"]["real_main"] = realMain;
                other["skills"]["uses_only"] = true;
                b.burstTriggers.push_back(std::make_shared<BuildState>(loadBuild(data, other)));
            }
        }
    }
    // Focus strikes (owner, 2026-11-03: "part of the focus skill's damage"): each worked out like a Full DPS skill, the
    // Focus skill in the main skill's place with its own level and supports, cast only by its Focus Pts (SkillDps).
    // Flame Focus: Flint (tlidb hover): "other skills consume 100 Focus Pts on hit and trigger the supported skill",
    // which casts Melting Strike: "Rains down 1 meteor on enemies, dealing 20 - 20 Spell Fire Damage ..., then dealing
    // 498 Fire Damage Over Time per second to them for 1s. The skill's Base Critical Strike Rating is 0." ASSUMED: those
    // are its Lv. 20 values, scaled by level as a card's are, and a new strike refreshes the 1 s of damage over time.
    if (b.mods.flag("MeltingStrike", EvalContext{b.main.tags, 0, &b.config, b.main.name, nullptr})) {
        b.main.spellParts = {{"melting strike", 20.0, 20.0}};
        b.main.baseMin = b.main.baseMax = 20.0;
        b.main.damageType = DamageType::Fire;
        b.main.dotPerSecond = 498.0;
        b.main.dotDuration = 1.0;
    }
    }();
    if (!skills.contains("real_main"))
        for (FocusPassive& fp : focusPassives) {
            if (fp.strike.trigger == "defeat" &&
                std::ranges::any_of(b.mods.mods(), [&](const Mod& m) { return m.stat == "FocusOnHit" && m.skillScope == fp.strike.name; })) {
                fp.strike.trigger = "hit";
                fp.strike.cost = 100.0;
            }
            nlohmann::json strike = build;
            strike["skills"] = skills;
            strike["skills"]["main"] = fp.strike.name;
            strike["skills"]["real_main"] = realMain;
            if (!strike["skills"]["active"].is_array()) strike["skills"]["active"] = nlohmann::json::array();
            strike["skills"]["active"].push_back({{"name", fp.strike.name}, {"level", fp.level}, {"fixed_level", true},
                                                  {"passive", true}, {"supports", fp.slot.value("supports", nlohmann::json::array())}});
            strike["config"]["vars"]["triggered casts per second"] = 0.0;   // set by SkillDps
            auto state = std::make_shared<BuildState>(loadBuild(data, strike));
            state->main.autoCast = true;
            state->config.flags["skill triggered"] = true;
            BuildState::FocusStrike f = fp.strike;
            f.state = std::move(state);
            b.focusStrikes.push_back(std::move(f));
        }
    if (!skills.value("uses_only", false) &&
        std::ranges::any_of(b.mods.mods(), [](const Mod& m) { return m.stat == "SpellBurstChargeOnCast"; })) {
        std::vector<std::string> others;
        if (!realMain.empty() && realMain != b.main.name) others.push_back(realMain);
        for (const auto& slot : skills.value("active", nlohmann::json::array())) {
            if (!slot.is_object() || !slot.value("full_dps", false)) continue;
            const std::string name = slot.value("name", "");
            if (!name.empty() && name != b.main.name && std::ranges::find(others, name) == others.end()) others.push_back(name);
        }
        for (const std::string& name : others) {
            nlohmann::json other = build;
            other["skills"] = skills;
            other["skills"]["main"] = name;
            other["skills"]["real_main"] = realMain;
            other["skills"]["uses_only"] = true;
            b.otherSkillUses.push_back(std::make_shared<BuildState>(loadBuild(data, other)));
        }
    }
    // Lines that say "recently" (owner, 2026-11-06) are on by themselves when an active skill does what they name. Only the ones a line
    // reads are set, so Config lists no others; Config can still switch them off.
    {
        std::set<std::string> done;
        for (const auto& s : skills.value("active", nlohmann::json::array())) {
            const nlohmann::json* card = s.is_object() && s.value("enabled", true) ? data.skill(s.value("name", "")) : nullptr;
            if (!card) continue;
            for (const auto& tag : card->value("tags", nlohmann::json::array())) {
                const std::string kind = normalizeText(tag.get<std::string>());
                if (kind == "fire" || kind == "cold" || kind == "lightning" || kind == "physical" || kind == "erosion") {
                    done.insert("used a " + kind + " skill recently");
                    done.insert("dealt " + kind + " damage recently");
                } else if (kind == "terra" || kind == "combo") done.insert("used " + kind + " skill recently");
                else if (kind == "channeled") done.insert("used a channeled skill recently");
            }
        }
        for (const Mod& m : b.mods.mods())
            for (const Condition& k : m.conditions)
                if (!k.flag.empty() && done.contains(k.flag)) b.config.flags.try_emplace(k.flag, true);
    }
    for (const auto& f : arr(cfg, "flags_off")) b.config.flags[f.get<std::string>()] = false;
    b.config.flags["moving while attacking"] = !b.config.flag("standing still while attacking");
    if (!aurasSet)
        for (const Mod& m : b.mods.mods())
            if (m.stat == "ExtraAura" &&
                std::ranges::all_of(m.conditions, [&](const Condition& c) { return b.config.flag(c.flag) != c.negate; }))
                b.config.vars["auras"] += 1.0;
    // Two weapons held: dual wielding, whatever the Config says (as SkillDps), so its block and "while Dual Wielding"
    // lines reach the defences too.
    [&]() TOB_NOINLINE {
    if (b.weapons.size() >= 2) b.config.flags["dual wielding"] = true;

    // Life and Mana states (owner, 2026-11-02): from what the seals leave, as Config switches a build can set (some
    // consume Life or Mana to hold one). Sealed Life counts as lost (Config "life lost", %, sets it). Low is under 35%
    // of the max (tlidb Low Life / Low Mana); Full is at least 95% left (owner). Energy Shield is full and never low on
    // the dummy unless the Config says so. Helmets' "Non-Full Life state will be considered as Low Life" makes any loss Low Life.
    {
        const EvalContext character{0, 0, &b.config, "", nullptr};
        const Defences d = calculateDefences(b);
        const double lifeLost = b.config.var("life lost").value_or(d.sealedLifePercent);
        b.config.flags.try_emplace("full life", 100.0 - lifeLost >= kFullPercent);
        b.config.flags.try_emplace("low life", 100.0 - lifeLost < kLowPercent ||
                                                   (lifeLost > 0.0 && b.mods.flag("NonFullLifeIsLow", character)));
        b.config.flags.try_emplace("full mana", 100.0 - d.sealedManaPercent >= kFullPercent);
        b.config.flags.try_emplace("full energy shield", true);
        b.config.flags.try_emplace("low mana", 100.0 - d.sealedManaPercent < kLowPercent);
        b.config.flags.try_emplace("low energy shield", false);
        // The enemy: at Low Life only with a line that deems it so (a trait's "deem this enemy to be at Low Life");
        // ASSUMED: the dummy is never at Full Life. "Low Life or Full Life" is either one.
        b.config.flags.try_emplace("enemy at low life", b.mods.flag("DeemEnemyLowLife", character));
        b.config.flags.try_emplace("enemy at full life", false);
        b.config.flags["enemy at low life or full life"] = b.config.flag("enemy at low life") || b.config.flag("enemy at full life");
    }

    // Energy unlocks support slots (owner's screenshot: 185 spent of 188). Each slot costs its column's Energy.
    // Slots fill in order with no gaps (owner), so a skill pays for every slot up to its last one with a support.
    auto slotEnergy = [](const nlohmann::json& skill, const double* cost) {
        if (!skill.is_object() || skill.value("name", "").empty()) return 0.0;
        const auto supports = skill.value("supports", nlohmann::json::array());
        int last = -1;
        for (int i = 0; i < static_cast<int>(supports.size()) && i < 5; ++i)
            if (supports[i].is_object() && !supports[i].value("name", "").empty()) last = i;
        double spent = 0.0;
        for (int i = 0; i <= last; ++i) spent += cost[i];
        return spent;
    };
    double spent = 0.0;
    for (const auto& s : skills.value("active", nlohmann::json::array())) spent += slotEnergy(s, kActiveSupportSlotEnergy);
    for (const auto& s : skills.value("passive", nlohmann::json::array())) spent += slotEnergy(s, kPassiveSupportSlotEnergy);
    energy += b.mods.sum(ModType::Base, {"MaxEnergy"}, EvalContext{b.main.tags, 0, &b.config});
    b.config.vars["energy"] = energy;
    b.config.vars["energy spent"] = spent;
    if (!b.config.var("remaining energy")) b.config.vars["remaining energy"] = energy - spent;
    }();
    return b;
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
std::string mediumLineShape(const std::string& line) {
    static const std::regex kNumber(R"([+-]?\(\s*[+-]?[\d.]+\s*(?:–|-)\s*[+-]?[\d.]+\s*\)|[+-]?[\d.]+)");
    return std::regex_replace(line, kNumber, "#");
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
    for (const auto& t : card.value("tiers", nlohmann::json::array()))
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
    const auto& tiers = card.value("tiers", nlohmann::json::array());
    if (tiers.empty()) {
        const auto& description = card.value("description", nlohmann::json::array());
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
    for (const auto& l : (*tier)["lines"]) {
        if (!keep(l.get<std::string>())) continue;   // the bonus picks whole lines, as saved before
        for (const std::string& line : splitLines(nlohmann::json{{"lines", {l}}})) out.push_back({groupOf(line), line});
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
