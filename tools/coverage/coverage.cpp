// Parser coverage report: runs every modifier line in the scraped tlidb data through the engine's
// parser and writes a Markdown summary plus a ranked list of unsupported wordings.
//
// Usage: tob_coverage <data dir> <output.md>
// Pinned DPS (ctest "DPS pinned: <build>"): --check-dps <build.json> <baselines.json> compares one build's main skill
// DPS with its pinned value; --pin-dps <baselines.json> writes every build's current DPS (only when a change is meant).

#include "tob/Build.h"
#include "tob/GameData.h"
#include "tob/ModParser.h"
#include "tob/SkillDps.h"
#include "tob/Upgrades.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <string>
#include <vector>

#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
#include <cstdlib>
#include <initializer_list>
#endif

using namespace tob;

namespace {

struct Line {
    std::string category;
    std::string source;
    std::string text;
};

nlohmann::json readJson(const std::string& path) {
    std::ifstream in(path);
    if (!in) return nlohmann::json();
    return nlohmann::json::parse(in);
}

// Legendary affixes are ranges: "+(340–408) gear Energy Shield". Use the top of the range.
std::string resolveRanges(const std::string& s) {
    static const std::regex kRange(R"(\((-?\d+(?:\.\d+)?)(?:\xE2\x80\x93|-)(-?\d+(?:\.\d+)?)\))");
    return std::regex_replace(s, kRange, "$2");
}

// Wording shape: numbers replaced by '#', so lines that differ only in values group together.
std::string shapeOf(const std::string& s) {
    static const std::regex kNumber(R"([+-]?\d+(?:\.\d+)?)");
    return std::regex_replace(normalizeText(s), kNumber, "#");
}

void collectSkills(const nlohmann::json& skills, std::vector<Line>& out) {
    for (auto it = skills.begin(); it != skills.end(); ++it) {
        const auto& s = it.value();
        bool support = false;
        for (const auto& t : s.value("tags", nlohmann::json::array())) support |= t.get<std::string>() == "Support";
        const std::string category = support ? "Support skills" : "Skills";
        const auto& levels = s.value("levels", nlohmann::json::array());
        if (!levels.empty()) {
            const auto& row = levels[std::min<std::size_t>(19, levels.size() - 1)];
            for (const auto& l : row["text"]) out.push_back({category, it.key(), l.get<std::string>()});
        } else {
            // Canvas supports and skills without a level table: use the card description.
            std::set<std::string> seen;
            for (const auto& block : s.value("description", nlohmann::json::array()))
                for (const auto& l : block)
                    if (seen.insert(l.get<std::string>()).second) out.push_back({category, it.key(), l.get<std::string>()});
        }
    }
}

void collectLegendaries(const nlohmann::json& legendaries, std::vector<Line>& out) {
    for (auto it = legendaries.begin(); it != legendaries.end(); ++it) {
        for (auto v = it.value()["variants"].begin(); v != it.value()["variants"].end(); ++v)
            for (const auto& l : v.value()) out.push_back({"Legendary gear", it.key(), l.get<std::string>()});
    }
}

void collectBoards(const nlohmann::json& boards, std::vector<Line>& out) {
    for (const auto& b : boards) {
        const std::string name = b.value("name", "");
        for (const auto& n : b["nodes"])
            for (const auto& l : n["mods"]) out.push_back({"Talent nodes", name, l.get<std::string>()});
        for (const auto& c : b["core_talents"])
            for (const auto& l : c["mods"]) out.push_back({"Core talents", name + ": " + c.value("name", ""), l.get<std::string>()});
    }
}

void collectTraits(const nlohmann::json& traits, std::vector<Line>& out) {
    for (const auto& t : traits) {
        for (const auto& n : t["nodes"]) {
            const auto& levels = n["levels"];
            if (levels.empty()) continue;
            const auto& top = levels.back();   // highest level shows every line the trait has
            for (const char* key : {"affix", "server_affix"})
                for (const auto& l : top[key]) out.push_back({"Hero traits", n.value("name", ""), l.get<std::string>()});
        }
    }
}

// One text that holds several lines: " | " between an affix's lines, "; " between a Pactspirit level's.
void addSplit(std::vector<Line>& out, const std::string& category, const std::string& source, const std::string& text,
              const std::string& separator = " | ") {
    // A Memory Revival affix ends in its trait label, "Hero Trait Exclusive: <hero> | <trait>"; the app cuts it off
    // (HeroEditor), so the bare trait name after it is not a line of its own.
    if (const auto label = text.find(" | Hero Trait Exclusive"); label != std::string::npos) {
        addSplit(out, category, source, text.substr(0, label), separator);
        return;
    }
    std::size_t start = 0;
    for (std::size_t at; (at = text.find(separator, start)) != std::string::npos; start = at + separator.size())
        out.push_back({category, source, text.substr(start, at - start)});
    out.push_back({category, source, text.substr(start)});
}

void addStrings(std::vector<Line>& out, const std::string& category, const std::string& source, const nlohmann::json& list) {
    if (!list.is_array()) return;
    for (const auto& l : list)
        if (l.is_string()) addSplit(out, category, source, l.get<std::string>());
        else if (l.is_object() && l.contains("text")) addSplit(out, category, source, l.value("text", ""));
}

// Gear and Vorax affixes: every tier's wording, the base affixes and the Corrosion Base pool.
void collectGear(const nlohmann::json& types, const std::string& category, std::vector<Line>& out) {
    for (auto it = types.begin(); it != types.end(); ++it) {
        if (!it.value().is_object()) continue;
        for (const char* key : {"prefixes", "suffixes", "base_affixes", "corrosion_base"})
            addStrings(out, category, it.key(), it.value().value(key, nlohmann::json::array()));
        for (const auto& b : it.value().value("bases", nlohmann::json::array()))
            addStrings(out, category, it.key() + ": " + b.value("name", ""), b.value("lines", nlohmann::json::array()));
    }
}

// Hero Memory affixes and the other crafting pools (blending, Tower Sequence, Memory Revival...).
void collectCrafting(const nlohmann::json& crafting, std::vector<Line>& out) {
    for (auto it = crafting.begin(); it != crafting.end(); ++it) {
        if (it.key() == "hero_memories") {
            for (auto mem = it.value().begin(); mem != it.value().end(); ++mem)
                for (auto pool = mem.value().begin(); pool != mem.value().end(); ++pool)
                    addStrings(out, "Hero Memories", mem.key() + ": " + pool.key(), pool.value());
        } else {
            addStrings(out, "Crafting pools", it.key(), it.value());
        }
    }
}

void collectSlates(const nlohmann::json& slates, std::vector<Line>& out) {
    for (const char* key : {"pools", "banishment_effects"}) {
        const nlohmann::json pools = slates.value(key, nlohmann::json::object());
        for (auto it = pools.begin(); it != pools.end(); ++it) addStrings(out, "Slates", it.key(), it.value());
    }
}

void collectPactspirits(const nlohmann::json& pacts, const nlohmann::json& fates, std::vector<Line>& out) {
    for (auto it = pacts.begin(); it != pacts.end(); ++it) {
        if (!it.value().is_object()) continue;
        const nlohmann::json levels = it.value().value("levels", nlohmann::json::object());
        if (!levels.empty())   // the highest level lists every line
            for (const auto& l : std::prev(levels.end()).value())
                if (l.is_string()) addSplit(out, "Pactspirits", it.key(), l.get<std::string>(), "; ");
        for (const auto& n : it.value().value("nodes", nlohmann::json::array()))
            addStrings(out, "Pactspirits", it.key() + ": " + n.value("name", ""), n.value("lines", nlohmann::json::array()));
    }
    for (const auto& f : fates) addStrings(out, "Fates", f.value("name", ""), f.value("lines", nlohmann::json::array()));
}

void collectFollowers(const nlohmann::json& followers, const nlohmann::json& mods, const nlohmann::json& modules,
                      std::vector<Line>& out) {
    for (const auto& f : followers) addStrings(out, "Followers", f.value("title", ""), f.value("lines", nlohmann::json::array()));
    for (auto it = mods.begin(); it != mods.end(); ++it)
        for (const char* pool : {"drop", "temper"})
            for (const auto& m : it.value().value(pool, nlohmann::json::array()))
                addStrings(out, "Follower mods", it.key() + ": " + m.value("name", ""), m.value("lines", nlohmann::json::array()));
    for (auto it = modules.begin(); it != modules.end(); ++it)
        addStrings(out, "Module affixes", it.key(), it.value().value("lines", nlohmann::json::array()));
}

// Prism lines as loadTalents reads them: slot 2's "All <type> Talent within the area also gain: X" adds X (its parts
// split at " | "), slot 3's "When activating N Legendary Medium Talent within the area, X" adds X, and a core mutation
// adds its penalty (the part before " | ").
void collectPrisms(const nlohmann::json& prisms, const nlohmann::json& keystones, std::vector<Line>& out) {
    static const std::regex kWithinArea(R"(^All (?:Micro|Medium|Legendary Medium) Talent within the area also gain: (.*)$)");
    static const std::regex kActivating(R"(^When activating \d+ Legendary Medium Talent within the area, (.*)$)");
    addStrings(out, "Prisms", "base", prisms.value("base", nlohmann::json::array()));
    for (const char* key : {"slot2", "slot3"})
        for (const auto& e : prisms.value(key, nlohmann::json::array())) {
            const std::string text = e.is_string() ? e.get<std::string>() : e.value("text", "");
            std::smatch m;
            if (std::regex_match(text, m, kWithinArea)) addSplit(out, "Prisms", key, m[1].str(), " | ");
            else if (std::regex_match(text, m, kActivating)) addSplit(out, "Prisms", key, m[1].str(), " | ");
            else if (text.find("Mutated Core Talents") != std::string::npos) out.push_back({"Prisms", key, text.substr(0, text.find(" | "))});
            else addSplit(out, "Prisms", key, text, " | ");
        }
    const nlohmann::json replacements = prisms.value("replacements", nlohmann::json::object());
    for (auto it = replacements.begin(); it != replacements.end(); ++it) addStrings(out, "Prisms", it.key(), it.value());
    for (auto it = keystones.begin(); it != keystones.end(); ++it) addStrings(out, "Keystones", it.key(), it.value());
}

} // namespace

