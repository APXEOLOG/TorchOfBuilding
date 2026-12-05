// rules(), first part (ModParserLine.cpp tries the parts in order; the first rule that matches wins): offence.
// Sentries, Spacetime Illusion, Jumps, aura and skill-area lines, enemy debuffs, crit and added damage, attributes,
// Spell Burst, crit and speed, skill levels, granted buffs and the single-stat lines of the tables below.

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

// "+X% <words>" / "+X <words>" lines whose words name a single stat.
struct StatWords {
    const char* words;
    const char* stat;
    ModType type;
};

constexpr StatWords kPercentStats[] = {
    {"projectile speed", "ProjectileSpeed", ModType::Increased},
    // The player's Movement Speed (tlidb: 6.5 m/s base). Parsed for lines that read it; nothing does yet.
    {"movement speed", "MovementSpeed", ModType::Increased},
    // Focus Pts gained (tlidb manual): how often a Focus skill fires its own strike, which is not the main skill.
    // Parsed; the main skill's DPS does not read it.
    {"focus speed", "FocusSpeed", ModType::Increased},
    // Sentries' attack rate (tlidb Sentry manual: worked out like Attack and Cast Speed). Only Sentries have it.
    {"sentry skill cast frequency", "SentryCastFrequency", ModType::Increased},
    {"spacetime illusion cast frequency", "IllusionCastFrequency", ModType::Increased},
    {"cast frequency", "SentryCastFrequency", ModType::Increased},
    // How much of the Damage Over Time counts toward Ill Omen's stacks (ASSUMED: the bonuses add up and scale it).
    {"ill omen cumulative efficiency", "IllOmenEfficiency", ModType::Increased},
    // Read by lines like Endless Frenzy's "for every +1% Knockback distance".
    {"knockback distance", "KnockbackDistance", ModType::Increased},
    // Moto's Overload buff on Minions (SkillDps "Synthetic Troops"): Skill Effect Duration and Empower Effect bonuses
    // count for it too (tlidb Overload hover).
    {"overload duration", "OverloadDuration", ModType::Increased},
    {"overload effect", "OverloadEffect", ModType::Increased},
    {"skill effect duration", "SkillEffectDuration", ModType::Increased},
    {"duration", "SkillEffectDuration", ModType::Increased},
    {"cooldown recovery speed", "CooldownRecoverySpeed", ModType::Increased},
    {"rage gained", "RageGained", ModType::Increased},   // Rehan: shortens the Berserk build-up (SkillDps)
    {"sealed mana compensation", "SealedManaCompensation", ModType::Increased},
    // Defences (tlidb Life, Mana, Shield; owner 2026-10-27), worked out by Defence.cpp. "gear Energy Shield" is local
    // to the item it is on.
    {"max life", "MaxLife", ModType::Increased},
    {"max mana", "MaxMana", ModType::Increased},
    {"max energy shield", "MaxEnergyShield", ModType::Increased},
    {"gear energy shield", "GearEnergyShield", ModType::Increased},
    {"armor", "Armor", ModType::Increased},
    {"evasion", "Evasion", ModType::Increased},
    {"aura effect", "AuraEffect", ModType::Increased},
    {"curse effect", "CurseEffect", ModType::Increased},
    {"frostbite effect", "FrostbiteEffect", ModType::Increased},
    {"hasten effect", "HastenEffect", ModType::Increased},   // Goddess of Hunting's Dirge (Corroded)
    {"cold infiltration effect", "ColdInfiltrationEffect", ModType::Increased},
    {"fire infiltration effect", "FireInfiltrationEffect", ModType::Increased},
    {"lightning infiltration effect", "LightningInfiltrationEffect", ModType::Increased},
    {"spell aggression effect", "SpellAggressionEffect", ModType::Increased},
    {"attack aggression effect", "AttackAggressionEffect", ModType::Increased},
    {"night feather entanglement effect", "NightFeatherEffect", ModType::Increased},
    {"effect for selves of all realms", "SelvesEffect", ModType::Increased},
    {"fervor effect", "FervorEffect", ModType::Increased},
    {"torment effect", "TormentEffect", ModType::Increased},
    {"blur effect", "BlurEffect", ModType::Increased},
    {"intimidating effect", "IntimidatingEffect", ModType::Increased},
    {"crowd control effects", "CrowdControlEffect", ModType::Increased},
    {"crowd control effect", "CrowdControlEffect", ModType::Increased},
    {"inflicted paralysis effect", "ParalysisEffect", ModType::Increased},
    {"paralysis effect", "ParalysisEffect", ModType::Increased},
    // Escapist's Genius Idea Generator: Mind Domain's Whimsy stacks and Whimsy Signal.
    {"whimsy signal effect", "WhimsySignalEffect", ModType::Increased},
    {"whimsy effect", "WhimsyEffect", ModType::Increased},
    // Empower Skill buffs (tlidb Empower manual): base value x (1 + all non-additional bonuses) x additional ones.
    {"empower effect", "EmpowerEffect", ModType::Increased},
    // A Focus skill's buff (owner, 2026-11-03: its lines take Focus Effect). "+55% buff effect for the supported skill" is
    // on Focus Buff supports only.
    {"focus buff effect", "FocusEffect", ModType::Increased},
    {"focus effect", "FocusEffect", ModType::Increased},
    {"buff effect", "FocusEffect", ModType::Increased},
    // Warcry buffs (tlidb Warcry manual): the same form as Empower Effect, a stat of its own.
    {"warcry skill effect", "WarcryEffect", ModType::Increased},
    {"warcry effect", "WarcryEffect", ModType::Increased},
    {"origin of spirit magus effect", "OriginEffect", ModType::Increased},
    {"attack block chance", "AttackBlock", ModType::Base},
    {"spell block chance", "SpellBlock", ModType::Base},
    {"chance to deal double damage", "DoubleDamageChance", ModType::Base},
    // "+1.8% Double Damage Chance for Combo Finishers for every 1 Combo Point(s) consumed" (Knight of Pale Blue).
    {"double damage chance", "DoubleDamageChance", ModType::Base},
    {"intelligence", "Intelligence", ModType::Increased},
    {"strength", "Strength", ModType::Increased},
    {"dexterity", "Dexterity", ModType::Increased},
    // Multiplies the Combo Finisher only, a bucket of its own; sources add (owner).
    {"combo finisher amplification", "ComboFinisherAmplification", ModType::Base},
    // Durations and areas of effects counted as always up: no DPS effect on their own (owner), but kept as stats so
    // a line that turns them into damage can read them.
    {"curse duration", "CurseDuration", ModType::Increased},
    {"fervor duration", "FervorDuration", ModType::Increased},
    {"numbed duration", "NumbedDuration", ModType::Increased},
    // Frost-Seal: Deep Chill's nova fires while it lasts (Hit.cpp), so its duration counts there.
    {"frost-seal duration", "FrostSealDuration", ModType::Increased},
    {"tangle duration", "TangleDuration", ModType::Increased},
    {"aura area", "AuraArea", ModType::Increased},
    {"holy domain radius", "HolyDomainRadius", ModType::Increased},
    // Vendetta's Sting (owner, 2026-11-08; docs/review/vendetta-questions.md): Incisive's effect and duration, and
    // Vendetta's own Skill Area (shown on the sheet; Vendetta deals no damage itself).
    {"incisive effect", "IncisiveEffect", ModType::Increased},
    {"incisive duration", "IncisiveDuration", ModType::Increased},
    {"vendetta skill area", "VendettaArea", ModType::Increased},
    // Vengeful Night Wraith's Phantom (owner, 2026-11-08): its Vendetta's triggered casts.
    {"phantom damage", "PhantomDamage", ModType::Increased},
    {"warcry cooldown recovery speed", "WarcryCooldownRecoverySpeed", ModType::Increased},
    // Scales plain Mark, not Spectral Slash's (owner); Enhanced Mark untested.
    {"mark effect", "MarkEffect", ModType::Increased},
    // Scales Numbed's per-stack value (owner).
    {"numbed effect", "NumbedEffect", ModType::Increased},
    // Scales Frail's +15% Spell Damage taken, as Mark Effect scales Mark.
    {"frail effect", "FrailEffect", ModType::Increased},
};

