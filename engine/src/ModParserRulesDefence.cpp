// rules(), second part (ModParserLine.cpp tries the parts in order; the first rule that matches wins): defences.
// Life, Mana and Energy Shield, resistances, damage taken and its conversions, avoidance, block, seals and costs.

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

void addDefenceRules(std::vector<Rule>& r) {
    // --- Defences ------------------------------------------------------------------------------
    // A gear slot's Defense (Dual Kismet: Heartless, Headless): "+30% additional Helmet, Glove, and Boot Defense",
    // "-50% Helmet Defense", "+100% Chest Armor Defense". One mod for each slot named (LoadContext::gearSlotDefence).
    r.push_back(Rule{re(std::string("^") + kNum +
                        R"(% (additional )?((?:helmet|chest armor|gloves?|boots?)(?:(?:,? and|,) (?:helmet|chest armor|gloves?|boots?))*) defense$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         static const std::regex kSlot(R"(helmet|chest armor|glove|boot)");
                         const std::string slots = m[3].str();
                         const ModType type = m[2].matched ? ModType::Additional : ModType::Increased;
                         for (std::sregex_iterator it(slots.begin(), slots.end(), kSlot), end; it != end; ++it) {
                             const std::string s = it->str();
                             const char* slot = s == "helmet" ? "Helmet" : s == "chest armor" ? "Chest" : s == "glove" ? "Gloves" : "Boots";
                             out.push_back(make(std::string("GearDefenseFor:") + slot, type, std::stod(m[1].str())));
                         }
                         return true;
                     }});
    // "+5% Max Life and Max Energy Shield", "+3% Max Life, Max Mana, and Max Energy Shield".
    r.push_back(Rule{re(std::string("^") + kNum + R"(% max life,? (?:max mana,? )?and max energy shield$|^)" + kNum +
                        R"(% max life, max mana,? and max energy shield$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const double v = std::stod(m[1].matched ? m[1].str() : m[2].str());
                         const bool mana = m[0].str().find("max mana") != std::string::npos;
                         out.push_back(make("MaxLife", ModType::Increased, v));
                         if (mana) out.push_back(make("MaxMana", ModType::Increased, v));
                         out.push_back(make("MaxEnergyShield", ModType::Increased, v));
                         return true;
                     }});
    // A seal from gear (Law of Greed: "Seals 10% Max Mana", before its "Gains Insatiable Greed"): that share of Max Mana
    // or Life sealed besides the skills' seals (Defence.cpp). ASSUMED: Sealed Mana Compensation does not lower it (it is
    // not a skill's seal).
    r.push_back(Rule{re(std::string("^seals ") + kNum + R"(% max (mana|life)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make(m[2].str() == "mana" ? "GearSealsMana" : "GearSealsLife", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // "+39% Defense": Armor, Evasion and Energy Shield (owner, 2026-11-10, Prophecy of Shelter; Killer_Sage_forking's
    // sheet, 2026-11-11: its Evasion and Energy Shield Bonus both carry the belt's +39%).
    r.push_back(Rule{re(std::string("^") + kNum + "% defense$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (const char* stat : {"Armor", "Evasion", "MaxEnergyShield"})
                             out.push_back(make(stat, ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    // "+2% Max Life and Max Mana".
    r.push_back(Rule{re(std::string("^") + kNum + "% max life and max mana$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxLife", ModType::Increased, std::stod(m[1].str())));
                         out.push_back(make("MaxMana", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    // "+120 Max Life and Max Energy Shield", "+80 Armor and Evasion".
    r.push_back(Rule{re(std::string("^") + kNum + " (max life and max energy shield|armor and evasion)$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const bool life = m[2].str().starts_with("max life");
                         out.push_back(make(life ? "MaxLife" : "Armor", ModType::Base, std::stod(m[1].str())));
                         out.push_back(make(life ? "MaxEnergyShield" : "Evasion", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Resistances (tlidb Resistance): "+12% Fire Resistance", "+8% Elemental and Erosion Resistance", "+5% Fire and
    // Cold Resistance", "+3% Max Elemental Resistance". Elemental is Fire, Cold and Lightning.
    r.push_back(Rule{re(std::string("^") + kNum +
                        R"(% (max )?((?:fire|cold|lightning|erosion|elemental)(?:(?:,| and|, and) (?:fire|cold|lightning|erosion|elemental))*) resistances?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const double v = std::stod(m[1].str());
                         const std::string prefix = m[2].matched ? "Max" : "";
                         const std::string named = m[3].str();
                         std::set<std::string> kinds;
                         for (const char* k : {"fire", "cold", "lightning", "erosion"})
                             if (named.find(k) != std::string::npos) kinds.insert(k);
                         if (named.find("elemental") != std::string::npos) kinds.insert({"fire", "cold", "lightning"});
                         for (const std::string& k : kinds) {
                             std::string stat = k;
                             stat[0] = static_cast<char>(std::toupper(stat[0]));
                             out.push_back(make(prefix + stat + "Resistance", ModType::Base, v));
                         }
                         return true;
                     }});
    // "+8% Sealed Mana Compensation for Aura Skills" (a tag) and "+20% Sealed Mana Compensation for Steadfast" (one
    // skill by name; an aura's name also covers its Precise version, owner). A named skill's stat carries the name, as
    // the parser does not know card names; Defence.cpp looks it up per sealing skill. Spirit Magus skills have no
    // card tag: they are the "Summon ... Magus" skills (owner).
    r.push_back(Rule{re(std::string("^") + kNum + R"(% (additional )?sealed mana compensation for (?!the supported skill$)(.+?)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         const ModType type = m[2].matched ? ModType::Additional : ModType::Increased;
                         const std::string target = m[3].str();
                         Mod mod = make("SealedManaCompensation", type, std::stod(m[1].str()));
                         if (target == "spirit magus skills") {
                             // The "Summon ... Magus" skills (owner); Defence.cpp matches them by name.
                             mod.stat = "SealedManaCompensationFor:spirit magus";
                         } else if (target.ends_with(" skills")) {
                             const auto tag = skillTagFromString(target.substr(0, target.size() - 7));
                             if (!tag) {
                                 err = "'" + target + "' are not a card tag";
                                 return false;
                             }
                             mod.requiredTags = bit(*tag);
                         } else {
                             mod.stat = "SealedManaCompensationFor:" + target;
                         }
                         out.push_back(mod);
                         return true;
                     }});
    // Damage you take (Defence.cpp's EHP; no DPS effect). Enemies' "damage taken" lines name the enemy ("Cursed
    // enemies ...", "... taken by Cursed enemies"), so a bare line is the player's own. "+X% additional ... taken"
    // multiplies (tlidb Damage Mitigation); a plain "+X% ... damage taken" adds with the others like it.
    r.push_back(Rule{re(std::string("^") + kNum +
                        R"(% (additional )?(?:(fire|cold|lightning|erosion|physical|elemental) )?(hit )?damage taken$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make(m[4].matched ? "IncomingHitDamage" : "IncomingDamage",
                                        m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
                         if (m[3].matched) {
                             const auto mask = damageTypeMaskFromString(m[3].str());
                             if (!mask) {
                                 err = "unknown damage type '" + m[3].str() + "'";
                                 return false;
                             }
                             mod.damageTypes = *mask;
                         }
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"(% (additional )?damage over time taken$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("IncomingDotDamage", m[2].matched ? ModType::Additional : ModType::Increased,
                                            std::stod(m[1].str())));
                         return true;
                     }});
    // "20% of damage is taken from Mana before Life" (tlidb Mana: Prioritized Reduction of Mana).
    r.push_back(Rule{re(std::string("^") + kNum + "% of damage is taken from mana before life$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ManaBeforeLife", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // "Converts 30% of Physical Damage taken to Fire Damage", "... of Cold and Lightning Damage taken to Fire
    // Damage", "... of Physical Damage and Elemental Damage taken to Erosion Damage", "... to random Elemental
    // Damage". group = "<from>><to>", one mod per type converted from.
    r.push_back(Rule{re(std::string("^converts ") + kNum +
                        R"(% of ((?:physical|fire|cold|lightning|erosion|elemental)(?: damage)?(?:(?:,| and|, and) (?:physical|fire|cold|lightning|erosion|elemental)(?: damage)?)*) damage taken to (physical|fire|cold|lightning|erosion|random elemental) damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         static const std::regex kType(R"(physical|fire|cold|lightning|erosion|elemental)");
                         const std::string from = m[2].str();
                         for (auto it = std::sregex_iterator(from.begin(), from.end(), kType); it != std::sregex_iterator(); ++it) {
                             const std::string f = it->str();
                             for (const char* one : {"fire", "cold", "lightning"}) {
                                 if (f != "elemental" && f != one) continue;
                                 Mod mod = make("TakenConversion", ModType::Base, std::stod(m[1].str()));
                                 mod.group = std::string(one) + ">" + m[3].str();
                                 out.push_back(std::move(mod));
                             }
                             if (f == "physical" || f == "erosion") {
                                 Mod mod = make("TakenConversion", ModType::Base, std::stod(m[1].str()));
                                 mod.group = f + ">" + m[3].str();
                                 out.push_back(std::move(mod));
                             }
                         }
                         return true;
                     }});
    // "+3% chance to avoid damage" (tlidb Chance to Avoid Damage: hits only, at most 60%).
    r.push_back(Rule{re(std::string("^") + kNum + "% chance to avoid damage$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AvoidDamage", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Spells meet 60% of your Evasion (owner); "Spell Damage will not additionally reduce Evasion by default"
    // removes that, and "+20% additional Evasion on Spell Damage" raises the Evasion spells meet.
    r.push_back(Rule{re(R"(^spell damage will not additionally reduce evasion by default\.?$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("NoSpellEvasionPenalty", ModType::Base, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + "% additional evasion on spell damage$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SpellEvasion", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // "Half of the damage taken bypasses Energy Shield".
    r.push_back(Rule{re(R"(^half of the damage taken bypasses energy shield$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("EnergyShieldBypass", ModType::Base, 50.0));
                         return true;
                     }});
    // "+12% Critical Strike Damage Mitigation": less of the extra damage of Critical Strikes you take. Parsed for
    // the EHP; not used until an enemy crit chance is chosen.
    r.push_back(Rule{re(std::string("^") + kNum + "% critical strike damage mitigation$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("CritDamageMitigation", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Block (tlidb Block): "+4% Block Ratio" adds to the 30% ratio; "... Block Ratio Upper Limit" to its 60% cap.
    r.push_back(Rule{re(std::string("^") + kNum + "% block ratio( upper limit)?$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make(m[2].matched ? "MaxBlockRatio" : "BlockRatio", ModType::Base,
                                            std::stod(m[1].str())));
                         return true;
                     }});
    // Last Stand: "Block Ratio is set to 0%" replaces the ratio whatever adds to it.
    r.push_back(Rule{re(R"(^block ratio is set to ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("BlockRatio", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    // "+15% Armor Effective Rate for Non-Physical Damage": added to the 60% of Armor's reduction that applies to
    // non-Physical Damage.
    r.push_back(Rule{re(std::string("^") + kNum + "% armor effective rate (?:for|against) non-physical damage$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ArmorNonPhysicalRate", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // "Adds 20% of Max Life to Energy Shield": a share of the final Max Life added to Max Energy Shield.
    r.push_back(Rule{re(std::string("^adds ") + kNum + "% of max life to energy shield$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("LifeToEnergyShield", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Ward: "Adds 13% of Sealed Mana as Energy Shield", "... of Sealed Life ...".
    r.push_back(Rule{re(std::string("^adds ") + kNum + R"(% of sealed (mana|life) as energy shield$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make(m[2].str() == "mana" ? "SealedManaToEnergyShield" : "SealedLifeToEnergyShield",
                                            ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Off The Beaten Track: "Support Skill's Mana Multiplier is fixed at 95%." Each support's Mana Cost
    // Multiplier is 95% instead of its card's (owner).
    r.push_back(Rule{re(std::string("^support skill's mana multiplier is fixed at ") + kNum + R"(%\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("FixedSupportManaMultiplier", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // "Replaces Sealed Mana of the supported skill with Sealed Life": that skill seals Life instead (tlidb Seal).
    // Drenched Hem: "Activation Medium: Terra seals Life instead" (the medium Silencing Severance adds).
    r.push_back(Rule{re(R"(^activation medium: terra seals life instead$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SealsLife", ModType::Base, 1.0);
                         mod.skillScope = "Activation Medium: Terra";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^replaces sealed mana(?: of the supported skill)? with sealed life$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SealsLife", ModType::Base, 1.0));
                         return true;
                     }});
}

} // namespace tob::parser