// One build's lines the calculator leaves out: unsupported, or parsed into stats it does not use.
// --stat impact: each damage-type mod dropped in turn, the DPS worked out again: the ones that change nothing (a count
// never set, a condition never true, a scope that misses), for finding lines that should add DPS but do not.
int modImpact(const tob::BuildState& b) {
    static const std::set<std::string> kDamageStats = {
        "Damage", "HitDamage", "DamageTaken", "CritRating", "CritDamage", "CritHitDamage", "AttackSpeed", "CastSpeed", "Speed",
        "Penetration", "ResistancePenetration", "GainAs", "ConvertDamage", "DoubleDamageChance", "DotDamage", "AilmentDamage",
        "MaxDamage", "MinDamage", "SkillLevel", "AddedDamageMin", "AddedDamageMax", "MaxSpellBurst", "SpellBurstChargeSpeed",
        "NumbedEffect", "NumbedExtraStacks", "ElixirEffect", "AuraEffect", "CurseEffect", "Dexterity", "Strength",
        "Intelligence", "ProjectileQuantity", "BaseDamageMin", "BaseDamageMax"};
    auto dpsOf = [](const tob::BuildState& s) {
        const tob::SkillDpsResult r = tob::calculateMainSkillDps(s);
        return r.uncappedDps > 0.0 ? r.uncappedDps : r.dps;
    };
    const double full = dpsOf(b);
    std::cout << "DPS " << full << "\n";
    const auto& mods = b.mods.mods();
    for (std::size_t i = 0; i < mods.size(); ++i) {
        const tob::Mod& m = mods[i];
        if (!kDamageStats.contains(m.stat) || m.value == 0.0) continue;
        tob::BuildState without = b;
        without.mods.mutableMods()[i].value = 0.0;
        // A Mobility skill cast by hand all the time (the main skill only by its triggers) is its own build, loaded from
        // the same lines: drop the same line there too (its k-th copy for this one's k-th), so lines that speed it up
        // count.
        if (b.handMobility) {
            auto same = [&](const tob::Mod& a) {
                return a.source == m.source && a.stat == m.stat && a.type == m.type && a.value == m.value && a.group == m.group;
            };
            const auto nth = std::count_if(mods.begin(), mods.begin() + static_cast<std::ptrdiff_t>(i), same);
            auto jumps = std::make_shared<tob::BuildState>(*b.handMobility);
            std::ptrdiff_t seen = 0;
            for (tob::Mod& j : jumps->mods.mutableMods())
                if (same(j) && seen++ == nth) {
                    j.value = 0.0;
                    break;
                }
            without.handMobility = std::move(jumps);
        }
        const double d = dpsOf(without);
        const double change = full > 0.0 ? (full - d) / full * 100.0 : 0.0;
        std::string when;
        for (const tob::Condition& c : m.conditions)
            when += " [" + (c.var.empty() ? (c.negate ? "not " : "") + c.flag : c.var + " >= " + std::to_string(c.atLeast)) + "]";
        if (m.per) when += " [per " + m.per->var + "]";
        if (m.requiredTags) when += " [" + tob::tagMaskToString(m.requiredTags) + "]";
        if (!m.skillScope.empty()) when += " (" + m.skillScope + ")";
        std::cout << (std::abs(change) < 1e-6 ? "ZERO  " : "      ") << std::format("{:+8.3f}%  ", change) << m.stat << " "
                  << tob::toString(m.type) << " " << m.value << "  " << m.source << when << "\n";
    }
    return 0;
}