// "+X% additional <words>": each its own multiplier on the stat.
constexpr StatWords kAdditionalStats[] = {
    {"movement speed", "MovementSpeed", ModType::Additional},
    {"knockback distance", "KnockbackDistance", ModType::Additional},
    {"intelligence", "Intelligence", ModType::Additional},
    {"strength", "Strength", ModType::Additional},
    {"dexterity", "Dexterity", ModType::Additional},
    {"fervor duration", "FervorDuration", ModType::Additional},
    {"numbed effect", "NumbedEffect", ModType::Additional},
    // Gemma's First Flake of Strange Snow: "-50% additional Frostbite Effect", a multiplier on the Frostbite bonus.
    {"frostbite effect", "FrostbiteEffect", ModType::Additional},
    // Chromatic Shot: Lightchaser: "+25% additional damage ratio granted by the supported skill's main attribute": the
    // 0.5% per main-stat point becomes 0.625% (owner, 2026-11-01).
    {"damage ratio granted by the supported skill's main attribute", "MainStatDamageRatio", ModType::Additional},
    {"sentry skill cast frequency", "SentryCastFrequency", ModType::Additional},
    {"cast frequency", "SentryCastFrequency", ModType::Additional},
    {"warcry skill effect", "WarcryEffect", ModType::Additional},
    {"empower effect", "EmpowerEffect", ModType::Additional},
    {"overload duration", "OverloadDuration", ModType::Additional},   // Moto's Veteran, All In, Overload Program
    {"overload effect", "OverloadEffect", ModType::Additional},
    {"focus buff effect", "FocusEffect", ModType::Additional},
    {"focus effect", "FocusEffect", ModType::Additional},
    // Precise: Disciplined's "The supported skill -17.9% additional Aura Effect": its own multiplier, as for Warcry.
    {"aura effect", "AuraEffect", ModType::Additional},
    // Shackles of Malice: "+43% additional Curse Effect": its own multiplier on the curse's values (owner, 2026-12-04).
    {"curse effect", "CurseEffect", ModType::Additional},
    // Judgment: "+25% additional Critical Strike Damage against Paralyzed enemies": a multiplier on the whole crit
    // multiplier (owner, 2026-10-31), the same as additional damage on Critical Strike.
    {"critical strike damage", "CritHitDamage", ModType::Additional},
    {"empower skill effect", "EmpowerEffect", ModType::Additional},
    {"warcry effect", "WarcryEffect", ModType::Additional},
    {"max life", "MaxLife", ModType::Additional},
    {"max mana", "MaxMana", ModType::Additional},
    {"max energy shield", "MaxEnergyShield", ModType::Additional},
    {"armor", "Armor", ModType::Additional},
    {"evasion", "Evasion", ModType::Additional},
    {"sealed mana compensation", "SealedManaCompensation", ModType::Additional},
    {"affliction effect", "AfflictionEffect", ModType::Additional},
    {"skill effect duration", "SkillEffectDuration", ModType::Additional},
    // Not a Projectile Speed bonus for lines that count those (owner, 2026-10-28): its own multiplier.
    {"projectile speed", "ProjectileSpeed", ModType::Additional},
    {"origin of spirit magus effect", "OriginEffect", ModType::Additional},
};

