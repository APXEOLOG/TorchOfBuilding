// rules(), third part (ModParserLine.cpp tries the parts in order; the first rule that matches wins): ailments and
// damage over time, then Terra, Selena, Shadow Strike and Frost Spike lines, Fervor, Steep Strike and Sweep Slash,
// reaping, added and converted damage, and last the broadest damage lines.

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

// A rule's build for an ailment chance line: Ignite, Wilt or Trauma ("all": each of them).
const auto chance = [](std::string ailment) {
    return [ailment](const std::smatch& m, std::vector<Mod>& out, std::string&) {
        for (const char* a : {"ignite", "wilt", "trauma"}) {
            if (ailment != "all" && ailment != a) continue;
            Mod mod = make("AilmentChance", ModType::Base, std::stod(m[1].str()));
            mod.group = a;
            out.push_back(std::move(mod));
        }
        return true;
    };
};

// Ailments and damage over time, Deterioration, Activation Media, Terra Charge, Selena, Mark and Storm Field.
TOB_NOINLINE void addAilmentAndTerraRules(std::vector<Rule>& r) {
    // --- Ailments and damage over time --------------------------------------------------------
    // Musket: "+15% chance for Attacks to inflict Damaging Ailments": Ignite, Wilt and Trauma chance each, for attack
    // hits only (owner, 2026-12-04).
    r.push_back(Rule{re(std::string("^") + kNum + R"(% chance for attacks to inflict damaging ailments$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         if (!chance("all")(m, out, err)) return false;
                         for (Mod& mod : out) mod.requiredTags = bit(SkillTag::Attack);
                         return true;
                     }});
    // Crossbow: "+12% chance to deal double Trauma Damage"; Shadowdancer: "+12% additional Trauma Damage dealt by
    // Critical Strikes" (CalcContext::ailmentRollFactor).
    r.push_back(Rule{re(std::string("^") + kNum + R"(% chance to deal double (ignite|wilt|trauma) damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AilmentDoubleChance", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional (ignite|wilt|trauma|ailment) damage (?:dealt by|on) critical strikes?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (const char* ailment : {"ignite", "wilt", "trauma"}) {
                             if (m[2].str() != "ailment" && m[2].str() != ailment) continue;
                             Mod mod = make("AilmentDamageOnCrit", ModType::Base, std::stod(m[1].str()));
                             mod.group = ailment;
                             out.push_back(std::move(mod));
                         }
                         return true;
                     }});
    // "Adds 10 - 20 Base Wilt Damage": the ailment's own base damage (group = ailment).
    // "Adds 10 - 10 Base Ailment Damage" (Digits): every damaging ailment, Ignite, Wilt and Trauma (owner, 2026-10-31).
    // Minions' damaging ailments (owner, 2026-11-02: base ailment damage and a chance inflict one, whatever the damage
    // type): "Adds 10 - 10 Base Ailment Damage to Minions", "+6% chance for Minions to inflict Damaging Ailments",
    // "+20% Ignite chance for Minions". SkillDps puts them on the enemy while the build has minions.
    r.push_back(Rule{re(std::string("^adds ") + kNum + " ?- ?" + kNum + R"( base (ignite|wilt|trauma|ailment) damage to minions$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const std::string kind = m[3].str();
                         for (const char* ailment : {"ignite", "wilt", "trauma"}) {
                             if (kind != "ailment" && kind != ailment) continue;
                             Mod mod = make("MinionAilmentBase", ModType::Base, (std::stod(m[1].str()) + std::stod(m[2].str())) / 2.0);
                             mod.group = ailment;
                             out.push_back(std::move(mod));
                         }
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum +
                        R"(% (?:chance for minions to inflict (damaging ailments|ignite|wilt|trauma)|(ignite|wilt|trauma) chance for minions)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const std::string kind = m[2].matched ? m[2].str() : m[3].str();
                         for (const char* ailment : {"ignite", "wilt", "trauma"}) {
                             if (kind != "damaging ailments" && kind != ailment) continue;
                             Mod mod = make("MinionAilmentChance", ModType::Base, std::stod(m[1].str()));
                             mod.group = ailment;
                             out.push_back(std::move(mod));
                         }
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^adds ") + kNum + " ?- ?" + kNum + R"( base (ignite|wilt|trauma|ailment) damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const std::string kind = m[3].str();
                         for (const char* ailment : {"ignite", "wilt", "trauma"}) {
                             if (kind != "ailment" && kind != ailment) continue;
                             Mod lo = make("AilmentBaseMin", ModType::Base, std::stod(m[1].str()));
                             Mod hi = make("AilmentBaseMax", ModType::Base, std::stod(m[2].str()));
                             lo.group = hi.group = ailment;
                             out.push_back(std::move(lo));
                             out.push_back(std::move(hi));
                         }
                         return true;
                     }});
    // "Gains 10% - 20% of the added Flat Damage's value as Base Ignite Damage".
    // Confusion Elemental Belt: "When Strength is greater than Dexterity, gains 25% - 60% of the added Flat Damage's
    // value as Base Trauma Damage" (the attributes as SkillDps works them out). King Lionheart's Ambition: "... Base
    // value as Ailment Damage": all three. The added Flat Damage is the "Adds X-Y" lines before the skill's
    // effectiveness (owner, 2026-11-03, ASSUMED: needs an in-game test).
    r.push_back(Rule{re(std::string(R"(^(?:when (strength|dexterity|intelligence) is greater than (strength|dexterity|intelligence), )?gains )") +
                        kNum + "% ?- ?" + kNum +
                        R"(% of the added flat damage's (?:base )?(?:value as )?(?:base )?(ignite|wilt|trauma|ailment) damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const std::string which = m[5].str();
                         for (const char* ailment : {"ignite", "wilt", "trauma"}) {
                             if (which != "ailment" && which != ailment) continue;
                             Mod lo = make("AilmentFromFlatMin", ModType::Base, std::stod(m[3].str()));
                             Mod hi = make("AilmentFromFlatMax", ModType::Base, std::stod(m[4].str()));
                             lo.group = hi.group = ailment;
                             for (Mod* mod : {&lo, &hi})
                                 if (m[1].matched) mod->conditions.push_back({"", false, m[1].str() + " over " + m[2].str(), 1e-9});
                             out.push_back(std::move(lo));
                             out.push_back(std::move(hi));
                         }
                         return true;
                     }});
    // Chances: "+3% Wilt chance", "+3% chance to inflict Trauma", "+3% chance to Ignite targets",
    // "+10% chance to inflict Damaging Ailments" (all three).
    for (const char* a : {"ignite", "wilt", "trauma"}) {
        r.push_back(Rule{re(std::string("^") + kNum + "% " + a + " chance$"), chance(a)});
        r.push_back(Rule{re(std::string("^") + kNum + "% chance to inflict " + a + "$"), chance(a)});
        r.push_back(Rule{re(std::string("^") + kNum + "% chance to " + a + "$"), chance(a)});   // "+30% chance to Wilt"
    }
    r.push_back(Rule{re(std::string("^") + kNum + "% chance to ignite targets$"), chance("ignite")});
    r.push_back(Rule{re(std::string("^") + kNum + "% chance to inflict damaging ailments$"), chance("all")});
    r.push_back(qualifiedRule("ailment duration", "AilmentDuration", ModType::Increased));
    // Conductive (Assassin core talent) and Assassin's Dirge: a new per-stack value for Numbed, Lightning Damage
    // taken or all damage taken (group).
    r.push_back(Rule{re(std::string(R"(^changes the base effect of numbed to: )") + kNum +
                        R"(% additional (lightning )?damage taken$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("NumbedBase", ModType::Override, std::stod(m[1].str()));
                         mod.group = m[2].matched ? "lightning" : "all";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "+1 Ignite limit" (also "for Numbed enemies", "+2 TraumaLimit") and "Inflicts 2 additional stack(s) of
    // Ignite": more stacks of that ailment (owner).
    // "+1 to Max Ignite Stacks" (Prophecy of Revelation's Warlord) is the same.
    r.push_back(Rule{re(std::string("^") + kNum + R"( to max (ignite|wilt|trauma) stacks$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AilmentLimit", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"( (ignite|wilt|trauma) ?limit( for numbed enemies)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AilmentLimit", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         if (m[3].matched) mod.conditions.push_back({"numbed"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "Inflicts 1 stack(s) of Wilt when this skill hits" (Tartarus: Wilt Spike): every hit inflicts it (owner).
    r.push_back(Rule{re(R"(^inflicts 1 stacks? of (ignite|wilt|trauma)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AilmentChance", ModType::Base, 100.0);
                         mod.group = m[1].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^inflicts ") + kNum + R"( additional stacks? of (ignite|wilt|trauma)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AilmentExtraStacks", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Strayed Healer's Waistguard: a chance of one more stack is that share of a stack on each application.
    r.push_back(Rule{re(std::string("^") + kNum + R"(% chance to inflict an additional stack of (ignite|wilt|trauma)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AilmentExtraStacks", ModType::Base, std::stod(m[1].str()) / 100.0);
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "+50% Ignite Duration": Ailment Duration for that ailment only (owner); "+15% additional Ignite Duration"
    // (Burning Shot: Combustion) is its own multiplier.
    r.push_back(Rule{re(std::string("^") + kNum + R"(% (additional )?(ignite|wilt|trauma) duration$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AilmentDuration", m[2].matched ? ModType::Additional : ModType::Increased,
                                        std::stod(m[1].str()));
                         mod.group = m[3].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"( affliction (?:inflicted )?per second$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AfflictionPerSecond", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(qualifiedRule("affliction effect", "AfflictionEffect", ModType::Increased));
    // Deterioration: base chance 0% (confirmed), scaled only by Deterioration-specific mods.
    r.push_back(Rule{re(std::string("^") + kNum + "% deterioration chance$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("DeteriorationChance", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // "There is a 30% chance for the supported skill to inflict 2 additional stack(s) of Deterioration":
    // stored as the expected extra stacks per inflicted stack (0.3 x 2).
    r.push_back(Rule{re(std::string("^(?:there is an? )?") + kNum +
                        R"(% chance (?:for the supported skill )?to (?:additionally )?inflict (\d+) additional stacks? of deterioration$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("DeteriorationExtraStacks", ModType::Base,
                                            std::stod(m[1].str()) / 100.0 * std::stod(m[2].str())));
                         return true;
                     }});
    for (ModType t : {ModType::Additional, ModType::Increased}) {
        r.push_back(qualifiedRule("deterioration damage", "DeteriorationDamage", t));
        r.push_back(qualifiedRule("deterioration duration", "DeteriorationDuration", t));
    }

    // Activation Medium bonuses: "The supported skill +19% additional Cooldown Recovery Speed",
    // "+19% additional Duration for the supported skill".
    r.push_back(qualifiedRule("cooldown recovery speed", "CooldownRecoverySpeed", ModType::Additional));
    r.push_back(qualifiedRule("(?:skill effect )?duration", "SkillEffectDuration", ModType::Additional));
    r.push_back(qualifiedRule("skill duration", "SkillEffectDuration", ModType::Increased));   // "+30% Terra Skill Duration"
    // Terra Charge (tlidb manual): "Max Terra Charge Stacks +1", "+1 Max Terra Charge stacks for the supported skill";
    // "+33% Terra Charge Recovery Speed" (restore time = base / (1 + non-additional bonuses)); Kingly Armor's
    // "Terra Charge's Restoration Speed is set to 300% of the default value".
    r.push_back(Rule{re(R"(^max terra charge stacks \+?(\d+)$|^\+?(\d+) (?:to )?max terra charge stacks$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TerraChargeMax", ModType::Base, std::stod(m[1].matched ? m[1].str() : m[2].str())));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"(% terra charge (?:recovery|restoration) speed$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TerraChargeSpeed", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^terra charge's restoration speed is set to (\d+(?:\.\d+)?)% of the default value$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TerraChargeSpeed", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    // Selena (owner, 2026-10-28). Artificial Moon: the per-charge bonus becomes 32% (replacing the card's 26%, still
    // additional). Layered Hem: Max Spell Burst (no base) also raises Max Terra Charge, up to the cap. The Cycle I
    // Resist: a share of Crit Rating bonuses lengthens Terra Skill Duration, and a recast reaps part of the
    // previous Terra's remaining duration. Lonely Ensemble: Crimson Shades, one per N Max Spell Burst, up to a cap,
    // each casting the Main Terra Skill with less damage.
    r.push_back(Rule{re(R"(^each terra charge consumed by terra skills now grants ([\d.]+)% damage bonus to that terra skill$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TerraChargeBonus", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^max spell burst also raises max terra charge stacks by at most (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TerraChargeFromSpellBurst", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([\d.]+)% of the increase/decrease on critical strike rating is also applied to terra skill duration$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TerraDurationFromCritRating", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^when casting a terra skill, if the previous main terra skill hasn't ended, reaps damage over time )"
                        R"(equal to ([\d.]+)% of the previous skill's remaining duration from enemies within this skill's area$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TerraRecastReap", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^crimson shade summoning ratio (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("CrimsonShadePer", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^crimson shades: (\d+) at most, ([+-]?[\d.]+)% additional damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("CrimsonShadeMax", ModType::Override, std::stod(m[1].str())));
                         out.push_back(make("CrimsonShadeDamage", ModType::Override, std::stod(m[2].str())));
                         return true;
                     }});
    // Crimson Endless Dance: a random Dance Step each cast. Only Eternal Sleep (+66% additional damage taken) does
    // damage; Config "eternal sleep" switches it on (owner).
    r.push_back(Rule{re(R"(^enters a random dance step state when casting a main terra skill(?:\. interval: [\d.]+ ?s)?$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("DanceStep", ModType::Flag, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?([\d.]+)% additional damage taken by enemies affected by crimson tide$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"crimson tide"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Mark (owner, 2026-10-28): "-20% Evasion and +10% additional Critical Strike Damage taken", always up with a
    // source; on-crit sources need the skill to crit. Kismet: Fisherman's Elite is the dummy unless the Config says
    // it is not an Elite. Wind Stalker marks while Stalker is active (Config "stalker active").
    r.push_back(Rule{re(R"(^\+?[\d.]+% chance to mark (?:the enemy|the target|enemies) on (hit|critical strike)$|)"
                        R"(^this skill inflicts mark on (critical strike)$|^casts the skill and marks (enemies) within [\d.]+ ?m$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const bool crit = m[1].str() == "critical strike" || m[2].matched;
                         out.push_back(make(crit ? "InflictMarkOnCrit" : "InflictMark", ModType::Flag, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"(% mark effect when an elite is in proximity$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MarkEffect", ModType::Increased, std::stod(m[1].str()));
                         mod.conditions.push_back({"not fighting an elite", true});
                         mod.conditions.push_back({kNotInProximity, true});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^stalker marks enemies with ([\d.]+)% mark effect$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mark = make("InflictMark", ModType::Flag, 1.0);
                         mark.conditions.push_back({"stalker active"});
                         Mod effect = make("MarkEffect", ModType::Increased, std::stod(m[1].str()));
                         effect.conditions.push_back({"stalker active"});
                         out.push_back(std::move(mark));
                         out.push_back(std::move(effect));
                         return true;
                     }});
    // Heartpiercer: per use of the skill in the last 4 s, up to 8.
    r.push_back(Rule{re(R"(^supported skill use mark effect ([\d.]+)% at most (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MarkEffect", ModType::Increased, std::stod(m[1].str()));
                         // Full stacks unless the Config sets the count (a skill in use is cast 8 times in 4 s).
                         mod.per = PerStat{"uses of the main skill recently", 1.0, std::nullopt, false,
                                           std::stod(m[2].str()), std::stod(m[2].str())};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Storm Field (owner): "+3% additional Hit Damage" per Currents target, you counted; Config "currents targets"
    // (default 2: the dummy and you). Tidewell: per Slow stack on the enemy, 5 at most (owner: the dummy sits at 5).
    r.push_back(Rule{re(R"(^currents target hit damage boost ([\d.]+)% at most (\d+) targets$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("HitDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.per = PerStat{"currents targets", 1.0, std::nullopt, false, std::nullopt, std::stod(m[2].str())};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^slow stack hit damage boost ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("HitDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.per = PerStat{"slow stacks", 1.0, std::nullopt, false, std::nullopt, 5.0};
                         out.push_back(std::move(mod));
                         return true;
                     }});
}

// Shadow Strike, Frost Spike and other skill cards, Steep Strike and Sweep Slash, reaping, added and converted damage,
// and last the broadest damage lines.
TOB_NOINLINE void addSkillCardAndDamageRules(std::vector<Rule>& r) {
    // Shadow Strike (tlidb manual, owner 2026-10-28): Shadow Quantity Shadows attack with each cast. "Shadow Quantity
    // +1 when buff reaches max stacks" (Wilt Spike): the buff sits at max (owner). Despised Shadow's "33% chance to
    // gain +3 Shadows" counts as its average (owner).
    r.push_back(Rule{re(R"(^([+-]?\d+) (?:to )?shadow quantity$|^shadow quantity \+?(\d+)(?: when buff reaches max stacks)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ShadowQuantity", ModType::Base, std::stod(m[1].matched ? m[1].str() : m[2].str())));
                         return true;
                     }});
    // Wilt Spike's buff ("Gains 1 stack of buff when this skill hits ... Stacks up to 5 times"): at max while the
    // skill keeps hitting (owner); Config "skill buff stacks" sets fewer. Its gain, from the card, goes in `group` for the
    // Dummy's Cold Start: "hit" (a stack per hit), "use" (per use) or the seconds between stacks.
    r.push_back(Rule{re(R"(^skill buff max stacks (\d+)(?: gain:(hit|use|[\d.]+))?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SkillBuffMaxStacks", ModType::Override, std::stod(m[1].str()));
                         mod.group = m[2].matched ? m[2].str() : "";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([\d.]+)% chance to gain \+?(\d+) shadows when using the shadow strike skill$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ShadowQuantity", ModType::Base, std::stod(m[1].str()) / 100.0 * std::stod(m[2].str())));
                         return true;
                     }});
    // Frost Spike (owner, 2026-10-28): the card's own +1 Icy Blade at 60 Frostbite Rating (bonuses do not add
    // blades), +10% additional damage at 30, and +8% additional per +1 Quantity past the base 2.
    r.push_back(Rule{re(R"(^own projectile quantity (\d+) at frostbite rating (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("OwnProjectileQuantity", ModType::Base, std::stod(m[1].str()));
                         mod.conditions.push_back({"", false, "frostbite rating", std::stod(m[2].str())});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^additional damage ([\d.]+)% at frostbite rating (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"", false, "frostbite rating", std::stod(m[2].str())});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^own projectile quantity damage ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.per = PerStat{"own projectile quantity", 1.0, std::nullopt, false, std::nullopt};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Restless: per enemy nearby with Trauma (the enemy count, an Elite as 5), up to the cap. ASSUMED: the enemies
    // have Trauma (Double Thrusts inflicts it).
    r.push_back(Rule{re(R"(^attack speed ([\d.]+)% with each traumatized enemy at most ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AttackSpeed", ModType::Additional, std::stod(m[1].str()));
                         mod.per = PerStat{"enemies nearby", 1.0, std::stod(m[2].str()), false, std::nullopt};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // The follower's Frost Spike (owner): its +12% for allies is always up; the Origin one's stacks are full unless
    // the Config sets "follower hits recently" (as Projectile Amplification's are).
    r.push_back(Rule{re(R"(^follower shadow damage ([\d.]+)% hits recently cap (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ShadowDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.per = PerStat{"follower hits recently", 1.0, std::nullopt, true, std::stod(m[2].str())};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^ally shadow damage ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ShadowDamage", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // Recourse (owner): every hit (yours and the Shadows') adds a stack; at N stacks a Shadow's hit deals the bonus
    // and the stacks reset.
    r.push_back(Rule{re(R"(^recourse ([\d.]+)% every (\d+) hits$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("RecourseBonus", ModType::Base, std::stod(m[1].str())));
                         out.push_back(make("RecourseHits", ModType::Override, std::stod(m[2].str())));
                         return true;
                     }});
    // Mirage (owner): the Shadows alone attack every N s, the interval shortened by Attack Speed bonuses.
    r.push_back(Rule{re(R"(^shadow mirage every ([\d.]+) s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MirageInterval", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    // Ice Fission's "Phantom Damage" is a mistranslation of Shadow Damage (owner).
    r.push_back(Rule{re(R"(^frozen phantom damage ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ShadowDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"frozen"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Rumbling Thunder: the True Body hits every cast, so the bonus is always up.
    r.push_back(Rule{re(R"(^true body lightning damage ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.damageTypes = bit(DamageType::Lightning);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Offshoot: the skill is used again within the 2 s.
    r.push_back(Rule{re(R"(^max frostbite rating (\d+) after use$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("FrostbiteRating", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Double Thrusts: counted as +30% additional Trauma Damage (owner).
    r.push_back(Rule{re(R"(^second thrust trauma damage ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TraumaDamage", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // Glaciate: the Icy Blades hit the thrust's target too, with a Shotgun Effect. ASSUMED: "30% Shotgun Effect" is
    // the falloff coefficient, so later blades deal 70%.
    r.push_back(Rule{re(R"(^icy blade shotgun effect (\d+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("IcyBladesHitThrustTarget", ModType::Flag, 1.0));
                         out.push_back(make("ShotgunFalloff", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Projectile Speed bonuses (the increased ones only, owner) also give additional damage at the card's share.
    // ASSUMED: "up to 200%" caps the Projectile Speed bonus counted, so +50% damage at most.
    r.push_back(Rule{re(R"(^projectile speed damage share ([\d.]+)% cap ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ProjectileSpeedDamageShare", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^projectile speed damage share set to ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ProjectileSpeedDamageShare", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^attack mobility casts trigger the main shadow strike skill (\d+) times$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MobilityShadowTriggers", ModType::Base, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::ShadowStrike);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // A talent's two lines joined: "Inflicts Lightning Infiltration on hit +100% Lightning Infiltration Effect".
    r.push_back(Rule{re(R"(^inflicts (fire|cold|lightning) infiltration on hit \+?([\d.]+)% \1 infiltration effect$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const std::string t = m[1].str() == "fire" ? "Fire" : m[1].str() == "cold" ? "Cold" : "Lightning";
                         out.push_back(make("Inflict" + t + "Infiltration", ModType::Flag, 1.0));
                         out.push_back(make(t + "InfiltrationEffect", ModType::Increased, std::stod(m[2].str())));
                         return true;
                     }});
    // Fervor's additional effects, not its basic one, from more than 6 m away (owner: the dummy is an enemy).
    r.push_back(Rule{re(R"(^fervor extra effect ([\d.]+)% away from enemies$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("FervorExtraEffect", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({kNotNearby});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^nearby enemies suffer ([+-]?[\d.]+)% additional (attack )?damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make(m[2].matched ? "Damage" : "DamageTaken", ModType::Additional, std::stod(m[1].str()));
                         if (m[2].matched) mod.requiredTags = bit(SkillTag::Attack);
                         mod.conditions.push_back({kNotNearby, true});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Languish (owner, 2026-10-28): Wilt Spike's buff becomes +6% additional Deterioration Damage per stack, the
    // stacks adding up, in place of the card's Erosion bonus; the +1 Shadow at max stays.
    r.push_back(Rule{re(R"(^skill buff deterioration damage ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DeteriorationDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.per = PerStat{"skill buff stacks", 1.0, std::nullopt, false, std::nullopt};
                         out.push_back(std::move(mod));
                         out.push_back(make("SkillBuffReplaced", ModType::Flag, 1.0));
                         return true;
                     }});
    // Evanescence (owner): per Wilt stack the skill inflicted in the last 4 s, counted from its Wilt rate unless
    // the Config sets "wilt stacks recently"; the bonuses add up, to the cap.
    r.push_back(Rule{re(R"(^wilt recently deterioration ([\d.]+)% duration ([+-]?[\d.]+)% cap (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const double cap = std::stod(m[3].str());
                         Mod dmg = make("DeteriorationDamage", ModType::Additional, std::stod(m[1].str()));
                         dmg.per = PerStat{"wilt stacks recently", 1.0, std::nullopt, false, std::nullopt, cap};
                         Mod dur = make("DeteriorationDuration", ModType::Additional, std::stod(m[2].str()));
                         dur.per = dmg.per;
                         out.push_back(std::move(dmg));
                         out.push_back(std::move(dur));
                         return true;
                     }});
    // Frantic Shadow (owner): each line is its own Attack Speed buff, refreshed by a new proc; group
    // "<chance>|<seconds>". Their uptime comes from the Shadows' hit rate in SkillDps.
    r.push_back(Rule{re(R"(^shadow hit attack speed ([\d.]+)% chance ([\d.]+)% lasting ([\d.]+) s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ShadowHitAttackSpeed", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str() + "|" + m[3].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Wither: "+6% chance to inflict 1 additional stack of Wilt for every stack of buff": the average extra stacks.
    r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to inflict (\d+) additional stacks? of (ignite|wilt|trauma)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("AilmentExtraStacks", ModType::Base, std::stod(m[1].str()) / 100.0 * std::stod(m[2].str()));
                         mod.group = m[3].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Barrage Wave Interval (Carpet Bombardment): owner, Fallen Star's comet waves come faster with it.
    r.push_back(qualifiedRule("(?:barrage )?wave interval", "BarrageWaveInterval", ModType::Increased));
    // Eruption Interval (Flame Jet's Scorched Earth and Furnace; owner, 2026-12-02): the interval x (1 + bonus).
    r.push_back(qualifiedRule("eruption interval", "EruptionInterval", ModType::Increased));

    // Steep Strike and Sweep Slash damage (owner, 2026-10-29): each "+X% additional" line is its own multiplier on
    // its form only (Icy Blade's explosions are part of the Steep Strike). Highest Glance has both, joined by ";".
    // The chance as one part of a line: Moon Strike: Rainbow's "+1% Steep Strike chance for every 100 Max Mana".
    r.push_back(qualifiedRule("steep strike damage", "SteepStrikeDamage", ModType::Additional));
    r.push_back(qualifiedRule("sweep slash damage", "SweepSlashDamage", ModType::Additional));
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% steep strike chance$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SteepStrikeChance", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Reaping scales only through its duration (seconds reaped) and recovery speed (confirmed).
    for (ModType t : {ModType::Additional, ModType::Increased}) {
        r.push_back(qualifiedRule("reaping duration", "ReapingDuration", t));
        r.push_back(qualifiedRule("reaping (?:cooldown )?recovery speed", "ReapingRecoverySpeed", t));
    }
    // Damage scaling that only applies to damage over time / ailments / one ailment.
    for (ModType t : {ModType::Additional, ModType::Increased}) {
        r.push_back(qualifiedRule("damage over time", "DotDamage", t));
        r.push_back(qualifiedRule("ailment damage", "AilmentDamage", t));
        r.push_back(qualifiedRule("ignite damage", "IgniteDamage", t));
        r.push_back(qualifiedRule("wilt damage", "WiltDamage", t));
        r.push_back(qualifiedRule("trauma damage", "TraumaDamage", t));
    }

    // Extra damage of another type: "Adds 30% of Physical Damage as Fire Damage". group = "<from>><to>". Several
    // types ("... as Fire, Cold, and Lightning Damage") each gain the %.
    // "Adds 12% of Elemental Damage as Erosion Damage": each of Fire, Cold and Lightning gains it; "Adds 25% Non-Erosion
    // Damage as Erosion Damage" (Dual Kismet: Wraith): each of Physical, Fire, Cold and Lightning.
    // Prophet: Mind Blade leaves out the "of" ("Adds 30% Physical Damage as Cold Damage when not wielding ...").
    r.push_back(Rule{re(std::string("^adds ") + kNum + R"(% (?:of )?(physical|fire|cold|lightning|erosion|elemental|non-erosion) damage (?:as|to) )"
                                                      R"(((?:physical|fire|cold|lightning|erosion)(?:(?:,| and|, and) (?:physical|fire|cold|lightning|erosion))*) damage( during multistrike)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         static const std::regex kType(R"(physical|fire|cold|lightning|erosion)");
                         const std::string to = m[3].str();
                         const std::vector<std::string> from =
                             m[2].str() == "elemental"     ? std::vector<std::string>{"fire", "cold", "lightning"}
                             : m[2].str() == "non-erosion" ? std::vector<std::string>{"physical", "fire", "cold", "lightning"}
                                                           : std::vector<std::string>{m[2].str()};
                         for (const std::string& f : from)
                             for (auto it = std::sregex_iterator(to.begin(), to.end(), kType); it != std::sregex_iterator(); ++it) {
                                 // "... during Multistrike" (Devouring Tide): only on a chain's attacks with a count (SkillDps).
                                 Mod mod = make(m[4].matched ? "MultistrikeGainAs" : "GainAs", ModType::Base, std::stod(m[1].str()));
                                 mod.group = f + ">" + it->str();
                                 out.push_back(std::move(mod));
                             }
                         return true;
                     }});
    // "Adds 5% of Physical Damage as random Elemental Damage": one third each as Fire, Cold and Lightning on average
    // (owner, 2026-12-04).
    r.push_back(Rule{re(std::string("^adds ") + kNum + R"(% (?:of )?(physical|fire|cold|lightning|erosion) damage as random elemental damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (const char* to : {"fire", "cold", "lightning"}) {
                             Mod mod = make("GainAs", ModType::Base, std::stod(m[1].str()) / 3.0);
                             mod.group = m[2].str() + ">" + to;
                             out.push_back(std::move(mod));
                         }
                         return true;
                     }});
    // Conversion: "Converts 100% of [the skill's | the supported skill's] Physical Damage to Cold Damage".
    // A skill's or support's own line is limited to that skill by where it is loaded. group = "<from>><to>".
    // (" of the supported skill" is stripped earlier, which leaves "converts 100%'s physical damage ...".)
    // [Sweet Pain] leaves out the "of" ("Converts 99% Fire Damage to Erosion Damage").
    r.push_back(Rule{re(std::string("^converts ") + kNum + R"(%(?:'s | of (?:(?:the (?:supported )?skill|this skill)'s |the )?| ))"
                                                      R"((physical|fire|cold|lightning|erosion) damage to )"
                                                      R"((physical|fire|cold|lightning|erosion) damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ConvertDamage", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str() + ">" + m[3].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // A skill card's own projectile count: "Projectile Quantity of this skill +2".
    r.push_back(Rule{re(std::string(R"(^projectile quantity of this skill )") + kNum + "$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ProjectileQuantity", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Follower lines for the player's skills: "Allies' Spell Skills have a +20% chance to deal Double Damage",
    // "+20% chance for allies' Attack Skills to deal Double Damage".
    auto alliesDouble = [](int tagAt, int valueAt) {
        return [tagAt, valueAt](const std::smatch& m, std::vector<Mod>& out, std::string&) {
            Mod mod = make("DoubleDamageChance", ModType::Base, std::stod(m[valueAt].str()));
            mod.requiredTags = bit(m[tagAt].str() == "spell" ? SkillTag::Spell : SkillTag::Attack);
            out.push_back(std::move(mod));
            return true;
        };
    };
    r.push_back(Rule{re(std::string(R"(^allies' (spell|attack) skills have a )") + kNum + "% chance to deal double damage$"),
                     alliesDouble(1, 2)});
    r.push_back(Rule{re(std::string("^") + kNum + R"(% chance for allies' (spell|attack) skills to deal double damage$)"),
                     alliesDouble(2, 1)});
    // Starcatcher: "+2% chance for Spells to deal Double Damage"; Crimson King's "for Attack Skills"; Fog Scorpion's
    // "Attack Skills: a +2% chance to deal Double Damage".
    r.push_back(Rule{re(std::string("^") + kNum + R"(% chance for (spell|attack)(?:s| skills) to deal double damage$)"),
                     alliesDouble(2, 1)});
    r.push_back(Rule{re(std::string(R"(^(spell|attack) skills: an? )") + kNum + "% chance to deal double damage$"),
                     alliesDouble(1, 2)});
    // Tidewell's Water Area: "Spell Skills of the allies within the Water Area have a +20% chance to deal Double
    // Damage". The player stands in it (owner, for Lewis's dummy run; it is cast at the target and lasts 6 s).
    r.push_back(Rule{re(std::string(R"(^(?:casts this skill to create a water area at the target location\. )?)"
                                    R"((spell|attack) skills of the allies within the water area have a )") +
                        kNum + "% chance to deal double damage$"),
                     alliesDouble(1, 2)});
    // Scaling of one end of the damage roll.
    r.push_back(qualifiedRule("max damage", "MaxDamage", ModType::Additional));
    r.push_back(qualifiedRule("min damage", "MinDamage", ModType::Additional));

    // "1.5% Elixir Skill Effect for every Elixir Skill cast recently" (the whole-line Elixir rules miss the "for every").
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?elixir skill effect$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ElixirEffect", m[2].matched ? ModType::Additional : ModType::Increased,
                                            std::stod(m[1].str())));
                         return true;
                     }});
    // An Empower support's "+20% effect for the supported skill ...": the supported skill's Empower Effect.
    r.push_back(qualifiedRule("effect", "EmpowerEffect", ModType::Increased));

    // Damage lines last: they are the broadest patterns.
    r.push_back(qualifiedRule("damage", "Damage", ModType::Additional));
    r.push_back(qualifiedRule("damage", "Damage", ModType::Increased));
}

} // namespace

void addAilmentRules(std::vector<Rule>& r) {
    addAilmentAndTerraRules(r);
    addSkillCardAndDamageRules(r);
}

} // namespace tob::parser