int reportBuild(const std::string& dataDir, const std::string& buildFile, const std::string& stat = {}) {
    const tob::GameData data = tob::GameData::load(dataDir);
    const tob::BuildState b = tob::loadBuildFile(data, buildFile);
    int unsupported = 0, unused = 0;
    for (const tob::LineReport& l : b.lines) {
        if (!l.ok) {
            std::cout << "UNSUPPORTED  " << l.source << " | " << l.line << " | " << l.error << "\n";
            ++unsupported;
            continue;
        }
        if (l.inert) continue;
        std::set<std::string> stats;
        for (const tob::Mod& m : tob::parseModLine(l.line).mods)
            if (!tob::isModelledStat(m.stat)) stats.insert(m.stat);
        if (stats.empty()) continue;
        std::string list;
        for (const std::string& s : stats) list += (list.empty() ? "" : ", ") + s;
        std::cout << "NOT MODELLED " << l.source << " | " << l.line << " | " << list << "\n";
        ++unused;
    }
    std::cout << unsupported << " unsupported, " << unused << " parsed but not used\n";
    std::set<std::string> configRead;
    std::map<std::string, double> configValues;   // what each value was read as: set, or the calculation's default
    const tob::SkillDpsResult r = [&] {
        tob::ConfigReadLog log(configRead, &configValues);
        return tob::calculateMainSkillDps(b);
    }();
    std::cout << "Main skill DPS: " << r.dps << " (hits " << r.hitDps << ", casts/s " << r.castsPerSecond << ", hits/cast "
              << r.hitsPerCast << ", Tangles " << r.tangles << ", crit " << r.critChance << " x" << r.critMultiplier
              << ", reaping " << r.reapingDps << ", deterioration " << r.deteriorationDps << ", ill omen " << r.illOmenDps << ")\n";
    // Full DPS, when skills are ticked for it: each part with its share of the time (rotation, Mobility once every 4 s).
    {
        std::ifstream in(buildFile);
        const nlohmann::json json = nlohmann::json::parse(in);
        const tob::FullDpsResult full = tob::calculateFullDps(data, json, &r);
        if (full.parts.size() > 1) {
            std::cout << "Full DPS: " << full.dps << "\n";
            for (const tob::FullDpsPart& p : full.parts)
                std::cout << "  " << p.skill << ": " << p.dps << " (" << p.result.dps << " at its full rate, x" << p.rotationShare << ")\n";
        }
    }
    const tob::Defences& d = r.defences;
    std::cout << "Defences: Life " << d.maxLife << " (sealed " << d.sealedLifePercent << "%), Mana " << d.maxMana
              << " (sealed " << d.sealedManaPercent << "%), Energy Shield " << d.maxEnergyShield << "\n";
    std::cout << "  Armor " << d.armor << " (" << d.armorReduction * 100 << "% physical, " << d.armorReductionNonPhysical * 100
              << "% other), Evasion " << d.evasion << " (" << d.evadeChance * 100 << "% evade), resistances fire "
              << d.fire.effective << "/" << d.fire.max << " cold " << d.cold.effective << "/" << d.cold.max << " lightning "
              << d.lightning.effective << "/" << d.lightning.max << " erosion " << d.erosion.effective << "/" << d.erosion.max
              << ", block " << d.attackBlock << "% attack " << d.spellBlock << "% spell at " << d.blockRatio << "%\n";
    std::cout << "  EHP pool " << d.ehpPool << "\n";
    for (const auto& [name, e] : {std::pair{"physical", d.physicalEhp}, {"fire", d.fireEhp}, {"cold", d.coldEhp},
                                  {"lightning", d.lightningEhp}, {"erosion", d.erosionEhp}})
        std::cout << "  " << name << ": taken x" << e.taken << ", max hit " << e.maxHit << ", attack EHP " << e.attackEhp
                  << ", spell EHP " << e.spellEhp << ", DoT EHP " << e.dotEhp << "\n";
    for (const tob::Defences::Seal& seal : d.seals)
        std::cout << "  seal " << seal.skill << ": " << seal.percent << "% of " << (seal.life ? "Life" : "Mana") << "\n";
    for (const tob::AilmentDps& a : r.ailments) std::cout << "  ailment " << a.name << ": " << a.dps << "\n";
    for (const tob::DpsFactor& f : r.factors) std::cout << "  factor " << f.name << ": " << f.value << "\n";
    for (const auto& [section, lines] : r.breakdown.sections)
        for (const std::string& line : lines) std::cout << "  [" << section << "] " << line << "\n";
    // --stat sheet: the Sheet tab's rows, each with the sources that add up to it (for comparing with the game's
    // character sheet and its source tooltips).
    if (stat == "sheet") {
        std::string group;
        for (const tob::SheetStat& s : r.sheet) {
            if (s.group != group) std::cout << "  " << (group = s.group) << "\n";
            std::cout << "    " << s.name << " = " << s.value << "\n";
            for (const tob::SheetSource& src : s.sources) std::cout << "        " << src.value << "  " << src.source << "\n";
        }
        return 0;
    }
    // --stat config: every Config condition and value the calculation read, with what the build has for it (as the
    // app's Config tab lists them; "unset" reads as off or the calculation's own default).
    if (stat == "config") {
        for (const std::string& name : configRead) {
            std::cout << "  " << name << " = ";
            if (const auto f = b.config.flags.find(name); f != b.config.flags.end()) std::cout << (f->second ? "on" : "off");
            else if (const auto v = b.config.vars.find(name); v != b.config.vars.end()) std::cout << v->second;
            else if (const auto used = configValues.find(name); used != configValues.end()) std::cout << "unset (uses " << used->second << ")";
            else std::cout << "unset";
            std::cout << "\n";
        }
        return 0;
    }
    // --stat inert: the lines recognised as having no DPS effect.
    if (stat == "inert") {
        for (const tob::LineReport& l : b.lines)
            if (l.ok && l.inert) std::cout << "  INERT " << l.source << " | " << l.line << "\n";
        return 0;
    }
    // --stat all: every mod in the build, whether it reaches the main skill (a mod scoped to another skill is checked
    // in that skill's context), and why not: for reviewing a build line by line.
    if (stat == "all") {
        tob::EvalContext ctx;
        ctx.skillTags = b.main.tags;
        ctx.config = &b.config;
        ctx.skillName = b.main.name;
        for (const tob::Mod& m : b.mods.mods()) {
            tob::EvalContext mctx = ctx;
            if (!m.skillScope.empty()) mctx.skillName = m.skillScope;
            if (m.damageTypes) mctx.damageTypes = m.damageTypes;
            std::string when;
            for (const tob::Condition& c : m.conditions)
                when += " [" + (c.var.empty() ? (c.negate ? "not " : "") + c.flag
                                              : c.var + " >= " + std::to_string(c.atLeast)) + "]";
            if (m.per) when += " [per " + m.per->var + "]";
            if (m.requiredTags) when += " [" + tob::tagMaskToString(m.requiredTags) + "]";
            if (!m.skillScope.empty()) when += " (" + m.skillScope + ")";
            if (!m.group.empty()) when += " {" + m.group + "}";
            if (!m.effectStat.empty()) when += " <" + m.effectStat + ">";
            const bool applies = b.mods.applies(m, mctx);
            std::cout << "  MOD " << (applies ? "yes" : "NO ") << " " << m.stat << " " << tob::toString(m.type) << " "
                      << (applies ? b.mods.effectiveValue(m, mctx) : m.value) << "  " << m.source << when << "\n";
        }
        return 0;
    }
    // --stat <name>: every mod of that stat that applies to the main skill, with its value (values the
    // calculation works out itself, such as stacks it assumes, may read 0 here).
    if (!stat.empty()) {
        tob::EvalContext ctx;
        ctx.skillTags = b.main.tags;
        ctx.damageTypes = tob::bit(b.main.damageType);
        ctx.config = &b.config;
        ctx.skillName = b.main.name;
        for (const tob::Mod& m : b.mods.mods()) {
            // A mod scoped to another skill (an Empower skill's supports) is shown in that skill's context.
            tob::EvalContext mctx = ctx;
            if (!m.skillScope.empty()) mctx.skillName = m.skillScope;
            if (m.stat == stat && b.mods.applies(m, mctx)) {
                std::string when;
                for (const tob::Condition& c : m.conditions)
                    when += " [" + (c.var.empty() ? (c.negate ? "not " : "") + c.flag
                                                  : c.var + " >= " + std::to_string(c.atLeast)) + "]";
                if (m.per) when += " [per " + m.per->var + "]";
                if (m.requiredTags) when += " [" + tob::tagMaskToString(m.requiredTags) + "]";
                if (!m.skillScope.empty()) when += " (" + m.skillScope + ")";
                std::cout << "  " << stat << " " << tob::toString(m.type) << " " << b.mods.effectiveValue(m, mctx) << "  "
                          << m.source << when << "\n";
            }
        }
    }
    return 0;
}