constexpr StatWords kFlatStats[] = {
    {"max tangle quantity", "MaxTangle", ModType::Base},
    {"to max frostbite rating", "FrostbiteRating", ModType::Base},
    // "+1 Max Tenacity Blessing stacks at Full Life" (Prophecy of Revelation).
    {"max focus blessing stacks", "MaxFocusBlessing", ModType::Base},
    {"max tenacity blessing stacks", "MaxTenacityBlessing", ModType::Base},
    {"max agility blessing stacks", "MaxAgilityBlessing", ModType::Base},
    {"to max focus blessing stacks", "MaxFocusBlessing", ModType::Base},
    {"to max tenacity blessing stacks", "MaxTenacityBlessing", ModType::Base},
    {"to max agility blessing stacks", "MaxAgilityBlessing", ModType::Base},
    {"intelligence", "Intelligence", ModType::Base},
    {"strength", "Strength", ModType::Base},
    {"dexterity", "Dexterity", ModType::Base},
    {"projectile quantity", "ProjectileQuantity", ModType::Base},
    {"combo points gained from combo starters", "ComboPointsPerStarter", ModType::Base},
    {"combo finisher charge", "ComboFinisherCharges", ModType::Base},
    {"max energy", "MaxEnergy", ModType::Base},
    {"max life", "MaxLife", ModType::Base},
    {"max mana", "MaxMana", ModType::Base},
    {"max energy shield", "MaxEnergyShield", ModType::Base},
    {"gear energy shield", "GearEnergyShield", ModType::Base},
    // tlidb Armor and Evade. Gear Armor and gear Evasion have no local % lines, so they add like flat lines.
    {"armor", "Armor", ModType::Base},
    {"gear armor", "Armor", ModType::Base},
    {"evasion", "Evasion", ModType::Base},
    {"gear evasion", "Evasion", ModType::Base},
    // A skill's charges (Mass Effect: "+1 Max Charges for the supported skill"), counted by "for every +1 Charge".
    {"max charges", "MaxCharges", ModType::Base},
};

