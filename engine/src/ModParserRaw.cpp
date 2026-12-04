// parseRawLine(): lines read whole as written (normalized), before preprocess() parts sentences and drops "(s)":
// Iris's Nourishment and Vigilant Breeze, Shamed / Ruinous Star / Heart of the Storm, and the rulings of
// 2026-11-05 and 2026-11-06, each line by its card.

#include "ModParserInternal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <functional>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace tob::parser {

namespace {

// Iris's Vigilant Breeze lines, matched whole (before preprocess() parts sentences and drops "(s)").
const std::vector<Rule>& vigilantRules() {
    static const std::vector<Rule> rules = [] {
        std::vector<Rule> r;
        // Iris's Vigilant Breeze (owner, 2026-11-07; SkillDps works out the Life loop and Breeze stacks). The Merged Magus' Life,
        // Breeze and its caps; "[Soft Storm]" and "[Blowing Breeze]" are Memory Revival affixes.
        auto vigilant = [](const char* stat, int group = 0) {
            return [=](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                Mod mod = make(stat, ModType::Base, m.size() > 1 && m[1].matched ? std::stod(m[1].str()) : 1.0);
                mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                if (group > 0) {
                    Mod second = mod;
                    second.stat = std::string(stat) + "Cap";
                    second.value = std::stod(m[group].str());
                    out.push_back(mod);
                    out.push_back(second);
                    return true;
                }
                out.push_back(mod);
                return true;
            };
        };
        r.push_back(Rule{re(R"(^merges with spirit magi after casting the trait skill, entering the vigilant state\. merged spirit magi gain (\d+) stack\(s\) of breeze\. casting the trait skill again will remove the vigilant state$)"),
                         vigilant("VigilantBreeze")});
        r.push_back(Rule{re(R"(^during vigilant, merged spirit magi consume ([\d.]+)% of max life per second when not reconjuring$)"), vigilant("VigilantDrain")});
        r.push_back(Rule{re(R"(^while in the vigilant state, merged spirit magi gain (\d+) stack of breeze every 1 ?s when not reconjuring, up to (\d+) stack\(s\)$)"),
                         vigilant("BreezeGain", 2)});
        r.push_back(Rule{re(R"(^when reconjuring or not merged, spirit magi lose (\d+) stack\(s\) of breeze every 1 ?s$)"), vigilant("BreezeLoss")});
        r.push_back(Rule{re(R"(^\+?([\d.]+) growth for every stack of breeze$)"), [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("MagusGrowth", ModType::Base, std::stod(m[1].str()));
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             mod.per = PerStat{"breeze stacks", 1.0};
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^the ultimate of merged spirit magi has no cooldown$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("MergedUltimateNoCooldown", ModType::Base, 1.0);
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^every time a merged spirit magus casts its ultimate, it consumes ([\d.]+)% of max life and gains (\d+) stack\(s\) of breeze$)"),
                         [vigilant](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             if (!vigilant("UltimateLifeCost")(m, out, err)) return false;
                             Mod gain = out.back();
                             gain.stat = "UltimateBreeze";
                             gain.value = std::stod(m[2].str());
                             out.push_back(gain);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^whenever a merged spirit magus casts an enhanced skill, restores ([\d.]+)% of max life and \+1 to max breeze stacks\. interval: ([\d.]+) ?s$)"),
                         [vigilant](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             if (!vigilant("WhisperLife")(m, out, err)) return false;
                             Mod every = out.back();
                             every.stat = "WhisperInterval";
                             every.value = std::stod(m[2].str());
                             out.push_back(every);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^up to \+(\d+) to max breeze stacks, lasting until reconjuring$)"), vigilant("WhisperCap")});
        r.push_back(Rule{re(R"(^while in the vigilant state, all spirit magi are considered merged spirit magi$)"), vigilant("AllMerged")});
        r.push_back(Rule{re(R"(^while in the vigilant state, for every spirit magus there is, \+?([\d.]+)% additional damage \(multiplies\) for merged spirit magi\. \+?([\d.]+)% to the amount of max life they consume per second when not reconjuring$)"),
                         [vigilant](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             if (!vigilant("MergedDamagePerMagus")(m, out, err)) return false;
                             Mod drain = out.back();
                             drain.stat = "VigilantDrain";
                             drain.value = std::stod(m[2].str());
                             out.push_back(drain);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+1 to the max breeze stacks for every ([\d.]+)% max life consumed by merged spirit magi, up to \+(\d+)$)"), vigilant("WarmestPer", 2)});
        r.push_back(Rule{re(R"(^iris is not affected by origin of spirit magus effects, and all basic origin of spirit magus effects will be applied to all spirit magi$)"),
                         vigilant("MergingStream")});
        r.push_back(Rule{re(R"(^for every (\d+) growth a spirit magus has, it \+?([\d.]+)% additional origin of spirit magus effect received$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("OriginEffect", ModType::Additional, std::stod(m[2].str()));
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             mod.per = PerStat{"spirit magus growth", std::stod(m[1].str())};
                             mod.per->exact = true;
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(?:\[soft storm\] )?while in vigilant, for every (\d+) use\(s\) of enhanced skills by spirit magi, triggers the ultimate$)"), vigilant("SoftStormEvery")});
        r.push_back(Rule{re(R"(^spirit magi cannot use the ultimate\. ([+-]?[\d.]+)% additional ultimate damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod no = make("MagiCannotUseUltimate", ModType::Base, 1.0);
                             no.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             out.push_back(no);
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | bit(SkillTag::Ultimate);
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^spirit magi cannot use the ultimate$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("MagiCannotUseUltimate", ModType::Base, 1.0);
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional ultimate damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | bit(SkillTag::Ultimate);
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(?:\[blowing breeze\] )?while in vigilant, for every (\d+) use\(s\) of the ultimate by spirit magi, \+1 to max breeze stacks, up to (\d+) stacks, lasting until reconjuring$)"),
                         vigilant("BlowingPer", 2)});
        r.push_back(Rule{re(R"(^while reconjuring, spirit magi regenerate \(?(?:[\d.]+–)?([\d.]+)\)?% life per second$)"), vigilant("ReconjuringRegen")});
        // "+81% Spirit Magus Ultimate Damage and Ailment Damage dealt by Ultimate" (God of Machines), and its "additional" and Enhanced
        // Skill forms: the Magi's Ultimates or Enhanced Skills. Scale of Original Sin's "when any two of Strength, Dexterity, and
        // Intelligence are equal": your attributes ("two attributes equal").
        r.push_back(Rule{re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% (additional )?spirit magus (ultimate|enhanced skill) damage and ailment damage dealt by (?:ultimate|enhanced skills)( when any two of strength, dexterity,? and intelligence are equal)?\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) |
                                                 bit(m[3].str() == "ultimate" ? SkillTag::Ultimate : SkillTag::EnhancedSkill);
                             if (m[4].matched) mod.conditions.push_back(Condition{"", false, "two attributes equal", 1.0});
                             out.push_back(mod);
                             return true;
                         }});
        // Source (Alchemist core): "Spirit Magi +30% additional Empower Skill Effect": the Magi's Empower Skills' buffs (owner,
        // 2026-11-07: Gold Rush's Euphoria x1.40 in his clip, 30% x 1.3).
        r.push_back(Rule{re(R"(^spirit magi \+?([\d.]+)% (additional )?empower skill effect$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("EmpowerEffect", m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             out.push_back(mod);
                             return true;
                         }});
        // Savage Growth (owner, 2026-11-07): each Magus counts its own 8 uses (an Ultimate too); the buff's Growth falls over its 5 s.
        r.push_back(Rule{re(R"(^gains a buff when minions summoned by the supported skill cast skills (\d+) time\(s\)\. lasts ([\d.]+) ?s\. you will not receive another buff while the buff is active$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod uses = make("SavageGrowthUses", ModType::Base, std::stod(m[1].str()));
                             uses.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             Mod lasts = uses;
                             lasts.stat = "SavageGrowthSeconds";
                             lasts.value = std::stod(m[2].str());
                             out.push_back(uses);
                             out.push_back(lasts);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^while a buff is active, spirit magi \+([\d.]+) initial growth\. the buff will reduce to \+([\d.]+) in ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod from = make("SavageGrowthFrom", ModType::Base, std::stod(m[1].str()));
                             from.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             Mod to = from;
                             to.stat = "SavageGrowthTo";
                             to.value = std::stod(m[2].str());
                             out.push_back(from);
                             out.push_back(to);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^([\d.]+)% of the bonus and additional bonus to life regeneration speed and life regeneration per second is also applied to merged spirit magi$)"),
                         vigilant("NurturingRegenShare")});
        // Life regeneration (owner, 2026-11-07): read for a Spirit Magus' Life loop (Vigilant); yours reaches a Merged Magus only
        // through Nurturing Breeze, auras and Minion lines reach every Magus. No DPS effect of its own.
        auto regen = [](const char* stat, ModType type, bool minion) {
            return [=](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                const double sign = m.size() > 2 && m[1].matched && m[1].str() == "-" ? -1.0 : 1.0;
                Mod mod = make(stat, type, sign * std::stod(m[m.size() - 1].str()));
                if (minion) mod.requiredTags |= bit(SkillTag::Minion);
                out.push_back(mod);
                return true;
            };
        };
        r.push_back(Rule{re(R"(^regenerates \(?(?:[\d.]+–)?([\d.]+)\)?% (?:of )?(?:max )?life per second$)"), regen("LifeRegenPct", ModType::Base, false)});
        r.push_back(Rule{re(R"(^regenerates \(?(?:[\d.]+–)?([\d.]+)\)? life per second$)"), regen("LifeRegenFlat", ModType::Base, false)});
        r.push_back(Rule{re(R"(^\+\(?(?:[\d.]+–)?([\d.]+)\)? life regeneration per second\.?$)"), regen("LifeRegenFlat", ModType::Base, false)});
        r.push_back(Rule{re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% minion life regeneration per second$)"), regen("LifeRegenPct", ModType::Base, true)});
        r.push_back(Rule{re(R"(^([+-])\(?(?:-?[\d.]+–)?-?([\d.]+)\)?% life regeneration speed$)"), regen("LifeRegenSpeed", ModType::Increased, false)});
        r.push_back(Rule{re(R"(^([+-])\(?(?:[\d.]+–)?([\d.]+)\)?% additional life regeneration speed$)"), regen("LifeRegenSpeed", ModType::Additional, false)});
        r.push_back(Rule{re(R"(^([+-])\(?(?:[\d.]+–)?([\d.]+)\)?% minion life regeneration speed$)"), regen("LifeRegenSpeed", ModType::Increased, true)});
        // Per stack of Tenacity Blessing owned (owner asked, 2026-11-09): the stacks the calculation works out.
        auto perTenacity = [](const char* stat) {
            return [=](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                const double sign = m.size() > 2 && m[1].matched && m[1].str() == "-" ? -1.0 : 1.0;
                Mod mod = make(stat, stat == std::string("LifeRegenSpeed") ? ModType::Increased : ModType::Base, sign * std::stod(m[m.size() - 1].str()));
                mod.per = PerStat{.var = "tenacity blessing", .per = 1.0};
                out.push_back(mod);
                return true;
            };
        };
        r.push_back(Rule{re(R"(^([+-])\(?(?:[\d.]+–)?([\d.]+)\)?% life regeneration speed per stack of tenacity blessing owned(?:\(max active divinity: \d+\))?$)"), perTenacity("LifeRegenSpeed")});
        r.push_back(Rule{re(R"(^regenerates? \(?(?:[\d.]+–)?([\d.]+)\)? life per second per stack of tenacity blessing owned(?:\(max active divinity: \d+\))?$)"), perTenacity("LifeRegenFlat")});
        // A follower skill's buff on you and nearby allies: up the whole time, as the follower's other "for N s when this
        // skill is used" buffs (Hasten).
        r.push_back(Rule{re(R"(^([+-])\(?(?:[\d.]+–)?([\d.]+)\)?% life regeneration speed for this unit and nearby allies for [\d.]+ ?s when this skill is used$)"),
                         regen("LifeRegenSpeed", ModType::Increased, false)});
        return r;
    }();
    return rules;
}

// Iris's Vigilant Breeze, and Shamed, Ruinous Star and Heart of the Storm.
TOB_NOINLINE std::optional<ParseResult> rawHeroLines(const std::string& whole, std::smatch& nm, const std::string& source, ParseResult& result) {
    static const std::vector<Rule> thea = [] {
        std::vector<Rule> r;
        addTheaRawRules(r);
        addRosaRawRules(r);
        return r;
    }();
    for (const Rule& rule : thea)
        if (rxMatch(whole, nm, rule.pattern)) {
            result.ok = rule.build(nm, result.mods, result.error);
            for (Mod& mod : result.mods) mod.source = std::string(source);
            return result;
        }
    for (const Rule& rule : vigilantRules())
        if (rxMatch(whole, nm, rule.pattern)) {
            result.ok = rule.build(nm, result.mods, result.error);
            for (Mod& mod : result.mods) mod.source = std::string(source);
            return result;
        }
    // Shamed, Ruinous Star and Heart of the Storm (owner, 2026-11-05): SkillDps works out each from the casts a second.
    static const Re kMomentum = re(
        R"(^(?:\[momentum\] )?\+?([\d.]+)% additional attack damage for the next main skill every ([\d.]+) ?s\. refreshes the interval on defeat\.?$)");
    // Ronin: "Every 1 s, +10% additional Melee Damage for the next Main Skill used": the same, for Melee skills (owner,
    // 2026-12-04: the bonus reaches one use per interval).
    static const Re kNextMainEvery = re(R"(^every ([\d.]+) ?s, \+?([\d.]+)% additional (melee|attack|spell) damage for the next main skill used$)");
    if (rxMatch(whole, nm, kNextMainEvery)) {
        Mod mod = make("MomentumDamage", ModType::Base, std::stod(nm[2].str()));
        mod.group = nm[1].str();
        mod.requiredTags = nm[3].str() == "melee" ? bit(SkillTag::Melee) : nm[3].str() == "spell" ? bit(SkillTag::Spell) : bit(SkillTag::Attack);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (rxMatch(whole, nm, kMomentum)) {
        Mod mod = make("MomentumDamage", ModType::Base, std::stod(nm[1].str()));
        mod.group = nm[2].str();
        mod.requiredTags = bit(SkillTag::Attack);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    static const Re kObliterate = re(R"(^every ([\d.]+) ?s, your next non-channeled main skill is enhanced by obliterate$)");
    static const Re kWindfield = re(R"(^automatically generates a windfield centered on yourself for ([\d.]+) ?s\. cooldown: ?([\d.]+) ?s$)");
    static const Re kStormEffect = re(R"(^for each attack horizontal projectile skill used recently, \+?([\d.]+)% storm effect\. stacks up to (\d+) times?(?:\(s\))?$)");
    static const Re kDeteriorationTicks = re(
        R"(^deterioration no longer deals true damage when it expires\. instead, it deals true damage once every ([\d.]+) ?s while it lasts\. the damage gains a ([\d.]+)% additional damage increment each time, up to (\d+) times?(?:\(s\))?$)");
    static const Re kNeedsObliterate = re(R"(^skills not enhanced by obliterate cannot inflict deterioration$)");
    static const Re kGainStorm = re(R"(^you gain storm while inside the windfield$)");
    if (rxMatch(whole, nm, kObliterate)) {
        Mod mod = make("ObliterateInterval", ModType::Base, std::stod(nm[1].str()));
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (rxMatch(whole, nm, kWindfield) || rxMatch(whole, nm, kStormEffect)) {
        const bool windfield = whole.find("windfield") != std::string::npos;
        Mod mod = make(windfield ? "WindfieldDuration" : "StormEffectPerUse", ModType::Base, std::stod(nm[1].str()));
        mod.group = nm[2].str();
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (rxMatch(whole, nm, kDeteriorationTicks)) {
        Mod mod = make("DeteriorationTicks", ModType::Base, std::stod(nm[2].str()));
        mod.group = nm[1].str() + "|" + nm[3].str();
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    const bool needsObliterate = rxMatch(whole, nm, kNeedsObliterate);
    if (needsObliterate || rxMatch(whole, nm, kGainStorm)) {
        Mod mod = make(needsObliterate ? "DeteriorationNeedsObliterate" : "StormSource", ModType::Flag, 1.0);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    return std::nullopt;
}

// The rulings of 2026-11-06, Beam Length to Banishment: Provision.
TOB_NOINLINE std::optional<ParseResult> rawRulingLines(const std::string& whole, std::smatch& nm, const std::string& source, ParseResult& result) {
    // Rulings of 2026-11-06 (owner), each line by its card; SkillDps and Build.cpp work out the ones with a stat of their own.
    auto single = [&](Mod mod) {
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    };
    auto passOver = [&]() {
        result.ok = true;
        result.inert = true;
        return result;
    };
    // Rat King's Escape Show: the dummy does not attack, so 0 stacks unless Config "evasions in the last 10 s" sets them.
    static const Re kEvasions = re(R"(^for every 1 evasions?(?:\(s\))? in the last 10 ?s, \+?([\d.]+)% additional damage \(multiplies\)\. stacks up to (\d+) times?(?:\(s\))?$)");
    if (rxMatch(whole, nm, kEvasions)) {
        Mod mod = make("Damage", ModType::Additional, std::stod(nm[1].str()));
        mod.per = PerStat{.var = "evasions in the last 10 s", .per = 1.0, .multiplies = true, .maxSteps = std::stod(nm[2].str())};
        return single(std::move(mod));
    }
    // Quantum Convergence: the Life its own line consumes counts as lost, and the damage is the troops'.
    static const Re kTroopConsume = re(R"(^consumes ([\d.]+)% of current life when synthetic troop minions use skills$)");
    if (rxMatch(whole, nm, kTroopConsume)) return single(make("TroopLifeConsume", ModType::Base, std::stod(nm[1].str())));
    static const Re kTroopLost = re(R"(^for every 5% life lost by a synthetic troop minion in the last second, \+?([\d.]+)% additional damage\. stacks up to (\d+) times?(?:\(s\))?$)");
    if (rxMatch(whole, nm, kTroopLost)) {
        Mod mod = make("Damage", ModType::Additional, std::stod(nm[1].str()));
        mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SyntheticTroop);
        mod.per = PerStat{.var = "troop life lost", .per = 5.0, .maxSteps = std::stod(nm[2].str()), .exact = true};
        return single(std::move(mod));
    }
    // Awakening Skull: from the Life consumed recently, the skill's costs included (SkillDps).
    static const Re kLifeConsumed = re(R"(^\+?([\d.]+)% armor dmg mitigation penetration for attack skills if you have consumed more than ([\d.]+)% of max life recently$)");
    if (rxMatch(whole, nm, kLifeConsumed)) {
        Mod mod = make("ArmorPenetration", ModType::Base, std::stod(nm[1].str()));
        mod.requiredTags = bit(SkillTag::Attack);
        mod.conditions.push_back({"", false, "life consumed recently", std::stod(nm[2].str()) + 1e-6});
        return single(std::move(mod));
    }
    static const Re kLifeCost = re(R"(^(?:\[arcane\] )?converts 100% of mana cost to life cost$)");
    if (rxMatch(whole, nm, kLifeCost)) return single(make("ManaCostToLife", ModType::Flag, 1.0));
    static const Re kSkillCostShare = re(R"(^([+-]?[\d.]+)% (additional )?skill cost$)");
    if (rxMatch(whole, nm, kSkillCostShare))
        return single(make("SkillCost", nm[2].matched ? ModType::Additional : ModType::Increased, std::stod(nm[1].str())));
    static const Re kSkillCostFlat = re(R"(^([+-]?[\d.]+) skill cost$)");
    if (rxMatch(whole, nm, kSkillCostFlat)) return single(make("SkillCost", ModType::Base, std::stod(nm[1].str())));
    // Cover the Sun: the Blessing is on the enemy, which a Curse keeps at its max stacks. ASSUMED: each stack has the cut,
    // and the enemy's Max Fire Resistance is not reached. Config "tenacity blessing on enemy" sets the stacks.
    static const Re kEnemyTenacity = re(R"(^tenacity blessing applied gains an additional effect: -([\d.]+)% fire resistance, -[\d.]+% max fire resistance$)");
    if (rxMatch(whole, nm, kEnemyTenacity)) {
        Mod mod = make("Penetration", ModType::Base, std::stod(nm[1].str()));
        mod.damageTypes = bit(DamageType::Fire);
        mod.group = kEnemyDebuffGroup;
        mod.conditions.push_back({"cursed"});
        mod.per = PerStat{.var = "tenacity blessing on enemy"};
        return single(std::move(mod));
    }
    // Grasp of Truth: enemies within reach gain it, by Config "metres from the dummy" (in reach unless set).
    static const Re kEnemyGains = re(R"(^\+?([\d.]+)% elemental resistance for enemies within ([\d.]+) ?m$)");
    if (rxMatch(whole, nm, kEnemyGains)) {
        Mod mod = make("Penetration", ModType::Base, -std::stod(nm[1].str()));
        mod.damageTypes = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
        mod.group = kEnemyDebuffGroup;
        mod.conditions.push_back({"", true, "metres from the dummy", std::stod(nm[2].str()) + 1e-6});
        return single(std::move(mod));
    }
    // Warden's Breastpin: X% of your totals on top of the minions' own; a restriction removes what it names.
    static const Re kCritShare = re(R"(^([\d.]+)% of critical strike rating and critical strike damage are also applied to minions$)");
    if (rxMatch(whole, nm, kCritShare)) return single(make("MinionCritShare", ModType::Base, std::stod(nm[1].str())));
    static const Re kMinionsOnly = re(R"(^your minions can only deal (physical|elemental|erosion) damage$)");
    if (rxMatch(whole, nm, kMinionsOnly)) {
        Mod mod = make("MinionOnlyDealDamage", ModType::Flag, 1.0);
        mod.group = nm[1].str();
        mod.requiredTags = bit(SkillTag::Minion);
        return single(std::move(mod));
    }
    // Fiend Crown: only the Critical Strikes themselves are Lucky.
    if (whole == "minions gain lucky upon a critical strike") {
        Mod mod = make("MinionLuckyOnCrit", ModType::Flag, 1.0);
        mod.requiredTags = bit(SkillTag::Minion);
        return single(std::move(mod));
    }
    // Call of Souls: at its cap on the dummy.
    static const Re kCritGrowth = re(R"(^gains [\d.]+ growth for [\d.]+ ?s when minions land a critical strike, up to ([\d.]+)\.?$)");
    if (rxMatch(whole, nm, kCritGrowth)) return single(make("MagusGrowth", ModType::Base, std::stod(nm[1].str())));
    // Evil Heart Armor: cuts the "Adds X - Y Base Ailment Damage" lines, not the share of added Flat Damage beside it.
    static const Re kBaseAilmentCut = re(R"(^adds -([\d.]+)% additional base ailment damage$)");
    if (rxMatch(whole, nm, kBaseAilmentCut)) return single(make("AilmentBaseMore", ModType::Additional, -std::stod(nm[1].str())));
    // Steel Stagnation: replaces every other Restoration Speed line.
    static const Re kRestoreSet = re(R"(^demolisher charge's restoration speed is set to ([\d.]+)% of the default value$)");
    if (rxMatch(whole, nm, kRestoreSet)) return single(make("DemolisherRestoreFixed", ModType::Base, std::stod(nm[1].str())));
    // Combo Lightning (tlidb hover): "Reduces enemy Lightning Resistance by 10% on hit for 8s, dealing minor damage". ASSUMED:
    // an attacking build keeps it up, it does not stack, and its minor damage is not counted (a gear trigger).
    static const Re kComboLightning = re(R"(^[\d.]+% for attacks chance to trigger combo lightning$)");
    if (rxMatch(whole, nm, kComboLightning)) {
        Mod mod = make("Penetration", ModType::Base, 10.0);
        mod.damageTypes = bit(DamageType::Lightning);
        mod.group = kEnemyDebuffGroup;
        mod.requiredTags = bit(SkillTag::Attack);
        return single(std::move(mod));
    }
    // Solid River: automates Spell Burst, which the engine already has used as it charges.
    static const Re kBurstAutomation = re(R"(^when burst charge recovery speed is at least .* triggers the main skill .*$)");
    if (rxMatch(whole, nm, kBurstAutomation)) return passOver();
    // Hekate's Vision: the enemy carries at most this many Curses.
    static const Re kCurseCap = re(R"(^you can only cast ([\d.]+) curses?$)");
    if (rxMatch(whole, nm, kCurseCap)) return single(make("CurseCap", ModType::Base, std::stod(nm[1].str())));
    // Mad Doctor's Silver-Plated Lung: averaged over the Defensive Skill's cooldown (Build.cpp).
    static const Re kFallingEffect = re(R"(^when casting a defensive skill, \+?([\d.]+)% empower skill effect and elixir skill effect\. the effect gradually falls off to 0 within ([\d.]+) ?s$)");
    if (rxMatch(whole, nm, kFallingEffect)) {
        Mod mod = make("DefensiveCastEffect", ModType::Base, std::stod(nm[1].str()));
        mod.group = nm[2].str();
        return single(std::move(mod));
    }
    // Illusory Chimera: the buffs under this header share the time (Build.cpp addLines).
    static const Re kByTurns = re(R"(^gains the following buffs by turns\. each buff lasts for [\d.]+ ?s:.*$)");
    if (rxMatch(whole, nm, kByTurns)) return passOver();
    if (whole == "damage dealt is guaranteed to inflict wilt while an elixir skill is active")
        return parseUncached("100% chance to inflict Wilt while an Elixir Skill is active", source);
    if (whole == "lightning damage has luck effect against ignited enemies") {
        Mod mod = make("LuckyDamage", ModType::Flag, 1.0);
        mod.damageTypes = bit(DamageType::Lightning);
        mod.conditions.push_back({"ignited"});
        return single(std::move(mod));
    }
    // Kragol's Roar: each different Warcry in the build counts, as it is cast within the 8 s.
    static const Re kWarcryMinimum = re(R"(^for each different warcry cast, \+?(\d+) to the minimum number of enemies affected by warcry for [\d.]+ ?s$)");
    if (rxMatch(whole, nm, kWarcryMinimum)) {
        Mod mod = make("WarcryMinEnemies", ModType::Base, std::stod(nm[1].str()));
        mod.per = PerStat{.var = "different warcries cast"};
        return single(std::move(mod));
    }
    // Torturer's Touch: a Reap takes this much Affliction away, which has to build up again (addAilments).
    static const Re kReapRemoves = re(R"(^reaping removes (?:enemy's affliction|([\d.]+)% affliction from enemies)$)");
    if (rxMatch(whole, nm, kReapRemoves))
        return single(make("ReapRemovesAffliction", ModType::Base, nm[1].matched ? std::stod(nm[1].str()) : 100.0));
    // Fire Lord's Pyric Stride: "Stacks up to 200% time(s)" caps the bonus.
    static const Re kResistTerra = re(R"(^(\+?[\d.]+% terra charge recovery speed) for every \+?([\d.]+)% fire resistance\. stacks up to ([\d.]+)% times?(?:\(s\))?$)");
    if (rxMatch(whole, nm, kResistTerra)) {
        ParseResult recovery = parseUncached(nm[1].str(), source);
        for (Mod& mod : recovery.mods)
            mod.per = PerStat{.var = "fire resistance", .per = std::stod(nm[2].str()), .limit = std::stod(nm[3].str()), .exact = true};
        return recovery;
    }
    // Iron and Bloom (owner, 2026-11-07): a proc gives that attack the damage of the chain's last strike (SkillDps).
    static const Re kCommandProc = re(R"(^whenever you have 1 command, \+?([\d.]+)% chance for that attack of synthetic troop minions to deal damage equal to the max multistrike count$)");
    if (rxMatch(whole, nm, kCommandProc)) {
        Mod mod = make("MaxMultistrikeProc", ModType::Base, std::stod(nm[1].str()));
        mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SyntheticTroop);
        mod.per = PerStat{.var = "command"};
        return single(std::move(mod));
    }
    static const Re kGrowthProc = re(R"(^\+?([\d.]+)% chance for this attack to deal damage equal to the max multistrike count for every (\d+) growth that spirit magi have$)");
    if (rxMatch(whole, nm, kGrowthProc)) {
        Mod mod = make("MaxMultistrikeProc", ModType::Base, std::stod(nm[1].str()));
        mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
        mod.per = PerStat{.var = "spirit magus growth", .per = std::stod(nm[2].str())};
        return single(std::move(mod));
    }
    // Beam Length (owner, 2026-11-07): only Lightning Beam's and the troops' beams read it, as Skill Area.
    static const Re kBeamLength = re(R"(^([+-]?[\d.]+)% (additional )?beam length(?: for the supported beam skill)?$)");
    if (rxMatch(whole, nm, kBeamLength))
        return single(make("BeamLength", nm[2].matched ? ModType::Additional : ModType::Increased, std::stod(nm[1].str())));
    static const Re kBeamToArea = re(R"(^([\d.]+)% of the bonuses and additional bonuses for the skill's beam length is also applied to the skill's skill area$)");
    if (rxMatch(whole, nm, kBeamToArea)) return single(make("BeamLengthToArea", ModType::Base, std::stod(nm[1].str())));
    // Shadow Dance: the Wilt is on you and hurts you (owner, 2026-11-06).
    static const Re kWiltOnYou = re(R"(^gains 1 stack of wilt with \d+ base damage every [\d.]+ ?s when there is an elite in proximity$)");
    if (rxMatch(whole, nm, kWiltOnYou)) return passOver();
    // Wind Chasers: the skill Aim's duration (owner, 2026-11-06).
    static const Re kAimDuration = re(R"(^\+?([\d.]+)% aiming skill duration\.?$)");
    if (rxMatch(whole, nm, kAimDuration)) {
        Mod mod = make("SkillEffectDuration", ModType::Increased, std::stod(nm[1].str()));
        mod.skillScope = "Aim";
        return single(std::move(mod));
    }
    // Banishment: Provision (tlidb hover): the Elixir's effects go to the minions (SkillDps elixirEffects).
    if (whole == "non-restorative elixir effects apply to minions instead of yourself") return single(make("ElixirsToMinions", ModType::Flag, 1.0));
    return std::nullopt;
}

// Legendary gear ruled on 2026-11-05 (Golden Touch to Contained Mind), and Iris's Nourishment.
TOB_NOINLINE std::optional<ParseResult> rawLegendaryLines(const std::string& whole, std::smatch& nm, const std::string& source, ParseResult& result) {
    // Golden Touch (owner, 2026-11-05): the Elixir still needs its charges, this only automates it, and the engine already
    // has Elixirs used as they charge.
    static const Re kGoldenTouch = re(R"(^triggers the elixir skill in the second slot when casting a main skill\. interval: ?[\d.]+ ?s$)");
    if (rxMatch(whole, nm, kGoldenTouch)) {
        result.ok = true;
        result.inert = true;
        return result;
    }
    // Hot Night's Embrace (tlidb hover; owner, 2026-11-05): SkillDps works out Ash's share of the time.
    static const Re kAsh = re(R"(^every (\d+) times?(?:\(s\))? a fire skill is cast, gains ash for ([\d.]+) ?s$)");
    if (rxMatch(whole, nm, kAsh)) {
        Mod mod = make("AshEvery", ModType::Base, std::stod(nm[1].str()));
        mod.group = nm[2].str();
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Realm Beyond Reach (tlidb hovers; owner, 2026-11-05): Build.cpp counts the stacks. group = the constellation.
    static const Re kConstellation = re(
        R"(^gains 1 stack of (aquarius|hercules|scutum) for each corrosion affix on equipped legendary gear\. gains \1 flash when having at least (\d+) stacks?(?:\(s\))? of \1$)");
    if (rxMatch(whole, nm, kConstellation)) {
        Mod mod = make("Constellation", ModType::Base, std::stod(nm[2].str()));
        mod.group = nm[1].str();
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Crimson Gash and Heart of Animitta (owner, 2026-11-05): SkillDps works out each over the casts.
    static const Re kGash = re(R"(^when consuming terra charge, gains (\d+) stacks?(?:\(s\))? of gash for every (\d+) stacks?(?:\(s\))? of terra charge consumed$)");
    if (rxMatch(whole, nm, kGash)) {
        Mod mod = make("GashPerTerraCharge", ModType::Base, std::stod(nm[1].str()));
        mod.group = nm[2].str();
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    static const Re kFinisherPoints = re(R"(^gains (\d+) combo points?(?:\(s\))? on critical strike from combo finishers\..*$)");
    if (rxMatch(whole, nm, kFinisherPoints)) {
        Mod mod = make("ComboPointOnFinisherCrit", ModType::Base, std::stod(nm[1].str()));
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Legendary Soldier Spectacles (tlidb hovers; owner, 2026-11-05): Build.cpp adds Notoriety and Renown. Giantism is only size.
    static const Re kArena = re(R"(^creates an arena after using a mobility skill\. interval: ?[\d.]+ ?s$)");
    static const Re kRenown = re(R"(^gains 1 stack of renown every [\d.]+ ?s while inside the arena\. renown lasts for [\d.]+ ?s$)");
    static const Re kRenownArmor = re(R"(^ignores enemy armor when you have at least (\d+) stacks?(?:\(s\))? of renown$)");
    // Ralph's Dreadcrest (tlidb hover; owner, 2026-11-05): SkillDps works out Laceration.
    static const Re kLaceration = re(R"(^gains 1 stack of laceration when inflicting trauma$)");
    static const Re kLacerationEffect = re(R"(^\+?([\d.]+)% laceration effect for each stack of trauma$)");
    if (whole == "enemies with notoriety have giantism") {
        result.ok = true;
        result.inert = true;
        return result;
    }
    const bool arena = rxMatch(whole, nm, kArena), renown = !arena && rxMatch(whole, nm, kRenown);
    if (arena || renown || rxMatch(whole, nm, kLaceration)) {
        Mod mod = make(arena ? "ArenaSource" : renown ? "RenownSource" : "LacerationSource", ModType::Flag, 1.0);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (rxMatch(whole, nm, kRenownArmor)) {
        Mod mod = make("IgnoreEnemyArmor", ModType::Flag, 1.0);
        mod.conditions.push_back({"", false, "renown stacks", std::stod(nm[1].str())});
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (rxMatch(whole, nm, kLacerationEffect)) {
        Mod mod = make("LacerationEffectPerTrauma", ModType::Base, std::stod(nm[1].str()));
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Supreme Throne (tlidb hover): Throne is +1% additional Channeled Skill Damage per stack. ASSUMED: at max on the dummy.
    static const Re kThrone = re(R"(^gains \d+ (?:stacks? of )?throne (?:at max channeled stacks|every [\d.]+ ?s when channeling), up to (\d+) stacks$)");
    if (rxMatch(whole, nm, kThrone)) {
        Mod mod = make("Damage", ModType::Additional, std::stod(nm[1].str()));
        mod.requiredTags = bit(SkillTag::Channeled);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Frozen Will: like the other gear triggers, Shattering's own damage is not counted (owner, 2026-11-03).
    static const Re kShattering = re(R"(^hitting a frostbitten enemy triggers shattering\. interval: ?[\d.]+ ?s$)");
    if (rxMatch(whole, nm, kShattering)) {
        result.ok = true;
        result.inert = true;
        return result;
    }
    // Cover the Sun's Hatred of the Last Dragon (keystones.json): Ordrak's attack does negligible damage (owner,
    // 2026-12-04), so it is not counted.
    static const Re kOrdrak = re(R"(^when dealing damage to an enemy target that has tenacity blessing, there is a [\d.]+% chance to trigger ordrak's attack\. interval: ?[\d.]+ ?s(?:\. enemies hit are dyed gold)?$)");
    if (rxMatch(whole, nm, kOrdrak)) {
        result.ok = true;
        result.inert = true;
        return result;
    }
    // The Three Saints (tlidb hover; owner, 2026-11-05): SkillDps works out the levels, the pick and the forced conversion.
    static const Re kSaintsLevels = re(R"(^cold, lightning,? and fire skill levels no longer provide skill level bonuses\.?$)");
    static const Re kSaintsDamage = re(
        R"(^\+?([\d.]+)% additional spell hit damage of the corresponding element for every 1 cold, lightning,? or fire skill level(?:\(s\))? \(multiplies\)\. stacks up to 9 times?(?:\(s\))?$)");
    static const Re kSaintsPick = re(R"(^when casting a spell, randomly chooses an element and forcibly converts all hit damage to that elemental damage\..*$)");
    static const Re kSaintsResistance = re(R"(^\+1 to corresponding elemental skill level for every ([\d.]+)% effective elemental resistance you have$)");
    const bool saintsLevels = rxMatch(whole, nm, kSaintsLevels), saintsPick = !saintsLevels && rxMatch(whole, nm, kSaintsPick);
    if (saintsLevels || saintsPick) {
        Mod mod = make(saintsLevels ? "ElementalLevelsNoBonus" : "SaintsConversion", ModType::Flag, 1.0);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    const bool saintsDamage = rxMatch(whole, nm, kSaintsDamage);
    if (saintsDamage || rxMatch(whole, nm, kSaintsResistance)) {
        Mod mod = make(saintsDamage ? "SaintsDamage" : "SaintsLevelPerResistance", ModType::Base, std::stod(nm[1].str()));
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Silent Monologue (tlidb hover; owner, 2026-11-05): Extremity's hits deal only their highest or lowest value.
    // ASSUMED: Reap What You Sow's Unlucky Damage is always up, as a Min Damage hit comes well within its 8 s. Piece for
    // the Crown changes Evade only.
    static const Re kExtremity = re(R"(^has extremity when evasion is no less than (\d+)$)");
    static const Re kReap = re(R"(^while having extremity, gains unlucky damage when dealing min damage\. lasts [\d.]+ ?s$)");
    static const Re kCrown = re(R"(^while having extremity, gains lucky evading and -[\d.]+% evade upper limit when dealing max damage\. lasts [\d.]+ ?s$)");
    if (rxMatch(whole, nm, kCrown)) {
        result.ok = true;
        result.inert = true;
        return result;
    }
    const bool extremity = rxMatch(whole, nm, kExtremity);
    if (extremity || rxMatch(whole, nm, kReap)) {
        Mod mod = make(extremity ? "Extremity" : "UnluckyDamage", ModType::Flag, 1.0);
        mod.conditions.push_back({"", false, "evasion", extremity ? std::stod(nm[1].str()) : 100000.0});
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Precise: Rejuvenation (Kismet: Deeproot and gear) only regenerates Life, and counts as an Aura affecting you
    // (owner, 2026-11-05).
    static const Re kRejuvenation = re(R"(^(?:obtain|has) a? ?lv\. \d+ precise: rejuvenation(?: buff| (while standing still))$)");
    if (rxMatch(whole, nm, kRejuvenation)) {
        Mod mod = make("ExtraAura", ModType::Flag, 1.0);
        if (nm[1].matched) mod.conditions.push_back({"standing still while attacking"});
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Magmaskull (owner, 2026-11-05): SkillDps works out when the enemy is at Max Affliction.
    static const Re kMaxAffliction = re(R"(^\+?([\d.]+)% additional hit fire damage to enemies with max affliction$)");
    if (rxMatch(whole, nm, kMaxAffliction)) {
        Mod mod = make("MaxAfflictionHitDamage", ModType::Additional, std::stod(nm[1].str()));
        mod.damageTypes = bit(DamageType::Fire);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Vajra Handguards (owner, 2026-11-05): the Infiltrations add up, +25% each is +75% with all three. Exact: one that
    // is up part of the time counts for that share.
    static const Re kVajra = re(R"(^\+?([\d.]+)% additional combo finisher damage to an enemy for every infiltration effect the enemy has$)");
    if (rxMatch(whole, nm, kVajra)) {
        Mod mod = make("Damage", ModType::Additional, std::stod(nm[1].str()));
        mod.conditions.push_back({"combo finisher"});
        PerStat per;
        per.var = "infiltration effects";
        per.exact = true;
        mod.per = per;
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Contained Mind (owner, 2026-11-05; the same on the cn page): each troop skill summons 1, the map's max unchanged,
    // and the multiplier counts the troops those skills have out. Read whole, before preprocess().
    static const Re kContained = re(
        R"(^the max minion quantity for each synthetic troop skill is 1, but \+?([\d.]+)% additional synthetic troop minion damage for each synthetic troop minion \(multiplies\)$)");
    if (rxMatch(whole, nm, kContained)) {
        Mod one = make("OneMinionPerTroopSkill", ModType::Flag, 1.0);
        Mod mod = make("Damage", ModType::Additional, std::stod(nm[1].str()));
        mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SyntheticTroop);
        PerStat per;
        per.var = "synthetic troop minions";
        per.multiplies = true;
        mod.per = per;
        one.source = mod.source = std::string(source);
        result.mods.push_back(std::move(one));
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Iris's Nourishment: two sentences each, which preprocess() would part (Growing Breeze; SkillDps works out its
    // uptime).
    static const Re kGain = re(R"(^grants (\d+) stack\(s\) of nourishment to all spirit magi when using trait skills\. cooldown: ([\d.]+) ?s$)");
    static const Re kBloomCooldown = re(R"(^when a spirit magus casts the ultimate while having full bloom, \+?([\d.]+)% additional ultimate cooldown recovery speed for every stack of nourishment$)");
    static const Re kUltimateDamage = re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional spirit magus ultimate damage and ailment damage dealt by ultimate\.?$)");
    static const Re kDamage = re(R"(^nourishment: when using a skill, \+?([\d.]+)% additional damage dealt by this skill\. lasts [\d.]+ ?s and stacks up to (\d+) time\(s\)\.?$)");
    const bool bloom = rxMatch(whole, nm, kBloomCooldown);
    if (bloom || rxMatch(whole, nm, kUltimateDamage)) {
        Mod mod = make(bloom ? "FullBloomUltimateCooldown" : "Damage", bloom ? ModType::Base : ModType::Additional, std::stod(nm[1].str()));
        mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | (bloom ? 0 : bit(SkillTag::Ultimate));
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    const bool gain = rxMatch(whole, nm, kGain);
    if (gain || rxMatch(whole, nm, kDamage)) {
        for (int i = 1; i <= 2; ++i) {
            Mod mod = make(i == 1 ? (gain ? "NourishmentGain" : "NourishmentDamage") : (gain ? "NourishmentCooldown" : "NourishmentMaxStacks"),
                           ModType::Base, std::stod(nm[i].str()));
            mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
        }
        result.ok = true;
        return result;
    }
    return std::nullopt;
}

} // namespace

std::optional<ParseResult> parseRawLine(std::string_view line, const std::string& source, ParseResult& result) {
    const std::string whole = normalizeText(std::string(line));
    std::smatch nm;
    if (std::optional<ParseResult> read = rawHeroLines(whole, nm, source, result)) return read;
    if (std::optional<ParseResult> read = rawRulingLines(whole, nm, source, result)) return read;
    return rawLegendaryLines(whole, nm, source, result);
}

} // namespace tob::parser