// --parse <lines.txt>: one line of text per row -> "status <tab> stats <tab> line" (status ok, inert or fail).
int parseLines(const std::string& path, bool vars = false) {
    std::ifstream in(path);
    std::string text;
    while (std::getline(in, text)) {
        if (text.empty()) continue;
        const ParseResult r = parseModLine(resolveRanges(text));
        std::string stats;
        for (const Mod& m : r.mods) stats += (stats.empty() ? "" : ",") + m.stat;
        if (vars) {   // what the line reads: "per:<var>", "var:<var>", "flag:<flag>"
            std::set<std::string> reads;
            for (const Mod& m : r.mods) {
                if (m.per) reads.insert("per:" + m.per->var);
                for (const Condition& k : m.conditions) reads.insert(k.var.empty() ? "flag:" + k.flag : "var:" + k.var);
            }
            for (const std::string& name : reads) stats += "|" + name;
        }
        std::cout << (!r.ok ? "fail" : r.inert ? "inert" : "ok") << "\t" << (r.ok ? stats : r.error) << "\t" << text << "\n";
    }
    return 0;
}

// One build's DPS against its pinned value (relative 1e-9). 77 = no pinned value (ctest skips it).
int checkDps(const std::string& dataDir, const std::string& buildFile, const std::string& baselineFile) {
    std::ifstream in(baselineFile);
    const nlohmann::json pins = nlohmann::json::parse(in, nullptr, false);
    const std::string name = std::filesystem::path(buildFile).filename().string();
    if (!pins.is_object() || !pins.contains(name)) {
        std::cout << name << ": no pinned DPS in " << baselineFile << "\n";
        return 77;
    }
    const tob::GameData data = tob::GameData::load(dataDir);
    const double dps = tob::calculateMainSkillDps(tob::loadBuildFile(data, buildFile)).dps;
    const double pinned = pins[name].get<double>();
    const bool same = std::abs(dps - pinned) <= std::abs(pinned) * 1e-9;
    std::cout << std::setprecision(17) << name << ": DPS " << dps << ", pinned " << pinned << (same ? "" : "  CHANGED") << "\n";
    return same ? 0 : 1;
}

