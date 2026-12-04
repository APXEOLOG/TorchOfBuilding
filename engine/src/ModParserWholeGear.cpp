// wholeLineRules(), fourth part (ModParserLine.cpp tries the parts in order; the first rule that matches wins).
// Legendary gear and slates (Dragon Breath, Sun's Embrace, Sage's Insight, ...), troop support slots, minion
// Multistrike, Elites, follower effects, Dirges, Mystic Mercury, Kitty Express, Elixirs, Cohesion, lines left out
// with a reason, Burning Shot and Scorching Beam.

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

// Legendary gear and slates, troop support slots, minion Multistrike, Elites, follower effects and Dirges.
TOB_NOINLINE void addLegendaryAndFollowerRules(std::vector<Rule>& r) {
    // Dragon Breath Armor, corroded (owner, 2026-11-05): with Config "you are ignited". Your own line: troops keep the
    // enemy's resistance.
    r.push_back(Rule{re(R"(^damage ignores enemy fire resistance when you are ignited$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("IgnoreEnemyResistance", ModType::Flag, 1.0);
                         mod.damageTypes = bit(DamageType::Fire);
                         mod.conditions.push_back(Condition{"you are ignited"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Sun's Embrace (owner, 2026-11-05): multiplies the enemy's resistance after its "-X% Resistance" cuts, so negative
    // resistance goes further negative; Penetration comes after (SkillDps enemyRes).
    r.push_back(Rule{re(R"(^additionally increases ignited enemies'? fire resistance by ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("EnemyResistanceIncrease", ModType::Base, std::stod(m[1].str()));
                         mod.damageTypes = bit(DamageType::Fire);
                         mod.conditions.push_back(Condition{"ignited"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Sage's Insight (owner, 2026-11-05): each line counts when the Spell deals its type in any amount (SkillDps).
    r.push_back(Rule{re(R"(^when a spell hit inflicts (fire|cold|lightning|erosion) damage, -([\d.]+)% (.+) resistance for the target for [\d.]+ ?s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SpellHitResistanceCut", ModType::Base, std::stod(m[2].str()));
                         mod.group = m[1].str();
                         mod.requiredTags = bit(SkillTag::Spell);
                         const std::string types = m[3].str();
                         for (const auto& [name, type] : {std::pair{"fire", DamageType::Fire}, std::pair{"cold", DamageType::Cold},
                                                          std::pair{"lightning", DamageType::Lightning},
                                                          std::pair{"erosion", DamageType::Erosion}})
                             if (types.find(name) != std::string::npos) mod.damageTypes |= bit(type);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // When Winter Comes: at its max stacks on Barrage Skills (owner, 2026-11-05).
    r.push_back(Rule{re(R"(^barrage hit elemental resistance cut ([\d.]+) cap (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Penetration", ModType::Base, std::stod(m[1].str()) * std::stod(m[2].str()));
                         mod.damageTypes = kElementalMask;
                         mod.requiredTags = bit(SkillTag::Barrage);
                         mod.group = kEnemyDebuffGroup;
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Alloy Covenant: always at Max Bond stacks (owner, 2026-11-05).
    r.push_back(Rule{re(R"(^\+?([\d.]+)% additional minion damage at max bond stacks$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Minion);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Each empty Support slot of a troop skill that is not the main skill (Build.cpp). No "(multiplies)", so they add.
    r.push_back(Rule{re(R"(^\+?([\d.]+)% additional damage for a non-main synthetic troop skill for each empty support skill slot this skill has$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("NonMainTroopEmptySlotDamage", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Minions' Multistrike (SkillDps troop block). Iron and Bloom: "additional" multiplies the increment, as yours
    // (owner, 2026-11-05).
    r.push_back(Rule{re(R"(^\+?([\d.]+)% minion multistrike chance$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MultistrikeChance", ModType::Base, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Minion);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^minions'? multistrikes deal ([\d.]+)% increasing damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MultistrikeIncrement", ModType::Base, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Minion);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^the damage of minion multistrikes increments by an additional ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MultistrikeIncrement", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Minion);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?(\d+) to the initial multistrike count for (synthetic troops|spirit magi)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MultistrikeInitialCount", ModType::Base, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Minion) | bit(m[2].str() == "spirit magi" ? SkillTag::SpiritMagus : SkillTag::SyntheticTroop);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // The dummy is an Elite (owner): "upon hitting an Elite" and "Elites nearby" effects are up while the build hits.
    r.push_back(Rule{re(std::string("^") + kNum + R"(% attack speed for [\d.]+ ?s upon hitting an elite\. effect cannot stack$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AttackSpeed", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional damage for [\d.]+ ?s if there are elites within the area$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("Damage", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional attack damage when there are elites within [\d.]+ ?m nearby$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Attack);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^(?:the supported skill )?") + kNum + R"(% aura effect if there is an elite within [\d.]+ ?m\. otherwise, .*$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AuraEffect", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    // Wilt Duration while the enemy has fewer than 30 stacks (owner, 2026-11-03: a longer Wilt holds more stacks):
    // SkillDps lengthens the stacks until they reach the 30.
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional wilt duration if enemies' wilt stacks are less than (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("WiltDurationBelow", ModType::Additional, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Ailment spreading does nothing on one dummy (owner), but the line's damage part counts (the dummy is nearby).
    r.push_back(Rule{re(std::string(R"(^when ignite is inflicted, ignite spreads and )") + kNum + R"(% additional ignite damage taken by nearby enemies$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("IgniteDamage", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // Heels of Hands: "Triggers Lv. 20 Aim while standing still. Interval: 1 s". A player stands still for a moment
    // every so often to trigger it and the buff lasts while moving (owner, 2026-11-02): its own Config switch, on
    // by default (Build.cpp), not "standing still while attacking".
    r.push_back(Rule{re(R"(^triggers lv\. (\d+) (.+?) while standing still(?:\. cooldown: [\d.]+ ?s)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("TriggeredSkill", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         mod.conditions.push_back({"stands still to trigger gear skills"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Weakness Infiltration: "+30% Infiltration Effect taken by enemies for 4 s when the supported skill deals damage":
    // every Infiltration's effect, always up on the dummy.
    r.push_back(Rule{re(std::string("^") + kNum +
                        R"(% infiltration effect taken by enemies for [\d.]+ ?s when the supported skill deals damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (const char* stat : {"FireInfiltrationEffect", "ColdInfiltrationEffect", "LightningInfiltrationEffect"})
                             out.push_back(make(stat, ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    // Follower (Ishtar's Coercion): "Inflicts Paralysis on enemies within 10m of this unit when casting the
    // supported skill": the dummy, by the Follower, is Paralyzed.
    r.push_back(Rule{re(R"(^inflicts paralysis on enemies within [\d.]+ ?m of this unit when casting the supported skill$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("InflictParalysis", ModType::Flag, 100.0));
                         return true;
                     }});
    // Follower: "+8% additional Affliction Effect for allies for 4 s when this skill deals damage" (its uptime is the
    // Follower line's).
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional affliction effect for allies for [\d.]+ ?s when this skill deals damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AfflictionEffect", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // Grudge: "When the supported skill deals damage to a Cursed target, there is a +50% chance to Paralyze it".
    r.push_back(Rule{re(std::string(R"(^when the supported skill deals damage to a cursed target, there is an? )") + kNum +
                        R"(% chance to paralyze it$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("InflictParalysis", ModType::Flag, std::stod(m[1].str()));
                         mod.conditions.push_back({"cursed"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Ishtar's Arcane Circle (follower): "Grants 1 stack of Mystic Spread to allies when casting this skill. ...".
    // Mystic Spread (tlidb): "+14% additional Spell Damage for 8s, stacks up to 4 time(s)"; the engine counts the
    // stacks held (Config "mystic spread stacks").
            // Trinity: "Law of Trinity" (5x) / "Edict of Trinity" (6x), tlidb hovers; SkillDps (trinityHit).
    // Ranger's Dirge: "While having Fervor, gains Attack Aggression and Spell Aggression, and +200% Attack Aggression and
    // Spell Aggression Effect": both Aggressions and their Effect while the build has Fervor. Its "Loses Fervor when
    // there are no enemies in Proximity" changes nothing: the player stands in Proximity of the dummy (owner).
    r.push_back(Rule{re(R"(^while having fervor, gains attack aggression and spell aggression, and \+?([\d.]+)% attack aggression and spell aggression effect$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (Mod mod : {make("GainAttackAggression", ModType::Flag, 1.0), make("GainSpellAggression", ModType::Flag, 1.0),
                                         make("AttackAggressionEffect", ModType::Increased, std::stod(m[1].str())),
                                         make("SpellAggressionEffect", ModType::Increased, std::stod(m[1].str()))}) {
                             mod.conditions.push_back({"fervor"});
                             out.push_back(std::move(mod));
                         }
                         return true;
                     }});
    // Goddess of Knowledge's Dirge: "+2% additional damage per 3 points of your lowest attribute among Strength,
    // Dexterity, and Intelligence. (Up to 80%. If the lowest attributes are tied, ...)": SkillDps (group "per|cap").
    r.push_back(Rule{re(R"(^\+?([\d.]+)% additional damage per (\d+) points of your lowest attribute among strength, dexterity,? and intelligence\.? ?\(up to ([\d.]+)%.*$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("LowestAttributeDamage", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str() + "|" + m[3].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(law|edict) of trinity$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TrinityMultiplier", ModType::Base, m[1].str() == "law" ? 5.0 : 6.0));
                         return true;
                     }});
}

// Mystic Mercury, Kitty Express, Elixirs, Cohesion, lines left out with a reason, Burning Shot and Scorching Beam.
TOB_NOINLINE void addMercuryAndElixirRules(std::vector<Rule>& r) {
    // Unsullied Blade's Mystic Mercury and Realm of Mercury (SkillDps works out the cycle).
    r.push_back(Rule{re(R"(^gains mystic mercury$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MysticMercurySource", ModType::Flag, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^upon reaching max mercury pts, mystic mercury becomes realm of mercury\. realm of mercury consumes ([\d.]+) mercury pts every second\..*$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("RealmDrain", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^mystic mercury still exists when it becomes realm of mercury and retains ([\d.]+)% effect$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MysticRetain", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Born to Cleanse: "- 30% additional Mana restoration for Realm of Mercury" (its 15% an attack).
    r.push_back(Rule{re(R"(^([+-]) ?([\d.]+)% additional mana restoration for realm of mercury$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("RealmManaRestored", ModType::Additional, (m[1].str() == "-" ? -1.0 : 1.0) * std::stod(m[2].str())));
                         return true;
                     }});
    // Baptism of Purity: "... records 20% of the non-Channeled Attack Elemental Hit Damage dealt to this enemy. Every
    // 0.5 s, it casts Mercury Baptism on all enemies within it and gains 5 Mercury Pts".
    r.push_back(Rule{re(R"(^inside realm of mercury, selects the enemy .*records ([\d.]+)% of the non-channeled attack elemental hit damage .*gains ([\d.]+) mercury pts$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("BaptismRecord", ModType::Base, std::stod(m[1].str())));
                         out.push_back(make("BaptismPts", ModType::Base, std::stod(m[2].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^mercury baptism inflicts an infiltration effect of the same type as the highest recorded damage\..*$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("BaptismInfiltration", ModType::Flag, 1.0));
                         return true;
                     }});
    // Unsullied Blade: "Bonus and additional bonus to Spell Damage and also apply to Attack Damage" (SkillDps copies them).
    r.push_back(Rule{re(R"(^bonus and additional bonus to spell damage (?:and )?also apply to attack damage$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SpellDamageAlsoAttack", ModType::Flag, 1.0));
                         return true;
                     }});
    // Trinity: "Gains Elemental Resistance Penetration equal to your minimum effective Elemental Resistance" (SkillDps).
    r.push_back(Rule{re(R"(^gains elemental resistance penetration equal to your minimum effective elemental resistance$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("PenFromMinElementalResistance", ModType::Flag, 1.0));
                         return true;
                     }});
    // Cruelty's buff (rewritten in preprocess): additional Aura Effect per stack, its max stacks and each stack's
    // duration; and the stacks gained a hit on an Elite (the dummy is one), on average. CalcContext::auraBuffStacks works
    // out the stacks held from these and the attack rate (owner, 2026-11-09).
    r.push_back(Rule{re(R"(^aura buff stacks ([\d.]+) (\d+) for ([\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AuraBuffPerStack", ModType::Base, std::stod(m[1].str())));
                         out.push_back(make("AuraBuffMaxStacks", ModType::Base, std::stod(m[2].str())));
                         out.push_back(make("AuraBuffDuration", ModType::Base, std::stod(m[3].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(?:gains \d+ stacks? of buffs upon defeating an enemy\. )?\+?([\d.]+)% chance to gain (\d+) stacks? of buffs when hitting an elite$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod gain = make("AuraBuffGain", ModType::Base, std::stod(m[1].str()) / 100.0 * std::stod(m[2].str()));
                         gain.group = m[2].str();   // the stacks a success gives (the Dummy rolls the chance)
                         out.push_back(std::move(gain));
                         return true;
                     }});
    // Kitty Express: "Gains 1 stack of Feline Stimulant when triggering a Main Skill"; Azure Gunslinger: "Gains 1 stack of
    // Pure Heart when using an Attack Mobility Skill". Both at max on the dummy (owner, 2026-10-31); the buffs are in
    // SkillDps. Their max stacks: "+2 to Max Feline Stimulant stacks", "+1 Max Pure Heart Stacks".
    r.push_back(Rule{re(R"(^gains 1 stack of (feline stimulant|pure heart) when (?:triggering a main skill|using an attack mobility skill)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make(m[1].str() == "pure heart" ? "PureHeartSource" : "FelineStimulantSource", ModType::Flag, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?(\d+) (?:to )?max (feline stimulant|pure heart) stacks$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make(m[2].str() == "pure heart" ? "MaxPureHeart" : "MaxFelineStimulant", ModType::Base,
                                            std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^grants 1 stack of mystic spread to allies when casting this skill(?:\..*)?$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MysticSpread", ModType::Flag, 1.0));
                         return true;
                     }});
    // Pedigree of Gods (slate): "Gains Blur per 5 stacks of Wilt inflicted": a Blur source once that many Wilt stacks
    // land recently.
    r.push_back(Rule{re(R"(^gains blur per (\d+) stacks? of wilt inflicted$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("BlurSource", ModType::Flag, 1.0);
                         mod.conditions.push_back({"", false, "wilt stacks recently", std::stod(m[1].str())});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Elixir Skill Effect (Sage, owner 2026-10-28: it scales everything an Elixir gives). group: "bottle" for the Scent
    // Bottles' Elixirs only (Artificial Moon), "max|N" while affected by no more than N Elixirs (Tailored Remedy),
    // "after|N|T" for T s after every N Elixir casts (Scent of Ambition).
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?elixir skill effect$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ElixirEffect", m[2].matched ? ModType::Additional : ModType::Increased,
                                            std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?elixir skill effect for the elixir skills from any scent bottle$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ElixirEffect", m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
                         mod.group = "bottle";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional elixir skill effect while affected by no more than (\d+) elixir skills?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ElixirEffect", ModType::Additional, std::stod(m[1].str()));
                         mod.group = "max|" + m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional elixir skill effect after casting elixir skills? (\d+) times?(?:\(s\))?\.? lasts for ([\d.]+) ?s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ElixirEffect", ModType::Additional, std::stod(m[1].str()));
                         mod.group = "after|" + m[2].str() + "|" + m[3].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?elixir skill effect duration$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ElixirDuration", m[2].matched ? ModType::Additional : ModType::Increased,
                                            std::stod(m[1].str())));
                         return true;
                     }});
    // "Elixir Skills gain 4 Charging Progress every second" (15 make a charge).
    // Hyper Metabolism: "The supported skill gains 0.95 Charging Progress every second" (the support's own Elixir).
    r.push_back(Rule{re(R"(^gains ([\d.]+) charging progress every second\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ElixirChargingProgress", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Medicinal Buildup: "When casting the supported skill, gains 20% of the skill's Charging Progress": each cast gives
    // back that share of a full charge (owner, 2026-11-11). Elixirs.cpp.
    r.push_back(Rule{re(R"(^when casting the supported skill, gains ([\d.]+)% of the skill's charging progress$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ElixirChargeRefund", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^elixir skills gain ([\d.]+) charging progress every second$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ElixirChargingProgress", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Everlasting Nectar: "140% of the bonus applied to Max Life or Max Mana is also applied to Elixir Skill Effect,
    // up to +50%". group = the cap.
    r.push_back(Rule{re(R"(^([\d.]+)% of the bonus applied to max life or max mana is also applied to elixir skill effect, up to \+?([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ElixirEffectFromLife", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Licorice Note: "Obtain a Basic Scent Bottle, ... The second Active Skill slot is treated as the Basic Scent
    // Bottle"; Licorice Tincture Blend: "Obtain a Special Scent Bottle, ... The third Active Skill slot is treated as the
    // Special Scent Bottle". Their Ingredients are kept with that skill in the build (the Hero tab's Scent Bottle page).
    r.push_back(Rule{re(R"(^obtain a (basic|special) scent bottle,.* the (second|third) active skill slot is treated as the (?:basic|special) scent bottle$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make(m[1].str() == "basic" ? "ScentBottleSlot" : "SpecialScentBottleSlot", ModType::Base,
                                            m[2].str() == "second" ? 2.0 : 3.0));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^elixir skills from (?:basic|special|any) scent bottle can be equipped with \d+ (?:additional )?ingredients?.*$)"),
                     [](const std::smatch&, std::vector<Mod>&, std::string&) { return true; }});
    // Pungent Stimulant Salt: "Every 6 s, randomly prepares an installed Empower or Curse Skill while an Elixir Skill
    // of the Basic Scent Bottle is active" and "260% of the Skill Effect Bonus applied to Elixir Skills of the Basic
    // Scent Bottle is also applied to its prepared Curse Skills, up to +70%" (group = "curse|70").
    r.push_back(Rule{re(R"(^every ([\d.]+) ?s, randomly prepares an installed empower or curse skill while an elixir skill of the basic scent bottle is active$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("PreparesSkill", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([\d.]+)% of the skill effect bonus applied to elixir skills of the basic scent bottle is also applied to its prepared (empower|curse) skills, up to \+?([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("PreparedEffectShare", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str() + "|" + m[3].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Cohesion: "+40% additional Critical Strike Rating for the next Main Skill used every 1 s". One use per interval
    // gets it (owner, 2026-10-28); the engine blends a boosted and a plain pass by that share of uses. group = the
    // interval in seconds.
    r.push_back(Rule{re(std::string("^") + kNum +
                        R"(% additional critical strike rating for the next main skill used every ([\d.]+) ?s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("CritRating", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"cohesion boost"});
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Blend and core talent lines for skill kinds or mechanics the engine does not model yet: they fail with a
    // reason, never silently.
    for (auto [pattern, reason] : {
             // Dual Kismet: Banshee: a buff after each Ill Omen trigger, whose uptime needs the enemy's Max Life (owner:
         // left out until there is a way to model it).
         std::pair{R"(after triggering ill omen)",
                   "buffs after triggering Ill Omen depend on the enemy's Max Life, which is not modelled"},
             std::pair{R"(^doubles max warcry skill effects$)", "Warcry skill effects are not modelled yet"},
             // Origin Tartarus's Safeguard Ring: takes the player's Ignite, Numbed, Frostbite and Wilt off the dummy and
             // curses it instead (left out for now, owner 2026-10-30).
             std::pair{R"(removes ignite, numbed, frostbite, and wilt from all units within sentry range)",
                       "Safeguard Ring's removal of the player's ailments is not modelled yet"},

         }) {
        const std::string why = reason;
        r.push_back(Rule{re(std::string("^(?=.*(?:") + pattern + ")).*$"),
                         [why](const std::smatch&, std::vector<Mod>&, std::string& err) {
                             err = why;
                             return false;
                         }});
    }
    // Sacrifice (core talent): "Changes the base effect of Tenacity Blessing to: +8% additional damage" per stack.
    r.push_back(Rule{re(std::string(R"(^changes the base effect of tenacity blessing to: )") + kNum + R"(% additional damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TenacityBase", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    // Spell Ripple (prism core talent): "Main Spell Skills on hit have a 50% chance to spawn a Pulse, dealing True
    // Damage equal to 150% of Hit Damage. Interval: 0.03s" (the interval is cut off in preprocessing; the engine uses
    // the card's 0.03 s).
    r.push_back(Rule{re(std::string("^main spell skills on hit have an? ") + kNum +
                        "% chance to spawn a pulse, dealing true damage equal to " + kNum + R"(% of hit damage\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("RippleChance", ModType::Base, std::stod(m[1].str())));
                         out.push_back(make("RipplePercent", ModType::Base, std::stod(m[2].str())));
                         return true;
                     }});
    // Burning Shot's explosion (tlidb): "This skill causes an explosion upon hitting an Ignited enemy, dealing True
    // Damage equal to 100% of the Ignite DPS taken by the enemy to enemies within a 3m radius. This effect's
    // Cooldown for the same enemy: 5s". Value = % of Ignite DPS, group = cooldown (s).
    r.push_back(Rule{re(R"(^this skill causes an explosion upon hitting an ignited enemy, dealing true damage equal to )"
                        R"((\d+(?:\.\d+)?)% of the ignite dps taken by the enemy to enemies within an? [\d.]+ ?m radius\.? )"
                        R"(this effect's cooldown for the same enemy: ([\d.]+) ?s\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("IgniteExplosion", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Burning Shot: Fiery Blast: "When a Projectile of the supported skill hits, +20% additional damage for the
    // explosion for every stack of Ignite the enemy has" (one line: the stacks add into one multiplier).
    r.push_back(Rule{re(std::string(R"(^when a projectile hits, )") + kNum +
                        R"(% additional damage for the explosion for every stack of ignite the enemy has$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ExplosionDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.per = PerStat{"ignite stacks", 1.0, std::nullopt, false, std::nullopt};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Burning Shot: Ignition: "When the supported skill's explosions deal damage, +34% additional Ignite Damage
    // taken by enemies for 4 s". group = duration (s).
    r.push_back(Rule{re(std::string(R"(^when the supported skill's explosions deal damage, )") + kNum +
                        R"(% additional ignite damage taken by enemies for ([\d.]+) ?s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ExplosionIgniteDamageTaken", ModType::Additional, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Scorching Beam: Disintegrate: "For each stack of Ignite additionally inflicted, +21% additional Ignite Damage".
    r.push_back(Rule{re(std::string(R"(^for each stack of (ignite|wilt|trauma) additionally inflicted, )") + kNum +
                        R"(% additional (ignite|wilt|trauma) damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         if (m[1].str() != m[3].str()) {
                             err = "counts one ailment's stacks for another's damage";
                             return false;
                         }
                         Mod mod = make(std::string(m[3].str() == "ignite" ? "IgniteDamage" : m[3].str() == "wilt" ? "WiltDamage" : "TraumaDamage"),
                                        ModType::Additional, std::stod(m[2].str()));
                         mod.per = PerStat{"additional " + m[1].str() + " stacks", 1.0, std::nullopt, false, std::nullopt};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "Inflicts 2 additional stack(s) of Numbed": added to the skills' one stack on the dummy, and to each of Feline
    // Figure's firings (owner, 2026-11-10; Ailments.cpp numbed).
    r.push_back(Rule{re(std::string("^inflicts ") + kNum + R"( additional stacks? of numbed$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("NumbedExtraStacks", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Other ways of Numbing, on top of the skills' one stack (owner, 2026-11-10; Ailments.cpp otherNumbStacks): Thunder
    // Spike's True Body adds 1 stack of its own; Thunder Spike: Numb's chance per Shadow hit stacks; the gear line every
    // interval.
    // Its interval rides in the group ("true body|0", filled from the line's cut "Interval: N s" in ModParserLine.cpp):
    // each application is a stack group of its own, put on at most once an interval and only on a use (Ailments.cpp).
    r.push_back(Rule{re(R"(^(?:when the skill's shadow strike true body hits an enemy, it|the skill's shadow strike true body) inflicts (\d+) stacks? of numbed on enemies within .*$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("NumbedOwnStacks", ModType::Base, std::stod(m[1].str()));
                         // Takes "Inflicts N additional stack(s) of Numbed" (owner, 2026-11-22).
                         mod.group = "true body|0";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([\d.]+)% chance to inflict (\d+) stacks? of numbed on enemies within a [\d.]+ ?m radius when the supported skill's shadows hit an enemy$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ShadowNumbChance", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Assassin slate: "Consumes 3 stack(s) of Agility Blessing when dealing Lightning Damage to inflict 2 stack(s) of
    // Numbed ... Interval: 1 s" (owner: every interval while 3 Blessings are there to spend).
    r.push_back(Rule{re(R"(^consumes (\d+) stacks? of agility blessing when dealing lightning damage to inflict (\d+) stacks? of numbed on enemies within [\d.]+ ?m around the target(?:\. interval: ?([\d.]+) ?s)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("NumbedFromAgility", ModType::Base, std::stod(m[2].str()));
                         mod.group = m[1].str() + "|" + (m[3].matched ? m[3].str() : "1");
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Thundercloud: Thunderous Blow: you and your minions get it; 3 stacks a hit, once a second for each target.
    r.push_back(Rule{re(R"(^all units within the supported skill's area gains a buff: inflicts (\d+) stacks? of numbed on hit(?:\. the effect has a ([\d.]+) ?s interval for each target)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("NumbedPerInterval", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].matched ? m[2].str() : "1";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Voltaic Ripple: Jolt: 3 stacks held (owner, until a dummy test).
    r.push_back(Rule{re(R"(^while the supported skill lasts, inflicts (\d+) stacks? of numbed when reaping$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("NumbedOwnStacks", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Thunder Focus: Tremor: on the hits that consume Focus, K more stacks for every N Focus Pts consumed.
    r.push_back(Rule{re(R"(^for every ([\d.]+) focus pts consumed by the supported skill, (?:the supported skill )?inflicts (\d+) additional stacks? of numbed on hit$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("NumbedPerFocus", ModType::Base, std::stod(m[2].str()));
                         mod.group = m[1].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "Inflicts N additional stack(s) of Numbed on hit": the same as without "on hit".
    r.push_back(Rule{re(std::string("^inflicts ") + kNum + R"( additional stacks? of numbed on hit$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("NumbedExtraStacks", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Thundercloud: Alarmed Awakening: eats a Numbed stack once a second for its additional damage, up while the dummy
    // has one (owner).
    r.push_back(Rule{re(std::string("^(?:the supported skill )?consumes 1 stack of numbed on the enemy on hit, dealing ") + kNum + R"(% additional damage to the enemy over the next [\d.]+ ?s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"numbed"});
                         out.push_back(std::move(mod));
                         out.push_back(make("ConsumesNumbed", ModType::Flag, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^numbed stacks (\d+) every ([\d.]+) s from lightning damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("NumbedPerInterval", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Thunder Manipulator: "+45% additional Max Lightning Damage to an enemy when they have at least 10 stack(s)
    // of Numbed".
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional max lightning damage to an enemy when they have )"
                        R"(at least (\d+) stacks? of numbed$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MaxDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.damageTypes = bit(DamageType::Lightning);
                         mod.conditions.push_back({"", false, "numbed stacks", std::stod(m[2].str())});
                         out.push_back(std::move(mod));
                         return true;
                     }});
}

} // namespace

// Coverage Set 3 (owner, 2026-12-04).
TOB_NOINLINE void addSet3GearRules(std::vector<Rule>& r) {
    // Followers' curses (owner, 2026-12-04): on the monster, so they count for you, and they take slots in its one curse
    // limit, shared with yours. "Followers can inflict 4 additional Curse(s)" raises that shared limit (ASSUMED: else the
    // line would do nothing). Origin Tartarus: Safeguard Ring's Brand of Agony: "Can inflict 1 additional Curse(s), and
    // units within the Safeguard Ring summoned by this skill are cursed by Lv. 20 Entangled Pain": a slot more and the
    // curse on the dummy, as a triggered curse (the curse limit keeps the best ones).
    r.push_back(Rule{re(R"(^followers can inflict (\d+) additional curses?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxCurses", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(?:brand of agony ?: ?)?can inflict (\d+) additional curses?, and units within the safeguard ring summoned by this skill are cursed by lv\. (\d+) (.+?)\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxCurses", ModType::Base, std::stod(m[1].str())));
                         Mod curse = make("TriggeredSkill", ModType::Base, std::stod(m[2].str()));
                         curse.group = m[3].str();
                         out.push_back(std::move(curse));
                         return true;
                     }});
    // Main-hand weapon for Spells (CalcContext::mainHandForSpells).
    r.push_back(Rule{re(R"(^adds ([\d.]+)% of the main-hand weapon damage to spells$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MainHandToSpells", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^adds ([\d.]+)% of main-hand weapon's critical strike rating to the base critical strike rating of spell skills$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MainHandCritToSpells", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Hare's Agility: "When exiting Stand Still, gains 1 stack of buff that lasts for 2s, up to 5 times. +14% additional
    // damage dealt to enemies in proximity for each stack of buff. +8% Attack Speed". Never up in a standing fight; with
    // Config "standing still while attacking" off (moving while attacking) at its max stacks (ASSUMED). The Attack
    // Speed is the buff's, once (ASSUMED).
    r.push_back(Rule{re(R"(^when exiting stand still, gains 1 stack of buff that lasts for [\d.]+ ?s, up to (\d+) times?\. \+?([\d.]+)% additional damage dealt to enemies in proximity for each stack of buff\. \+?([\d.]+)% attack speed$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const double stacks = std::stod(m[1].str());
                         Mod damage = make("Damage", ModType::Additional, std::stod(m[2].str()) * stacks);
                         damage.conditions = {{"moving while attacking"}, {kNotInProximity, true}};
                         Mod speed = make("AttackSpeed", ModType::Increased, std::stod(m[3].str()));
                         speed.conditions = {{"moving while attacking"}};
                         out.push_back(std::move(damage));
                         out.push_back(std::move(speed));
                         return true;
                     }});
    // A prism's core_add gives Hare's Agility as its two lines: the first only says how the stacks come (5 at most), the
    // second carries the bonus, at those 5 stacks.
    r.push_back(Rule{re(R"(^when exiting stand still, gains 1 stack of buff that lasts for [\d.]+ ?s, up to \d+ times?$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("HaresAgilityStacks", ModType::Flag, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?([\d.]+)% additional damage dealt to enemies in proximity for each stack of buff\. \+?([\d.]+)% attack speed$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         constexpr double kStacks = 5.0;   // Hare's Agility's first line: "up to 5 times"
                         Mod damage = make("Damage", ModType::Additional, std::stod(m[1].str()) * kStacks);
                         damage.conditions = {{"moving while attacking"}, {kNotInProximity, true}};
                         Mod speed = make("AttackSpeed", ModType::Increased, std::stod(m[2].str()));
                         speed.conditions = {{"moving while attacking"}};
                         out.push_back(std::move(damage));
                         out.push_back(std::move(speed));
                         return true;
                     }});
}

// Coverage Set 3, the Warlock and Demolisher slates (owner, 2026-12-04).
TOB_NOINLINE void addSet3SlateRules(std::vector<Rule>& r) {
    // Warlock: "For every +2% Ignite, Wilt, and Trauma Chance, +1% Ignite, Wilt, and Trauma Damage respectively".
    r.push_back(Rule{re(R"(^for every \+?([\d.]+)% ignite, wilt,? and trauma chance, \+?([\d.]+)% ignite, wilt,? and trauma damage respectively$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         const double step = std::stod(m[1].str());
                         if (step <= 0.0) {
                             err = "a step of 0";
                             return false;
                         }
                         out.push_back(make("AilmentDamagePerChance", ModType::Base, std::stod(m[2].str()) / step));
                         return true;
                     }});
    // Demolisher: "Inflicts Paralysis on enemies within 15m when casting a Demolisher Skill": while the main skill is one.
    r.push_back(Rule{re(R"(^inflicts paralysis on enemies within [\d.]+ ?m when casting a demolisher skill$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("InflictParalysis", ModType::Flag, 1.0);
                         mod.requiredTags = bit(SkillTag::Demolisher);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "Demolisher Skills deal +10% additional damage to Paralysis enemies. Bonuses to Paralysis are also applied to this
    // bonus": scaled as Paralysis is (Paralysis Effect, Crowd Control Effects).
    r.push_back(Rule{re(R"(^demolisher skills deal \+?([\d.]+)% additional damage to paraly[sz](?:is|ed) enemies\. bonuses to paralysis are also applied to this bonus$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Demolisher);
                         mod.conditions.push_back({"paralyzed"});
                         mod.effectStat = "ParalysisEffect";
                         out.push_back(std::move(mod));
                         return true;
                     }});
}

// Coverage Set 4 (owner, 2026-12-04): Noble and Magnificent support lines with a general rule.
TOB_NOINLINE void addSet4SupportRules(std::vector<Rule>& r) {
    const std::string sup = "(?:for the supported skill )?";
    const std::string times = R"( stacks up to (\d+) times?(?:\(s\))?$)";
    // J2: stacks on the dummy. Thornfield: Retribution, "every 0.6 s while within the supported skill's Terra": you stand
    // in your Terra, so at max. Lightning Beam: Relentless, "For 2s, +3% ... every time it is used": min(max, uses a
    // second x seconds).
    r.push_back(Rule{re("^" + std::string(kNum) + "% additional damage " + sup +
                        R"(every [\d.]+ ?s while within the supported skill's terra\.)" + times),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("Damage", ModType::Additional, std::stod(m[1].str()) * std::stod(m[2].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^for ([\d.]+) ?s, )" + std::string(kNum) + "% additional damage " + sup + R"(every time it is used\.)" + times),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
                         PerStat per{"casts per second", 1.0 / std::stod(m[1].str())};
                         per.exact = true;
                         per.maxSteps = std::stod(m[3].str());
                         mod.per = per;
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // J3: the dummy is at the center and in close range; Config turns each off.
    r.push_back(Rule{re("^(?:the supported skill )?(?:deals )?up to " + std::string(kNum) + "% additional damage to enemies at the center$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"enemy not at the center", true});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(?:the supported skill )?(?:deals )?more damage to enemies that are closer within [\d.]+ ?m, dealing up to )" +
                        std::string(kNum) + R"(% additional damage to enemies within [\d.]+ ?m$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"enemy not at close range", true});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // J4: the damage types the skill deals (CalcContext::damageTypesDealt). Elemental Conversion's "of the corresponding
    // type": each Non-Physical type the skill deals takes it on its own damage (ASSUMED).
    r.push_back(Rule{re("^" + std::string(kNum) + "% additional damage of the corresponding type " + sup +
                        "for each type of non-physical damage dealt recently$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (const auto& [name, type] : {std::pair{"fire", DamageType::Fire}, std::pair{"cold", DamageType::Cold},
                                                          std::pair{"lightning", DamageType::Lightning}, std::pair{"erosion", DamageType::Erosion}}) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.damageTypes = bit(type);
                             mod.conditions.push_back({"", false, std::string(name) + " damage dealt", 1.0});
                             out.push_back(std::move(mod));
                         }
                         return true;
                     }});
    r.push_back(Rule{re("^" + std::string(kNum) + "% additional elemental damage " + sup +
                        "if it has dealt all types of elemental damage recently$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.damageTypes = kElementalMask;
                         mod.conditions.push_back({"", false, "elemental damage types dealt", 3.0});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // J8: debuffs on the dummy. Atrophy-style supports: "When the supported skill deals damage, inflict Weaken on the
    // enemy and +15% additional Erosion Damage taken by the enemy": always up. Ice Puppet's prison: 4 stacks on a
    // Frostbitten dummy. Atalanta's Claw Mark: up its seconds out of every interval. Quagmire: per curse on the dummy.
    r.push_back(Rule{re("^when the supported skill deals damage, inflict weaken on the enemy and " + std::string(kNum) +
                        "% additional erosion damage taken by the enemy$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("InflictWeaken", ModType::Flag, 1.0));
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                         mod.damageTypes = bit(DamageType::Erosion);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^focus energy to create an ice prison near yourself and the pact holder, which debuffs frostbitten enemies )"
                        R"(inside every second and makes them take )" + std::string(kNum) +
                        R"(% additional cold damage, up to (\d+) stacks, for [\d.]+ ?s\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()) * std::stod(m[2].str()));
                         mod.damageTypes = bit(DamageType::Cold);
                         mod.conditions.push_back({"frostbitten"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^every ([\d.]+) ?s, if there are enemies within [\d.]+ ?m of you, inflicts claw mark on enemies within [\d.]+ ?m, )"
                        "causing them to take " + std::string(kNum) + R"(% additional physical damage for ([\d.]+) ?s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const double up = std::min(1.0, std::stod(m[3].str()) / std::stod(m[1].str()));
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[2].str()) * up);
                         mod.damageTypes = bit(DamageType::Physical);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re("^terra skills deal " + std::string(kNum) + "% additional damage to an enemy for every curse effect on the enemy$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Terra);
                         mod.per = PerStat{"curses on enemy", 1.0};
                         mod.conditions.push_back({"cursed"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // J9: Pain Amplification, at Max Affliction as Magmaskull (CalcContext::maxAffliction). The Psychic slate's bonus
    // (inertPatterns) is up only its first seconds against the one dummy.
    r.push_back(Rule{re("^" + std::string(kNum) + "% additional damage over time against enemies with max affliction(?: for the supported skill)?$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxAfflictionDotDamage", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // J10: the Nether King slate's "+1% additional Erosion Damage on Hit. Stacks up to 12 time(s). Lasts 3 s": at max.
    r.push_back(Rule{re("^" + std::string(kNum) + R"(% additional erosion damage on hit\.)" + times.substr(0, times.size() - 1) +
                        R"(\. lasts [\d.]+ ?s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("HitDamage", ModType::Additional, std::stod(m[1].str()) * std::stod(m[2].str()));
                         mod.damageTypes = bit(DamageType::Erosion);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // J7 (owner, 2026-12-04): repeats on crit chance and double damage chance, from the first pass's chances.
    // Fire Burst: Violent Blast: one more cast for each cast that crits (CalcContext::triggeredCasts).
    r.push_back(Rule{re(R"(^when the supported skill lands a critical strike, triggers the supported skill on the target once$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("CritRetrigger", ModType::Flag, 1.0));
                         return true;
                     }});
    // Marked Rain of Arrows: Threads of Arrows; Electrifying Shot: Multishot (CalcContext::projectileCount).
    r.push_back(Rule{re(R"(^when using the supported skill, there is a chance to double the projectile quantity\. this chance is )"
                        R"(equal to the critical strike chance(?: of the supported skill)?$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("CritDoublesProjectiles", ModType::Flag, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^for every \+?([\d.]+)% double damage chance the supported skill has, \+?([\d.]+)% chance to double projectile quantity$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("DoubleDamageDoublesProjectiles", ModType::Base, std::stod(m[2].str()) / std::stod(m[1].str())));
                         return true;
                     }});
    // Unstoppable Force (a prism's core): CalcContext::attackDps puts a Finisher in Multistrike at the chain's last count.
    r.push_back(Rule{re(R"(^when a combo finisher is in multistrike ?, it is guaranteed to deal damage equal to the max multistrike count$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("FinisherMaxMultistrike", ModType::Flag, 1.0));
                         return true;
                     }});
    // Dark Advance (a prism's core): "+50% additional Cooldown Recovery Speed to Dark Gate": Dark Gate's own cooldown, so
    // its Euphoria is up more of the time (load/Skills.cpp reads the buff's cooldown in its own context).
    r.push_back(Rule{re("^" + std::string(kNum) + "% additional cooldown recovery speed to dark gate$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("CooldownRecoverySpeed", ModType::Additional, std::stod(m[1].str()));
                         mod.skillScope = "Dark Gate";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Sweeping Fury (a prism's core): the ring cast's weight, chance x (1 + its additional damage) (CalcContext::sweepingFury).
    r.push_back(Rule{re(R"(^on hit, main ranged horizontal projectile skills have a ([\d.]+)% chance to cast an additional main skill, )"
                        R"(whose projectiles fire in a ring and deal ([+-]?[\d.]+)% additional damage)"
                        R"((?:\. interval: [\d.]+ ?s)?(?:\. does not affect sentry skills, vertical skills, and channeled skills)?\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const double weight = std::min(1.0, std::stod(m[1].str()) / 100.0) * (1.0 + std::stod(m[2].str()) / 100.0);
                         out.push_back(make("SweepingFuryRing", ModType::Base, weight));
                         return true;
                     }});
    // God of War's Blessing (owner, 2026-12-04; sheet: 2 stacks took Movement Speed 16% -> 36% and Skill Area 0 -> 20%):
    // +10% Movement Speed, +10% Skill Area and +0.5 Projectile Quantity a stack (2 stacks gave 1 projectile). Vorax Limb:
    // Neck's "Gains 2 stack(s)" are held all the time.
    r.push_back(Rule{re(R"(^gains (\d+) stacks?(?:\(s\))? of god of war's blessing$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const double stacks = std::stod(m[1].str());
                         out.push_back(make("MovementSpeed", ModType::Increased, 10.0 * stacks));
                         out.push_back(make("SkillArea", ModType::Increased, 10.0 * stacks));
                         out.push_back(make("ProjectileQuantity", ModType::Base, 0.5 * stacks));
                         return true;
                     }});
    // Miraculous Touch (a prism's core): CalcContext::miraculousGains.
    r.push_back(Rule{re(R"(^triggers miraculous gain when casting an elixir skill$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MiraculousGain", ModType::Flag, 1.0));
                         return true;
                     }});
    // J11: a prism's cap on the projectiles fired (CalcContext::projectileCount).
    r.push_back(Rule{re(R"(^projectile quantity upper limit: (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ProjectileQuantityCap", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // J5: cooldowns (CalcContext::fixedCooldownCasts; Cooldown Recovery Speed applies) and a fixed Attack Speed.
    // Bombard: Cannon's "only attacks once" (one shell a use) is not modelled: ASSUMED no change to a use's damage.
    r.push_back(Rule{re(R"(^(?:the supported skill )?(?:now has|only attacks once and has) an? ([\d.]+) ?s cooldown$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SkillCooldownSet", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?([\d.]+) ?s to the cooldown(?: of the supported skill)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SkillCooldownAdd", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^the supported skill's attack speed is fixed at ([\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AttackSpeedFixed", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
}

void addGearLineRules(std::vector<Rule>& r) {
    addSet4SupportRules(r);
    addSet3GearRules(r);
    addSet3SlateRules(r);
    addLegendaryAndFollowerRules(r);
    addMercuryAndElixirRules(r);
}

} // namespace tob::parser