// Sentries, Spacetime Illusion, Jumps, auras, Skill Area, Nether King and other skill lines.
TOB_NOINLINE void addSkillRules(std::vector<Rule>& r) {
    // "+60% additional damage for deployed Sentries when they Multistrike" (read as "sentry damage when they
    // multistrike"): the extra attacks of a chain only (tlidb Multistrike manual: Multistrike "automatically uses the
    // skill N more times"; the increment starts at the second attack).
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional sentry damage when they multistrike$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MultistrikeExtraDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Sentry);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Heat Up / Artisan: "+30% additional Sentry Damage if Sentry Skill has been cast recently", "+10% ... if Sentry
    // Skill is not used in the last 1 s": Config "sentry skill cast recently" (on by default, owner 2026-10-30).
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional sentry damage if sentry skill (has been cast recently|is not used in the last [\d.]+ ?s)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Sentry);
                         mod.conditions.push_back(Condition{"sentry skill cast recently", m[2].str().starts_with("is not")});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^detonation hit damage ([\d.]+)% by chance cap (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DetonationDamagePerChance", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Haze (a prism): "+30% Empower Skill Effect for Harmonious Field".
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?empower (?:skill )?effect for harmonious field$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("EmpowerEffect", m[2].matched ? ModType::Additional : ModType::Increased,
                                        std::stod(m[1].str()));
                         mod.skillScope = "Harmonious Field";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^spacetime illusion cooldown recovery ([\d.]+)% times (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("CooldownRecoverySpeed", ModType::Increased, std::stod(m[1].str()) * std::stod(m[2].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^spacetime illusion mana damage ([\d.]+)% times (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("Damage", ModType::Additional, std::stod(m[1].str()) * std::stod(m[2].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^illusion frequency from recovery ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("IllusionFrequencyPerRecovery", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^illusion damage from cast speed ([\d.]+)% cap ([\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("IllusionDamageFromCastSpeed", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^illusion damage from frequency ([\d.]+)% by ([\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("IllusionDamagePerFrequency", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // I'm an Illusion: "+1 Spacetime Illusion upper limit", "+11% additional Spacetime Illusion Damage".
    r.push_back(Rule{re(R"(^\+?(\d+) spacetime illusion upper limit$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SpacetimeIllusionLimit", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional spacetime illusion damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SpacetimeIllusionDamage", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^twisted spacetime records ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TurbulenceRecord", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^twisted spacetime recorded damage ([\d.]+)% times (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TurbulenceRecordBonus", ModType::Base, std::stod(m[1].str()) * std::stod(m[2].str())));
                         return true;
                     }});
    // Jumps (tlidb Chain manual): "+4 Jumps for the supported skill".
    r.push_back(Rule{re(R"(^([+-]?\d+) jumps?(?: for the skill)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("Jumps", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // "+1 Projectile Jump", "+1 Horizontal Projectile Jump(s)": the same Jumps for Projectile (Horizontal Projectile)
    // skills. A Jump alone does nothing on one dummy, but skills that read the count gain from it (owner, 2026-12-04).
    r.push_back(Rule{re(R"(^\+?(\d+) (horizontal )?projectile jumps?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Jumps", ModType::Base, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Projectile) | (m[2].matched ? bit(SkillTag::Horizontal) : TagMask{0});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "+2 Penetration(s) for this skill": the times a Projectile passes through (nothing on one dummy), counted for
    // I Will Hunt You Down's "for every +1 Penetration(s) it has" (owner, 2026-11-10: these lines only).
    r.push_back(Rule{re(R"(^([+-]?\d+) (?:projectile )?penetrations?(?: for the skill)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ProjectilePenetrations", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^lightning lasso bolts (\d+) cap (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("LassoBolts", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^numbed dummy sentry cast frequency ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SentryCastFrequency", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"numbed"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^sentry demolisher interval ([\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SentryDemolisherInterval", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Berserking Blade: Desperation: "For every 5% Life lost, +3.2% additional damage for the supported skill, up to 45%
    // additional damage". Sealed Life counts as lost (owner, 2026-10-31); % steps count their fractions.
    r.push_back(Rule{re(R"(^for every ([\d.]+)% life lost, \+?([\d.]+)% additional damage(?: for the supported skill)?(?:, up to \+?([\d.]+)% additional damage)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
                         mod.per = PerStat{.var = "life lost", .per = std::stod(m[1].str()), .exact = true};
                         if (m[3].matched) mod.per->limit = std::stod(m[3].str());
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "7.5% Warcry Skill Effect Duration" (Pactspirits): Skill Effect Duration for Warcry skills (their buffs' uptime).
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?warcry skill effect duration$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SkillEffectDuration", m[2].matched ? ModType::Additional : ModType::Increased,
                                        std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Warcry);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "+4 to Projectile Quantity for this skill" (follower mods): the same as "+4 Projectile Quantity".
    r.push_back(Rule{re(R"(^([+-]?\d+) to projectile quantity$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ProjectileQuantity", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^ailment chance step (ignite|wilt|trauma) ([+-]?[\d.]+) ([\d.]+) ([\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const std::string ailment = m[1].str();
                         const std::string stat = ailment == "ignite" ? "IgniteDamage" : ailment == "wilt" ? "WiltDamage" : "TraumaDamage";
                         Mod mod = make(stat, ModType::Additional, std::stod(m[2].str()));
                         mod.per = PerStat{.var = ailment + " chance above 100", .per = std::stod(m[4].str()),
                                           .limit = std::stod(m[3].str()), .exact = true};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Bladerunner's Movement Speed share (ModParserPreprocess.cpp): only Mobility Skills take it, by their tag (a support
    // that gives the tag, as Wrathful Vault does, counts).
    r.push_back(Rule{re(R"(^movement speed to mobility speed share ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MovementSpeedMobilitySpeedShare", ModType::Base, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Mobility);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    for (const char* stat : {"MovementSpeedAttackSpeedShare", "FocusSpeedMovementSpeedShare"}) {
        const std::string words = std::string(stat) == "MovementSpeedAttackSpeedShare" ? "movement speed to attack speed"
                                                                                       : "focus speed to movement speed";
        r.push_back(Rule{re("^" + words + R"( share ([\d.]+)% cap ([\d.]+)%$)"),
                         [stat](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make(stat, ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
    }
    // One aura's Aura Effect (owner, 2026-11-01: from gear too; an aura's name covers its Precise version).
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?(spell amplification|steadfast|energy fortress|stand as one|selfless|selfishness|disciplined|concentrated|malleable|safety in numbers|fearless|weapon amplification|rejuvenation|electric conversion|frigid domain|nimbleness|magical source|precise projectiles|elemental resistance|swiftness|deep pain|erosion amplification|charged flames|radical order|cruelty|domain expansion|ailment amplification) aura(?: effect)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AuraEffectFor:" + m[3].str(),
                                            m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^meditate at max stacks$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MultistrikeIncrement", ModType::Base, 50.0);   // 10% x 5 stacks
                         mod.conditions.push_back({"standing still while attacking"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^crowd control step (\w+) ([+-]?[\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
                         if (m[1].str() != "any" && !applyQualifiers(m[1].str(), mod, err)) return false;
                         mod.per = PerStat{.var = "crowd control types", .per = 1.0};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^max damage to dot share ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxDamageToDot", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^erosion to deterioration share ([\d.]+)% cap ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ErosionToDeterioration", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^projectile speed to damage ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ProjectileSpeedToDamage", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Nether King: "+16% additional damage on Projectile Critical Strike": on crits of Projectile skills.
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional damage on ((?:[a-z-]+ )+)critical strike$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("CritHitDamage", ModType::Additional, std::stod(m[1].str()));
                         if (!applyQualifiers(m[2].str(), mod, err)) return false;
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Nether King: "+15% additional Physical Damage against enemies in Proximity": the dummy is in Proximity unless
    // the Config says the player stands further away (as "damage taken by enemies in Proximity").
    // "The supported skill deals -10% additional damage to enemies in proximity" (Mind Control: Entice) the same.
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?((?:[a-z-]+ )*)damage (?:against|to|dealt to) enemies in proximity$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("Damage", m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
                         if (!applyQualifiers(m[3].str(), mod, err)) return false;
                         mod.conditions.push_back({kNotInProximity, true});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Nether King: "+14% additional Max Lightning Damage": the top of that type's damage range.
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional max ((?:[a-z-]+ )+)damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("MaxDamage", ModType::Additional, std::stod(m[1].str()));
                         if (!applyQualifiers(m[2].str(), mod, err)) return false;
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "+21% additional Projectile Skill Critical Strike Damage": additional crit damage for that kind of skill.
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional ((?:[a-z-]+ )+)critical strike damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("CritHitDamage", ModType::Additional, std::stod(m[1].str()));
                         if (!applyQualifiers(m[2].str(), mod, err)) return false;
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Skill Area: read by the "X% of the increase/decrease on Skill Area" lines and Berserking Blade: Rampage, "29% of the bonuses and additional bonuses to Skill Area is
    // also applied to the skill's additional Steep Strike Damage" (SkillDps).
    // "Slash-Strike Skill Area" (Blazing Sun), "Attack Skill Area" (Raging Warcry's "+80% Attack Skill Area for
    // allies"): Skill Area for those skills only.
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?(?:(slashstrike|attack|spell|melee) )?skill area$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SkillArea", m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
                         const std::string kind = m[3].str();
                         if (kind == "slashstrike") mod.requiredTags = bit(SkillTag::SlashStrike);
                         else if (kind == "attack") mod.requiredTags = bit(SkillTag::Attack);
                         else if (kind == "spell") mod.requiredTags = bit(SkillTag::Spell);
                         else if (kind == "melee") mod.requiredTags = bit(SkillTag::Melee);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([\d.]+)% of the bonuses and additional bonuses to skill area is also applied to the skill's additional steep strike damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SkillAreaToSteepStrike", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Ranger, Nether King: "+15% additional damage taken by enemies in Proximity": a debuff on the dummy, which is in
    // Proximity unless Config says the player stands further away.
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional damage taken by enemies in proximity$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({kNotInProximity, true});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Formation Breaker: "+30% additional damage taken by enemies in proximity to Sentries": the dummy, when the
    // main skill places them.
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional damage taken by enemies in proximity to sentries$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"non-sentry main skill", true});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Cat's Punches: "+1 to the initial Multistrike Count for every 3 stack(s) of Stalker".
    // Bladerunner's Preemptive Strike, Corrosive Throw's Augmentation: "+1 initial Multistrike Count".
    r.push_back(Rule{re(R"(^\+?(\d+) (?:to the )?initial multistrike count$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MultistrikeInitialCount", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Overly Modified: "-50% non-Sentry Active Skill damage" when the main skill is not a Sentry skill.
    r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?non-sentry (?:active )?skill damage(?: for you)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
                         mod.conditions.push_back(Condition{"non-sentry main skill"});
                         out.push_back(std::move(mod));
                         return true;
                     }});

    // Special multiplicative buckets, e.g. "+20% Tangle Damage Enhancement".
    r.push_back(Rule{re(std::string("^") + kNum + R"(% ((?:[a-z]+ )+)damage enhancement$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Bucket, std::stod(m[1].str()));
                         mod.group = trim(m[2].str()) + " damage enhancement";
                         // Combo Damage Enhancement: damage and Ailment Damage of Combo skills (owner).
                         if (mod.group == "combo damage enhancement") mod.requiredTags = bit(SkillTag::Combo);
                         // Focus Damage Enhancement: Focus skills' damage only; Ailment Damage Enhancement: ailment
                         // damage only (owner, 2026-11-21: both multiplied the Gale Slash build's hits).
                         if (mod.group == "focus damage enhancement") mod.requiredTags = bit(SkillTag::Focus);
                         // Tangle and Terra Damage Enhancement: tangled and Terra skills only (owner, 2026-11-21).
                         if (mod.group == "tangle damage enhancement") mod.requiredTags = bit(SkillTag::Tangle);
                         if (mod.group == "terra damage enhancement") mod.requiredTags = bit(SkillTag::Terra);
                         if (mod.group == "ailment damage enhancement") mod.stat = "AilmentDamage";
                         out.push_back(std::move(mod));
                         return true;
                     }});
}

// Set 3 (2026-12-04): the Elemental-to-Erosion Penetration share and the enemy's Damage Over Time taken.
TOB_NOINLINE void addPenShareAndDotTakenRules(std::vector<Rule>& r) {
    // Ronin: Falling Leaves: "-20% additional damage for Weapons": weapon (attack) hits only (owner, 2026-12-04).
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional damage for weapons$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("HitDamage", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Attack);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "+20% Focus Blessing Effect", "-100% additional Tenacity Blessing, Agility Blessing, and Focus Blessing Effect"
    // (a Prism), "+10% Blessing Effect" (every Blessing): CalcContext::blessingEffect. group = the Blessing.
    r.push_back(Rule{re(std::string("^") + kNum + R"(% (additional )?((?:(?:tenacity|agility|focus)(?: blessing)?(?:, and |, | and ))*(?:tenacity|agility|focus) )?blessing effect$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const std::string named = m[3].str();
                         for (const char* type : {"tenacity", "agility", "focus"}) {
                             if (!named.empty() && named.find(type) == std::string::npos) continue;
                             Mod mod = make("BlessingEffect", m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
                             if (!named.empty()) mod.group = type;
                             out.push_back(std::move(mod));
                             if (named.empty()) break;
                         }
                         return true;
                     }});
    // "(21-22)% of the Elemental Resistance Penetration of the supported skill is also applied to Erosion Resistance
    // Penetration" (CalcContext::erosionPenFromElemental).
    r.push_back(Rule{re(std::string("^") + kNum +
                        R"(% of the elemental resistance penetration(?: of the supported skill|'s)? is also applied to erosion resistance penetration$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ElementalPenToErosion", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Entangled Pain: "+39% additional Damage Over Time taken by Cursed enemies" (read as "Cursed enemies ... taken"):
    // an enemy debuff that multiplies every DoT the dummy takes (owner, 2026-12-04).
    r.push_back(Rule{re(std::string("^(?:enemies (?:take )?|the target takes )") + kNum + R"(% additional damage over time(?: taken)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("DotDamageTaken", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
}

// Enemy debuffs, weapon and gear lines, attributes, Spell Burst, skill levels, granted buffs and skills, and the
// single-stat lines of the tables above.
TOB_NOINLINE void addDebuffAndStatRules(std::vector<Rule>& r) {
    addPenShareAndDotTakenRules(r);
    // Enemy debuffs: "Cursed enemies +47.5% additional Cold Damage taken", "Enemies take +5% additional damage", "The
    // target takes +12% additional Spell Damage" (the enemy hit).
    r.push_back(Rule{re(std::string("^(?:enemies (?:take )?|the target takes )") + kNum + R"(% additional )" + kQual +
                        "damage(?: taken)?$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                         if (!applyQualifiers(m[2].str(), mod, err)) return false;
                         out.push_back(std::move(mod));
                         return true;
                     }});

    // "+50% additional damage dealt": the same as additional damage.
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional damage dealt$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("Damage", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // "+40% additional Base Damage for Off-Hand Weapons": multiplies that weapon's own damage, before Conspire /
    // Joined Forces add it to the main hand.
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional base damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("WeaponBaseDamage", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // "+12% damage dealt (when holding a Shield)": the plain increased damage bucket (owner).
    r.push_back(Rule{re(std::string("^") + kNum + R"(% damage dealt$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("Damage", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});

    // "8% additional damage applied to Life": the dummy and enemies take hits to Life (owner, 2026-10-31: counts on
    // every hit; her sheet shows it as "Increases additional damage against Life"). Unlike other additional damage,
    // these lines add together first and multiply once (owner).
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional damage applied to life$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.group = "damage applied to life";
                         out.push_back(mod);
                         return true;
                     }});

    // "+18% additional damage on Critical Strike": multiplies crit hits only. Slates' "+14% additional Cold Damage
    // on Critical Strike": the same for that type's hits (and what is converted from it).
    r.push_back(Rule{re(std::string("^") + kNum + R"(% additional (?:([a-z]+) )?damage on critical strike$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("CritHitDamage", ModType::Additional, std::stod(m[1].str()));
                         if (m[2].matched) {
                             const auto mask = damageTypeMaskFromString(m[2].str());
                             if (!mask) return false;
                             mod.damageTypes = *mask;
                         }
                         out.push_back(std::move(mod));
                         return true;
                     }});

    // Gale: "60% of the Projectile Speed bonus is also applied to the additional bonus for Projectile Damage". The
    // increased bonuses only, not additional Projectile Speed (owner, 2026-10-30; the Chinese reads like Rain of Arrows).
    r.push_back(Rule{re(R"(^(\d+(?:\.\d+)?)% of the (.+?) bonus is also applied to the additional bonus for )" +
                        std::string(kQual) + "damage$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()) / 100.0);
                         if (!applyQualifiers(m[3].str(), mod, err)) return false;
                         mod.per = PerStat{canonicalVar(m[2].str()), 1.0, std::nullopt, false, std::nullopt};
                         out.push_back(std::move(mod));
                         return true;
                     }});

    // "100% of bonuses to Cooldown Recovery Speed or Skill Effect Duration also apply to
    //  Clockwork Core's additional damage" (cap handled by the generic "up to" clause).
    r.push_back(Rule{re(R"(^(\d+(?:\.\d+)?)% of bonuses to (.+?) or (.+?) also apply to (\w+)'s additional damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()) / 100.0);
                         if (!applyQualifiers(m[4].str() + " ", mod, err)) return false;
                         mod.per = PerStat{canonicalVar(m[2].str()) + " + " + canonicalVar(m[3].str()), 1.0,
                                           std::nullopt, false, std::nullopt};
                         out.push_back(std::move(mod));
                         return true;
                     }});

    // "Adds 10 - 20 Fire Damage to Attacks"; "... to the gear" is local to the weapon it is on. Several types
    // ("Adds 5 - 10 Cold, Fire, Lightning, and Physical Damage to Spells") add the range of each.
    r.push_back(Rule{re(std::string("^adds ") + kNum + " ?- ?" + kNum +
                        R"( (?:additional )?([a-z]+(?:(?:,| and|, and) [a-z]+)*) damage(?: to (attacks and spells|attacks|spells|the gear))?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         std::vector<DamageTypeMask> masks;
                         static const std::regex kWord(R"([a-z]+)");
                         const std::string types = m[3].str();
                         for (auto it = std::sregex_iterator(types.begin(), types.end(), kWord); it != std::sregex_iterator(); ++it) {
                             if (it->str() == "and") continue;
                             auto mask = damageTypeMaskFromString(it->str());
                             if (!mask) {
                                 err = "unknown damage type '" + it->str() + "'";
                                 return false;
                             }
                             masks.push_back(*mask);
                         }
                         const std::string target = m[4].matched ? m[4].str() : "";
                         TagMask tags = 0;
                         if (target == "attacks") tags = bit(SkillTag::Attack);
                         if (target == "spells") tags = bit(SkillTag::Spell);
                         const bool local = target == "the gear";
                         for (DamageTypeMask mask : masks) {
                             Mod lo = make(local ? "WeaponAddedMin" : "AddedDamageMin", ModType::Base, std::stod(m[1].str()));
                             Mod hi = make(local ? "WeaponAddedMax" : "AddedDamageMax", ModType::Base, std::stod(m[2].str()));
                             lo.damageTypes = hi.damageTypes = mask;
                             lo.requiredTags = hi.requiredTags = tags;
                             out.push_back(std::move(lo));
                             out.push_back(std::move(hi));
                         }
                         return true;
                     }});

    // Weapon base stats and local ("gear") modifiers. They only affect the weapon they are on.
    r.push_back(Rule{re(std::string("^") + kNum + " ?- ?" + kNum + R"( ([a-z]+) damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         auto mask = damageTypeMaskFromString(m[3].str());
                         if (!mask) {
                             err = "unknown damage type '" + m[3].str() + "'";
                             return false;
                         }
                         Mod lo = make("WeaponBaseMin", ModType::Base, std::stod(m[1].str()));
                         Mod hi = make("WeaponBaseMax", ModType::Base, std::stod(m[2].str()));
                         lo.damageTypes = hi.damageTypes = *mask;
                         out.push_back(std::move(lo));
                         out.push_back(std::move(hi));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + " attack speed$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("WeaponAttackSpeed", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + R"(% gear ([a-z]+) damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("WeaponDamage", ModType::Increased, std::stod(m[1].str()));
                         return applyQualifiers(m[2].str() + " ", mod, err) && (out.push_back(std::move(mod)), true);
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + "% gear attack speed$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("WeaponAttackSpeed", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    // "+50 Critical Strike Rating for this gear": added to the weapon's own rating.
    r.push_back(Rule{re(std::string("^") + kNum + " critical strike rating for this gear$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("WeaponCritRating", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + "% (?:attack )?critical strike rating for this gear$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("WeaponCritRating", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});

    // Attributes: "+12% All Stats", "+30 Strength and Intelligence".
    r.push_back(Rule{re(std::string("^") + kNum + "% all stats$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (const char* s : {"Strength", "Dexterity", "Intelligence"})
                             out.push_back(make(s, ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + "(%?) (strength|dexterity|intelligence) and (strength|dexterity|intelligence)$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         const ModType t = m[2].length() ? ModType::Increased : ModType::Base;
                         for (int g : {3, 4}) {
                             std::string name = m[g].str();
                             name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                             out.push_back(make(name, t, std::stod(m[1].str())));
                         }
                         return true;
                     }});

    // Spell Burst: full recharge 2 s / charge speed; Max Spell Burst = casts per activation.
    for (ModType t : {ModType::Additional, ModType::Increased})
        r.push_back(qualifiedRule("spell burst charge speed", "SpellBurstChargeSpeed", t));
    // Squiddle: "+1 to Max Spell Burst when having Squidnova" too.
    r.push_back(Rule{re(std::string("^") + kNum + " (?:to )?max spell burst$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxSpellBurst", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Counts the calculator does not use yet, recorded so the coverage report can show them.
    // "You can inflict 1 additional Curse" (Dual Kismet: Two-Headed Crow) is the same limit.
    r.push_back(Rule{re(std::string("^you can (?:cast|inflict) ") + kNum + R"( additional curses?(?:\(s\))?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxCurses", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});

    // Squiddle (owner, 2026-11-11): "Consuming Spell Burst with at least 4 stack(s) of Max Spell Burst grants 1 stack of
    // Squidnova", a 10 s buff of +16% additional Hit Damage for skills cast by Spell Burst; "+50% Squidnova Effect" scales
    // it. SpellBurst.cpp squidnova.
    r.push_back(Rule{re(R"(^consuming spell burst with at least (\d+) stacks?(?:\(s\))? of max spell burst grants \d+ stacks? of squidnova$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SquidnovaSource", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + "% squidnova effect$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SquidnovaEffect", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    // "+60% Demolisher Charge Restoration Speed when wielding a hammer" (Kismet: War Hammer): the whole-line rule's stat
    // (ModParserWholeBlessings.cpp) with its condition taken off.
    r.push_back(Rule{re(std::string("^") + kNum + R"(% demolisher charge (?:restoration|recovery) speed$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("DemolisherRestorationSpeed", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(qualifiedRule("critical strike rating", "CritRating", ModType::Additional));
    r.push_back(qualifiedRule("critical strike rating", "CritRating", ModType::Increased));
    r.push_back(qualifiedRule("critical strike rating", "CritRating", ModType::Base, /*percent=*/false));
    // Points added onto the base 150% crit damage. "Additional" crit damage (Judgment) is CritHitDamage
    // (kAdditionalStats).
    r.push_back(qualifiedRule("critical strike damage", "CritDamage", ModType::Base));

    // "+3% Attack and Cast Speed" (also "Attack Speed and Cast Speed") raises both; qualifiers ("channeled") apply
    // to both.
    for (ModType t : {ModType::Additional, ModType::Increased}) {
        r.push_back(Rule{re(std::string("^") + kNum + (t == ModType::Additional ? "% additional " : "% ") + kQual +
                            "attack (?:speed )?and cast speed$"),
                         [t](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
                                 Mod mod = make(stat, t, std::stod(m[1].str()));
                                 if (!applyQualifiers(m[2].str(), mod, err)) return false;
                                 out.push_back(std::move(mod));
                             }
                             return true;
                         }});
    }
    r.push_back(qualifiedRule("attack speed", "AttackSpeed", ModType::Additional));
    r.push_back(qualifiedRule("attack speed", "AttackSpeed", ModType::Increased));
    r.push_back(qualifiedRule("cast speed", "CastSpeed", ModType::Additional));
    r.push_back(qualifiedRule("cast speed", "CastSpeed", ModType::Increased));

    r.push_back(Rule{re(std::string("^") + kNum + "% attack and spell block(?: chance)?$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AttackBlock", ModType::Base, std::stod(m[1].str())));
                         out.push_back(make("SpellBlock", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});

    r.push_back(Rule{re(std::string("^") + kNum + R"(% armou?r (?:damage |dmg )?mitigation penetration$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ArmorPenetration", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    auto penetration = [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
        Mod mod = make("Penetration", ModType::Base, std::stod(m[1].str()));
        if (!applyQualifiers(m[2].str(), mod, err)) return false;
        if (mod.damageTypes == 0) {
            err = "penetration needs a damage type";
            return false;
        }
        out.push_back(std::move(mod));
        return true;
    };
    r.push_back(Rule{re(std::string("^") + kNum + R"(% ((?:[a-z]+ )+?)(?:resistance )?penetration$)"), penetration});
    r.push_back(Rule{re(std::string("^damage penetrates ") + kNum + R"(% ((?:[a-z]+ )+?)resistance$)"), penetration});
    // "Upon inflicting damage, penetrates 3% of Elemental Resistance" (the prefix is stripped earlier).
    r.push_back(Rule{re(std::string("^penetrates ") + kNum + R"(% of ((?:[a-z]+ )+?)resistance$)"), penetration});

    // Skill levels: "+2 Active Skill Level", "+3 Cold Skill Level", "+1 to All Skills' Levels".
    r.push_back(Rule{re(std::string("^") + kNum + R"( (?:to )?((?:[a-z]+ )*)skills?'? levels?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("SkillLevel", ModType::Base, std::stod(m[1].str()));
                         std::string q = m[2].str();
                         // Damage type words here mean the skill's tag ("Cold Skill Level").
                         if (!applyQualifiers(q + "skill ", mod, err)) return false;
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(std::string(R"(^projectile quantity )") + kNum + "$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("ProjectileQuantity", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^") + kNum + " to all stats$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (const char* s : {"Strength", "Dexterity", "Intelligence"})
                             out.push_back(make(s, ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Deep Chill's nova (owner, 2026-10-25): the secondary Icy Blades are effectively another hit, once per cast.
    // It needs a Frozen target and fires only while it is Frost-Sealed, which the DPS calculation applies.
    r.push_back(Rule{re(std::string("^there is a ") + kNum +
                        "% chance (?:for the supported skill )?to release a nova of secondary icy blades .*$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ExtraHitChance", ModType::Base, std::stod(m[1].str()));
                         mod.conditions.push_back({"frozen"});
                         out.push_back(mod);
                         return true;
                     }});
    r.push_back(Rule{re(std::string("^there is a ") + kNum + "% chance to paralyze it$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("InflictParalysis", ModType::Flag, std::stod(m[1].str())));
                         return true;
                     }});
    // God of Might: Judgment: "+100% chance for Attacks to inflict Paralysis on hit".
    r.push_back(Rule{re(std::string("^") + kNum + "% chance for (attacks|spells) to inflict paralysis on hit$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("InflictParalysis", ModType::Flag, std::stod(m[1].str()));
                         mod.requiredTags = bit(m[2].str() == "attacks" ? SkillTag::Attack : SkillTag::Spell);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Iron Lion: "+100% chance to inflict Intimidated on hit": Intimidated whenever there is a chance.
    r.push_back(Rule{re(std::string("^") + kNum + "% chance to inflict intimidated on hit$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("InflictIntimidated", ModType::Flag, std::stod(m[1].str())));
                         return true;
                     }});
    // The same chance on a legendary: "5% chance to inflict Paralysis on hit".
    r.push_back(Rule{re(std::string("^") + kNum + "% chance to inflict paralysis on hit$"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("InflictParalysis", ModType::Flag, std::stod(m[1].str())));
                         return true;
                     }});
    // Granted Focus buffs and Origins (owner, 2026-11-03: the card's buff or Origin lines at that level, which count
    // as being affected by Focus or Origin of Spirit Magus): "Gains Lv. 20 Precise: Acuteness Focus Buff", "Has Lv. 20
    // Precise: Corrosion Focus Buff", "Gains the Origin of Spirit Magus Effect of a Lv. 20 Fire Magus", "Has Lv. 20
    // Erosion Magus Origin of Spirit Magus Effect" (Build.cpp).
    r.push_back(Rule{re(R"(^(?:gains|has) lv\. (\d+) (.+ focus) buff$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("GrantFocusBuff", ModType::Flag, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(?:gains the origin of spirit magus effect of a lv\. (\d+) (\w+) magus|has lv\. (\d+) (\w+) magus origin of spirit magus effect)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("GrantOrigin", ModType::Flag, std::stod(m[1].matched ? m[1].str() : m[3].str()));
                         mod.group = "summon " + (m[2].matched ? m[2].str() : m[4].str()) + " magus";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Three-Eyed Cat: "+30% additional damage when simultaneously affected by Aura, Focus, and Origin of Spirit Magus".
    r.push_back(Rule{re(R"(^\+?([\d.]+)% additional damage when simultaneously affected by aura, focus, and origin of spirit magus$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                         mod.conditions.push_back({"", false, "auras", 1.0});
                         mod.conditions.push_back({"affected by focus"});
                         mod.conditions.push_back({"affected by origin of spirit magus"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Granted skills: "You have a Lv. 20 Precise Spell Amplification."
    r.push_back(Rule{re(R"(^you have a lv\. (\d+) (.+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("GrantSkill", ModType::Flag, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});

    // Single-stat lines from the tables above.
    for (const StatWords& w : kPercentStats) {
        std::string stat = w.stat;
        ModType type = w.type;
        r.push_back(Rule{re(std::string("^") + kNum + "% " + w.words + "$"),
                         [stat, type](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make(stat, type, std::stod(m[1].str())));
                             return true;
                         }});
    }
    for (const StatWords& w : kAdditionalStats) {
        std::string stat = w.stat;
        ModType type = w.type;
        r.push_back(Rule{re(std::string("^") + kNum + "% additional " + w.words + "$"),
                         [stat, type](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make(stat, type, std::stod(m[1].str())));
                             return true;
                         }});
    }
    for (const StatWords& w : kFlatStats) {
        std::string stat = w.stat;
        ModType type = w.type;
        r.push_back(Rule{re(std::string("^") + kNum + " " + w.words + "$"),
                         [stat, type](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make(stat, type, std::stod(m[1].str())));
                             return true;
                         }});
    }
}

} // namespace

void addOffenceRules(std::vector<Rule>& r) {
    addSkillRules(r);
    addDebuffAndStatRules(r);
}

} // namespace tob::parser