// Every build in <data dir>/builds with its current DPS, written to the baseline file.
int pinDps(const std::string& dataDir, const std::string& baselineFile) {
    const tob::GameData data = tob::GameData::load(dataDir);
    nlohmann::json pins = nlohmann::json::object();
    for (const auto& e : std::filesystem::directory_iterator(std::filesystem::path(dataDir) / "builds"))
        if (e.path().extension() == ".json")
            pins[e.path().filename().string()] = tob::calculateMainSkillDps(tob::loadBuildFile(data, e.path().string())).dps;
    std::ofstream(baselineFile) << std::setprecision(17) << pins.dump(1) << "\n";
    std::cout << pins.size() << " builds pinned in " << baselineFile << "\n";
    return 0;
}

// --time [build.json]: what a hover's DPS (buildDps: load, main skill, ticked Full DPS skills) costs, in ms, per build
// (every build in <data dir>/builds when none is named); the best of a few runs of each step.
int timeBuilds(const std::string& dataDir, const std::string& only) {
    using Clock = std::chrono::steady_clock;
    const tob::GameData data = tob::GameData::load(dataDir);
    std::vector<std::filesystem::path> files;
    if (!only.empty()) files.push_back(only);
    else
        for (const auto& e : std::filesystem::directory_iterator(std::filesystem::path(dataDir) / "builds"))
            if (e.path().extension() == ".json") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    std::cout << "build\tload ms\tmain ms\tfull ms\ttotal ms\thover ms (buildDps)\n";
    for (const auto& file : files) {
        std::ifstream in(file);
        const nlohmann::json build = nlohmann::json::parse(in, nullptr, false);
        if (build.is_discarded()) continue;
        auto ms = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        double load = 1e300, main = 1e300, full = 1e300, total = 1e300, hover = 1e300;
        try {
            for (int k = 0; k < 3; ++k) {
                const auto t0 = Clock::now();
                const tob::BuildState state = tob::loadBuild(data, build);
                const auto t1 = Clock::now();
                const tob::SkillDpsResult r = tob::calculateMainSkillDps(state);
                const auto t2 = Clock::now();
                (void)tob::calculateFullDps(data, build, &r);
                const auto t3 = Clock::now();
                load = std::min(load, ms(t0, t1));
                main = std::min(main, ms(t1, t2));
                full = std::min(full, ms(t2, t3));
                total = std::min(total, ms(t0, t3));
                const auto t4 = Clock::now();
                (void)tob::buildDps(data, build);
                hover = std::min(hover, ms(t4, Clock::now()));
            }
        } catch (const std::exception& e) {
            std::cout << file.filename().string() << "\tfailed: " << e.what() << "\n";
            continue;
        }
        std::cout << std::fixed << std::setprecision(1) << file.filename().string() << "\t" << load << "\t" << main << "\t"
                  << full << "\t" << total << "\t" << hover << "\n";
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 3 && argc <= 4 && std::string(argv[2]) == "--time") return timeBuilds(argv[1], argc == 4 ? argv[3] : "");
#if defined(_WIN32) && defined(_DEBUG)
    // Failed asserts go to stderr and fail the run, not to a dialog on the owner's screen (the DPS pin tests run this).
    for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    if (argc == 5 && std::string(argv[2]) == "--check-dps") return checkDps(argv[1], argv[3], argv[4]);
    if (argc == 4 && std::string(argv[2]) == "--pin-dps") return pinDps(argv[1], argv[3]);
    if (argc == 3 && std::string(argv[1]) == "--parse") return parseLines(argv[2]);
    if (argc == 3 && std::string(argv[1]) == "--parse-vars") return parseLines(argv[2], true);
    if (argc == 4 && std::string(argv[2]) == "--build") return reportBuild(argv[1], argv[3]);
    if (argc == 6 && std::string(argv[2]) == "--build" && std::string(argv[4]) == "--stat" && std::string(argv[5]) == "impact") {
        // The main skill, then each other Full DPS part loaded as calculateFullDps loads it.
        const tob::GameData data = tob::GameData::load(argv[1]);
        std::ifstream in(argv[3]);
        const nlohmann::json build = nlohmann::json::parse(in);
        const nlohmann::json skills = build.value("skills", nlohmann::json::object());
        const std::string main = skills.value("main", "");
        std::cout << "== " << main << "\n";
        modImpact(tob::loadBuild(data, build));
        nlohmann::json ticked = skills.value("active", nlohmann::json::array());
        for (nlohmann::json s : skills.value("passive", nlohmann::json::array()))
            if (s.is_object()) {
                s["passive"] = true;
                ticked.push_back(std::move(s));
            }
        for (const auto& s : ticked) {
            const std::string name = s.is_object() ? s.value("name", "") : "";
            if (!s.is_object() || !s.value("full_dps", false) || name.empty() || name == main) continue;
            nlohmann::json other = build;
            other["skills"]["main"] = name;
            if (s.value("passive", false)) other["skills"]["active"].push_back(s);
            other["skills"]["real_main"] = main;
            std::cout << "== " << name << " (Full DPS)\n";
            modImpact(tob::loadBuild(data, other));
        }
        return 0;
    }
    if (argc == 6 && std::string(argv[2]) == "--build" && std::string(argv[4]) == "--stat")
        return reportBuild(argv[1], argv[3], argv[5]);
    if (argc < 3 || std::string(argv[2]).starts_with("--")) {   // an unknown option is not an output file name
        std::cerr << "usage: tob_coverage <data dir> <output.md>\n"
                     "       tob_coverage <data dir> --build <build.json> [--stat <name> | --stat inert | --stat all | --stat sheet | --stat config]\n";
        return 2;
    }
    const std::string dir = std::string(argv[1]) + "/json/";
    std::vector<Line> lines;
    collectSkills(readJson(dir + "skills.json"), lines);
    collectLegendaries(readJson(dir + "legendaries.json"), lines);
    collectBoards(readJson(dir + "talent_boards.json"), lines);
    collectTraits(readJson(dir + "hero_traits.json"), lines);
    collectGear(readJson(dir + "gear_types.json"), "Gear affixes", lines);
    collectGear(readJson(dir + "vorax.json"), "Vorax affixes", lines);
    collectCrafting(readJson(dir + "crafting.json"), lines);
    collectSlates(readJson(dir + "slates.json"), lines);
    collectPactspirits(readJson(dir + "pactspirits.json"), readJson(dir + "fates.json"), lines);
    collectFollowers(readJson(dir + "followers.json"), readJson(dir + "follower_mods.json"), readJson(dir + "module_affixes.json"), lines);
    collectPrisms(readJson(dir + "prisms.json"), readJson(dir + "keystones.json"), lines);
    // The same wording in one source group counts once (gear tiers and memory pools repeat it).
    {
        std::set<std::pair<std::string, std::string>> seen;
        std::erase_if(lines, [&](const Line& l) { return !seen.insert({l.category, l.text}).second; });
    }

    struct Tally {
        int total = 0, effect = 0, unused = 0, inert = 0, failed = 0;
    };
    std::map<std::string, Tally> byCategory;
    struct Gap {
        int count = 0;
        std::string example, source, error;
        std::set<std::string> categories;
    };
    std::map<std::string, Gap> gaps;
    std::map<std::string, int> unusedStats;

    for (const Line& line : lines) {
        if (normalizeText(line.text).empty()) continue;
        // tlidb shows rolled values as ranges everywhere ("+(16–19)%"); parse the top of the range.
        ParseResult r = parseModLine(resolveRanges(line.text));
        Tally& t = byCategory[line.category];
        ++t.total;
        if (!r.ok) {
            ++t.failed;
            Gap& g = gaps[shapeOf(line.text)];
            if (g.count++ == 0) {
                g.example = line.text;
                g.source = line.source;
                g.error = r.error;
            }
            g.categories.insert(line.category);
        } else if (r.inert) {
            ++t.inert;
        } else if (std::any_of(r.mods.begin(), r.mods.end(), [](const Mod& m) { return isModelledStat(m.stat); })) {
            ++t.effect;
        } else {
            ++t.unused;
            for (const Mod& m : r.mods) ++unusedStats[m.stat];
        }
    }

    std::vector<std::pair<std::string, Gap>> ranked(gaps.begin(), gaps.end());
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.second.count > b.second.count; });

    std::ofstream md(argv[2]);
    Tally all;
    md << "# Parser coverage report\n\n"
       << "Generated by `tools/coverage` from the scraped tlidb data in `data/json`. "
          "\"Modelled\" lines change the DPS calculation; \"parsed, not modelled\" lines are understood but feed a "
          "mechanic the calculator does not use yet; \"no DPS effect\" lines are recognised as defensive or descriptive; "
          "\"unsupported\" lines need a new parser pattern or mechanic.\n\n"
       << "| Source | Lines | Modelled | Parsed, not modelled | No DPS effect | Unsupported | Recognised |\n|---|---:|---:|---:|---:|---:|---:|\n";
    for (const auto& [cat, t] : byCategory) {
        md << "| " << cat << " | " << t.total << " | " << t.effect << " | " << t.unused << " | " << t.inert << " | " << t.failed << " | "
           << (t.total ? 100 * (t.total - t.failed) / t.total : 0) << "% |\n";
        all.total += t.total;
        all.effect += t.effect;
        all.unused += t.unused;
        all.inert += t.inert;
        all.failed += t.failed;
    }
    md << "| **Total** | " << all.total << " | " << all.effect << " | " << all.unused << " | " << all.inert << " | " << all.failed << " | **"
       << (all.total ? 100 * (all.total - all.failed) / all.total : 0) << "%** |\n\n";

    md << "## Parsed but not modelled yet (by stat)\n\n| Stat | Lines |\n|---|---:|\n";
    std::vector<std::pair<std::string, int>> unusedRanked(unusedStats.begin(), unusedStats.end());
    std::sort(unusedRanked.begin(), unusedRanked.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    for (const auto& [stat, n] : unusedRanked) md << "| " << stat << " | " << n << " |\n";
    md << "\n";

    md << "## Unsupported wordings, most common first\n\n"
       << ranked.size() << " distinct wordings (numbers replaced by `#`).\n\n"
       << "| # | Lines | Wording | Example (source) | Where |\n|---:|---:|---|---|---|\n";
    int rank = 0;
    for (const auto& [shape, g] : ranked) {
        std::string where;
        for (const auto& c : g.categories) where += (where.empty() ? "" : ", ") + c;
        auto esc = [](std::string s) {
            for (std::size_t p = 0; (p = s.find('|', p)) != std::string::npos; p += 2) s.replace(p, 1, "\\|");
            return s;
        };
        md << "| " << ++rank << " | " << g.count << " | `" << esc(shape) << "` | " << esc(g.example) << " (" << esc(g.source)
           << ") | " << where << " |\n";
    }
    std::cout << "lines " << all.total << ", modelled " << all.effect << ", parsed not modelled " << all.unused << ", no DPS effect " << all.inert << ", unsupported "
              << all.failed << " (" << ranked.size() << " wordings) -> " << argv[2] << "\n";
    return 0;
}
