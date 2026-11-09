#include "tob/ModParser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <functional>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <tuple>
#include <unordered_map>

namespace tob {

namespace {

// In-game Shotgun Effect tooltip: "Most skills' subsequent on hit damage is 36%", unless the skill states its own.
constexpr double kDefaultShotgunFalloff = 64.0;

// The Config switch for fights that are not against an Elite. The calculator assumes the dummy, an Elite, so lines
// "against Elites" or "when an Elite is nearby" count unless it is set (owner).
const std::string kNotElite = "not fighting an elite";
// Nearby is within 6 m of the target, Proximity within 4 m (owner, 2026-10-28). The calculator assumes the player stands
// that close to the dummy unless these Config switches say otherwise; out of Nearby is also out of Proximity.
const std::string kNotNearby = "not nearby the enemy";
const std::string kNotInProximity = "not in proximity of the enemy";

constexpr const char* kNum = R"(([+-]?\d+(?:\.\d+)?))";
constexpr const char* kQual = R"(((?:[a-z]+ )*))";   // zero or more qualifier words, each followed by a space

std::regex re(const std::string& pattern) {
    return std::regex(pattern, std::regex::ECMAScript | std::regex::optimize);
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '.' || s.back() == ',')) s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    return s;
}

bool contains(const std::string& s, std::string_view part) {
    return s.find(part) != std::string::npos;
}

// Removes every occurrence of `part`; returns true if anything was removed.
bool strip(std::string& s, std::string_view part) {
    bool any = false;
    for (std::size_t pos; (pos = s.find(part)) != std::string::npos;) {
        s.erase(pos, part.size());
        any = true;
    }
    return any;
}

bool stripPrefix(std::string& s, std::string_view prefix) {
    if (s.rfind(prefix, 0) != 0) return false;
    s.erase(0, prefix.size());
    return true;
}

// Applies qualifier words such as "attack", "spell", "fire", "elemental", "hit" to a mod.
// With "skill(s)" present ("Cold Skill Critical Strike Damage"), damage type words mean the
// skill's tag rather than the damage type of the portion being scaled.
bool applyQualifiers(const std::string& words, Mod& mod, std::string& error) {
    const bool skillQualified = (' ' + words).find(" skill") != std::string::npos;
    std::size_t i = 0;
    while (i < words.size()) {
        std::size_t end = words.find(' ', i);
        if (end == std::string::npos) end = words.size();
        std::string w = words.substr(i, end - i);
        i = end + 1;
        if (w.empty()) continue;

        if (w == "hit") {
            if (mod.stat == "Damage") mod.stat = "HitDamage";
            if (mod.stat == "DamageTaken") mod.stat = "HitDamageTaken";   // hits only, not damage over time
            continue;
        }
        // "Attack and Spell Critical Strike Rating": either kind of skill.
        if (w == "attack" && words.compare(i, 9, "and spell") == 0) {
            mod.anyTags |= bit(SkillTag::Attack) | bit(SkillTag::Spell);
            i += 10;
            continue;
        }
        if (w == "skill" || w == "skills" || w == "all" || w == "and" || w == "the") continue;
        // Anger's Burst (owner, 2026-11-09): "+110% additional Burst Damage", "Burst Cooldown Recovery Speed": only in Burst's
        // own pass (SkillDps sets "burst skill"). "Spell Burst" is another thing.
        if (w == "burst" && !words.starts_with("spell")) {
            mod.conditions.push_back({"burst skill"});
            continue;
        }
        // "Shadow Strike (Skill) Damage" is the skill's tag (two words); "Shadow Damage" reaches only the Shadows'
        // hits (owner).
        // "Spirit Magus Skill Level", as "Synthetic Troop Skill Level" (owner, 2026-11-04).
        if (w == "spirit" && words.compare(i, 5, "magus") == 0) {
            mod.requiredTags |= bit(SkillTag::SpiritMagus);
            i += 6;
            continue;
        }
        // "Synthetic Troop Skill Level": the skill's tag (two words).
        if (w == "synthetic" && words.compare(i, 5, "troop") == 0) {
            mod.requiredTags |= bit(SkillTag::SyntheticTroop);
            i += 6;
            continue;
        }
        if (w == "shadow") {
            if (words.compare(i, 6, "strike") == 0) {
                mod.requiredTags |= bit(SkillTag::ShadowStrike);
                i += 7;
            } else if (mod.stat == "Damage") {
                mod.stat = "ShadowDamage";
            } else {
                error = "'shadow' qualifier only works on damage";
                return false;
            }
            continue;
        }
        if (auto mask = damageTypeMaskFromString(w)) {
            if (!skillQualified) {
                mod.damageTypes |= *mask;
                continue;
            }
            // "Elemental Skill" means any of the Fire/Cold/Lightning tags (confirmed), which needs
            // any-of tag matching. No such mod exists in the current game, so it stays unsupported.
            if (auto tag = skillTagFromString(w)) {
                mod.requiredTags |= bit(*tag);
                continue;
            }
            error = "'" + w + " skill' qualifier not supported yet";
            return false;
        }
        // Plural forms used in game text: "attacks", "spells", "projectiles", "minions".
        std::string singular = (w.size() > 1 && w.back() == 's') ? w.substr(0, w.size() - 1) : w;
        if (auto tag = skillTagFromString(w)) {
            mod.requiredTags |= bit(*tag);
            continue;
        }
        if (auto tag = skillTagFromString(singular)) {
            mod.requiredTags |= bit(*tag);
            continue;
        }
        error = "unknown qualifier '" + w + "'";
        return false;
    }
    return true;
}

struct Rule {
    std::regex pattern;
    // Fills `mods` from the match; returns false with `error` set if the match is unusable.
    std::function<bool(const std::smatch&, std::vector<Mod>&, std::string&)> build;
};

Mod make(std::string stat, ModType type, double value) {
    Mod m;
    m.stat = std::move(stat);
    m.type = type;
    m.value = value;
    return m;
}

// Rule for "<num>% [additional] <qualifiers> <stat words>" style lines.
Rule qualifiedRule(const std::string& suffix, std::string stat, ModType type, bool percent = true) {
    std::string pattern = std::string("^") + kNum + (percent ? "%" : "") +
                          (type == ModType::Additional ? " additional " : " ") + kQual + suffix + "$";
    return Rule{re(pattern), [stat, type](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                    Mod mod = make(stat, type, std::stod(m[1].str()));
                    if (!applyQualifiers(m[2].str(), mod, err)) return false;
                    out.push_back(std::move(mod));
                    return true;
                }};
}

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

// Exact (normalized) lines that set a flag stat.
const std::unordered_map<std::string, std::string>& flagLines() {
    static const std::unordered_map<std::string, std::string> k = {
        {"inflicts frostbite when dealing hit cold damage", "InflictFrostbite"},
        {"inflicts frostbite when this skill deals damage", "InflictFrostbite"},   // a skill card's own line
        {"converts physical damage taken by enemies within 10m to lightning damage", "PhysicalTakenAsLightning"},   // Shadowdancer's Dirge
        {"inflicts frostbite", "InflictFrostbite"},   // Prophet's Dirge: "Upon inflicting damage, inflicts Frostbite"
        {"inflicts frostbite when this skill deals hit cold damage", "InflictFrostbite"},
        {"inflicts frostbite when the supported skill deals hit cold damage", "InflictFrostbite"},
        // Lifts the block on cooldown, triggered and Combo skills activating Spell Burst (SkillDps).
        {"sentries can activate spell burst", "SentrySpellBurst"},
        // Youga (owner, 2026-10-30): Spacetime Illusion's base trait, Eeeendless Mana, I'm an Illusion; Spacetime
        // Elapse's Twisted Spacetime (cast by dealing Damage Over Time, so always up for a build that deals it) and
        // Spacetime Cutting's Torment.
        {"own spacetime illusion", "SpacetimeIllusion"},
        {"spacetime illusion no longer has cast frequency limitations", "IllusionUnlimited"},
        {"unable to cast the main skill", "CannotCastMainSkill"},
        {"clicking the trait skill or dealing damage over time to an enemy casts twisted spacetime", "TwistedSpacetime"},
        {"gains a stack of torment when dealing damage over time", "TormentSource"},
        // Torment (tlidb hover: +5% additional Damage Over Time per stack, 3 stacks, 4 s) also from Reaping, while the
        // build reaps (SkillDps).
        {"gains a stack of torment when reaping", "TormentOnReap"},
        // Ghost Blade Einherjar's Unbroken: no wait after a chain, no Explosion (SkillDps).
        {"sentries deployed no longer stop after performing a multistrike and no longer cause explosions", "SentryUnbroken"},
        // Wind Stalker: "Gains 1 stack of Stalker for every 1 m of movement": Stalker at max stacks (owner, 2026-10-30).
        {"gains 1 stack of stalker", "StalkerSource"},
        {"gains 1 stack of stalker for every 1 m of movement", "StalkerSource"},
        {"sentries can perform multistrike", "SentryMultistrike"},
        {"sentries placed by this skill can multistrike", "SentryMultistrike"},
        {"can activate spell burst", "CanActivateSpellBurst"},
        // Ominous: "Cursed enemies can gain Ill Omen" (SkillDps).
        {"enemies can gain ill omen", "IllOmen"},
        {"cursed enemies can gain ill omen", "IllOmen"},
        {"the supported skill can activate spell burst", "CanActivateSpellBurst"},
        {"inflicts fire infiltration on hit", "InflictFireInfiltration"},
        {"inflicts fire infiltration when this skill hits", "InflictFireInfiltration"},
        {"inflicts lightning infiltration on hit", "InflictLightningInfiltration"},
        {"inflicts lightning infiltration when this skill hits", "InflictLightningInfiltration"},
        {"inflicts cold infiltration when this skill hits", "InflictColdInfiltration"},
        // Spell Tangle: the main skill is cast as Tangles (Build.cpp, SkillDps).
        {"is cast as a spell tangle", "SpellTangle"},
        {"deems the enemy at low life", "DeemEnemyLowLife"},
        {"has dormant entanglement", "DormantEntanglement"},
        {"tangle attaches to minions instead of enemies", "TangleOnMinions"},
        {"loses fervor", "LosesFervor"},
        {"non-full life state will be considered as low life", "NonFullLifeIsLow"},
        // On Critical Strike: up while the skill can crit (as Mark on crit).
        {"inflicts lightning infiltration on critical strike", "InflictLightningInfiltrationOnCrit"},
        {"inflicts lightning infiltration when this skill lands a critical strike", "InflictLightningInfiltrationOnCrit"},
        {"cannot inflict ignite", "CannotInflictIgnite"},
        {"cannot inflict frostbite", "CannotInflictFrostbite"},
        // Restrictions (owner, 2026-11-03): each removes what it names.
        {"the supported skill cannot inflict wilt", "CannotInflictWilt"},
        {"this skill cannot inflict wilt", "CannotInflictWilt"},
        {"cannot inflict wilt", "CannotInflictWilt"},
        {"cannot inflict critical strike", "CannotCrit"},
        // "Critical Strikes cannot deal additional damage": a crit hits for x1 (owner, 2026-11-03).
        {"critical strikes cannot deal additional damage", "NoCritDamage"},
        // The Coward's Counterfire: the dummy is an Elite, so its armor is ignored (owner, 2026-11-05).
        {"ignores armor when an elite is nearby", "IgnoreEnemyArmor"},
        {"physical damage can't be converted to other types of damage", "NoPhysicalConversion"},
        {"physical damage cannot be converted to other types of damage", "NoPhysicalConversion"},
        {"unable to use empower skills", "NoEmpowerSkills"},
        {"unable to trigger empower skills", "NoEmpowerSkills"},
        {"cannot inflict reap", "CannotReap"},
        // Unlucky: the damage roll is made twice and the lower one kept.
        {"unlucky damage", "UnluckyDamage"},
        {"inflicts cold infiltration when dealing damage", "InflictColdInfiltration"},
        // Grasp of Truth: each Infiltration for the damage types the skill deals (SkillDps).
        {"when dealing fire, lightning, or cold damage, inflicts fire infiltration, lightning infiltration, or cold infiltration respectively", "InflictDealtInfiltration"},
        {"[penetrating] when dealing fire, lightning, or cold damage, inflicts fire infiltration, lightning infiltration, or cold infiltration respectively", "InflictDealtInfiltration"},
        {"inflicts frostbites when dealing cold damage", "InflictFrostbite"},   // Chaotic Ending
        {"inflicts fire infiltration when dealing damage", "InflictFireInfiltration"},
        {"inflicts lightning infiltration when dealing damage", "InflictLightningInfiltration"},
        // The gear wording the other way round ("When dealing damage, inflicts Fire Infiltration").
        {"when dealing damage, inflicts cold infiltration", "InflictColdInfiltration"},
        {"when dealing damage, inflicts fire infiltration", "InflictFireInfiltration"},
        {"when dealing damage, inflicts lightning infiltration", "InflictLightningInfiltration"},
        // Every hit of a Frostbite build Frostbites the target first (Frostbite applies at once).
        {"inflicts cold infiltration when dealing damage to frostbitten enemies", "InflictColdInfiltration"},
        // Warlord's node: only while the target is Ignited (tryFixed adds the condition).
        {"inflicts fire infiltration when dealing fire damage to ignited enemies", "InflictFireInfiltration"},
        // Counted as an ailment on the target only when the main skill deals Lightning Damage.
        {"inflicts numbed when dealing hit lightning damage", "InflictNumbedOnLightningHit"},
        {"inflicts numbed when this skill deals hit lightning damage", "InflictNumbedOnLightningHit"},
        {"inflicts numbed when the supported skill deals hit lightning damage", "InflictNumbedOnLightningHit"},
        // Chaotic Ending: Numbs while the main skill can crit with Lightning Damage (owner).
        {"critical strikes are guaranteed to inflict numbed.", "InflictNumbedOnCrit"},
        {"critical strikes are guaranteed to inflict numbed", "InflictNumbedOnCrit"},
        // Burning Shot: Through Fire.
        {"no longer causes explosions on hit", "NoExplosion"},
        // Elemental Fusion ("The supported skill cannot inflict ..."): other sources still apply them (owner).
        {"cannot inflict ignite, frostbite or numbed", "CannotInflictElementalAilments"},
        // A Spirit Magus' projectiles (Target Projection): the enemy takes more Projectile Damage.
        {"inflicts enhanced mark when the supported skill hits", "InflictEnhancedMark"},
        // Thunder Spike's True Body and Numb: Numbed sources on a Lightning skill (owner, 2026-10-28: the dummy sits at
        // the default 10 stacks; Config "numbed stacks" sets fewer).
        {"when the skill's shadow strike true body hits an enemy, it inflicts 1 stack of numbed on enemies within 1000 m of the enemy hit",
         "InflictNumbedOnLightningHit"},
        {"20% chance to inflict 1 stack of numbed on enemies within a 10m radius when the supported skill's shadows hit an enemy",
         "InflictNumbedOnLightningHit"},
        // Ferocity (tlidb): +10% additional Physical Damage. The follower's Double Thrusts and God of War keep it up.
        {"this unit and nearby allies gain ferocity for 4s when this skill deals damage", "Ferocity"},
        {"gains ferocity when dealing physical damage", "Ferocity"},
        // Selena (Dance of the Deep), owner 2026-10-28: the Main Terra Skill follows you, so the dummy is always inside
        // it. Silencing Severance's Activation Medium: Terra recasts it at max Terra Charge (+30% additional damage, seals
        // 20% Mana); Dreambreaker's Gyre's Crimson Tide is always up; The Paradise I Curse curses the dummy.
        {"the main terra skill is supported by activation medium: terra", "TerraMedium"},
        {"creates a crimson tide while the main terra skill lasts", "CrimsonTide"},
        {"enemies within the main terra skill's area are cursed with lv. 1 ominous", "TerraCurse"},
        // Immolating World: the max stack bonuses (not the base 4) of Tenacity also raise Focus.
        {"bonuses to max stacks of tenacity blessing also apply to focus blessing", "TenacityMaxBonusToFocus"},
        // Predicted Justice: Focus gets the bigger of Agility's and Tenacity's max stack bonuses as well.
        {"the biggest max stack bonus of agility blessing or tenacity blessing is also applied to the max stack bonus of focus blessing",
         "BiggestMaxBonusToFocus"},
        {"unable to gain agility blessing", "CannotGainAgilityBlessing"},
        {"gains 1 stack of focus blessing when tangle casts a skill", "FocusBlessingSourceTangle"},
        {"gains 1 stack of focus blessing when consuming spell burst", "FocusBlessingSourceSpellBurst"},
        // Heart of Magic, rewritten in preprocessing: stacks build while you keep landing Critical Strikes.
        {"gains focus blessing over time", "FocusBlessingSource"},
        {"inflicts frail when dealing spell damage", "InflictFrail"},
        {"gains spell aggression when casting a spell skill", "GainSpellAggression"},
        {"gains attack aggression when casting an attack skill", "GainAttackAggression"},
        // Coverage pass, 2026-11-03: the same Aggression worded otherwise (the dummy is hit).
        {"has spell aggression", "GainSpellAggression"},
        {"gains attack aggression on hit", "GainAttackAggression"},
        // Kitty Express: its Feline Stimulant is at max on the dummy (owner, 2026-10-31).
        {"has attack aggression when reaching max feline stimulant stacks", "GainAttackAggression"},
        {"has hasten", "Hasten"},
        // Ishtar's Chant of Conquest (follower): Spell Aggression for you too.
        {"the follower and allies have spell aggression", "GainSpellAggression"},
        {"gains 1 stack of night feather entanglement for every 1 active tangle", "NightFeatherSource"},
        {"gains 1 stack of focus blessing every 1 s when night feather entanglement reaches max stacks",
         "FocusBlessingSource"},
        {"lucky critical strike", "LuckyCrit"},
        {"unlucky critical strike", "UnluckyCrit"},
        {"this skill is guaranteed to land critical strikes", "GuaranteedCrit"},
        {"guaranteed to land critical strikes", "GuaranteedCrit"},   // God of War's Dirge
        {"the base main attribute no longer additionally increases damage", "NoMainStatDamage"},   // Goddess of Knowledge's Dirge
        // Off-hand does not attack; its damage is added to the main-hand weapon's base damage.
        {"conspire", "Conspire"},
        // Same, with 60% of the off-hand's damage.
        {"joined forces", "JoinedForces"},
        {"gains fervor when this skill hits", "FervorSource"},
        {"have fervor", "FervorSource"},
        {"has blur", "BlurSource"},
        {"gains blur when the supported skill deals damage over time", "BlurSource"},
        {"grants you blur when the shadows of this skill hit", "BlurSource"},
        // Lucky damage: the damage roll is made twice and the higher one kept.
        {"lucky damage", "LuckyDamage"},
        {"deals lucky damage", "LuckyDamage"},
        {"damage triggers lucky", "LuckyDamage"},
    };
    return k;
}

// Lines recognised as having no effect on damage: defence, utility and descriptive skill text.
const std::vector<std::regex>& inertPatterns() {
    static const std::vector<std::regex> k = {
        re(R"(\b(life|energy shield|mana|evasion|armor|resistance|movement speed|block ratio|skill area|)"
           R"(skill cost|minion|minions|barrier|defense|xp|avoid|immune|regenerates|restores|blessing duration|)"
           R"(parabolic|knockback|movement distance|refractions?|blind|slow|max charges|damage over time taken|damage taken|crowd control|ailment duration|)"
           R"(beam length|spirit magi|spirit magi's|harmonious field)\b)"),
        re(R"(^(homing frost bolt:|removes the effect when no longer standing still|)"
           R"(deals \d+-\d+ |generates \d+ additional|base condensation time|cast speed affects|)"
           R"(this skill's shotgun effect|casts the skill|casts this skill|lasts \d|activates the aura|supports |)"
           R"(non-main skills|tanglable main|bonuses and additional bonuses to cooldown|duration increases apply|)"
           R"(spacetime overlord|nearby enemies are guaranteed|consumes \d+% of current mana|)"
           R"(automatically summons|)"
           // "The supported skill gains the Cold Tag": Build.cpp reads it from the support's card and tags the skill.
           R"((?:the supported skill )?gains the \w+ tag$|)"
           R"(the supported curse skill becomes|replaces sealed mana|this skill can only be installed|)"
           R"(there is a \d+% chance (for the supported skill )?to release(?! a nova of secondary icy blades)|)"
           R"(secondary icy blades|)"
           // Rat King's Megagon Dice's header: Build.cpp counts the effect lines after it at their share of the time.
           R"(randomly triggers one of the following effects every [\d.]+ ?s for [\d.]+ ?s|)"
           // Eternity's stacks gained on defeat: Build.cpp gives them as Config numbers of stacks held.
           R"([+-]?[\d.]+% chance to gain \d+ stacks? of eternal \w+ (?:on defeat|upon defeating an elite)(?:, up to \d+ stacks?)?|)"
           R"([+-]?\d+ max warcry skill charges|)"
           R"(.*\bbond stacks?\b.*|can obtain bond|.*while having bond|upon reaching the cap of meditate.*|)"
           R"(.*growth a spirit magus has.*|gains growth equal to .*|.*command return speed.*|)"
           // One dummy: spreading an ailment does nothing (owner, 2026-11-01); tlidb's season placeholders are not lines.
           R"([\d.]+% chance to spread \w+ to nearby enemies|.*赛季.*|)"
           R"(cannot be supported|energy shield charge|\+?\d+ penetrations?$|\+?\d+ to parabolic|)"
           R"(supports? |the buff lasts|<.*>$|deals .*weapon attack damage|^[\d.]+% weapon attack damage$|deals .* damage equal to |lasts for |)"
           R"(skill's max base |the skill fires |the skill's shotgun effect|cannot support |)"
           R"(defeating enemies can increase|)"
           // Chromatic Shot: its shots hitting the same enemy are its Shotgun Effect (its 80% falloff); Lightchaser's
           // tracking only steers them. Weaken lowers the enemy's damage; Activation Medium: Root triggers a buff skill.
           R"(the projectiles shot by this skill can hit the same enemy|enhances the tracking ability|)"
           R"([+-]?[\d.]+% weaken effect received|triggers the supported skill upon stopping moving|)"
           // Spirit Magus summons: the minion's own skills and survival; its buff to the player is Origin.
           R"(summons \d+ |(base|empower|enhanced) skill: |ultimate: |)"
           R"(when using a mobility skill, you can use \d+ stacks? of agility blessing to reset|)"
           // A Blessing with a dummy source already sits at max; enemies' Blessings and Block do nothing for damage.
           R"([+-]?\d+% chance to get the max stacks of (focus|agility|tenacity) blessing when|)"
           R"(for every [\d.]+ ?m of movement, gives nearby enemies|block lucky when|)"
           // Thea: the trait skills' clicks and automatic use (modelled from the effect lines), Skill Area, defence,
           // kills, and one-off or Life-loss effects a dummy never has (ASSUMED: the dummy's Life does not drop).
           R"(click the trait skill to cast god's boon|automatically try to use god's boon|)"
           R"([+-]?[\d.]+% skill area for each stack of focus blessing consumed by god's boon|)"
           R"([+-]?[\d.]+% additional divine realm skill area|[+-]?[\d.]+% additional damage taken for every stack of any blessing|)"
           R"(when defeating an enemy outside the divine realm|when there are no enemies in the divine realm|)"
           R"(desecration only affects elites|up to \d+ elites within|when inflicting desecration on an elite for the first time|)"
           R"(inflicts desecration on yourself|desecration gains an additional base effect: .* for every [\d.]+% of life the target loses|)"
           // Almighty ("Own massive Energy"): the chest's Energy, read by the loader (owner, 2026-11-05).
           R"(almighty$|)"
           // Hero Trait Level: the trait levels in a build are the game's, already raised by it (owner, 2026-10-29).
           R"(\+?\d+ to (?:non-base )?hero trait level$|)"
           // Escapist (Creative Genius): a second trait per level threshold; the Hero tab offers it ("picks_b").
           R"(bing's ingenious ideas allow him to possess more traits\.|)"
           // Auto-Ingenuity Program's trigger is the same as clicking the Trait Skill whenever it is full (owner,
           // 2026-11-07); Creative Genius's "IngenuityOverload" times it.
           R"(when ingenuity essence reaches 100, triggers ingenuity overload$|)"
           // Genius Idea Generator: the Whimsy Explosion's own damage is negligible (owner, 2026-11-07).
           R"(\+?\d+ to whimsy explosion projectile quantity$|)"
           // Blast Nova's bombs (owner, 2026-11-07): when they detonate changes when the damage lands, not how much
           // (Phantom Delivery's count is Config "bombs before detonating"); Firepower Coverage throws them for you at the
           // same rate.
           R"(the bomb automatically detonates [\d.]+ ?s after landing, firing projectiles in all directions$|)"
           R"(bombs explode immediately after landing$|bombs do not automatically explode when the upper limit is not reached$|)"
           R"(upon starting to move or stopping moving, detonates all bombs on the ground$|)"
           R"(cannot use main skills$|automatically throws bombs at nearby enemies$|)"
           // Divineshot's magazine (owner, 2026-11-08): the magazine is always emptied, then reloaded (SkillDps), so these
           // add nothing to it.
           // ("while reloading" is taken off as a condition first.)
           R"(^projectile skills are unavailable$|)"
           // Special Ammo slots: the build's picks are the slots (the Hero tab opens them).
           R"(^\+?\d+ special ammo slot(?:\(s\))?$|^projectiles can jump off the ground$|)"
           R"(^projectile skills can be cast$|)"
           // Heat Up's cycle (SkillDps): Overheated comes with Blank Firing, a reload drops the stacks, Burning Red ends in one.
           R"(^during blank firing, gains overheated when casting a projectile skill$|)"
           R"(^after reloading, loses all stacks of heat up and overheated$|^reload immediately when burning red ends$|)"
           // True Flame Immolation's refill, read from its card by the loader.
           R"(for every [\d.]+% cooldown recovery speed, grants focus blessing and tenacity blessing with|)"
           // Activation Medium: Resonance Activation is taken for its Cooldown or Duration bonus; Resonance itself
           // does nothing for damage (owner, 2026-10-25).
           R"(activates resonance when you use the supported skill|)"
           // Activation Medium: Multistrike's trigger, for Multistrike skills; taken for its Duration bonus.
           R"(triggers the supported skill upon reaching the max multistrike count|)"
           // Combo stage facts the loader reads from the card, and Moon Halo / Wind Wake, which only matter
           // when another effect turns them into damage (owner).
           R"(deals \d+ hits? of damage in total|deals an additional hit of damage|)"
           R"(the falloff coefficient of the clones|when the combo starter of this skill hits, gains|)"
           R"(after casting this skill's starter, gains|combo (starter \d|finisher):$|)"
           // Spectral Slash's Mark: the loader reads which stage inflicts it; the dummy is a single target.
           R"(on hit, inflicts mark|on hit, spreads the target's mark|when defeating an enemy, this skill directly spreads|)"
           R"(removes mark from enemies|this skill can only hit \d+ enem|)"
           // The follower's Projectile Amplification: counted from the build's projectile_amplification_stacks.
           R"(this unit and nearby allies gain \d+ stacks? of projectile amplification|)"
           // Memory Revival lines that open a base trait memory slot; the Hero editor applies them.
           R"(base traits now have|reduces the base stats and the value of random affixes|)"
           R"(base traits gain additional affixes|)"
           // Nether King's Divinity lines that act on the slate board; the slate editor applies them.
           R"(when (judgment|contamination|banishment) is active, .*(effect increase multiplier|projection effect|)"
           R"(diagonally adjacent spaces|divinity slate.*, gains?:$)|)"
           // Ethereal Prism allocation rules: the Talents tab applies them, so the build's points already hold them.
           R"(points can be allocated to all (?:micro|medium) talent within the area \d+ additional times?|)"
           R"(all (?:legendary )?medium talent within the area can ignore prerequisite point requirements|)"
           // A prism's own labels: its core talent swap or addition ("core_replace" / "core_add", read by the loader) and
           // "+75% to the effects of Random Affixes", already in its rolled values (owner, 2026-10-29).
           R"(replaces the core talent on the .* advanced talent panel with |adds an additional effect to the core talent on the |)"
           R"(\+?\d+% to the effects of random affixes on this prism|)"
        // ... and their "for every 1 Divinity Slate ..., gain:" label, once the per clause is taken off.
           R"(when (judgment|contamination|banishment) is active,?$))"),
        // Defence, recovery and utility that do not touch damage (a line that mentions damage, inflicts something
        // or acts on enemies is never caught here): Injury Buffer, Regain, Deflection, Evade, Fortify, knockback,
        // taunts, Restoration (potion) skills, Defensive skill levels, Stealth, Pactspirit Bond, and projectile size,
        // range and flight time.
        re(R"(^(?!.*(?:damage|inflict))(?!enemies ).*\b(injury buffer|regain interval|deflection|evade|fortify|knocks? back|knocking back|)"
           R"(taunts?|defensive skill (?:level|effect)|restoration skills?|restoration effect|restoration duration|stealth|)"
           R"(bond gaining speed|can obtain bond|projectile size|projectile range|projectile flight duration|)"
           // Fortitude is defensive (owner, 2026-10-27; modelled with defence later).
           R"(cannot block|fortitude)\b)"),
        // Resurrection Warcry: Weaken lowers the damage you take ("-2% additional damage taken by you for each enemy
        // affected"), and its restoration ignores Warcry effects; neither touches damage dealt.
        re(R"(^(weakens nearby enemies|the effect is not affected by warcry effects)\.?$)"),
        // Precise: Cruelty's stack gains: its stacks are counted at max (owner, 2026-10-31).
        re(R"(^gains \d+ stacks? of buffs upon defeating an enemy(?:\. \+?[\d.]+% chance to gain \d+ stacks? of buffs when hitting an elite)?$)"),
        re(R"(^\+?[\d.]+% chance to gain \d+ stacks? of buffs when hitting an elite$)"),
        // Mercury Pts sources and Realm of Mercury's area: the cycle in SkillDps counts attacks and Baptisms; the dummy is
        // never defeated, and area does nothing on one target.
        re(R"(^((?:while mystic mercury is active, )?using non-channeled attack skills grants mercury pts|)"
           R"([+-]?[\d.]+% area for realm of mercury.*|gains \d+ mercury pts upon defeating an enemy within realm of mercury)$)"),
        // Berserking Blade's buff (Skill Area, nothing on one target) and how it stacks; Activation Medium: Start's trigger on
        // starting to move, kept up the whole fight (owner, 2026-10-27).
        re(R"(^(grant a stack of buff when this skill defeats an enemy or hits an elite|stacks up to \d+ times?\.?|)"
           R"(the skill has a [\d.]+% chance to obtain an additional stack of buff upon hitting an elite with steep strikes|)"
           R"(triggers the supported skill upon starting to move(?:\. interval: [\d.]+ ?s)?)$)"),
        // Pure Heart is counted at max (owner, 2026-10-31), so faster stacking and a longer duration add nothing.
        re(R"(^(when gaining pure heart, there is a [\d.]+% chance to gain \d+ additional stacks? of pure heart|)"
           R"([+-]?[\d.]+% pure heart duration)$)"),
        // Blocking: the dummy never attacks, so nothing triggered by a block happens (owner, 2026-10-27). Lines that
        // read Block Chance are modelled.
        re(R"(\b(when blocking|on block|triggered on block)\b)"),
        // Farming and crafting: drops, rewards and replicated loot, map and season events, laborers and trades, and
        // what a corrosion does to gear. A line that mentions damage is never caught here.
        re(R"(^(?!.*damage).*\b(drop quantity|drop rarity|drop rate|items dropped|dropped (?:have|has)|drops? an additional|)"
           R"(to drop|replicated|rewards?|laborers?|chests? of (?:destiny|folklores)|splendor eggs?|dream (?:bubbles|omens?)|)"
           R"(nightmare roots|member services|cogwheel|carjack|central vault|star of calamity|gladiators?|mistville|)"
           R"(whispering mist|clock tower|candelabrum|twinightmare|warden's cache|antidote vial|seal whisper|void pirates|)"
           R"(during (?:\w+ )?corrosion|when already corroded|without rendering this gear bound)\b)"),
        // Blend / core talent lines with no DPS effect on the dummy: Joined Force's first line (its second carries the
        // merge), Blunt's enemy Injury Buffer (tlidb hover: "Delays a portion of Hit Damage taken in the next 4s", so
        // the damage still lands), Centralize (the dummy sits at max Fervor Rating and never hits you), Resistance's ailment avoidance (tlidb writes "avoidElemental"), and
        // Rotted Taboo's self damage.
        re(R"(^(off-hand weapons do not participate in attacks(?: while dual wielding)?|enemies [+-]?[\d.]+% injury buffer|)"
           R"(gains additional fervor rating equal to .*|)"
           R"([+-]?[\d.]+% chance to avoid ?elemental ailments(?: for every .*)?|takes \d+ true damage when casting a skill.*|)"
           // Perpetual Motion's trigger (the medium casts the skill), the player's chance to be Ignited (the dummy never
           // hits), Blind's duration, and Warlord's Ignite chance against enemies not yet Ignited (ASSUMED: the dummy is
           // Ignited after the first hit, when the build ignites at all).
           R"(always attempts to trigger the supported skill.*|[+-]?[\d.]+% chance to be ignited when you are hit .*|)"
           // Sentries on the dummy are all up all the time (owner, 2026-10-30), so their start time, duration and
           // tracking do nothing; Sentry skills' Cast Speed only places them (ASSUMED: the manual has Cast Frequency,
           // not Cast Speed, set how fast they cast). Card facts the loader reads.
           R"([+-]?[\d.]+% (?:additional )?sentry start time.*|[+-]?[\d.]+% sentry duration|)"
           R"([+-]?[\d.]+% tracking distance(?: for sentries)?|[+-]?[\d.]+% sentry projectile speed|)"
           // Thunder Core: its repeat Jumps are a card fact the loader reads; Jump area does nothing on one dummy. The
           // follower's own Sentries' shockwaves (Origin Tartarus) are follower damage, not counted.
           R"(if the player is within \d+ ?m from the sentry, the skills cast by the sentry can jump at the same enemy repetitively\.?|)"
           R"([+-]?[\d.]+% skill area for every jump|sentries unleash \d+ additional shockwaves? each time a spell skill is cast|)"
           // Lines that keep a chain going while moving or using other skills: nothing on the dummy (fought standing).
           R"(.*multistrike will not be interrupted.*|)"
           // Youga: the Illusion's casting, recall and mana; Twisted Spacetime's moves, Turbulence spreading and
           // durations (the records are released whole: duration changes when, not how much), kills and Elite-only
           // Turbulence (the dummy is an Elite).
           R"(the spacetime illusion uses your main skill once every [\d.]+ ?s\. the spacetime illusion's castings are considered your castings|)"
           R"(click the trait skill to recall spacetime illusion|)"
           R"(spacetime illusion no longer has casting actions and is only limited by cast frequency\.?|)"
           R"(cast twisted spacetime again to move it and extend its duration by [\d.]+ ?s?|)"
           R"(after moving, twisted spacetime inflicts turbulence on enemies within, having them share the damage it records equally and clearing the records|)"
           R"([+-]?[\d.]+% additional (?:spacetime turbulence duration|duration for twisted spacetime and spacetime turbulence)|)"
           R"(reduces the casting interval of twisted spacetime by [\d.]+ ?s on defeat|)"
           R"(twisted spacetime only inflicts spacetime turbulence on elites within its area\. records are not cleared when there are no elites within its area|)"
           R"(enemies with spacetime turbulence are deemed as being within twisted spacetime|)"
           // Wind Stalker: moving cannot break a chain (nothing on the dummy); Stalker already sits at max (owner).
           // Unbroken's extra projectiles are extra targets (Ghost Blade's card); one dummy.
           R"([+-]?\d+ projectile quantity for every [\d.]+% multistrike chance of the sentry deployed|)"
           R"([\d.]+% additional detonation skill area for every 1% multistrike chance of the sentry deployed|)"
           R"(your multistrike count will not be interrupted during stalker|at max multistrike count, gains 1 stack of stalker|)"
           R"([+-]?[\d.]+ ?s to the interval to gain buffs|sentries deployed will now follow the character|)"
           R"(projectiles fired by sentries deployed will prioritize tracking the same target.*|)"
           // One dummy: Ghost Blade's extra targets and Arrow Einherjar's repeat hits (its card's Shotgun falloff).
           R"(projectile quantity bonuses also apply to target quantity\.?|the projectiles shot by the skill can hit the same enemy\.?|)"
           R"([+-]?[\d.]+% (?:additional )?(?:attack and )?cast speed for sentry skills|)"
           R"(the number of sentries that can be deployed at a time is equal to the max sentry quantity|)"
           R"(the sentry lasts [\d.]+ ?s\.?|sentry lasts [\d.]+ ?s|sentries last [\d.]+ ?s|skill's max base sentry quantity is \d+|)"
           R"(the skill can only place \d+ sentry\.?|)"
           R"(the interval is affected by sentry cast frequency bonus|triggers the sentry main skill when there are no sentries within .*|)"
           R"((?:\w+ )*deals damage (?:once|1 time) every [\d.]+ ?s\.?|)"
           R"((?:the )?base sentry cast frequency is (?:equal to )?100% of average weapon attack speed\.?|)"
           // Burst Activation's trigger: the loader marks the skill and SkillDps times it.
           R"(when spell burst is fully charged, triggers the supported skill on the nearest enemy .*|)"
           R"([+-]?[\d.]+% blinding duration.*|[+-]?[\d.]+% ignite chance against enemies that haven't been ignited|)"
           // Taunt: no line in the data reads Taunted enemies.
           R"([+-]?[\d.]+% chance for attacks to inflict taunt on enemies on hit|)"
           // Kills and self damage: the dummy never dies, and the main skill is always in use.
           R"([\d.]+% chance to eliminate non-elite enemies within [\d.]+ ?m when defeating elite enemies|)"
           R"(loses fervor when there are no enemies in proximity|)"   // Ranger's Dirge: the dummy is in Proximity
           R"(when defeating a frostbitten enemy, - ?[\d.]+% current cooldown of potion and mobility skills|)"
           R"(you remove negative effects and damage over time from self upon defeating a crowd-controll?ed enemy.*|)"
           R"(takes [\d.]+ true damage every [\d.]+ ?s if you haven't used a main skill recently|)"
           // Mobility skill charges: how often a mobility skill can be used, not what the main skill deals.
           R"([+-]?[\d.]+ max mobility skill charges)$)"),
        // Projectile spread: it matters for shotgunning, which a "projectiles hitting the dummy" setting will cover later
        // (owner, 2026-10-27); until then no DPS effect. Feline Figure Area (Swift Claw): area only.
        re(R"(projectile max deviation angle|feline figure area)"),
        // "In general, the Projectiles shot by this skill cannot hit the same enemy": no Shotgun Effect by default, which is
        // the engine's default; a Hero Trait or support that grants Shotgun Effect still lifts it (owner).
        re(R"(^(?:in general, )?(?:the )?projectiles (?:shot|fired) by this skill cannot hit the same enemy\.?$)"),
        // Terra card facts Build.cpp reads (duration, charges, eruptions); one Terra at a time, a recast replaces it
        // (owner). Its damage over time lasts 2 s after leaving the Terra; the dummy never leaves (owner).
        re(R"(^(?:[\w ]*? )?(?:terra|thornfield) lasts (?:for )?[\d.]+ ?s\.?$|^the maximum stacks? of terra charge (?:are|is) \d+\.?$|)"
           R"(^gain 1 stack of terra charge|^this skill's max base terra quantity is \d+\.?$|)"
           R"(^terra charge cannot be consumed until the terra charge of this skill is full$|)"
           R"(^damage over time statuses inflicted by the skill can't be spread \(excludes ailments\)$|)"
           R"(^(?:rains down a wave of comets|erupts) every [\d.]+ ?s\. this interval is affected by cast speed$|)"
           R"(^each (?:wave rains down|eruption fires) \d+ \w+$|^currents generation(?: interval: [\d.]+ ?s \(affected by cast speed\))?$|)"
           R"(^erupts \d+ fire bombs? every [\d.]+ ?s\. this interval is affected by cast speed$|)"
           R"(^creates a nether grasp to hit enemies every [\d.]+ ?s, dealing [\d.]+-[\d.]+ spell \w+ damage and reverse knocking back enemies toward the central area of nether terra$|)"
           // Split projectiles hit other enemies; the dummy takes the first (ASSUMED).
           R"(^the skill's projectiles' effect after splitting [+-]?[\d.]+% additional damage$|)"
           // Selena: placement, other Terra skills, the medium's exclusivity and the Dance Step timer.
           R"(^the main terra skill is always centered on you and follows you$|^non-main terra skill cannot deal damage$|)"
           R"(^[+-]?[\d.]+% (?:shadows? )?tracking area(?: for shadow strike skills)?$|)"
           R"(^[+-]?[\d.]+% shadow tracking area for [\d.]+ ?s when the true body of this skill hits(?:\. stacks up to \d+ times?)?$|)"
           // Frost Spike's card facts, read in Build.cpp; Glaciate's penetration and Rumbling Thunder's charge do
           // nothing on one dummy; Double Thrusts' spread only reaches other enemies.
           R"(^fires \d+ projectiles? in its base state$|^this skill's projectile quantity is not affected by bonuses$|)"
           // Card facts read in Build.cpp (Projectile Quantity, Shotgun falloff), and Penetrate / Jump / Return, which
           // do nothing on one dummy.
           R"(^projectiles fired by the skill are not affected by projectile quantity bonuses\.?$|)"
           R"(^this skill fires \d+ projectiles? in its base state$|)"
           R"(^deals \d+(?:\.\d+)? (?:persistent |spell )*\w+ damage every second$|)"
           R"(^the shotgun effect falloff coefficient of this skill is [\d.]+%$|)"
           R"(^projectiles from this skill always penetrate$|)"
           R"(^the projectiles launched by this skill are not affected by penetrate, jump, or return effects$|)"
           R"(^[+-]?\d+ horizontal projectile penetrations?(?:\(s\))?$|)"
           R"(^this skill gains the mobility tag\. charges forward when casting this skill$|)"
           R"(^if a shadow's first thrust inflicts trauma, the trauma inflicted by its second thrust will spread(?: to nearby enemies)?$|)"
           // The follower Frost Spike's description lines.
           R"(^fires \d+ icy blades on hit, dealing [\d-]+ attack cold damage$|^enemy frostbite rating increases this skill's damage and icy blade quantity$|)"
           R"(^the attack speed and additional attack speed (?:of the supported skill )?is also applied to the reduction of this effect's interval$|)"
           R"(^main skills cannot be supported by other activation mediums$|^the dance step state lasts [\d.]+ ?s$|)"
           R"(^deals [\d.]+ persistent \w+ damage (?:every|per) second for [\d.]+ ?s\.?(?: this damage changes randomly between 50% and 150%\.)?$|)"
           R"(^deals [\d.]+ persistent \w+ damage$)"),
        // Movement while channelling; each channel round still counts as using the skill (owner).
        re(R"(movement is not restricted when the skill is being channeled|forced to move forward when channeling|)"
           R"(pass through enemies while channeling|^you can pass through enemies$|allows movement while channeling|)"
           R"(this effect lasts up to [\d.]+ ?s longer when channeling stops|)"
           // Whirlwind's Steep Strike at max channeled stacks: the engine's Slash-Strike rule.
           R"(^at max channeled stacks, there's a chance to deal damage to enemies in a large area\. the chance is equal to the skill's steep strike chance\.?$)"),
        // Burning Heart's description; its "Debuff:" line is the effect.
        re(R"(^covers targets within a [\d.]+ ?m radius with flames and debuffs enemies within the area\.?$)"),
        // Physique only changes the character model's size (owner, 2026-10-27).
        re(R"(^[+-]?[\d.]+% physique\b|^enlarges physique\b)"),
        // Damage reflected onto attackers, and defence against enemy crits.
        re(R"(^[+-]?\d+(?:\.\d+)? (?:[a-z]+ )?damage reflection$|critical strike damage mitigation$)"),
        // The damage enemies deal to you ("-15% additional damage dealt by Blinded enemies"), curses on you, and gear
        // binding.
        re(R"(^[+-]?\d+(?:\.\d+)?% (?:additional )?damage dealt by (?:[a-z]+ )?enemies$|^does not render this gear bound|)"
           R"(^[+-]?\d+(?:\.\d+)?% curse effect against you$)"),
        // Iris's base traits: the Skills tab offers a Magus in the Active slots for her. Windrider is left out (owner), and the
        // Trait Skill is taken as used on its cooldown.
        re(R"(^always attempts to auto-trigger the trait skill, growing breeze$|^allows movement(?: while channeling windrider)?$|)"
           R"(^changes the base trait to holding a trait skill or spirit magus skill to use windrider$|)"
           R"(^spirit magus skills can be equipped to active skill slots$|)"
           R"(^when a spirit magus skill is set as an active skill, casting the active skill is considered as casting the trait skill as well$)"),
        // A Spirit Magus' own damage and skills (like "spirit magi" above; its Origin buff on you is parsed).
        re(R"(^[+-]?\d+(?:\.\d+)?%? (?:additional )?spirit magus (?:skill |ultimate |enhanced skill )?)"
           R"((?:damage|cooldown recovery speed|skill level)(?: and ailment damage dealt by (?:ultimate|enhanced skills))?)"
           R"((?: when any two of strength, dexterity, and intelligence are equal)?\.?$)"),
        // Burning Shot's explosion radius and Ignition's spread: other targets only, the dummy is one.
        re(R"(^when a projectile hits, [+-]?[\d.]+% base radius for the explosion|)"
           R"(^when the supported skill's projectiles cause an explosion, spreads \d+ stack of ignite)"),
        // Component labels on skill cards ("Icy Lances:", "Artificial Moon:"); the loader reads them.
        re(R"(^[a-z' -]+:$)"),
        // A Memory Revival affix's hero restriction ("Hero Trait Exclusive: Scent Weaver Sage|Licorice Note").
        re(R"(^hero trait exclusive: .*$)"),
    };
    return k;
}

const std::vector<Rule>& rules() {
    static const std::vector<Rule> kRules = [] {
        std::vector<Rule> r;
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
        r.push_back(Rule{re(R"(^([+-]?[\d.]+)% (additional )?((?:[a-z-]+ )*)damage against enemies in proximity$)"),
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
                             out.push_back(std::move(mod));
                             return true;
                         }});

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
        r.push_back(Rule{re(std::string("^") + kNum + " max spell burst$"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("MaxSpellBurst", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Counts the calculator does not use yet, recorded so the coverage report can show them.
        r.push_back(Rule{re(std::string("^you can cast ") + kNum + " additional curses?$"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("MaxCurses", ModType::Base, std::stod(m[1].str())));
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

        // --- Defences ------------------------------------------------------------------------------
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

        // --- Ailments and damage over time --------------------------------------------------------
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
        auto chance = [](std::string ailment) {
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
        // Shadow Strike (tlidb manual, owner 2026-10-28): Shadow Quantity Shadows attack with each cast. "Shadow Quantity
        // +1 when buff reaches max stacks" (Wilt Spike): the buff sits at max (owner). Despised Shadow's "33% chance to
        // gain +3 Shadows" counts as its average (owner).
        r.push_back(Rule{re(R"(^([+-]?\d+) (?:to )?shadow quantity$|^shadow quantity \+?(\d+)(?: when buff reaches max stacks)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ShadowQuantity", ModType::Base, std::stod(m[1].matched ? m[1].str() : m[2].str())));
                             return true;
                         }});
        // Wilt Spike's buff ("Gains 1 stack of buff when this skill hits ... Stacks up to 5 times"): at max while the
        // skill keeps hitting (owner); Config "skill buff stacks" sets fewer.
        r.push_back(Rule{re(R"(^skill buff max stacks (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SkillBuffMaxStacks", ModType::Override, std::stod(m[1].str())));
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
        // "Adds 12% of Elemental Damage as Erosion Damage": each of Fire, Cold and Lightning gains it.
        // Prophet: Mind Blade leaves out the "of" ("Adds 30% Physical Damage as Cold Damage when not wielding ...").
        r.push_back(Rule{re(std::string("^adds ") + kNum + R"(% (?:of )?(physical|fire|cold|lightning|erosion|elemental) damage (?:as|to) )"
                                                          R"(((?:physical|fire|cold|lightning|erosion)(?:(?:,| and|, and) (?:physical|fire|cold|lightning|erosion))*) damage( during multistrike)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             static const std::regex kType(R"(physical|fire|cold|lightning|erosion)");
                             const std::string to = m[3].str();
                             const std::vector<std::string> from = m[2].str() == "elemental"
                                                                       ? std::vector<std::string>{"fire", "cold", "lightning"}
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
        // Conversion: "Converts 100% of [the skill's | the supported skill's] Physical Damage to Cold Damage".
        // A skill's or support's own line is limited to that skill by where it is loaded. group = "<from>><to>".
        // (" of the supported skill" is stripped earlier, which leaves "converts 100%'s physical damage ...".)
        r.push_back(Rule{re(std::string("^converts ") + kNum + R"(%(?:'s | of (?:(?:the (?:supported )?skill|this skill)'s |the )?))"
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
        return r;
    }();
    return kRules;
}

// Rewrites that make wording uniform before any matching.
std::string preprocess(std::string_view line, ParseResult& result) {
    std::string s = normalizeText(line);

    // Keyword labels some items put in front of a line: "[Beacon] +2 Max Spell Burst".
    static const std::regex kLabel = re(R"(^\[[^\]]+\] )");
    s = std::regex_replace(s, kLabel, "");
    // Attack Focus: "For every 10 Fervor Rating, the supported skill +3% Critical Strike Rating" -> "the supported skill
    // +3% Critical Strike Rating for every 10 Fervor Rating", as its additional damage line reads.
    static const std::regex kForEveryFirst = re(R"(^(for every [\d.]+ fervor rating), (the supported skill .+)$)");
    s = std::regex_replace(s, kForEveryFirst, "$2 $1");
    // "+20% additional Channeled Skill Damage and Ailment Damage dealt by Channeled Skills", "+12% additional Attack
    // Damage and Ailment Damage dealt by attacks": one damage bonus of that tag, which reaches its ailments too.
    static const std::regex kAndAilmentDamage =
        re(R"(\b(\w+)( skill)? damage and ailment damage dealt by (?:\w+ )?\w+ skills\b|\battack damage and ailment damage dealt by attacks\b)");
    if (std::smatch am; std::regex_search(s, am, kAndAilmentDamage))
        s.replace(am.position(0), am.length(0), am[1].matched ? am[1].str() + am[2].str() + " damage" : std::string("attack damage"));
    static const std::regex kDivinity = re(R"(\(max active divinity: \d+\))");
    static const std::regex kPlusSpace = re(R"(\+ (\d))");
    static const std::regex kSpacePercent = re(R"((\d) %)");
    s = std::regex_replace(s, kSpacePercent, "$1%");
    // Formation Breaker: "Gains Demolisher Charge when using Sentry Skills. Interval: 0.25s" (a Sentry's own cast is a
    // use, owner 2026-10-30); read before the interval is taken off.
    static const std::regex kSentryDemolisher = re(R"(^gains demolisher charge when using sentry skills\. interval: ([\d.]+) ?s$)");
    s = std::regex_replace(s, kSentryDemolisher, "sentry demolisher interval $1");
    // A gear trigger keeps its interval as a cooldown: "Triggers Lv. 20 Fearless Warcry when hitting an enemy. Interval: 8s".
    static const std::regex kTriggerInterval = re(R"(^((?:\+?[\d.]+% chance to )?triggers? lv\. \d+ .+?)\. interval: ?([\d.]+) ?s\.?$)");
    s = std::regex_replace(s, kTriggerInterval, "$1. cooldown: $2s");
    // Hunter's Hand: "Trigger the Main Skill for every 2 m of movement. Interval: 3 s": an extra cast of the main skill
    // every interval (owner, 2026-11-01).
    // "Triggers the Main Active Skill 0.5 s after using an Attack Horizontal Projectile Skill. Interval: 1 s" too.
    static const std::regex kMainTriggerMove = re(R"(^trigger the main skill for every [\d.]+ ?m of movement\. interval: ?([\d.]+) ?s$)");
    static const std::regex kMainTriggerAfter =
        re(R"(^triggers the main active skill [\d.]+ ?s after using an attack horizontal projectile skill\. interval: ?([\d.]+) ?s$)");
    s = std::regex_replace(s, kMainTriggerMove, "triggers the main active skill every $1 s");
    // God of Machines's Dirge: "Continuously triggers the Main Active Skill. Interval: 0.2s", the same kind of trigger.
    static const std::regex kMainTriggerContinuous = re(R"(^continuously triggers the main active skill\. interval: ?([\d.]+) ?s$)");
    s = std::regex_replace(s, kMainTriggerContinuous, "triggers the main active skill every $1 s");
    s = std::regex_replace(s, kMainTriggerAfter, "triggers the main active skill every $1 s");
    // Gemma's Cold Pulse (Frostbitten Heart, Blooming Frost Flower): its triggers keep their intervals.
    static const std::regex kColdPulseTrigger =
        re(R"(^when dealing cold damage, triggers cold pulse at the enemy's location\. interval: ?([\d.]+) ?s$)");
    static const std::regex kColdPulseOnFrostbite =
        re(R"(^upon inflicting frostbite, additionally casts cold pulse at the frostbitten target once\. interval: ?([\d.]+) ?s for the same target$)");
    s = std::regex_replace(s, kColdPulseTrigger, "cold pulse interval $1");
    s = std::regex_replace(s, kColdPulseOnFrostbite, "cold pulse on frostbite interval $1");
    // Dance of Frost: "Enemies +8% additional Cold Damage taken for every Cold Pulse hit they took recently. Lasts for
    // 8 s. Stacks up to 4 time(s)." (whole, before its "lasts" and "stacks" are split off).
    static const std::regex kColdPulseStacks = re(
        R"(^enemies \+?([\d.]+)% additional cold damage taken for every cold pulse hit they took recently\. lasts for [\d.]+ ?s\. stacks up to (\d+) time(?:\(s\)|s)?\.?$)");
    s = std::regex_replace(s, kColdPulseStacks, "cold pulse hit cold damage taken $1 cap $2");
    // When Winter Comes (whole, before its "stacks" and "lasts" are split off).
    static const std::regex kWinterStacks = re(
        R"(^-([\d.]+)% elemental resistance for enemies when a barrage skill hits\. stacks up to (\d+) time(?:\(s\)|s)?\. lasts for [\d.]+ ?s\.?$)");
    s = std::regex_replace(s, kWinterStacks, "barrage hit elemental resistance cut $1 cap $2");
    // Escapist (Creative Genius), whole, before their intervals and stacks are taken off.
    static const std::regex kWhimsyOnBurst = re(
        R"(^instantly restores ([\d.]+) whimsy essence when activating spell burst, and restores ([\d.]+) additional whimsy essence for every (\d+) stacks of spell burst charge consumed\. interval: ([\d.]+) ?s$)");
    s = std::regex_replace(s, kWhimsyOnBurst, "whimsy essence on spell burst $1 plus $2 per $3 charges interval $4");
    static const std::regex kFlashWhimsy = re(
        R"(^casting a main skill has a ([\d.]+)% chance to trigger whimsy explosion without consuming whimsy essence\. interval: ([\d.]+) ?s$)");
    s = std::regex_replace(s, kFlashWhimsy, "whimsy explosion on main skill cast $1% interval $2");
    static const std::regex kContingency = re(
        R"(^summons (\d+) contingency inspiration machines when casting ingenuity overload\. their skill interval: ([\d.]+) ?s$)");
    s = std::regex_replace(s, kContingency, "contingency inspiration machines $1 interval $2");
    static const std::regex kSpareBombs = re(
        R"(^when bombs deal damage, they can generate (\d+) additional spare bomb(?:\(s\)|s)?, with a chance equal to ([\d.]+)% of the bomb's critical strike chance\. ([+-]?[\d.]+)% additional spare bomb damage$)");
    s = std::regex_replace(s, kSpareBombs, "spare bombs $1 at $2% of crit chance with $3% damage");
    static const std::regex kCoupling = re(
        R"(^for every (\d+) empower or defensive skill\(s\) affecting you, \+(\d+) max spell burst\. stacks up to (\d+) time(?:\(s\)|s)?\.?$)");
    s = std::regex_replace(s, kCoupling, "max spell burst $2 for every $1 empower or defensive skills affecting you cap $3");
    // Divineshot's magazine lines (owner, 2026-11-08), whole, before their commas split them.
    static const std::regex kRangerReload = re(R"(^click the trait skill to reload the magazine\. base reloading time is ([\d.]+) ?s$)");
    s = std::regex_replace(s, kRangerReload, "base reloading time is $1 s");
    static const std::regex kLethalReload = re(R"(^always auto-reload ammo, reloading (\d+) ammo each time\. reload time: ([\d.]+) ?s$)");
    s = std::regex_replace(s, kLethalReload, "reload quantity $1 with reload time $2");
    static const std::regex kLethalInterrupt = re(R"(^projectile skills can be cast while reloading, but will interrupt the reloading process$)");
    s = std::regex_replace(s, kLethalInterrupt, "projectile skills can be cast while reloading");
    static const std::regex kZealotMagazine = re(
        R"(^for every \+1 projectile quantity or \+1 split quantity, \+(\d+) magazine capacity \(excludes the projectile quantity and split quantity provided by the skill itself and linked support skills\)$)");
    s = std::regex_replace(s, kZealotMagazine, "magazine capacity $1 per outside projectile quantity");
    // Special Ammo and Magic Shot (owner, 2026-11-08), whole, before their interval and conditions are taken off.
    static const std::regex kMagicShotGain = re(
        R"(^(\d+)% chance to gain magic shot for ([\d.]+) ?s when consuming a special ammo\. interval: ([\d.]+) ?s\.?$)");
    s = std::regex_replace(s, kMagicShotGain, "magic shot chance $1 for $2 interval $3");
    static const std::regex kLandslide = re(R"(^while magic shot is active, using or triggering projectile skills consume all ammo in the magazine$)");
    s = std::regex_replace(s, kLandslide, "magic shot consumes the whole magazine");
    static const std::regex kNeverStopping = re(
        R"(^while magic shot is active, for every special ammo consumed, extends magic shot's duration by ([\d.]+) ?s$)");
    s = std::regex_replace(s, kNeverStopping, "magic shot extended $1 per special ammo");
    static const std::regex kWellPrepared = re(
        R"(^\+(\d+) special ammo slot(?:\(s\))?\. these slots can be installed with projectile-exclusive magnificent and noble support skills$)");
    s = std::regex_replace(s, kWellPrepared, "+$1 special ammo slot");
    // Ranger of Glory's Artificial Moon: two lines in one.
    static const std::regex kRangerMoon = re(R"(^\+([\d.]+)% chance to reload special ammo\. \+([\d.]+)% magic shot duration$)");
    s = std::regex_replace(s, kRangerMoon, "special ammo chance $1 with magic shot duration $2");
    // Heat Up (Zealot of War; owner, 2026-11-08), whole, before "while having ammo" and "while active" are taken off as
    // conditions.
    static const std::regex kHeatUpGain = re(R"(^while having ammo, for every ammo consumed, gains 1 stack of heat up$)");
    s = std::regex_replace(s, kHeatUpGain, "gains heat up for every ammo consumed");
    static const std::regex kCeasefireOverheated = re(R"(^while active, overheated can last without forcing reload$)");
    s = std::regex_replace(s, kCeasefireOverheated, "overheated never forces a reload");
    // Vendetta's Sting's two-in-one lines.
    static const std::regex kVendettaMoon = re(R"(^\+([\d.]+)% vendetta skill area\. \+([\d.]+)% additional attack damage for skills triggered by vendetta$)");
    s = std::regex_replace(s, kVendettaMoon, "vendetta skill area $1 with triggered attack damage $2");
    // Twinblade Onslaught and Feline Fury (owner, 2026-11-08; vendetta-questions.md 7-10), whole, before their commas,
    // "while" and "for every" are taken off.
    static const std::regex kTwinSpeed = re(R"(^no additional attack speed bonus is granted while dual wielding\. instead, \+?([\d.]+)% additional attack damage$)");
    s = std::regex_replace(s, kTwinSpeed, "dual wielding attack speed becomes $1% additional attack damage");
    static const std::regex kTwinBlock = re(
        R"(^no attack block chance bonus is granted while dual wielding\. instead, converts ([\d.]+)% of life regain and shield regain to restoration over time$)");
    s = std::regex_replace(s, kTwinBlock, "dual wielding block becomes $1% of regain as restoration over time");
    static const std::regex kFelineTrigger = re(
        R"(^for every ([\d.]+)% effective critical strike chance, vendetta has a 1% chance to trigger main melee attack skill 1 additional time$)");
    s = std::regex_replace(s, kFelineTrigger, "vendetta extra trigger per $1 effective crit");
    static const std::regex kFelineExcess = re(
        R"(^for every ([\d.]+)% excess critical strike chance, 1% chance to \+?([\d.]+)% additional attack damage for skills triggered by vendetta$)");
    s = std::regex_replace(s, kFelineExcess, "vendetta excess crit damage $2 per $1");
    // Feline Fury: "+20% additional attack damage for Critical Strikes", crit hits only (owner: Critical Strike Damage x 1.2).
    static const std::regex kCritStrikes = re(R"(^\+?([\d.]+)% additional attack damage for critical strikes\b)");
    s = std::regex_replace(s, kCritStrikes, "+$1% additional attack critical strike damage");
    // Leisurely Stroll, Swift Stalk and Vengeful Night Wraith (owner, 2026-11-08; questions 11-13), whole.
    static const std::regex kStrollL1 = re(R"(^vendetta has no cooldown when you have hasten$)");
    s = std::regex_replace(s, kStrollL1, "vendetta has no cooldown with hasten and 0% attack speed");
    static const std::regex kStroll = re(R"(^when having hasten, vendetta has no cooldown and vendetta gains \+?([\d.]+)% additional attack speed$)");
    s = std::regex_replace(s, kStroll, "vendetta has no cooldown with hasten and $1% attack speed");
    static const std::regex kManual = re(R"(^([+-]?[\d.]+)% additional damage for manually used main skills while incisive is active$)");
    s = std::regex_replace(s, kManual, "manual main skill damage $1% with incisive");
    static const std::regex kEndlessElites = re(
        R"(^skills triggered by vendetta deal \+?([\d.]+)% additional damage to elites while endless vendetta is active$)");
    s = std::regex_replace(s, kEndlessElites, "endless vendetta triggered damage $1%");
    static const std::regex kPhantom = re(
        R"(^for every (\d+) casts of vendetta, generates (\d+) phantoms? that casts? vendetta (\d+) additional times? on a random target within [\d.]+ ?m$)");
    s = std::regex_replace(s, kPhantom, "vendetta phantom $2 casting $3 every $1 casts");
    static const std::regex kSwiftStalk = re(R"(^\+([\d.]+)% additional incisive duration\. \+([\d.]+)% incisive effect$)");
    s = std::regex_replace(s, kSwiftStalk, "incisive duration $1 with incisive effect $2");
    // Weightless Step: where jumps may go (its +1 Jumps is its own line).
    static const std::regex kGroundJump = re(R"(^projectiles can jump off the ground, but cannot jump toward enemies they have hit before$)");
    s = std::regex_replace(s, kGroundJump, "projectiles can jump off the ground");
    static const std::regex kInterval = re(R"(\.? ?interval(?: for each enemy)?: [\d.]+ ?s.*$)");
    static const std::regex kIntervalValue = re(R"(interval(?: for each enemy)?: ([\d.]+) ?s)");
    if (std::smatch im; std::regex_search(s, im, kIntervalValue)) result.interval = std::stod(im[1].str());
    s = std::regex_replace(s, kDivinity, "");
    s = std::regex_replace(s, kPlusSpace, "+$1");
    // Valerie's refresh keeps its interval (its value) and, Corroded, the Blur Effect after it.
    if (!s.starts_with("refreshes blur upon gaining blur")) s = std::regex_replace(s, kInterval, "");
    strip(s, "(s)");
    // Multi-word names that act as a single qualifier.
    for (std::size_t pos; (pos = s.find("clockwork core")) != std::string::npos;) s.replace(pos, 14, "clockworkcore");
    // The Slash-Strike tag as one word, so qualifier and "dealt by" patterns take it.
    for (std::size_t pos; (pos = s.find("slash-strike")) != std::string::npos;) s.replace(pos, 12, "slashstrike");

    if (strip(s, " (multiplies)")) result.multiplies = true;
    // Combo stages, before the strips below: "for the Combo Finisher of this skill", "for the supported skill's
    // Combo Starter", "for this skill's Combo Starter", "for Combo Finishers" all become "for combo <stage>",
    // a condition the engine sets while working out that stage (owner).
    {
        static const std::regex kStage = re(R"( for (the supported skill's |this skill's |the )?combo (starter \d|starters?|finishers?))"
                                            R"(( of (?:this|the supported) skill)?)");
        std::smatch sm;
        if (std::regex_search(s, sm, kStage)) {
            const std::string who = sm[1].str() + sm[3].str();
            if (who.find("supported") != std::string::npos) result.supportScoped = true;
            else if (who.find("this skill") != std::string::npos) result.selfScoped = true;
            std::string stage = sm[2].str();
            if (stage.back() == 's') stage.pop_back();
            s = sm.prefix().str() + " for combo " + stage + sm.suffix().str();
        }
    }
    // Before the strips below, which would cut "for the supported skill" out of "for the supported skills cast by".
    for (std::size_t pos; (pos = s.find("the supported skills cast by")) != std::string::npos;) {
        s.erase(pos, 14);   // drop "the supported "
        result.supportScoped = true;
    }
    // Follower mods: "Sentry Array Deployment : Your Main Skill is supported by ..." (the name, then the effect). The
    // ones for the follower's own skill do nothing for the player's damage (follower damage is not counted).
    {
        static const std::regex kFollowerOwn = re(R"(^(?:close guard sentry|sensory deprivation|chain shockwave) : .*$)");
        static const std::regex kFollowerMod = re(R"(^[a-z][a-z' -]* : )");
        if (std::regex_match(s, kFollowerOwn)) s = "follower's own skill only";
        else s = std::regex_replace(s, kFollowerMod, "");
    }
    // Sentry wordings (owner, 2026-10-30): "... deployed (at the same time) by the supported skill", "for Sentries
    // deployed by the supported skill", "for the Sentry/Sentries placed by this skill", and a card's "If you are within
    // 10m from the Sentry placed by the skill, the Sentry has/deals ..." (the player stands near the dummy and its
    // Sentries). "... for deployed Sentries" is for Sentry skills.
    {
        if (strip(s, " for sentries deployed by the supported skill")) result.supportScoped = true;
        if (s.find("deployed") != std::string::npos && strip(s, " by the supported skill")) result.supportScoped = true;
        if (strip(s, " for the sentry/sentries placed by this skill")) result.selfScoped = true;
        if (strip(s, " dealt by the sentries placed by this skill")) result.selfScoped = true;
        static const std::regex kNearSentry =
            re(R"(^if (?:you are|the player is) within \d+ ?m from the sentry(?: placed by (?:the|this) skill)?, the sentry (?:has |deals )?)");
        if (std::regex_search(s, kNearSentry)) {
            s = std::regex_replace(s, kNearSentry, "");
            result.selfScoped = true;
        }
        static const std::regex kDeployed = re(R"(([+-]?[\d.]+% (?:additional )?)([a-z ]+?) for deployed sentries)");
        s = std::regex_replace(s, kDeployed, "$1sentry $2");
    }
    {
        static const std::regex kToTangle = re(R"(^\+(\d+) to max tangle quantity)");
        s = std::regex_replace(s, kToTangle, "+$1 max tangle quantity");
    }
    if (strip(s, " for the supported skill")) result.supportScoped = true;
    if (strip(s, " of the supported skill")) result.supportScoped = true;
    if (strip(s, " to the supported skill")) result.supportScoped = true;
    if (stripPrefix(s, "the supported skill deals ")) result.supportScoped = true;
    if (stripPrefix(s, "the supported skill ")) result.supportScoped = true;
    // Added Physical Damage: "Supported skills add 78 - 130 physical damage".
    if (stripPrefix(s, "supported skills add ")) {
        s = "adds " + s;
        result.supportScoped = true;
    }
    if (strip(s, " for this skill")) result.selfScoped = true;
    if (strip(s, " inflicted by this skill")) result.selfScoped = true;
    if (strip(s, " to this skill")) result.selfScoped = true;   // "Adds 1 - 1 Base Wilt Damage to this skill"
    // Howling Gale's card: "This skill 21.5 % additional damage for every ..." has no sign and a spaced %.
    {
        static const std::regex kBare = re(R"(^this skill ([\d.]+) ?% )");
        std::smatch sm;
        if (std::regex_search(s, sm, kBare)) {
            s = "+" + sm[1].str() + "% " + sm.suffix().str();
            result.selfScoped = true;
        }
    }

    // Phrases that are always true while hitting the target and add nothing to the condition.
    stripPrefix(s, "upon inflicting damage, ");
    stripPrefix(s, "upon dealing damage, ");
    strip(s, " for you and your minions");
    strip(s, " and minion damage");   // "+8% additional damage and Minion Damage while ...": the player's part
    strip(s, " for you and followers");
    strip(s, " when hitting an enemy with elemental damage");
    strip(s, " every time you hit an enemy with elemental damage recently");
    strip(s, " to enemies on the path");
    // A follower skill's buff for "(this unit and) (nearby) allies", which reaches the player (owner). A skill with
    // a cooldown is up only part of the time: the Follower tab works that out and saves the line with its uptime.
    static const std::regex kFollowerBuff =
        re(R"( for (?:this unit and )?(?:nearby )?allies(?: for [\d.]+ ?s)?(?: when (?:casting this skill|this skill is used))?$)");
    s = std::regex_replace(s, kFollowerBuff, "");
    // A follower skill's debuff on what it hits ("Enemies take +12% additional Spell Damage when this skill hits").
    // A skill card's own line read whole ("Gains Fervor when this skill hits", "Inflicts Fire Infiltration when this skill
    // hits", "Gains 5 Fervor Rating when this skill hits", "Reaps 1 s of all Damage Over Time when this skill hits") keeps
    // its ending.
    static const std::regex kWhenHits = re(R"( when this skill hits$)");
    static const std::regex kFervorOnHit = re(R"(^(?:gains \d+ fervor rating|reaps .*) when this skill hits$)");
    if (!flagLines().contains(s) && !std::regex_match(s, kFervorOnHit)) s = std::regex_replace(s, kWhenHits, "");
    // A buff for a few seconds after a Critical Strike: "+30% additional Numbed Effect on Critical Strike with
    // Lightning Damage for 2 s", "(The supported skill) gains a buff on Critical Strike: +66% Numbed Effect for 2 s".
    {
        static const std::regex kOnCrit = re(R"(^(.+) on critical strike(?: with [a-z]+ damage)? for ([\d.]+) ?s$)");
        static const std::regex kBuffOnCrit = re(R"(^gains a buff on critical strike: (.+) for ([\d.]+) ?s$)");
        std::smatch cm;
        if (std::regex_match(s, cm, kBuffOnCrit) || std::regex_match(s, cm, kOnCrit)) {
            result.critBuffSeconds = std::stod(cm[2].str());
            s = cm[1].str();
        }
        // A skill card's buff: "Gains a buff when casting this skill: +60% Skill Area and +40% additional Area Damage
        // for 4 s" (the loader joins the card's label line to the next).
        static const std::regex kBuffOnCast =
            re(R"(^gains a buff when casting this skill: (.+?)(?: for ([\d.]+) ?s|\.? lasts (?:for )?([\d.]+) ?s)$)");
        if (std::regex_match(s, cm, kBuffOnCast)) {
            result.castBuffSeconds = std::stod(cm[cm[2].matched ? 2 : 3].str());
            s = cm[1].str();
        }
    }

    // An Empower Skill's buff on the caster (Aim's Euphoria). The loader applies it for the skill's uptime, so
    // "while this skill lasts" adds nothing; a part "not affected by the effects of Empower Skills" is never scaled.
    strip(s, " while this skill lasts");
    strip(s, " while the skill lasts");
    if (strip(s, ". this effect is not affected by the effects of empower skills")) result.fixedEffect = true;
    // Well-Fought Battle: "The supported skill +10% Effect every time it is cast, stacking up to 3 time(s)".
    strip(s, " every time it is cast");
    // Rosa's Mystic Mercury (Unsullied Blade): "Mystic Mercury gains an additional effect: +25% additional Elemental Damage"
    // and "While Mystic Mercury is active, +34% additional damage for Main-Hand Weapon": scaled by its share of the time
    // (SkillDps: MysticMercuryEffect).
    static const std::regex kMystic = re(R"(^(?:mystic mercury gains an additional effect: (.+)|while mystic mercury is active, (.+))$)");
    if (std::smatch mm; std::regex_match(s, mm, kMystic) && s.find("grants mercury pts") == std::string::npos) {
        s = std::string(mm[1].matched ? mm[1].str() : mm[2].str());
        result.effectStat = "MysticMercuryEffect";
    }
    // Heat Up (owner, 2026-11-08; divineshot-questions.md 11-15): "Heat Up: For every stack of Heat Up, +3% additional
    // Projectile Skill Damage and 0.1 Projectile Max Deviation Angle" and Eternal Flames' "Heat Up gains an additional
    // effect: For every stack of Heat Up, 0.4% additional Attack and Cast Speed": per stack (SkillDps sets the stacks),
    // scaled by Heat Up Effect. The spread has no DPS effect (as elsewhere).
    static const std::regex kHeatUp = re(
        R"(^heat up(?: gains an additional effect)?: for every stack of heat up, (.+?)(?: and [\d.]+ projectile max deviation angle)?$)");
    if (std::smatch hm; std::regex_match(s, hm, kHeatUp)) {
        s = hm[1].str() + " for every stack of heat up";
        result.effectStat = "HeatUpEffect";
    }
    // Boundless Sanctuary: "For every enemy inside Realm of Mercury, +6% additional Elemental Damage, up to +60%": only
    // while Realm is up, so scaled by its share of the time (SkillDps: RealmOfMercuryEffect).
    if (s.find("inside realm of mercury, ") != std::string::npos && s.find("additional") != std::string::npos &&
        s.find("records") == std::string::npos)
        result.effectStat = "RealmOfMercuryEffect";
    // A Spirit Magus summon's Origin, a buff on the summoner, scaled by "Origin of Spirit Magus effect".
    // Fire Magus words it "Gains Origin of Fire, giving the summoner +115 Attack and Spell Critical Strike Rating".
    static const std::regex kOrigin = re(R"(^gains origin of [a-z ]+?(?::|, giving the summoner) (.+?)(?: to the summoner)?$)");
    if (std::smatch om; std::regex_match(s, om, kOrigin)) {
        s = std::string(om[1].str());
        result.playerBuff = true;
        result.effectStat = "OriginEffect";
    }
    // Modularization: Sever (Noble): "+1.2% additional damage for the summoner when there is at least 1 Minion summoned
    // by the supported skill", a buff on you. The Module's minion is always there (owner, 2026-10-28).
    static const std::regex kSummonerBuff =
        re(R"(^(.+) for the summoner when there (?:is|are) at least 1 minions? summoned by the supported skill$)");
    if (std::smatch sm; std::regex_match(s, sm, kSummonerBuff)) {
        s = std::string(sm[1].str());
        result.playerBuff = true;
    }
    // Heart of Magic: "Gains 1 stack of Focus Blessing every 0.5 s. Loses Focus Blessing instead if you have not
    // dealt any Critical Strikes recently": a Focus Blessing source while you crit.
    static const std::regex kFocusOverTime = re(
        R"(^gains 1 stack of focus blessing every [\d.]+ ?s\. loses focus blessing instead if you have not dealt any critical strikes recently$)");
    if (std::regex_match(s, kFocusOverTime)) s = "gains focus blessing over time";
    // Pantheon's Elegy's Assassin's Dirge (tlidb Numbed page).
    if (s == "assassin's dirge") s = "changes the base effect of numbed to: +8% additional damage taken";
    // Blessing conditions, reworded into the "while"/"when having at least" forms the condition parser reads.
    // "+10% additional Spell Damage at Max Focus Blessings", "... when at max Tenacity Blessing", "... when Agility
    // Blessing reaches max stacks", "Has Hasten when reaching Max Agility Blessing stacks": the regular stacks are at
    // their max (canonicalFlag "<type> blessing at max").
    static const std::regex kAtMaxBlessing = re(
        R"(^(.*?),? (?:when )?(?:at max|when reaching max) (focus|agility|tenacity) blessings?(?: stacks)?$)");
    s = std::regex_replace(s, kAtMaxBlessing, "$1 while $2 blessing is at max");
    static const std::regex kReachesMax = re(R"(^(.*?),? when (focus|agility|tenacity) blessing reaches max stacks$)");
    s = std::regex_replace(s, kReachesMax, "$1 while $2 blessing is at max");
    // "When Tenacity Blessing is at least at 5 stack(s), +300 Attack Critical Strike Rating and ...".
    static const std::regex kLeadingAtLeast = re(R"(^when (focus|agility|tenacity) blessing is at least at (\d+) stacks?, (.+)$)");
    s = std::regex_replace(s, kLeadingAtLeast, "$3 when having at least $2 stacks of $1 blessing");
    // Will: "... when any Blessing is at least at 6 stack(s)": the type with the most stacks (canonicalVar).
    static const std::regex kAnyAtLeast = re(R"(^(.*) when any blessing is at least at (\d+) stacks?$)");
    s = std::regex_replace(s, kAnyAtLeast, "$1 when having at least $2 stacks of highest blessing");
    // "When having Agility Blessing, has Hasten".
    static const std::regex kLeadingHaving = re(R"(^when having (focus|agility|tenacity) blessing, (.+)$)");
    s = std::regex_replace(s, kLeadingHaving, "$2 while $1 blessing is active");
    // Providential Grace: "... if the max stacks of Focus Blessing is not lower than the stacks of other Blessings",
    // max stacks against max stacks (owner).
    static const std::regex kMaxNotLower = re(
        R"(^(.*) if the max stacks of (focus|agility|tenacity) blessing is not lower than the stacks of other blessings$)");
    s = std::regex_replace(s, kMaxNotLower, "$1 while $2 blessing max stacks are the highest");
    // Starcatcher: "+6% additional Cast Speed per second when an Elite is Nearby, up to +18%". It reaches the cap
    // within seconds of an Elite (the dummy counts as one, owner), so the cap applies while one is nearby.
    static const std::regex kPerSecondNearElite =
        re(R"(^[+-]?[\d.]+% (.+?) per second when an elite is nearby, up to (\+?[\d.]+%)$)");
    s = std::regex_replace(s, kPerSecondNearElite, "$2 $1 while an elite is nearby");
    // Thrive in Adversity: "when there is an Elite within 20 m" / "when there are no Elites within 20 m" (the dummy is
    // an Elite in reach).
    static const std::regex kEliteWithin = re(R"( when there is an elite within [\d.]+ ?m$)");
    static const std::regex kNoEliteWithin = re(R"( when there are no elites within [\d.]+ ?m$)");
    s = std::regex_replace(s, kEliteWithin, " while an elite is nearby");
    s = std::regex_replace(s, kNoEliteWithin, " while no elite is nearby");
    // ASSUMED (not confirmed): a "at max channeled stacks" bonus counts in full for Channeled skills.
    static const std::regex kMaxChanneled = re(R"(^at max channeled stacks, (.+) for [\d.]+ ?s$)");
    s = std::regex_replace(s, kMaxChanneled, "$1");
    // Domain Expansion: "... when there are at least 5 enemies within 10 m": the dummy, an Elite, counts as 5 (owner).
    static const std::regex kAtLeastEnemies = re(R"(^(.+) when there are at least [1-5] enemies within [\d.]+ ?m$)");
    s = std::regex_replace(s, kAtLeastEnemies, "$1");

    // "+19% additional Elemental Damage dealt by Spell Skills" -> "+19% additional spell elemental damage";
    // "+62% additional Ailment Damage dealt by Projectiles" -> "+62% additional projectile ailment damage".
    // Other wordings of lines read below: "+30% additional damage to Elites" (against Elites), "Inflicts Cold Infiltration
    // on hit" (when dealing damage: a hit deals damage).
    static const std::regex kToElites = re(R"(^(.*% additional damage) to elites$)");
    s = std::regex_replace(s, kToElites, "$1 against elites");
    // "Against Legendary enemy units": Legendary is Elite here, so the dummy is one (owner, 2026-11-03).
    static const std::regex kLegendaryUnits = re(R"(^(.*) against legendary enemy units$)");
    s = std::regex_replace(s, kLegendaryUnits, "$1 against elites");
    static const std::regex kInfiltrationOnHit = re(R"(^inflicts (\w+) infiltration on hit$)");
    s = std::regex_replace(s, kInfiltrationOnHit, "inflicts $1 infiltration when dealing damage");
    // "+30% additionalSpell Burst Charge Speed": a missing space in the game's text.
    static const std::regex kAdditionalJoined = re(R"(% additional(?=[a-z]))");
    s = std::regex_replace(s, kAdditionalJoined, "% additional ");
    // "-20% additional Spell Burst Hit Damage": hit damage for skills cast by Spell Burst.
    static const std::regex kBurstHit = re(R"(^([+-]?[\d.]+% additional) spell burst hit damage$)");
    s = std::regex_replace(s, kBurstHit, "$1 hit damage for skills cast by spell burst");
    // A canvas's "... for skills cast by Spell Burst when Spell Burst is activated by the supported skill": the main
    // skill is the only one that activates Spell Burst here, so its bursts are the ones meant.
    static const std::regex kActivatedBySupported = re(R"( when spell burst is activated by the supported skill$)");
    s = std::regex_replace(s, kActivatedBySupported, "");
    // A per clause after it stays: "5.9% additional damage dealt by Slash-Strike skills for each enemy affected, ...".
    static const std::regex kDealtBy =
        re(R"(^(.*?% (?:additional )?)(.*?)damage dealt by (\w+?)s?(?: skills)?((?: for each | for every | per |, ).*)?$)");
    std::smatch m;
    if (std::regex_match(s, m, kDealtBy)) s = m[1].str() + m[3].str() + " " + m[2].str() + "damage" + m[4].str();
    // Terra Charge bonus (owner: the per-charge bonuses add up, and last the whole Terra): "+26% additional damage for
    // the skill for every Terra Charge consumed", Frost Terra's "For each Terra Charge consumed when this skill is cast,
    // that cast deals 26% additional damage", Corrosive Shot's "... this skill +26% additional damage dealt to enemies
    // on the Terra" (the dummy stands on it) -> "+26% additional damage for every terra charge consumed".
    static const std::regex kTerraBonus = re(
        R"(^(?:([+-]?[\d.]+% additional damage) for the skill for every terra charge consumed|)"
        R"(for each terra charge consumed when this skill is cast, that cast deals ([+-]?[\d.]+)% additional damage|)"
        R"(for every stack of terra charge consumed, this skill ([+-]?[\d.]+)% additional damage dealt to enemies on the terra)$)");
    if (std::regex_match(s, m, kTerraBonus)) {
        const std::string pct = m[1].matched ? m[1].str() : (m[2].matched ? m[2].str() : m[3].str()) + "% additional damage";
        s = pct + " for every terra charge consumed";
    }
    // A follower Origin mod's name ahead of its text: "Elemental Intensification : +12% Elemental Damage ...".
    static const std::regex kModName = re(R"(^[a-z' -]+ : (.+)$)");
    s = std::regex_replace(s, kModName, "$1");
    // Selena, Storm Field and Tidewell lines whose "up to" / "for every" / "stacks up to" are not a cap or a per-stat
    // on another line: rewritten whole so the condition splitting leaves them alone.
    static const std::vector<std::pair<std::regex, std::string>> kWhole = {
        // Follower Origin Tartarus mods (owner, 2026-11-03: their buffs to allies and debuffs on the target are always up
        // while the follower uses that skill).
        {re(R"(^(.+) for (?:this unit and |the follower and )?(?:nearby )?allies for [\d.]+ ?s(?: when this skill hits(?: an enemy)?)?$)"), "$1"},
        {re(R"(^(.+) for (?:this unit and )?allies when a steep strike from this skill hits an enemy\. lasts [\d.]+ ?s$)"), "$1"},
        {re(R"(^(.+) for allies against enemies affected by this skill for [\d.]+ ?s after casting this skill$)"), "$1"},
        {re(R"(^(.+) for you when this skill deals damage\. lasts [\d.]+ ?s$)"), "$1"},
        {re(R"(^(.+) for the follower and you$)"), "$1"},
        {re(R"(^\+?([\d.]+)% infiltration effect taken for the target for [\d.]+ ?s when this skill hits an enemy$)"),
         "+$1% infiltration effect taken by enemies for 4 s when the supported skill deals damage"},
        {re(R"(^this skill inflicts (fire|cold|lightning) infiltration upon dealing damage$)"), "inflicts $1 infiltration when this skill hits"},
        {re(R"(^inflicts (fire|cold|lightning) infiltration when this skill deals damage to enemies with 1 or more frostbite rating$)"),
         "inflicts $1 infiltration when this skill hits"},
        {re(R"(^(?:the follower and nearby allies|this unit and allies) gain hasten for [\d.]+ ?s (?:when casting this skill|when this skill is used)$)"),
         "has hasten"},
        {re(R"(^the follower and nearby allies gain attack aggression for [\d.]+ ?s for every \d+ steep strikes cast by this skill$)"),
         "gains attack aggression on hit"},
        {re(R"(^there is a \+?[\d.]+% chance for this unit and allies to gain spell aggression for [\d.]+ ?s when this skill is cast$)"),
         "has spell aggression"},
        {re(R"(^generates a shocked terra when casting this skill\. allies on the ground gain lucky damage for [\d.]+ ?s$)"), "lucky damage"},
        {re(R"(^enemies within [\d.]+ ?m take (.+)$)"), "enemies take $1"},
        // Gear wordings of lines the parser reads in another form. "Nearby enemies within 15 m have Frail" is Frail on
        // the dummy (in range of every area, as elsewhere); "when channeling" is "while channeling"; Paralyze is
        // Paralysis; "every 5% of Attack Block" is Attack Block Chance.
        {re(R"(^nearby enemies within [\d.]+ ?m have frail$)"), "inflicts frail when dealing spell damage"},
        // Elementalist's Dirge: "-35% Elemental Resistance for enemies within 20m" lowers the dummy's resistance as
        // Penetration does (owner, 2026-11-01: 30% becomes -5%).
        {re(R"(^-([\d.]+)% elemental resistance for enemies within [\d.]+ ?m$)"), "penetrates $1% of elemental resistance"},
        // Corroded Heart (The Coward's Counterfire), the same cut with Erosion.
        {re(R"(^-([\d.]+)% elemental and erosion resistance for enemies within [\d.]+ ?m$)"), "penetrates $1% of elemental and erosion resistance"},
        {re(R"(^(.+) when channeling$)"), "$1 while channeling"},
        // Mammoth follower Slash-Strike skills (owner, 2026-11-01): the follower's own Steep Strikes and Sweep Slashes,
        // counted by its editor ("follower steep strikes recently", "follower sweep slashes recently"). A buff "for 4 s
        // when this skill launches a Steep Strike" carries its uptime from the editor.
        {re(R"(^(.+) for nearby allies for [\d.]+ ?s when this skill launches a steep strike$)"), "$1"},
        {re(R"(^([+-]) ?([\d.]+)% (.+?) for nearby allies for each sweep slash launched by this skill recently\. stacks up to (\d+) times?$)"),
         "$1$2% $3 for each follower sweep slash recently. stacks up to $4 times"},
        {re(R"(^\+?([\d.]+)% additional steep strike damage (\(multiplies\) )?for the follower and nearby allies for each steep strike cast recently\. stacks up to (\d+) times?$)"),
         "+$1% additional steep strike damage $2for each follower steep strike recently. stacks up to $3 times"},
        // Dual Kismet: Sun Slash's "Gains Blazing Sun" (tlidb Blazing Sun hover, 2026-11-01).
        {re(R"(^gains blazing sun$)"),
         "+1% slashstrike skill area and +1% additional steep strike damage for every +6% steep strike chance"},
        {re(R"(^(\+?[\d.]+)% chance to paralyze the target on hit$)"), "$1% chance to inflict paralysis on hit"},
        {re(R"(^(\+?[\d.]+)% critical strike rating and critical strike damage for every ([\d.]+)% of attack block$)"),
         "$1% critical strike rating and $1% critical strike damage for every $2% attack block chance"},
        // Synthetic Troop Module affixes (tlidb hover): what the Module's minions give you. The minion is always there
        // (owner, 2026-10-28). "Grant a Lv. 1 Precise: Charged Flames to you and allies" is a granted Aura.
        {re(R"(^minions summoned by this skill grant a (lv\. \d+ .+) to you and allies$)"), "you have a $1"},
        {re(R"(^minions summoned by this skill grant (.+) to (?:you and allies|the summoner)$)"), "$1"},
        // Their Infiltration on the enemy (ASSUMED: the minions hit the dummy, with Sever's -99% damage too).
        {re(R"(^inflicts (fire|cold|lightning) infiltration when minions summoned by this skill deal \w+ damage$)"),
         "inflicts $1 infiltration when this skill hits"},
        {re(R"(^any increase/decrease on max spell burst stacks is also applied to max terra charge stacks, up to \+(\d+)$)"),
         "max spell burst also raises max terra charge stacks by at most $1"},
        {re(R"(^when casting a main terra skill, summons 1 crimson shade inside the terra skill's area for every (\d+) stacks? of max spell burst(?:\. interval: [\d.]+ ?s)?$)"),
         "crimson shade summoning ratio $1"},
        {re(R"(^max crimson shade quantity is (\d+) ?\. ([+-]?[\d.]+)% additional damage for the terra cast by crimson shade$)"),
         "crimson shades: $1 at most, $2% additional damage"},
        {re(R"(^additional hit damage boost per target hit by currents: ([\d.]+)%\. stacks up to (\d+) times?$)"),
         "currents target hit damage boost $1% at most $2 targets"},
        {re(R"(^this skill deals \+?([\d.]+)% additional hit damage to an enemy for every stack of slow that enemy has$)"),
         "slow stack hit damage boost $1%"},
        {re(R"(^gains 1 stack of buff when this skill hits\. lasts [\d.]+ ?s\. stacks up to (\d+) times?$)"),
         "skill buff max stacks $1"},
        // Precise: Cruelty: "2.5% additional Aura Effect per stack of the buff for 8 s. Stacks up to 40 time(s) (Not affected
        // by Aura Effects)": at its 40 stacks on the dummy (owner, 2026-10-31), added up into one multiplier; Build.cpp scopes
        // it to Cruelty itself. Its stacking line adds nothing at max.
        {re(R"(^\+?([\d.]+)% additional aura effect per stack of the buff for [\d.]+ ?s\. stacks up to (\d+) times?(?: \(not affected by aura effects\))?$)"),
         "aura buff stacks $1 $2"},
        // Memory of Progress (Mercury Purged revival, tlidb hovers): "When inflicting Numbed, gains Baptism: Indolent for 8s"
        // (+30% additional Max Damage), "... Ignite ... Baptism: Rage" (+30% additional damage on Critical Strike); up
        // while the build inflicts that ailment. Their "-30% additional <type> Damage taken" and Impassive's Skill Area
        // do nothing for damage.
        {re(R"(^when inflicting numbed, gains baptism: indolent for [\d.]+ ?s$)"), "+30% additional max damage against numbed enemies"},
        {re(R"(^when inflicting ignite, gains baptism: rage for [\d.]+ ?s$)"),
         "+30% additional damage on critical strike against ignited enemies"},
        {re(R"(^when inflicting frostbite, gains baptism: impassive for [\d.]+ ?s$)"), "+60% skill area against frostbitten enemies"},
        // Willpower: "While standing still, gains 1 stack of buff when using the supported skill. Stacks up to 6 time(s)": at
        // max, the player keeping it up on the dummy (owner, 2026-10-31); its damage line needs standing still.
        {re(R"(^while standing still, gains 1 stack of buff when using the supported skill\. stacks up to (\d+) times?$)"),
         "skill buff max stacks $1"},
        // Arrow Einherjar: "Sentries placed by this skill gain 1 stack of buff every 1 s. Stacks up to 5 time(s)": at max,
        // every Sentry being up all the time (owner, 2026-10-30).
        {re(R"(^sentries placed by this skill gain 1 stack of buff every [\d.]+ ?s\. stacks up to (\d+) times?$)"),
         "skill buff max stacks $1"},
        // Its Arrowstorm support: "+1 Base Projectile Quantity when the Sentries deployed by the supported skill reach max
        // buffs": always (owner: every Sentry is up and at max).
        {re(R"(^([+-]?\d+) base projectile quantity when the sentries deployed reach max buffs$)"), "$1 base projectile quantity"},
        // Flame Core's Lone Vanguard: "For every +1 Max Sentry Quantity, +75% additional Hit Damage for the supported skill
        // (Sentry Skills have +1 Max Sentry Quantity by default)": the card's quantity and the bonuses. Its "Damage dealt
        // by Sentries ... is additionally increased based on the distance between them and the enemy, up to +38%
        // additional damage to enemies in proximity": all of it, the Sentry placed at the dummy (ASSUMED).
        {re(R"(^for every \+?(\d+) max sentry quantity, ([+-]?[\d.]+% additional hit damage) \(sentry skills have \+?\d+ max sentry quantity by default\)$)"),
         "$2 for every $1 total max sentry quantity"},
        // Wind Stalker (owner, 2026-10-30): the max Multistrike Count is wherever a chain ends, so "at Max Multistrike
        // Count" comes every chain; Stalker sits at max. Cat's Vision: "+1 to Max Stalker Stacks, up to +3" (all of it);
        // Cat's Scratch: "+55% additional Multistrike damage increment for 4 s when the Max Multistrike Count is
        // reached" (always: chains end within 4 s); Cat Dive: "a 0.36% chance for this attack to deal damage equal to
        // the Max Multistrike Count for every +1% Movement Speed"; Interest: "36% of the increase/decrease on Movement
        // Speed is also applied to additional Attack Damage, up to +54%" (the sheet's total Movement Speed, owner).
        // Harmonious Field's Euphoria (owner, 2026-10-30): "+12% additional damage for Sentries in the area while the skill
        // lasts" (the area follows the caster: every Sentry is in it).
        {re(R"(^([+-]?[\d.]+% additional) damage for sentries in the area(?: while the skill lasts)?$)"), "$1 sentry damage"},
        // Youga's Spacetime Illusion (owner, 2026-10-30): its stacking buffs sit at max ("1.5% Cooldown Recovery Speed
        // every time you or the Spacetime Illusion casts a skill ... up to 10", I'm Out of Mana's "+10% additional damage
        // ... up to 10"); Me and Myself, Make it Quick and Eeeendless Mana read by SkillDps.
        {re(R"(^([\d.]+)% cooldown recovery speed every time you or the spacetime illusion casts a skill\. lasts for [\d.]+ ?s\. stacks up to (\d+) times?$)"),
         "spacetime illusion cooldown recovery $1% times $2"},
        {re(R"(^\+?([\d.]+)% additional damage for you and spacetime illusion for each time spacetime illusion consumed mana recently\. stacks up to (\d+) times?$)"),
         "spacetime illusion mana damage $1% times $2"},
        {re(R"(^for every \+5% cooldown recovery speed or 2\.5% additional cooldown recovery speed, \+?([\d.]+)% spacetime illusion cast frequency$)"),
         "illusion frequency from recovery $1%"},
        {re(R"(^([\d.]+)% of the bonuses for cast speed is also applied to additional spacetime illusion damage, up to ([\d.]+)%\.?$)"),
         "illusion damage from cast speed $1% cap $2"},
        {re(R"(^\+?([\d.]+)% additional spacetime illusion damage for every \+?([\d.]+)% spacetime illusion cast frequency$)"),
         "illusion damage from frequency $1% by $2"},
        // Eeeendless Mana: the Illusion's unlimited casting (the Mana seal was read as inert before, and still is).
        {re(R"(^seals [\d.]+% max mana\. (spacetime illusion no longer has cast frequency limitations)$)"), "$1"},
        // Spacetime Elapse: "Records 50% of Damage Over Time, Reaping Damage, and Additional Damage dealt to enemies while
        // Twisted Spacetime is active" (the additional, settled damage is not modelled), Speed-up's "+11% to all recorded
        // damage for every 1 s Twisted Spacetime lasts. Stacks up to 5", Pause's "+100% to all recorded damage".
        {re(R"(^records ([\d.]+)% of damage over time, reaping damage, and additional damage dealt to enemies while twisted spacetime is active$)"),
         "twisted spacetime records $1%"},
        {re(R"(^for every 1 ?s twisted spacetime lasts, \+?([\d.]+)% to all recorded damage for twisted spacetime\. stacks up to (\d+) times?$)"),
         "twisted spacetime recorded damage $1% times $2"},
        {re(R"(^\+?([\d.]+)% to all recorded damage for twisted spacetime$)"), "twisted spacetime recorded damage $1% times 1"},
        // Thunder Core's Lightning Lasso: "The supported skill cannot Jump, launches 2 bolt(s) of lightning in its base
        // state, and launches 1 additional bolt of lightning at Numbed enemies within 10m nearby, up to 4 bolts".
        {re(R"(^(?:the supported skill )?cannot jump, launches (\d+) bolts?(?:\(s\))? of lightning in its base state, and launches 1 additional bolt of lightning at numbed enemies within [\d.]+ ?m nearby, up to (\d+) bolts of lightning$)"),
         "lightning lasso bolts $1 cap $2"},
        // Its Electric Field: "For each Numbed enemy within 10m of a Sentry generated by this skill, +6% additional Sentry
        // Cast Frequency. Stacks up to 8 time(s)": one, the dummy, while it is Numbed.
        {re(R"(^for each numbed enemy within [\d.]+ ?m of a sentry generated by this skill, \+?([\d.]+)% additional sentry cast frequency\. stacks up to \d+ times?$)"),
         "numbed dummy sentry cast frequency $1%"},
        // Origin Tartarus's Bond of Archery (follower): its Sentry is up, so "+1 to Max Sentry Quantity for the caster and
        // you"; "+15% additional damage to skills cast by your Spell Burst for each Sentry this unit and you have. Stacks
        // up to 5 time(s)" and Multi-Point Diversion's "+3% additional Spell Burst Charge Speed to you for each Sentry you
        // and your Followers have. Stacks up to 6 time(s)" count its Sentry with yours; Clinging Curse's "+3% additional
        // damage taken by enemies within the area of Sentries summoned by this skill for each Curse affecting them".
        {re(R"(^\+(\d+) to max sentry quantity for the caster and you if there is a sentry placed by this skill$)"), "max sentry quantity +$1"},
        {re(R"(^while this unit is within a sentry's area, ([+-]?[\d.]+% additional) damage to skills cast by your spell burst for each sentry this unit and you have\. stacks up to (\d+) times?$)"),
         "$1 damage for skills cast by spell burst for every sentry you and your followers have. stacks up to $2 times"},
        {re(R"(^while within range of the sentry placed by this skill, grants ([+-]?[\d.]+% additional spell burst charge speed) to you for each sentry you and your followers have\. stacks up to (\d+) times?$)"),
         "$1 for every sentry you and your followers have. stacks up to $2 times"},
        {re(R"(^([+-]?[\d.]+%) additional damage taken by enemies within the area of sentries summoned by this skill for each curse affecting them$)"),
         "enemies take $1 additional damage for each curse affecting them"},
        // Ghost Blade's Prestige: "+0.3% additional Detonation Hit Damage for every 1% Multistrike chance of the Sentry
        // deployed by the supported skill. Stacks up to 200 time(s)": its Explosion (ASSUMED: the Chinese 引爆,
        // "detonation", is the card's 爆炸), the Sentry's chance with the card's +100%, counted up to 200%.
        {re(R"(^([\d.]+)% additional detonation hit damage for every 1% multistrike chance of the sentry deployed\. stacks up to (\d+) times?$)"),
         "detonation hit damage $1% by chance cap $2"},
        {re(R"(^at max multistrike count, \+1 to max stalker stacks, up to \+(\d+) ?, until stalker ends$)"), "+$1 max stalker stacks"},
        {re(R"(^(\+[\d.]+% additional multistrike damage increment) for [\d.]+ ?s when the max multistrike count is reached$)"), "$1"},
        {re(R"(^during multistrike, there is a ([\d.]+)% chance for this attack to deal damage equal to the max multistrike count for every \+1% movement speed you have$)"),
         "multistrike max count chance $1% per speed"},
        {re(R"(^([\d.]+)% of the increase/decrease on movement speed is also applied to additional attack damage, up to \+([\d.]+)% additional attack damage$)"),
         "speed to attack damage share $1% cap $2%"},
        // Thunder Spike: Rumbling Thunder: "75% of the bonuses for Movement Speed is also applied to the additional Attack
        // Speed of the skill, up to +60% additional Attack Speed": the increased Movement Speed only, as "bonuses to
        // Projectile Speed" (owner, 2026-10-28).
        {re(R"(^([\d.]+)% of the bonuses for movement speed is also applied to the additional attack speed of the skill, up to \+([\d.]+)% additional attack speed$)"),
         "movement speed to attack speed share $1% cap $2%"},
        // "30% of the bonuses to Focus Speed is also applied to Movement Speed, up to +50% Movement Speed".
        {re(R"(^([\d.]+)% of the bonuses to focus speed is also applied to movement speed, up to \+([\d.]+)% movement speed$)"),
         "focus speed to movement speed share $1% cap $2%"},
        {re(R"(^damage dealt by sentries deployed is additionally increased based on the distance between them and the enemy, up to \+?([\d.]+)% additional damage to enemies in proximity$)"),
         "+$1% additional damage"},
        {re(R"(^while stalker is active, marks all enemies within \+?[\d.]+ ?m\. \+?([\d.]+)% mark effect$)"),
         "stalker marks enemies with $1% mark effect"},
        {re(R"(^for every time you used the supported skill recently, \+?([\d.]+)% mark effect, stacking up to (\d+) times?$)"),
         "supported skill use mark effect $1% at most $2"},
        // Shadow Strike skills and supports (owner, 2026-10-28).
        {re(R"(^\+?(\d+) projectile quantity when this skill hits an enemy with at least (\d+) frostbite rating$)"),
         "own projectile quantity $1 at frostbite rating $2"},
        {re(R"(^\+?([\d.]+)% additional damage when this skill hits an enemy with at least (\d+) frostbite rating$)"),
         "additional damage $1% at frostbite rating $2"},
        {re(R"(^\+?([\d.]+)% additional damage for every \+1 projectile quantity of this skill$)"),
         "own projectile quantity damage $1%"},
        {re(R"(^\+?([\d.]+)% additional attack speed, up to \+?([\d.]+)% ?,(?: for the supported skill)? for every enemy with trauma nearby$)"),
         "attack speed $1% with each traumatized enemy at most $2%"},
        {re(R"(^([\d.]+)% additional shadow damage(?: \(multiplies\))? for the follower and nearby allies for each hit recently\. stacks up to (\d+) times?$)"),
         "follower shadow damage $1% hits recently cap $2"},
        {re(R"(^\+?([\d.]+)% additional shadow damage for nearby allies for [\d.]+ ?s(?: when this skill hits)?$)"),
         "ally shadow damage $1%"},
        {re(R"(^inflicts 1 stack of debuff when the supported skill hits\. \+?([\d.]+)% additional hit damage for this hit and removes all debuff stacks when the supported skill's shadows hit an enemy with (\d+) or more stacks of debuffs$)"),
         "recourse $1% every $2 hits"},
        {re(R"(^triggers the supported skill every ([\d.]+) ?s\. skills triggered by this effect can only generate shadows that attack enemies\. the number of shadows generated is equal to the shadow quantity of this skill\.?$)"),
         "shadow mirage every $1 s"},
        {re(R"(^\+?([\d.]+)% additional phantom damage when the supported skill hits a frozen enemy$)"),
         "frozen phantom damage $1%"},
        {re(R"(^when the supported skill's shadow strike true body hits an enemy, \+?([\d.]+)% additional lightning damage dealt by the skill to the enemy for [\d.]+ ?s$)"),
         "true body lightning damage $1%"},
        {re(R"(^\+?(\d+) max frostbite rating for [\d.]+ ?s after using the supported skill$)"),
         "max frostbite rating $1 after use"},
        {re(R"(^if the first thrust inflicts trauma, the second thrust deals \+?([\d.]+)% additional trauma damage$)"),
         "second thrust trauma damage $1%"},
        {re(R"(^icy blades launched by the supported skill also deal damage to enemies hit by thrust, and the icy blades have a (\d+)% shotgun effect$)"),
         "icy blade shotgun effect $1%"},
        {re(R"(^reaps ([\d.]+) ?s of damage over time when the supported skill hits\. only reaps (trauma|ignite|wilt) damage dealt by the supported skill$)"),
         "reaps $1 s of $2 on hit"},
        // Enemies near you: "+20% additional damage taken by Nearby enemies", "+15% additional Attack Damage dealt to
        // Nearby enemies".
        {re(R"(^([+-]?[\d.]+)% additional damage taken by nearby enemies$)"), "nearby enemies suffer $1% additional damage"},
        // Curses: "+39% additional Fire Damage taken by Cursed enemies" (Scorch, Timid, Electrocute, Vulnerability,
        // Entangled Pain) is Biting Cold's "Cursed enemies +39% additional Cold Damage taken".
        {re(R"(^([+-]?[\d.]+% additional (?:[a-z]+ )*?damage (?:over time )?taken) by cursed enemies\.?$)"), "cursed enemies $1"},
        // Fire Explosion: "+25 Affliction Per Second if the supported skill has dealt damage recently": always, on the dummy.
        {re(R"(^(.+) if the supported skill has dealt damage recently$)"), "$1"},
        // "+(72–86)% Area Damage if no enemies are defeated recently": the dummy is never defeated.
        {re(R"(^(.+) if no enemies are defeated recently$)"), "$1"},
        // Owner's answers, 2026-11-01 (docs/mechanics/open-questions.md). Every shot consumes ammo (11), except while
        // Blank Firing (owner, 2026-11-08: no ammo, so no ammo bonuses).
        {re(R"(^(.+) when consuming ammo$)"), "$1 while not blank firing"},
        // Feline Fury: the two worn weapons' types (Build.cpp).
        {re(R"(^(.+) when dual wielding (the same type|different types) of weapons$)"), "$1 while dual wielding $2 of weapons"},
        // Distant enemies are a Config switch (22); Proximity is on against the dummy (23).
        {re(R"(^projectile damage increases with the distance traveled, dealing up to \+?([\d.]+)% (additional )?damage to distant enemies$)"),
         "+$1% $2projectile damage against distant enemies"},
        {re(R"(^projectile damage increases with the distance traveled, increasing the critical strike rating by up to \+?([\d.]+)% against distant enemies$)"),
         "+$1% projectile critical strike rating against distant enemies"},
        {re(R"(^projectiles deal up to \+?([\d.]+)% additional damage to enemies in proximity, and this damage reduces with the distance traveled by the projectiles$)"),
         "+$1% additional projectile damage against enemies in proximity"},
        // One aura's Sealed Mana Compensation (21), as "for Steadfast" (its Precise version too).
        {re(R"(^([+-]?[\d.]+)% (additional )?(spell amplification|steadfast|energy fortress|stand as one|selfless|selfishness|disciplined|concentrated|malleable|safety in numbers|fearless|weapon amplification|rejuvenation|electric conversion|frigid domain|nimbleness|magical source|precise projectiles|elemental resistance|swiftness|deep pain|erosion amplification|charged flames|radical order|cruelty|domain expansion|ailment amplification) sealed mana compensation$)"), "$1% $2sealed mana compensation for $3"},
        // "90% of the bonuses and additional bonuses for Max Damage is also applied to Damage Over Time" (16), "15% of the
        // bonus to Erosion Damage also applied to Deterioration Damage, up to +30%" (17).
        {re(R"(^([\d.]+)% of the bonuses and additional bonuses for max damage is also applied to damage over time$)"),
         "max damage to dot share $1%"},
        {re(R"(^([\d.]+)% of the bonus to erosion damage also applied to deterioration damage, up to \+?([\d.]+)%$)"),
         "erosion to deterioration share $1% cap $2%"},
        // Meditate (tlidb hover): "Multistrikes deal 10% increasing damage" per stack, 5 stacks, gained while standing still:
        // at max while the player stands still on the dummy. "Upon reaching the cap of Meditate, Critical Strikes can lose
        // no more than 10 Fervor Rating" does nothing there (Fervor does not drop).
        {re(R"(^gains [\d.]+ stacks? of meditate per second while standing still$)"),
         "meditate at max stacks"},
        // "+12% additional Erosion Damage to an enemy for each type of Crowd Control Effect they are under" (owner,
        // 2026-11-01; tlidb: Frostbite, Freeze, Paralysis, Knockback, Weaken, Slow, Taunt, Blinding).
        {re(R"(^([+-]?[\d.]+)% additional (\w+) damage to an enemy for each type of crowd control effect they are under$)"),
         "crowd control step $2 $1"},
        // "Recently" counts (owner, 2026-11-01): Kismet: Lion's "For each time Warcry has been cast recently, +5% Warcry
        // Effect. Stacks up to 3 time(s)"; "Enemies take +4.2% additional damage from the supported skill each time they
        // were hit by the supported skill recently. Stacks up to 5 time(s)".
        {re(R"(^for each time warcry has been cast recently, (.+?)\. stacks up to (\d+) times?$)"),
         "$1 for each warcry cast recently. stacks up to $2 times"},
        {re(R"(^enemies take ([+-]?[\d.]+)% additional damage from the supported skill each time they were hit by the supported skill recently\. stacks up to (\d+) times?$)"),
         "$1% additional damage for each hit by the supported skill recently. stacks up to $2 times"},
        // Gemma's Cold Pulse (owner, 2026-11-01): a pulse comes at least every 4 s, so its 6 s buff and debuffs are always
        // up; Dance of Frost's stacks count the pulse hits of their 8 s (Build.cpp).
        {re(R"(^([+-]?[\d.]+)% additional cold damage for [\d.]+ ?s when cold pulse hits an enemy$)"), "$1% additional cold damage"},
        {re(R"(^-([\d.]+)% cold resistance for [\d.]+ ?s when cold pulse hits an enemy$)"), "penetrates $1% of cold resistance"},
        // Wings of Light: "Intimidated gains an additional base effect: +29% additional Spell and Ailment Damage taken
        // for each type of crowd control effect the target is under. Stacks up to 6 times".
        {re(R"(^intimidated gains an additional base effect: \+?([\d.]+)% additional spell and ailment damage taken for each type of crowd control effect the target is under\. stacks up to (\d+) times?$)"),
         "intimidated spell damage taken $1 per crowd control type up to $2"},
        // Damage lines the keyword list in inertPatterns() used to drop (audit 2026-11-02, docs/review/dropped-damage-lines.md).
        // Lucky and added damage "for you and your Minions": the player's part.
        {re(R"(^your and minions' damage gains lucky$)"), "lucky damage"},
        {re(R"(^adds ([\d.]+ - [\d.]+) (\w+) damage to your and your minions' attacks and spells$)"), "adds $1 $2 damage to attacks and spells"},
        // Hasten's "+10% Attack Speed, Cast Speed, and Movement Speed when having Hasten" (Movement Speed does nothing here).
        {re(R"(^\+?([\d.]+)% attack speed, cast speed,? and movement speed when having hasten$)"), "+$1% attack and cast speed when having hasten"},
        // Block to speed: "+1% Attack Speed and Movement Speed for every 5% of Attack or Spell Block", "+1% Cast Speed and
        // Skill Area for every 2% of Spell Block" (the Movement Speed and Skill Area do nothing here).
        {re(R"(^\+?([\d.]+)% attack speed and movement speed for every ([\d.]+)% of attack or spell block$)"),
         "+$1% attack speed for every $2% of attack or spell block"},
        {re(R"(^\+?([\d.]+)% cast speed and skill area for every ([\d.]+)% of spell block$)"), "+$1% cast speed for every $2% of spell block"},
        // "50% of the increase/decrease on Skill Area is also applied to Area Damage, up to +200%" (any share: Pale Mist's
        // Embrace 25%, Illusory Chimera 60%).
        {re(R"(^([\d.]+)% of the increase/decrease on skill area is also applied to area damage, up to \+ ?([\d.]+)%$)"),
         "+$1% area damage for every +100% skill area, up to +$2%"},
        // Twisted Branch.
        {re(R"(^([\d.]+)% of the increase/decrease on skill area is also applied to projectile speed$)"), "+$1% projectile speed for every +100% skill area"},
        // Troublemaker: the plural of "Spirit Magus Critical Strike Rating".
        {re(R"(^([+-]?[\d.]+) spirit magi critical strike rating$)"), "$1 spirit magus critical strike rating"},
        // "120% of the increase/decrease on Knockback distance is also applied to damage bonuses, up to +100% damage".
        {re(R"(^120% of the increase/decrease on knockback distance is also applied to damage bonuses, up to \+?([\d.]+)% damage$)"),
         "+1.2% damage for every +1% knockback distance, up to +$1%"},
        // Enemy debuffs worded "by nearby enemies" / "by enemies within 10 m": the dummy is in reach while it is in Proximity
        // (the Ranger rule). Impending's stacks are at max on the dummy.
        {re(R"(^([+-]?[\d.]+)% additional (.*damage) taken by (?:nearby enemies|enemies within [\d.]+ ?m)$)"), "proximity debuff $1 $2"},
        {re(R"(^every [\d.]+ ?s, \+?([\d.]+)% additional damage taken for enemies within [\d.]+ ?m\. stacks up to (\d+) times?$)"),
         "proximity stacked debuff $1 $2"},
        // Euphoria buffs (owner, 2026-11-02). Ice Bond: "While the buff is active, the character's other skills +24%
        // additional Cold Damage against Frostbitten enemies". Arcane Circle: "Each buff grants 2.35% additional Spell
        // Damage. Stacks up to 15 times", a stack per enemy entering, the dummy counted as 5 (the enemy count). Speed
        // Phantom: "For every 1 stack(s) of Euphoria, 2.5% additional Spell Damage, up to 8 stacks, lasting for 1.2s", a
        // stack per Remnant explosion hit, Config "remnant stacks" (1 by default).
        {re(R"(^while the buff is active, the character's other skills (.+)$)"), "$1"},
        {re(R"(^each buff grants \+?([\d.]+)% (additional [^.]+?)\. stacks up to (\d+) times?\.?$)"),
         "+$1% $2 for each enemy affected. stacks up to $3 times"},
        {re(R"(^for every 1 stacks?(?:\(s\))? of euphoria, \+?([\d.]+)% additional ([^,]*?)damage, up to (\d+) stacks, lasting for [\d.]+ ?s$)"),
         "euphoria per remnant stack $1 $3 $2"},
        // Second round (owner's rules, 2026-11-02).
        // Discord of the Second Will: every Crowd Control effect it can pick (all but Freeze and Knockback) is up.
        {re(R"(^when dealing damage, inflicts a random crowd control effect \(except freeze and knockback\), prioritizing effects that have not yet been inflicted(?:\. interval: ?[\d.]+ ?s)?\.?$)"),
         "inflicts paralysis, weaken, slow, blind, taunt, and frostbite"},
        // Tendonslicer: "... 50% chance to inflict a debuff: +10% damage taken by the enemy from the supported skill for 4 s",
        // an additional multiplier (owner), up on the dummy like the other chance-on-damage debuffs.
        {re(R"(^when the supported skill deals damage, there is a [\d.]+% chance to inflict a debuff: \+?([\d.]+)% damage taken by the enemy from the supported skill for [\d.]+ ?s$)"),
         "supported skill debuff $1"},
        // Juggernaut: "-10% additional Armor and -2% Elemental and Erosion Resistance for enemies on Critical Strike for 8 s.
        // Stacks up to 10 times": the stacks add up (owner).
        {re(R"(^-([\d.]+)% additional armou?r and -([\d.]+)% elemental and erosion resistance for enemies on critical strike for [\d.]+ ?s\. stacks up to (\d+) times?$)"),
         "juggernaut $1 $2 $3"},
        // Per-stack debuffs: the engine's own stack counts (owner); Config "trauma stacks" etc. set them.
        {re(R"(^\+?([\d.]+)% additional hit physical damage taken for every stack of trauma the enemy has, up to \+?([\d.]+)%$)"),
         "trauma stack debuff $1 $2"},
        {re(R"(^(?:upon inflicting damage, )?\+?([\d.]+)% additional damage taken(?: \(multiplies\))? for enemies for each stack of wilt they have\. stacks up to (\d+) times?$)"),
         "wilt stack debuff $1 $2"},
        {re(R"(^\+?([\d.]+)% additional deterioration damage taken per stack of deterioration the enemy has\. stacks up to (\d+) times?$)"),
         "deterioration stack debuff $1 $2"},
        // Low Life switches (Build.cpp): a trait deeming the enemy at Low Life; a helmet making any lost Life Low Life.
        {re(R"(^(?:upon inflicting damage, )?deem this enemy to be at low life for [\d.]+ ?s\. this effect's cooldown for the same enemy: [\d.]+ ?s$)"),
         "deems the enemy at low life"},
        // "For every type of crowd control effect the enemy has, you and your Minions deal 0.4% additional damage to them".
        {re(R"(^for every type of crowd control effect the enemy has, you and your minions deal ([\d.]+)% additional damage to them$)"),
         "crowd control step any $1"},
        // Crowd Control and Intimidated sources (owner, 2026-11-01: a chance keeps them up on the dummy).
        {re(R"(^adds intimidated when you or minions deal damage$)"), "inflicts intimidated"},
        {re(R"(^(?:\+?[\d.]+% chance to )?inflicts? (.+?) when you or minions deal damage$)"), "inflicts $1"},
        {re(R"(^inflicts (paralysis, blind, weaken, slow, taunt, and frostbite) on hit$)"), "inflicts $1"},
        {re(R"(^\+?[\d.]+% chance to inflict a stack of slow on hit$)"), "inflicts slow"},
        {re(R"(^\+?[\d.]+% chance to inflict \d+ stacks?(?:\(s\))? of slow when the supported skill deals damage$)"), "inflicts slow"},
        {re(R"(^\+?[\d.]+% chance for attacks to inflict taunt on enemies on hit$)"), "attacks inflict taunt"},
        // Curses triggered by Minions' damage: the dummy is cursed while the build has a Summon skill (Build.cpp "has minions").
        {re(R"(^triggers lv\. (\d+) (.+?) when (?:minions deal damage to enemies|a minion deals damage)(?:\. cooldown: ?[\d.]+ ?s)?\.?$)"),
         "minions trigger lv. $1 $2"},
        // Gemma's Deepfreeze: "Frostbite Rating can exceed its upper limit, up to 200" raises the 120 cap.
        {re(R"(^frostbite rating can exceed its upper limit, up to (\d+)$)"), "frostbite rating upper limit $1"},
        // First Flake of Strange Snow (Gemma's Origin memory, owner 2026-11-01): "Each type of Crowd Control Effect,
        // Ailment, and Curse afflicting an enemy is deemed to have 50 additional Frostbite Rating, up to 350".
        {re(R"(^each type of crowd control effect, ailment, and curse afflicting an enemy is deemed to have ([\d.]+) additional frostbite rating, up to ([\d.]+)$)"),
         "frostbite rating per affliction type $1 up to $2"},
        // Weaken sources (a Crowd Control Effect, owner 2026-11-01): Fallen Starlight's "+50% chance to Weaken nearby
        // enemies when triggering any skill" (Cold Pulse and Activation Media trigger skills) and Defense Form's "+20%
        // chance to Weaken the enemy for every 10 Command when hit by a Minion summoned by the supported skill".
        {re(R"(^\+?[\d.]+% chance to weaken nearby enemies when triggering any skill$)"), "inflicts weaken"},
        // Warlock's "+5% chance to inflict Slow on hit" and "+20% chance to Blind the target on hit": Crowd Control
        // Effects on the dummy (owner, 2026-11-01).
        {re(R"(^\+?[\d.]+% chance to inflict slow on hit$)"), "inflicts slow"},
        {re(R"(^\+?[\d.]+% chance to blind the target on hit$)"), "inflicts blind"},
        {re(R"(^\+?[\d.]+% chance to weaken the enemy for every \d+ command when hit by a minion summoned by the supported skill$)"),
         "inflicts weaken"},
        // Coverage pass, 2026-11-03, the same rule: a support's or the follower's Weaken and Paralysis, Paralysis on
        // Nearby enemies (the dummy is in Proximity), and the follower's Frail (its debuffs reach the enemy).
        {re(R"(^(?:the supported skill |this skill )?inflicts (weaken|paralysis) on hit$)"), "inflicts $1"},
        {re(R"(^there is an? \+?[\d.]+% chance to inflict weaken (?:when the supported skill deals damage|on enemies within [\d.]+ ?m of this unit when casting the supported skill)$)"),
         "inflicts weaken"},
        {re(R"(^nearby enemies are paralyzed$)"), "inflicts paralysis"},
        {re(R"(^inflicts frail on the enemy when this skill deals damage$)"), "inflicts frail when dealing spell damage"},
        // Nether King's Divinity: "When Tangle casts a skill, +1% additional Tangle Damage for every 80 Max Life the
        // nearest Synthetic Troop Minion has, up to +130%" (owner, 2026-11-01: the Tangles sit on Synthetic Troop minions).
        {re(R"(^when tangle casts a skill, \+?([\d.]+)% additional tangle damage for every (\d+) max life the nearest synthetic troop minion has, up to \+?([\d.]+)%$)"),
         "tangle damage $1 per $2 synthetic troop max life up to $3"},
        // "+9% damage for Triggered Skills": a skill something triggers (owner, 2026-11-01: anything that mentions trigger).
        {re(R"(^(.+) for triggered skills$)"), "$1 when this skill is triggered"},
        // The dummy stands at the center of an area and in Proximity (owner, 2026-11-01): the full bonus.
        {re(R"(^area skills deal up to ([+-]?[\d.]+)% additional damage to enemies at the center$)"), "$1% additional area damage"},
        {re(R"(^deals up to ([+-]?[\d.]+)% additional (\w+) damage to enemies in proximity, and this damage reduces as the distance from the enemy grows$)"),
         "$1% additional $2 damage against enemies in proximity"},
        // "+3% additional Ignite Damage, up to +150% , for every +1% Ignite Chance above 100%" (owner, 2026-11-01: all of
        // that ailment's chance above 100% counts).
        {re(R"(^([+-]?[\d.]+)% additional (ignite|wilt|trauma) damage, up to \+?([\d.]+)% ?, for every \+?([\d.]+)% \2 chance above 100%$)"),
         "ailment chance step $2 $1 $3 $4"},
        // Blind Vision: "(80–95)% of the Projectile Speed bonus is also applied to Projectile Damage": an increased bonus
        // (owner, 2026-11-01).
        {re(R"(^([\d.]+)% of the projectile speed bonus is also applied to projectile damage$)"), "projectile speed to damage $1%"},
        // Warlord: "+8 Affliction inflicted per second by Minions" is a minion line, like its "+15% Minion Affliction
        // Effect": it counts only for Affliction the minions inflict, not yours (owner, 2026-10-29).
        {re(R"(^([+-]?[\d.]+) (affliction inflicted per second) by minions$)"), "$1 minion $2"},
        // Long Shot: "When there are no enemies nearby, Fervor's effect on the supported skill additionally +60% (does
        // not apply to the basic effects of Fervor)".
        {re(R"(^when there are no enemies nearby, fervor's effect on the supported skill additionally \+?([\d.]+)%.*$)"),
         "fervor extra effect $1% away from enemies"},
        // "+30% additional damage when there is only 1 enemy nearby": the dummy is that one enemy (owner).
        {re(R"(^(.+) when (?:there (?:is|are) )?only 1 enem(?:y|ies) (?:is |are )?nearby$)"), "$1 near a lone enemy"},
        {re(R"(^([+-]?[\d.]+)% additional attack damage dealt to nearby enemies$)"), "nearby enemies suffer $1% additional attack damage"},
        // Rain of Arrows, Inexhaustible Barrage: "25% of bonuses to Projectile Speed for this skill (up to 200% ) also
        // apply to this skill's additional damage"; a support "Increases the Projectile Speed additional damage bonus
        // for the supported skill to 30%".
        {re(R"(^([\d.]+)% of bonuses to projectile speed(?: for this skill)? \(up to ([\d.]+)% ?\) also apply(?: to this skill)?'s additional damage$)"),
         "projectile speed damage share $1% cap $2%"},
        {re(R"(^increases the projectile speed additional damage bonus(?: for the supported skill)? to ([\d.]+)%$)"),
         "projectile speed damage share set to $1%"},
        // Nether King's Shadow Strike effect: "+5% additional Shadow Strike Skill Damage for 4s after casting an Attack
        // Mobility Skill", "Triggers the Main Shadow Strike Skill 2 time(s) when casting an Attack Mobility Skill".
        {re(R"(^(.+) for [\d.]+ ?s after casting an attack mobility skill$)"), "$1 while attack mobility skill used recently"},
        {re(R"(^triggers the main shadow strike skill (\d+) times? when casting an attack mobility skill$)"),
         "attack mobility casts trigger the main shadow strike skill $1 times"},
        // "Additional -30% Skill Effect Duration" is "-30% additional Skill Effect Duration".
        {re(R"(^additional ([+-]?[\d.]+)% skill effect duration$)"), "$1% additional skill effect duration"},
        {re(R"(^changes the buff effect to: \+?([\d.]+)% additional deterioration damage$)"),
         "skill buff deterioration damage $1%"},
        {re(R"(^for every stack of wilt inflicted by the supported skill recently, \+?([\d.]+)% additional deterioration damage and ([+-]?[\d.]+)% additional deterioration duration\. stacks up to (\d+) times?$)"),
         "wilt recently deterioration $1% duration $2% cap $3"},
        {re(R"(^([\d.]+)% chance to gain \+?([\d.]+)% attack speed for ([\d.]+) ?s when shadows hit enemies$)"),
         "shadow hit attack speed $2% chance $1% lasting $3 s"},
    };
    for (const auto& [from, to] : kWhole)
        if (std::regex_match(s, from)) {
            s = std::regex_replace(s, from, to);
            break;
        }
    return trim(s);
}

// A Blessing source flag that also carries its rate: the flag's value is the chance per trigger (0-1], its group
// "<trigger>|<interval s>|<stacks per gain>", trigger "hit", "crit", "noncrit", "cast" or "every <s>". An empty group
// is a source of unknown rate, counted as fast enough for any consumption (ASSUMED). The interval is filled in by
// parseUncached from the line's "Interval: X s".
Mod blessingSource(const std::string& stat, const std::string& trigger = {}, double chance = 1.0, double stacks = 1.0) {
    Mod mod = make(stat, ModType::Flag, std::clamp(chance, 1e-9, 1.0));
    if (!trigger.empty()) mod.group = trigger + "|0|" + std::format("{:g}", stacks);
    return mod;
}

std::string capitalised(std::string s) {
    s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

// Whole lines matched before the condition and per clauses are taken off, which would split them.
const std::vector<Rule>& wholeLineRules() {
    static const std::vector<Rule> kRules = [] {
        std::vector<Rule> r;
        // Electric Punishment: "+16% additional damage to Numbed enemies. For every stack of Numbed the enemy has,
        // +1% additional damage". One line, so both parts add into one multiplier (owner).
        r.push_back(Rule{re(std::string("^") + kNum + R"(% additional damage to numbed enemies\. for every stack of numbed )"
                            R"(the enemy has, (?:the supported skill deals )?)" + kNum + "% additional damage$"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod flat = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             Mod perStack = make("Damage", ModType::Additional, std::stod(m[2].str()));
                             perStack.per = PerStat{"numbed stacks", 1.0, std::nullopt, false, std::nullopt};
                             for (Mod* mod : {&flat, &perStack}) {
                                 mod->group = "damage to numbed enemies";
                                 mod->conditions.push_back({"numbed"});
                             }
                             out.push_back(std::move(flat));
                             out.push_back(std::move(perStack));
                             return true;
                         }});
        // Additional Ignite: "For each stack of Ignite an enemy has, the supported skill deals +9% additional Ignite
        // Damage to the enemy, up to +27%"; the engine sets "<ailment> stacks" from the stacks it works out.
        r.push_back(Rule{re(std::string(R"(^for each stack of (ignite|wilt|trauma) an enemy has, (?:the supported skill deals )?)") +
                            kNum + R"(% additional (ignite|wilt|trauma) damage to the enemy, up to \+?(\d+(?:\.\d+)?)% ?\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             if (m[1].str() != m[3].str()) {
                                 err = "counts one ailment's stacks for another's damage";
                                 return false;
                             }
                             Mod mod = make(std::string(m[3].str() == "ignite" ? "IgniteDamage" : m[3].str() == "wilt" ? "WiltDamage" : "TraumaDamage"),
                                            ModType::Additional, std::stod(m[2].str()));
                             mod.per = PerStat{m[1].str() + " stacks", 1.0, std::stod(m[4].str()), false, std::nullopt};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "Gains 1 stack(s) of Tenacity Blessing, Agility Blessing, and Focus Blessing in turn" (also every N s while
        // standing still, then only while the Config says so).
        r.push_back(Rule{re(R"(^gains? (?:a |\d+ )?stacks? of tenacity blessing ?, agility blessing ?, and focus blessing )"
                            R"((in turn|every [\d.]+ ?s while standing still)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             for (const char* f : {"TenacityBlessingSource", "AgilityBlessingSource", "FocusBlessingSource"}) {
                                 Mod mod = make(f, ModType::Flag, 1.0);
                                 if (m[1].str() != "in turn") mod.conditions.push_back({"standing still while attacking"});
                                 out.push_back(std::move(mod));
                             }
                             return true;
                         }});
        // Blur from moving: "100% chance to gain Blur per 5 m you move", a source while the Config says the player moved
        // recently (owner).
        r.push_back(Rule{re(R"(^\+?[\d.]+% chance to gain blur per [\d.]+ ?m you move$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("BlurSource", ModType::Flag, 1.0);
                             mod.conditions.push_back({"moved recently"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Blessing sources (owner: max stacks whenever the build can gain them on the dummy). Triggers a dummy test
        // has (hitting, dealing damage, casting, crits, standing still, full Life, intervals) make a source; ones it
        // never has (defeats, taking damage or hits, blocking, moving, Regain) are recognised with no effect.
        r.push_back(Rule{re(R"(^(?:\+?([\d.]+)% chance to )?gains? (a |\d+ )?(?:stacks? (?:of )?)?(focus|agility|tenacity) blessing,? (.+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             static const std::regex kOnDummy = re(
                                 R"(^(when hitting an enemy|upon inflicting damage|upon dealing damage|on hit|on critical strike|)"
                                 R"(when casting an? (?:\w+ )?skill|)"
                                 R"(when casting this skill|per [\d.]+ ?s while standing still|per second when at full life)$)");
                             static const std::regex kOffDummy = re(
                                 R"(^(on defeat|on taking damage|when taking (?:\w+ )?damage|when blocking|when regaining|)"
                                 R"(if you have blocked recently|after taking a hit.*|)"
                                 R"(every [\d.]+ ?s if you have blocked recently|)"
                                 // ASSUMED: a dummy test has no Barrier unless a skill grants one; the Config can set stacks.
                                 R"(every [\d.]+ ?s when having barrier)$)");
                             // Sources that need something else in the build; SkillDps checks it.
                             static const std::vector<std::pair<std::regex, const char*>> kNeeds = {
                                 {re(R"(^upon inflicting damage to a frostbitten enemy$)"), "Frostbite"},
                                 {re(R"(^when reaping$)"), "Reaping"},
                                 {re(R"(^when consuming spell burst$)"), "SpellBurst"},
                             };
                             static const std::regex kHit = re(R"(^(when hitting an enemy|upon inflicting damage.*|upon dealing damage|on hit)$)");
                             static const std::regex kCast = re(R"(^when casting (an? (?:\w+ )?skill|this skill)$)");
                             static const std::regex kEvery = re(R"(^per ([\d.]+) ?s while standing still$)");
                             const double chance = m[1].matched ? std::stod(m[1].str()) / 100.0 : 1.0;
                             const double stacks = m[2].matched && m[2].str() != "a " ? std::stod(m[2].str()) : 1.0;
                             const std::string name = capitalised(m[3].str());
                             const std::string trigger = m[4].str();
                             std::smatch tm;
                             std::string rate;
                             if (std::regex_match(trigger, kHit)) rate = "hit";
                             else if (trigger == "on critical strike") rate = "crit";
                             else if (std::regex_match(trigger, kCast)) rate = "cast";
                             else if (std::regex_match(trigger, tm, kEvery)) rate = "every " + tm[1].str();
                             else if (trigger == "per second when at full life") rate = "every 1";
                             for (const auto& [pattern, need] : kNeeds)
                                 if (std::regex_match(trigger, pattern)) {
                                     out.push_back(blessingSource(name + "BlessingSource" + need, rate, chance, stacks));
                                     return true;
                                 }
                             // Moving (owner): a source while the Config says the player moved recently, at an
                             // unknown rate. Standing still: only while the Config says so.
                             static const std::regex kPerMetre = re(R"(^(?:per [\d.]+ ?m you move|per [\d.]+ ?s when moving)$)");
                             if (std::regex_match(trigger, kPerMetre)) {
                                 Mod mod = blessingSource(name + "BlessingSource", {}, chance, stacks);
                                 mod.conditions.push_back({"moved recently"});
                                 out.push_back(std::move(mod));
                                 return true;
                             }
                             // Using a Mobility Skill (owner, 2026-11-03): with the Config's "used mobility skill recently".
                             static const std::regex kMobility = re(R"(^when using (?:a )?mobility skills?$)");
                             if (std::regex_match(trigger, kMobility)) {
                                 Mod mod = blessingSource(name + "BlessingSource", {}, chance, stacks);
                                 mod.conditions.push_back({"used mobility skill recently"});
                                 out.push_back(std::move(mod));
                                 return true;
                             }
                             if (std::regex_match(trigger, kOnDummy)) {
                                 Mod mod = blessingSource(name + "BlessingSource", rate, chance, stacks);
                                 if (contains(trigger, "standing still")) mod.conditions.push_back({"standing still while attacking"});
                                 out.push_back(std::move(mod));
                             }
                             else if (std::regex_match(trigger, kOffDummy))
                                 out.push_back(make(name + "BlessingSourceOffDummy", ModType::Flag, 1.0));
                             else {
                                 err = "blessing gained '" + trigger + "': not known whether a dummy test triggers it";
                                 return false;
                             }
                             return true;
                         }});
        // An ally's skill: "This unit and allies gain 3 stack(s) of Tenacity Blessing when casting this skill".
        r.push_back(Rule{re(R"(^this unit and allies gain \d+ stacks? of (focus|agility|tenacity) blessing when casting this skill$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             std::string name = m[1].str();
                             name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                             out.push_back(make(name + "BlessingSource", ModType::Flag, 1.0));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% chance for critical strikes to grant (\d+) stacks? of (focus|agility|tenacity) blessing$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(blessingSource(capitalised(m[3].str()) + "BlessingSource", "crit",
                                                          std::stod(m[1].str()) / 100.0, std::stod(m[2].str())));
                             return true;
                         }});
        // "Gains 1 stack of random Blessing upon dealing damage", "Gains 3 stack(s) of a random Blessing when consuming
        // Spell Burst": every type at max (owner: given time each type fills up; the Config lowers them).
        r.push_back(Rule{re(R"(^gains? (a |\d+ )?stacks? of (?:a )?random blessing (upon dealing damage|when consuming spell burst)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             const bool onDamage = m[2].str() == "upon dealing damage";
                             const double stacks = m[1].matched && m[1].str() != "a " ? std::stod(m[1].str()) : 1.0;
                             // Each type gets a third of the gains.
                             for (const char* t : {"Focus", "Agility", "Tenacity"})
                                 out.push_back(onDamage ? blessingSource(std::string(t) + "BlessingSource", "hit", 1.0, stacks / 3.0)
                                                        : blessingSource(std::string(t) + "BlessingSourceSpellBurst"));
                             return true;
                         }});
        // Grace Boots: "+20% chance for Non-Critical Strikes to grant 1 stack of Focus Blessing", "+30% for Non-Critical
        // Strikes to grant 1 stack of any Blessing": a source unless every hit crits (owner).
        r.push_back(Rule{re(R"(^\+?([\d.]+)%(?: chance)? for non-critical strikes to grant (\d+) stacks? of (focus|agility|tenacity|any) blessing$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             std::vector<std::string> types = {"Focus", "Agility", "Tenacity"};
                             double stacks = std::stod(m[2].str());
                             if (m[3].str() != "any") types = {capitalised(m[3].str())};
                             else stacks /= 3.0;   // any Blessing: a third of the gains each
                             for (const std::string& t : types)
                                 out.push_back(blessingSource(t + "BlessingSourceNonCrit", "noncrit", std::stod(m[1].str()) / 100.0, stacks));
                             return true;
                         }});
        // Cover the Sun: "When casting a Curse, simultaneously apply 1 stack(s) of Tenacity Blessing": needs a curse.
        r.push_back(Rule{re(R"(^when casting a curse, simultaneously apply \d+ stacks? of (focus|agility|tenacity) blessing$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             std::string name = m[1].str();
                             name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                             out.push_back(make(name + "BlessingSourceCurse", ModType::Flag, 1.0));
                             return true;
                         }});
        // Heart of Rock: "After taking a hit, gains 1 stack of Tenacity Blessing every 0.25 s for 2 s": no hits on a dummy.
        r.push_back(Rule{re(R"(^after taking a hit, gains? \d+ stacks? of (focus|agility|tenacity) blessing every [\d.]+ ?s for [\d.]+ ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             std::string name = m[1].str();
                             name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                             out.push_back(make(name + "BlessingSourceOffDummy", ModType::Flag, 1.0));
                             return true;
                         }});
        // "Has Hasten when reaching Max Agility Blessing stacks", "When having Agility Blessing, has Hasten" (reworded
        // in preprocessing): "has hasten" is a whole-line flag, so its condition is taken here.
        r.push_back(Rule{re(R"(^has hasten while (.+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Hasten", ModType::Flag, 1.0);
                             mod.conditions.push_back({canonicalFlag(m[1].str())});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Thunderclap: "If you have Agility Blessing stacks when casting the Main Skill, consumes 1 stack(s) of Agility
        // Blessing to make that cast deal +35% additional Lightning Damage"; Burst Hammer: "If the summoner has Tenacity
        // Blessing stacks when casting this skill, consumes 1 stack of Tenacity Blessing to make this cast deal +30%
        // additional damage". Group "<Type>|<stacks per cast>"; SkillDps works out how many casts get it.
        r.push_back(Rule{re(R"(^if (?:you have|the summoner has) (focus|agility|tenacity) blessing stacks when casting (?:the main skill|this skill), )"
                            R"(consumes (\d+) stacks? of (?:focus|agility|tenacity) blessing to make (?:that|this) cast deal )" +
                            std::string(kNum) + R"(% additional (?:(physical|fire|cold|lightning|erosion) )?damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("BlessingCastBonus", ModType::Base, std::stod(m[3].str()));
                             mod.group = capitalised(m[1].str()) + "|" + m[2].str();
                             if (m[4].matched) mod.damageTypes = damageTypeMaskFromString(m[4].str()).value_or(0);
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Bladerunner: "Consumes 1 stack of Agility Blessing when casting an Attack Skill" (SkillDps: the stacks held, and
        // "consumed recently").
        r.push_back(Rule{re(R"(^consumes (\d+) stacks? of (focus|agility|tenacity) blessing when casting an? (\w+) skill$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& error) {
                             const auto tag = skillTagFromString(m[3].str());
                             if (!tag) {
                                 error = "unknown skill tag '" + m[3].str() + "'";
                                 return false;
                             }
                             Mod mod = make("BlessingConsumePerCast", ModType::Base, std::stod(m[1].str()));
                             mod.group = capitalised(m[2].str());
                             mod.requiredTags = bit(*tag);
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Waiting Attack: "Consumes all Agility Blessing every 8s. For each stack consumed, +5% additional damage in the
        // next 8s". Group "<Type>|<period s>".
        r.push_back(Rule{re(R"(^consumes all (focus|agility|tenacity) blessing every ([\d.]+) ?s\. for each stack consumed, )" +
                            std::string(kNum) + R"(% additional damage in the next [\d.]+ ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("BlessingPeriodicConsume", ModType::Base, std::stod(m[3].str()));
                             mod.group = capitalised(m[1].str()) + "|" + m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Thea (Oracle) and Blessing-linked gear. Stats read in SkillDps (Blessings block, Divine Realm, Desecration).
        // "Gain a Divine Blessing every 2s in the following order: Focus - Agility - Tenacity": each type every 6 s.
        r.push_back(Rule{re(R"(^gain a divine blessing every ([\d.]+) ?s in the following order: .*$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             const std::string every = std::format("every {:g}", 3.0 * std::stod(m[1].str()));
                             for (const char* t : {"Focus", "Agility", "Tenacity"})
                                 out.push_back(blessingSource(std::string(t) + "BlessingSource", every));
                             return true;
                         }});
        // Prophecy of Punishment: "Deals Lucky Damage and +5% additional Max Damage per stack of Agility Blessing when
        // the number of Agility Blessing stacks equals the number of Focus Blessing stacks".
        r.push_back(Rule{re(std::string(R"(^deals lucky damage and )") + kNum +
                            R"(% additional max damage per stack of agility blessing when the number of agility blessing )"
                            R"(stacks equals the number of focus blessing stacks$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod lucky = make("LuckyDamage", ModType::Flag, 1.0);
                             Mod max = make("MaxDamage", ModType::Additional, std::stod(m[1].str()));
                             max.per = PerStat{"agility blessing", 1.0, std::nullopt, false, std::nullopt};
                             for (Mod* mod : {&lucky, &max}) mod->conditions.push_back({"agility equals focus blessing"});
                             out.push_back(std::move(lucky));
                             out.push_back(std::move(max));
                             return true;
                         }});
        // End Night Banquet: "Loses 2 stack(s) of Agility Blessing and gains Banquet when Agility Blessing reaches max
        // stacks" (reworded in preprocessing to "... while agility blessing is at max").
        r.push_back(Rule{re(R"(^loses (\d+) stacks? of agility blessing and gains banquet while agility blessing is at max$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BanquetLoss", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // God's Boon (Wisdom of The Gods): "God's Boon: Consumes all Focus Blessings to grant self God's Boon. Cooldown:
        // 15 s". The value is the cooldown.
        r.push_back(Rule{re(R"(^god's boon: consumes all focus blessings to grant self god's boon\. cooldown: ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("GodsBoon", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // God's Boon's buffs, group "<stat>|<max or stack>|<seconds>|<stack cap>".
        r.push_back(Rule{re(std::string("^") + kNum +
                            R"(% additional damage if god's boon consumes max stacks of focus blessing\. lasts for ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("GodsBoonBuff", ModType::Base, std::stod(m[1].str()));
                             mod.group = "Damage|max|" + m[2].str() + "|0";
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(std::string("^") + kNum +
                            R"(% (additional damage|double damage chance) for each stack of focus blessing that god's boon )"
                            R"(consumes\. lasts for \+?([\d.]+) ?s\. stacks up to (\d+) times?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("GodsBoonBuff", ModType::Base, std::stod(m[1].str()));
                             mod.group = std::string(m[2].str() == "additional damage" ? "Damage" : "DoubleDamageChance") +
                                         "|stack|" + m[3].str() + "|" + m[4].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^buffs gained from god's boon can stack (\d+) additional times?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("GodsBoonExtraStacks", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // "The supported skill has Shotgun Effect. The Shotgun Effect falloff coefficient is 70%, but it has a shorter
        // range": its projectiles all hit the same target, later ones at (100 - 70)%.
        // "-20% base damage coefficient for subsequent effects (Projectiles) of Shotgun Effect for the supported skill":
        // multiplies the later hits' coefficient (owner's reading, 2026-10-27: 36% x 0.8 = 28.8%).
        r.push_back(Rule{re(R"(^([+-]?[\d.]+)% base damage coefficient for subsequent (?:effects|projectiles) of shotgun effect(?: for the supported skill)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ShotgunSubsequent", ModType::Additional, std::stod(m[1].str())));
                             return true;
                         }});
        // Without a number (Sparkle: Magnetic Field), most skills' later hits deal 36% (in-game Shotgun Effect tooltip):
        // a 64% falloff.
        r.push_back(Rule{re(R"(^(?:the supported skill )?has shotgun effect\.?$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ShotgunFalloff", ModType::Base, kDefaultShotgunFalloff));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(?:the supported skill )?has shotgun effect\. the shotgun effect falloff coefficient is ([\d.]+)%(?:, but it has a shorter range)?\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ShotgunFalloff", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Demolisher (tlidb manual): the skill gains a charge once every N s while it has none, sooner with Restoration
        // Speed; casting with a charge consumes it ("when consuming Demolisher Charge" bonuses).
        r.push_back(Rule{re(R"(^(?:the|this) skill gains (?:1 )?demolisher charge (?:once )?every ([\d.]+) ?s\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("DemolisherInterval", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^([+-]?[\d.]+)% demolisher charge (?:restoration|recovery) speed$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("DemolisherRestorationSpeed", ModType::Increased, std::stod(m[1].str())));
                             return true;
                         }});
        // Charged Pummel: "When consuming Demolisher Charge, 70% additional Hit Damage for the Pummel per channeled
        // stacks."
        r.push_back(Rule{re(R"(^when consuming demolisher charge, \+?([\d.]+)% additional hit damage for the pummel per channeled stacks\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("PummelDemolisherDamage", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Slash-Strike (tlidb manual): a cast is a Sweep Slash, or a Steep Strike at the Steep Strike chance. "This skill
        // +20% Steep Strike chance." on the card, "+12% Steep Strike chance." from talents and supports.
        r.push_back(Rule{re(R"(^(?:this skill )?([+-]?[\d.]+)% steep strike chance(?: for the supported skill)?\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SteepStrikeChance", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Thunder Slash gets its Steep Strikes from Multistrikes instead; with Icy Blade: Hidden Edge, Icy Blade gets
        // them only from attempts (hitting a Frozen enemy, owner 2026-10-29).
        r.push_back(Rule{re(R"(^(?:(?:this|the supported) skill )?cannot obtain steep strike attempts with steep strike chance\.?$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("NoSteepStrikeChance", ModType::Base, 1.0));
                             return true;
                         }});
        // Focused Slash: Behead; Whirlwind: Wind Barrier.
        r.push_back(Rule{re(R"(^(?:the supported skill |this skill )?is guaranteed to (?:perform|land) a steep strike$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SteepStrikeChance", ModType::Base, 1000.0));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(?:the supported skill |this skill )?no longer launches steep strikes?$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("NoSteepStrike", ModType::Base, 1.0));
                             return true;
                         }});
        // Icy Blade: Hidden Edge: "For every +1% Steep Strike chance, +1.2% additional Hit Damage for this skill's Steep
        // Strike form", counting chance above 100% (owner).
        r.push_back(Rule{re(R"(^for every \+?1% steep strike chance, \+?([\d.]+)% additional hit damage(?: for this skill)?'s steep strike form$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SteepStrikeDamagePerChance", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Activation Medium: Preparation's trigger. It sets how often a curse it casts is renewed (curse uptime,
        // SkillDps.cpp).
        r.push_back(Rule{re(R"(^prepares the supported skill every ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("PrepareInterval", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Broken Sun Ring's keyword (tlidb): "+48% Skill Area; enemies within the Solar Ring take +40% additional damage
        // (Corona +60%) and are considered to be within 3m of you". The dummy is always inside it (owner) unless Config
        // says otherwise; the 3m part makes it Nearby and in Proximity whatever the distance switches say (SkillDps).
        r.push_back(Rule{re(R"(^(solar ring|corona)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod taken = make("DamageTaken", ModType::Additional, m[1].str() == "corona" ? 60.0 : 40.0);
                             taken.conditions.push_back({"enemy outside the solar ring", true});
                             out.push_back(std::move(taken));
                             out.push_back(make("SolarRing", ModType::Flag, 1.0));
                             return true;
                         }});
        // Icy Blade: "+100% chance to grant 1 Steep Strike attempt(s) when this skill hits a Frozen enemy" (its interval
        // is cut off earlier): an attempt makes the next cast a Steep Strike.
        r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to grant 1 steep strike attempt\(?s?\)? when this skill hits a frozen enemy$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SteepStrikeAttemptOnFrozen", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Channelling (tlidb manual, owner): a card's "Max channeled stacks: 5" / "Channels up to 5 stacks" is the skill's
        // base; "+2 Max Channeled Stacks (for the supported skill)" and "+2 to the Min Channeled Stacks" add to it.
        r.push_back(Rule{re(R"(^(?:max channeled stacks: ?|channels up to )(\d+)(?: stacks)?\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BaseMaxChanneledStacks", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^([+-]?\d+) (?:to (?:the )?)?(max|min|minimum) channeled stacks$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make(m[2].str() == "max" ? "MaxChanneledStacks" : "MinChanneledStacks", ModType::Base,
                                                std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(max|min|minimum) channeled stacks \+?(\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make(m[1].str() == "max" ? "MaxChanneledStacks" : "MinChanneledStacks", ModType::Base,
                                                std::stod(m[2].str())));
                             return true;
                         }});
        // Melting Flames' Burning Heart: "Debuff: +26% additional Fire Damage taken by the enemy for 3s." with its
        // "Cooldown: 5 s." joined on. Up duration (x Skill Effect Duration) / cooldown of the time (owner).
        r.push_back(Rule{re(R"(^debuff: \+?([\d.]+)% additional (fire|cold|lightning|erosion|physical) damage taken by the enemy )"
                            R"(for ([\d.]+) ?s\. cooldown: ?([\d.]+) ?s\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                             if (!applyQualifiers(m[2].str() + " ", mod, err)) return false;
                             mod.timedSeconds = std::stod(m[3].str());
                             mod.timedCooldown = std::stod(m[4].str());
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Bitter Thunder's Excruciating Thunder: "Bestows the surging power of lightning to the pact holder, granting +14%
        // additional Lightning Damage and +15% additional Max Damage for 5s." with "Cooldown: 10s." joined on.
        r.push_back(Rule{re(R"(^bestows the surging power of lightning to the pact holder, granting \+?([\d.]+)% additional )"
                            R"(lightning damage and \+?([\d.]+)% additional max damage for ([\d.]+) ?s\. cooldown: ?([\d.]+) ?s\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod lightning = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             if (!applyQualifiers("lightning ", lightning, err)) return false;
                             Mod max = make("MaxDamage", ModType::Additional, std::stod(m[2].str()));
                             for (Mod* mod : {&lightning, &max}) {
                                 mod->timedSeconds = std::stod(m[3].str());
                                 mod->timedCooldown = std::stod(m[4].str());
                             }
                             out.push_back(std::move(lightning));
                             out.push_back(std::move(max));
                             return true;
                         }});
        // Ice Puppet's Ice Cage: "Focus energy to create an ice prison Near yourself and the Pact Holder, which debuffs
        // Frostbitten enemies inside every second and makes them take +10% additional Cold Damage, up to 4 stacks, for
        // 6s." with its "Cooldown: 10s" line joined on. Value = % per stack, group = "<stacks>|<duration>|<cooldown>".
        r.push_back(Rule{re(R"(^focus energy to create an ice prison near yourself and the pact holder, which debuffs )"
                            R"(frostbitten enemies inside every second and makes them take \+?([\d.]+)% additional cold )"
                            R"(damage, up to (\d+) stacks, for ([\d.]+) ?s\. cooldown: ?([\d.]+) ?s\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("IceCage", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str() + "|" + m[3].str() + "|" + m[4].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Blur (owner): Valerie's Night Stroll's refresh is the only way a new Blur gain resets the Rating. The Corroded
        // line adds Blur Effect. Value = interval (s).
        r.push_back(Rule{re(R"(^refreshes blur upon gaining blur[.,] interval: ?([\d.]+) ?s(?:\. ([+-]?[\d.]+)% blur effect)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BlurRefreshInterval", ModType::Base, std::stod(m[1].str())));
                             if (m[2].matched) out.push_back(make("BlurEffect", ModType::Increased, std::stod(m[2].str())));
                             return true;
                         }});
        // "Gains Blur for 1 s after losing Blur": Blur comes back that many seconds after it ends. Value = seconds.
        r.push_back(Rule{re(R"(^gains blur for ([\d.]+) ?s after losing blur$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BlurRegainAfterLoss", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Blur Rating gained every second offsets its decay (owner, 2026-11-01); a fixed Blur Rating holds at its value,
        // past the max, as a fixed Fervor Rating does.
        r.push_back(Rule{re(R"(^gains? ([\d.]+) blur rating per second$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BlurRatingPerSecond", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^has ([\d.]+) points?(?:\(s\))? of fixed blur rating$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("FixedBlurRating", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Warcry (owner, 2026-11-01): Max Warcry Skill Charges do nothing on the dummy (it is recast on cooldown);
        // "Doubles Max Warcry Skill Effects" doubles the per-enemy stack cap.
        r.push_back(Rule{re(R"(^doubles max warcry skill effects$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("DoubleMaxWarcryStacks", ModType::Flag, 1.0));
                             return true;
                         }});
        // "+25% additional damage for 3 s after Blur ends". Value = %, group = duration (s).
        r.push_back(Rule{re(std::string("^") + kNum + R"(% additional damage for ([\d.]+) ?s after blur ends$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("BlurEndDamage", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(std::string("^") + kNum + R"(% additional cooldown recovery speed for god's boon$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("GodsBoonRecovery", ModType::Additional, std::stod(m[1].str())));
                             return true;
                         }});
        // Divine Realm: cast on the closest enemy for 8 s with an 8 s cooldown, or prepared every few seconds: up on the
        // dummy. Whether the player stands in it is the Config's "inside divine realm" (owner: builds do either).
        r.push_back(Rule{re(R"(^click the trait skill to use divine realm on the closest enemy for [\d.]+ ?s\. cooldown: [\d.]+ ?s$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("DivineRealm", ModType::Flag, 1.0));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^every [\d.]+ ?s, prepares divine realm\. prioritizes triggering divine realm on the (?:nearest|farthest) enemy$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("DivineRealm", ModType::Flag, 1.0));
                             return true;
                         }});
        // "+6% additional damage for every stack of Blessing when the Divine Realm is active. Stacks up to 8 time(s)":
        // all three types together (owner).
        r.push_back(Rule{re(std::string("^") + kNum +
                            R"(% additional damage for every stack of blessing when the divine realm is active\. stacks up to (\d+) times?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.per = PerStat{"total blessing", 1.0, std::stod(m[1].str()) * std::stod(m[2].str()), false, std::nullopt};
                             mod.conditions.push_back({"divine realm active"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^converts all (tenacity|agility) blessing to (?:agility|tenacity) blessing when (outside|within) the divine realm$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make(m[2].str() == "outside" ? "DivineRealmConvertOutside" : "DivineRealmConvertInside",
                                                ModType::Flag, 1.0));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^the increase/decrease of max (?:tenacity|agility) blessing stacks is also applied to (?:agility|tenacity) )"
                            R"(blessing when you're (outside of|within) the divine realm\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make(m[1].str() == "within" ? "DivineRealmMaxShareInside" : "DivineRealmMaxShareOutside",
                                                ModType::Flag, 1.0));
                             return true;
                         }});
        // "1.7% additional damage for every stack of any Blessing owned when outside the Divine Realm, up to an additional
        // +34%", and the same for Attack and Cast Speed.
        r.push_back(Rule{re(std::string("^") + kNum +
                            R"(% additional (damage|attack and cast speed) for every stack of any blessing owned when outside the )"
                            R"(divine realm, up to an additional \+?([\d.]+)%$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             const std::vector<std::string> stats =
                                 m[2].str() == "damage" ? std::vector<std::string>{"Damage"} : std::vector<std::string>{"AttackSpeed", "CastSpeed"};
                             for (const std::string& stat : stats) {
                                 Mod mod = make(stat, ModType::Additional, std::stod(m[1].str()));
                                 mod.per = PerStat{"total blessing", 1.0, std::stod(m[3].str()), false, std::nullopt};
                                 mod.conditions.push_back({"outside divine realm"});
                                 out.push_back(std::move(mod));
                             }
                             return true;
                         }});
        r.push_back(Rule{re(std::string(R"(^(when in the divine realm, )?)") + kNum + R"(% additional damage to enemies in the divine realm$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
                             mod.conditions.push_back({m[1].matched ? "inside divine realm" : "divine realm active"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(std::string("^") + kNum + R"(% attack and cast speed when outside the divine realm while the divine realm is active$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
                                 Mod mod = make(stat, ModType::Increased, std::stod(m[1].str()));
                                 mod.conditions.push_back({"outside divine realm"});
                                 mod.conditions.push_back({"divine realm active"});
                                 out.push_back(std::move(mod));
                             }
                             return true;
                         }});
        // Desecration (Blasphemer): inflicted every 5 s, each time a third of the max, refreshing the duration, so it
        // builds to the max (owner).
        r.push_back(Rule{re(R"(^click the trait skill to inflict desecration on the enemy with the highest rarity within [\d.]+ ?m\. )"
                            R"(cooldown: [\d.]+ ?s\. inflicts one-third of the max stacks each time \(rounded up\)$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("InflictDesecration", ModType::Flag, 1.0));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^converts the effects of affixes that increase max blessings stacks into effects that reduce max )"
                            R"(blessings stacks and increase max desecration stacks\. increases max desecration stacks by up to (\d+) )"
                            R"(for each type of blessings$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BlessingToDesecration", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^if the max blessings stacks are further increased when the max stacks of all blessings are 0, converts )"
                            R"(the effects of their affixes into effects that increase max desecration stacks\. desecration stacks up )"
                            R"(to (\d+) times$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ExtremeDesecration", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Life costs (owner, 2026-11-01): "Consumes 10% of current Life on skill use", "Consumes 2% of current Life when you
        // use Attack Skills", "Consumes 10% of current Life and Energy Shield per second while Fervor is active". They
        // count towards Life consumed recently (SkillDps); no DPS effect of their own.
        r.push_back(Rule{re(R"(^consumes ([\d.]+)% of current life(?: and energy shield)? (on skill use|when you use attack skills|per second)( while fervor is active)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             const bool perSecond = m[2].str() == "per second";
                             Mod mod = make(perSecond ? "LifeConsumedPerSecond" : "LifeConsumedPerCast", ModType::Base,
                                            std::stod(m[1].str()));
                             if (m[2].str() == "when you use attack skills") mod.requiredTags = bit(SkillTag::Attack);
                             if (m[3].matched) mod.conditions.push_back({"fervor"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "+1% additional duration for the current Warcry for each enemy affected by Warcry" (owner, 2026-11-01): the
        // Warcry's duration x (1 + 1% x the enemies it affects), the dummy's count plus the minimum (Build.cpp).
        r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional duration for the current warcry for each enemy affected by warcry$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("WarcryDurationPerEnemy", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Barrage waves (owner, 2026-11-01): "Barrage Skills +60% damage increase per wave", "The supported skill +20%
        // damage increase per wave" (increased damage per wave after the first, averaged over the waves, SkillDps);
        // "+125% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill" (value = chance, group = waves).
        r.push_back(Rule{re(R"(^(barrage skills|the supported skill) \+?([\d.]+)% damage increase per wave$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("BarrageWaveDamage", ModType::Increased, std::stod(m[2].str()));
                             if (m[1].str() == "barrage skills") mod.requiredTags = bit(SkillTag::Barrage);
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to \+?(\d+) to barrage skill total waves when casting a barrage skill$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("BarrageExtraWaves", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             mod.requiredTags = bit(SkillTag::Barrage);
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Gemma's Cold Pulse: Frostbitten Heart's trigger interval, Dance of Frost's "-2 s Cold Pulse Interval", Blooming
        // Frost Flower's extra cast per Frostbite (its per-target interval). The pulse itself is worked out in SkillDps.
        r.push_back(Rule{re(R"(^cold pulse interval ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ColdPulseInterval", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^([+-][\d.]+) ?s cold pulse interval$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ColdPulseInterval", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^cold pulse on frostbite interval ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ColdPulseFrostbiteInterval", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Dance of Frost's stacks: one per pulse hit of their 8 s (Build.cpp sets "cold pulse hits recently").
        r.push_back(Rule{re(R"(^cold pulse hit cold damage taken ([\d.]+) cap (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                             if (!applyQualifiers("cold ", mod, err)) return false;
                             const double cap = std::stod(m[2].str());
                             mod.per = PerStat{"cold pulse hits recently", 1.0, std::nullopt, false, cap, cap};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Wings of Light's add-on to Intimidated: while the enemy is Intimidated, per Crowd Control type on it (up to the
        // stacks), on Spell damage, scaled by Intimidating Effect (owner, 2026-11-02). ASSUMED: the ailment damage of
        // non-Spell skills is left out.
        r.push_back(Rule{re(R"(^intimidated spell damage taken ([\d.]+) per crowd control type up to (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags = bit(SkillTag::Spell);
                             mod.conditions.push_back({"intimidated"});
                             mod.effectStat = "IntimidatingEffect";
                             mod.per = PerStat{.var = "crowd control types", .per = 1.0, .maxSteps = std::stod(m[2].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^frostbite rating upper limit (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("FrostbiteRatingCap", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Value: the rating per type; group: the cap of that bonus (owner: 350 caps the bonus, which can pass the
        // Frostbite Rating's upper limit).
        r.push_back(Rule{re(R"(^frostbite rating per affliction type ([\d.]+) up to ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("FrostbiteRatingPerAffliction", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "inflicts paralysis, blind, weaken, slow, taunt, and frostbite": each one named.
        r.push_back(Rule{re(R"(^(attacks )?inflicts? ((?:(?:paralysis|weaken|slow|blind|taunt|frostbite|intimidated)(?:,? and |, |$))+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             static const std::regex kName = re(R"(paralysis|weaken|slow|blind|taunt|frostbite|intimidated)");
                             const std::string list = m[2].str();
                             for (std::sregex_iterator it(list.begin(), list.end(), kName), end; it != end; ++it) {
                                 std::string name = it->str();
                                 name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                                 Mod mod = make("Inflict" + name, ModType::Flag, 1.0);
                                 if (m[1].matched) mod.requiredTags = bit(SkillTag::Attack);
                                 out.push_back(std::move(mod));
                             }
                             return true;
                         }});
        r.push_back(Rule{re(R"(^proximity debuff ([+-]?[\d.]+) (.*)damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                             if (!applyQualifiers(m[2].str(), mod, err)) return false;
                             mod.conditions.push_back({kNotInProximity, true});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^euphoria per remnant stack ([\d.]+) (\d+) ?(.*)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             if (!applyQualifiers(m[3].str(), mod, err)) return false;
                             mod.per = PerStat{.var = "remnant stacks", .per = 1.0, .maxSteps = std::stod(m[2].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^supported skill debuff ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("DamageTaken", ModType::Additional, std::stod(m[1].str())));
                             return true;
                         }});
        // Juggernaut at max stacks: Armor scaled down (EnemyArmor, SkillDps) and the resistance as penetration, like
        // Elementalist's Dirge. ASSUMED: the dummy holds every stack while the skill crits.
        r.push_back(Rule{re(R"(^juggernaut ([\d.]+) ([\d.]+) (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             const double stacks = std::stod(m[3].str());
                             out.push_back(make("EnemyArmor", ModType::Increased, -std::stod(m[1].str()) * stacks));
                             Mod pen = make("Penetration", ModType::Base, std::stod(m[2].str()) * stacks);
                             if (!applyQualifiers("elemental and erosion", pen, err)) return false;
                             out.push_back(std::move(pen));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^trauma stack debuff ([\d.]+) ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                             if (!applyQualifiers("hit physical", mod, err)) return false;
                             mod.per = PerStat{.var = "trauma stacks", .per = 1.0, .limit = std::stod(m[2].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^wilt stack debuff ([\d.]+) (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                             mod.per = PerStat{.var = "wilt stacks", .per = 1.0, .multiplies = true, .maxSteps = std::stod(m[2].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^deterioration stack debuff ([\d.]+) (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("DeteriorationDamage", ModType::Additional, std::stod(m[1].str()));
                             mod.per = PerStat{.var = "deterioration stacks", .per = 1.0, .maxSteps = std::stod(m[2].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "Adds Elemental Damage equal to 1.4% of Max Energy Shield to Attacks and Spells": the full amount of each of
        // Fire, Cold and Lightning (owner, 2026-11-02).
        r.push_back(Rule{re(std::string("^adds elemental damage equal to ") + kNum + R"(% of max energy shield to attacks and spells$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             for (DamageType t : {DamageType::Fire, DamageType::Cold, DamageType::Lightning})
                                 for (const char* stat : {"AddedDamageMin", "AddedDamageMax"}) {
                                     Mod mod = make(stat, ModType::Base, std::stod(m[1].str()) / 100.0);
                                     mod.damageTypes = bit(t);
                                     mod.per = PerStat{.var = "max energy shield", .per = 1.0, .exact = true};
                                     out.push_back(std::move(mod));
                                 }
                             return true;
                         }});
        r.push_back(Rule{re(R"(^proximity stacked debuff ([\d.]+) (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()) * std::stod(m[2].str()));
                             mod.conditions.push_back({kNotInProximity, true});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // The nearest minion's Max Life is the Config's "synthetic troop max life" (not worked out by the engine); none
        // without a Synthetic Troop skill.
        r.push_back(Rule{re(R"(^tangle damage ([\d.]+) per (\d+) synthetic troop max life up to ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags = bit(SkillTag::Tangle);
                             mod.per = PerStat{.var = "synthetic troop max life", .per = std::stod(m[2].str()),
                                               .limit = std::stod(m[3].str())};
                             mod.conditions.push_back({"has synthetic troops"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^inflicts frostbite when cold pulse hits an enemy$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ColdPulseFrostbite", ModType::Flag, 1.0));
                             return true;
                         }});
        // "Triggers the Main Active Skill every 1.5 s": one more cast of the main skill every interval, beside your own
        // (owner, 2026-11-01). Value = the interval (s).
        r.push_back(Rule{re(R"(^triggers the main active skill every ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("MainSkillTriggerInterval", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Immolating World: "Triggers a Main Skill once every 0.5 s while having at least 20 Max Blessing Stack(s). The
        // interval is affected by Cast Speed": the main skill's casts come from this trigger alone (owner). Group: the
        // max stacks needed, the three types together.
        r.push_back(Rule{re(R"(^triggers a main skill once every ([\d.]+) ?s while having at least (\d+) max blessing stacks?\. )"
                            R"(the interval is affected by cast speed$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("BlessingTrigger", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // tlidb: "Additional <type> Blessing stacks will not count towards maximum <type> Blessing stacks" and are never
        // consumed. "Own 2 additional stacks of Tenacity Blessing".
        r.push_back(Rule{re(R"(^own (\d+) additional stacks? of (focus|agility|tenacity) blessing$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             std::string name = m[2].str();
                             name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                             out.push_back(make("Additional" + name + "Blessing", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // "+30% chance to gain Agility Blessing per 2 m you move": the dummy test stands still.
        r.push_back(Rule{re(R"(^[+-]?[\d.]+% chance to gain (focus|agility|tenacity) blessing per [\d.]+ ?m you move$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             std::string name = m[1].str();
                             name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                             out.push_back(make(name + "BlessingSourceOffDummy", ModType::Flag, 1.0));
                             return true;
                         }});
        // Divine Grace (a Blending Ritual, owner's hover 2026-10-28): "Changes the base effect of all Blessings to: +4%
        // additional damage and -4% additional damage taken (multiplies) | Max stacks of each Blessing: 4".
        r.push_back(Rule{re(std::string(R"(^changes the base effect of all blessings to: )") + kNum +
                            R"(% additional damage(?: and ([+-]?[\d.]+)% additional damage taken)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("AllBlessingBase", ModType::Override, std::stod(m[1].str())));
                             // "-4% additional damage taken (multiplies)": every stack multiplies (SkillDps, defences).
                             if (m[2].matched) out.push_back(make("AllBlessingTaken", ModType::Override, std::stod(m[2].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^max stacks of each blessing: (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BlessingMaxFixed", ModType::Override, std::stod(m[1].str())));
                             return true;
                         }});
        // Transition (core talent / blend): "When casting a skill, there is a 50% chance for that cast to deal +16%
        // additional damage". Averaged over casts it is chance x bonus as one additional multiplier (independent of the
        // other multipliers, so the mean of the product is the product of the means).
        r.push_back(Rule{re(std::string(R"(^when casting a skill, there is an? ([\d.]+)% chance for that cast to deal )") + kNum +
                            R"(% additional damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("Damage", ModType::Additional,
                                                std::stod(m[1].str()) / 100.0 * std::stod(m[2].str())));
                             return true;
                         }});
        // Impermanence: "-90% additional Min Physical Damage, and +80% additional Max Physical Damage".
        r.push_back(Rule{re(std::string("^") + kNum + R"(% additional min (\w+ )?damage,? and )" + kNum +
                            R"(% additional max (\w+ )?damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod lo = make("MinDamage", ModType::Additional, std::stod(m[1].str()));
                             Mod hi = make("MaxDamage", ModType::Additional, std::stod(m[3].str()));
                             if (!applyQualifiers(m[2].str(), lo, err) || !applyQualifiers(m[4].str(), hi, err)) return false;
                             out.push_back(std::move(lo));
                             out.push_back(std::move(hi));
                             return true;
                         }});
        // Joined Force: "Adds 60% of the damage of the Off-Hand Weapon to the final damage of the Main-Hand Weapon"
        // (with "Off-Hand Weapons do not participate in Attacks while Dual Wielding", inert): the off-hand's share
        // joins the main hand, as Joined Forces / Conspire do (confirmed).
        r.push_back(Rule{re(std::string(R"(^adds )") + kNum +
                            R"(% of the damage of the off-hand weapon to the final damage of the main-hand weapon$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("OffHandMerge", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Play Safe: "100% of the bonuses and additional bonuses to Cast Speed is also applied to Spell Burst Charge
        // Speed" (tlidb Spell Burst page: "100% of Cast Speed bonuses and additional bonuses").
        r.push_back(Rule{re(std::string("^") + kNum +
                            R"(% of (?:the )?(?:bonuses and additional bonuses to cast speed|cast speed bonuses and additional bonuses) )"
                            R"((?:is|are) also applied to spell burst charge speed$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("CastSpeedToBurstCharge", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Ambition: "+100% chance to gain 10 Fervor rating on hit" and "Gains Fervor when there are enemies Nearby"
        // (the dummy is Nearby): Fervor sources; the dummy sits at max Fervor Rating (confirmed).
        // "Has 80 point(s) of fixed Fervor Rating": Fervor held at that rating (owner, 2026-10-30).
        r.push_back(Rule{re(R"(^has ([\d.]+) points?(?:\(s\))? of fixed fervor rating$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("FixedFervorRating", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Escapist: Creative Genius (owner, 2026-11-07; docs/review/escapist-questions.md). Whimsy Explosions come from
        // Whimsy Essence (20 a second, "Whimsy Essence Recovery Speed", Inspiration Overflow's restores on Spell Burst) and
        // Flash of Brilliance; each inflicts Whimsy Signal and restores 25 Ingenuity Essence; 100 Ingenuity casts Ingenuity
        // Overload (by hand or Auto-Ingenuity Program: the same). SkillDps works out the rates.
        auto escapist = [&r](const char* pattern, std::function<void(const std::smatch&, std::vector<Mod>&)> build) {
            r.push_back(Rule{re(pattern), [build](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                                 build(m, out);
                                 return true;
                             }});
        };
        escapist(R"(^when whimsy essence reaches 100, dealing spell damage to an enemy causes inspiration machines to use a whimsy explosion, inflicting whimsy signal on affected enemies$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("WhimsySignalSource", ModType::Flag, 1.0)); });
        escapist(R"(^when ingenuity essence reaches 100, clicking the trait skill causes inspiration machines to use ingenuity overload$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("IngenuityOverload", ModType::Flag, 1.0)); });
        escapist(R"(^gains \d+ inspiration machines .*\brestores ([\d.]+) whimsy essence per second$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("WhimsyEssenceRegen", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^([+-]?[\d.]+)% whimsy essence recovery speed$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("WhimsyEssenceRecovery", ModType::Increased, std::stod(m[1].str()))); });
        // Trouble Maker: the Signal's base value, in place of 20%.
        escapist(R"(^effect of whimsy signal enhanced to: \+?([\d.]+)% additional spell damage taken$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("WhimsySignalBase", ModType::Override, std::stod(m[1].str()))); });
        // Mind Domain: Whimsy (tlidb hover: "+5% additional Spell Damage (multiplies)") at max stacks unless the Config's
        // "whimsy stacks" says otherwise; the player stands in the field on the dummy (owner).
        r.push_back(Rule{re(R"(^whimsy explosion spawns an energy field\. gains 1 stack of whimsy for every [\d.]+ ?s staying in the energy field\. stacks up to (\d+) times?(?:\(s\))?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod mod = make("Damage", ModType::Additional, 5.0);   // tlidb Whimsy hover
                             if (!applyQualifiers("spell", mod, err)) return false;
                             const double most = std::stod(m[1].str());
                             mod.per = PerStat{.var = "whimsy stacks", .per = 1.0, .multiplies = true, .maxStacks = most, .maxSteps = most};
                             mod.effectStat = "WhimsyEffect";
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Inspiration Overflow: Whimsy Essence on activating Spell Burst, at most once per interval. group: "<charges>|<interval>".
        r.push_back(Rule{re(R"(^whimsy essence on spell burst ([\d.]+) plus ([\d.]+) per (\d+) charges interval ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod first = make("WhimsyOnBurst", ModType::Base, std::stod(m[1].str()));
                             first.group = m[4].str();
                             Mod per = make("WhimsyPerBurstCharges", ModType::Base, std::stod(m[2].str()));
                             per.group = m[3].str() + "|" + m[4].str();
                             out.push_back(std::move(first));
                             out.push_back(std::move(per));
                             return true;
                         }});
        // Flash of Brilliance: free Whimsy Explosions on Main Skill casts. group: the interval.
        r.push_back(Rule{re(R"(^whimsy explosion on main skill cast ([\d.]+)% interval ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("FlashWhimsyChance", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        escapist(R"(^ingenuity overload has a ([\d.]+)% chance to not consume ingenuity essence$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("IngenuityKeepChance", ModType::Base, std::stod(m[1].str()))); });
        // Ingenious Chaos Principle.
        escapist(R"(^\+?([\d.]+)% ingenuity essence restoration per max spell burst$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("IngenuityRestoration", ModType::Increased, std::stod(m[1].str()));
            mod.per = PerStat{.var = "max spell burst", .per = 1.0};
            out.push_back(std::move(mod));
        });
        // Multi-Coupling Equation: Empower and Defensive skills affecting you, from the skill slots and items (owner); Config
        // "empower or defensive skills affecting you" sets the count.
        escapist(R"(^max spell burst (\d+) for every (\d+) empower or defensive skills affecting you cap (\d+)$)",
                 [](const std::smatch& m, std::vector<Mod>& out) {
                     Mod mod = make("MaxSpellBurst", ModType::Base, std::stod(m[1].str()));
                     mod.per = PerStat{.var = "empower or defensive skills affecting you", .per = std::stod(m[2].str()),
                                       .maxSteps = std::stod(m[3].str())};
                     out.push_back(std::move(mod));
                 });
        // Hyper-Resonance Hypothesis: up for its duration after each Overload. group: the duration.
        escapist(R"(^when casting ingenuity overload, gains buff effect: \+?([\d.]+)% additional spell burst charge speed for ([\d.]+) ?s$)",
                 [](const std::smatch& m, std::vector<Mod>& out) {
                     Mod mod = make("HyperResonance", ModType::Base, std::stod(m[1].str()));
                     mod.group = m[2].str();
                     out.push_back(std::move(mod));
                 });
        // Contingency Inspiration Delivery: machines that cast the Main Skill after each Overload. group: their interval.
        escapist(R"(^contingency inspiration machines (\d+) interval ([\d.]+)$)",
                 [](const std::smatch& m, std::vector<Mod>& out) {
                     Mod mod = make("ContingencyMachines", ModType::Base, std::stod(m[1].str()));
                     mod.group = m[2].str();
                     out.push_back(std::move(mod));
                 });
        // Escapist: Blast Nova's bombs (owner, 2026-11-07; docs/review/escapist-questions.md). SkillDps times the throws
        // and sets "throws bombs" for a Main Attack Projectile skill; the bomb lines need it.
        auto bombLine = [](Mod mod) {
            mod.conditions.push_back({"throws bombs"});
            return mod;
        };
        escapist(R"(^when using a non-channeling or non-sentry main attack projectile skill, throw (\d+) bombs instead$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BombsPerThrow", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^there can be up to (\d+) undetonated bombs at the same time\. exceeding the limit will detonate the bomb that landed first$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MaxBombs", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^base bomb throwing speed is ([\d.]+) times? per second\.?$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BombThrowRate", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^([\d.]+)% of the bonus and additional bonus to attack speed is also applied to bomb throwing speed$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("AttackSpeedToBombSpeed", ModType::Base, std::stod(m[1].str()))); });
        // Radiation Effect's, and Firepower Coverage's while moving (Config "standing still while attacking").
        escapist(R"(^([+-]?[\d.]+)% additional bomb throwing speed( while moving)?$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("BombThrowSpeed", ModType::Additional, std::stod(m[1].str()));
            if (m[2].matched) mod.conditions.push_back({"moving while attacking"});
            out.push_back(std::move(mod));
        });
        // Blast Barrage: group = the extra bombs.
        escapist(R"(^([\d.]+)% chance to \+(\d+) bomb quantity when throwing bombs$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("BombQuantityChance", ModType::Base, std::stod(m[1].str()));
            mod.group = m[2].str();
            out.push_back(std::move(mod));
        });
        escapist(R"(^the projectiles of bombs upon detonation will not be fired in all directions\.?$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BombsAimed", ModType::Flag, 1.0)); });
        // Bomb Damage (Blast Nova), and Frenzy Hound's (the dummy is always within 10 m of a bomb): each its own multiplier.
        escapist(R"(^([+-]?[\d.]+)% additional (?:bomb damage|damage to enemies within [\d.]+ ?m around a bomb when it detonates)$)",
                 [bombLine](const std::smatch& m, std::vector<Mod>& out) { out.push_back(bombLine(make("Damage", ModType::Additional, std::stod(m[1].str())))); });
        // Dangerous Runaway: bombs thrown in the last 4 s.
        escapist(R"(^\+?([\d.]+)% additional bomb damage for each bomb recently thrown, up to ([\d.]+)%$)", [bombLine](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = bombLine(make("Damage", ModType::Additional, std::stod(m[1].str())));
            mod.per = PerStat{.var = "bombs thrown recently", .per = 1.0, .limit = std::stod(m[2].str())};
            out.push_back(std::move(mod));
        });
        // Phantom Delivery: the bombs on the ground when they detonate (Config "bombs before detonating", the limit).
        escapist(R"(^\+?([\d.]+)% additional damage for every bomb on the battlefield when the bombs detonate, up to \+?([\d.]+)% additional damage\.?$)",
                 [bombLine](const std::smatch& m, std::vector<Mod>& out) {
                     Mod mod = bombLine(make("Damage", ModType::Additional, std::stod(m[1].str())));
                     mod.per = PerStat{.var = "bombs before detonating", .per = 1.0, .limit = std::stod(m[2].str())};
                     out.push_back(std::move(mod));
                 });
        // Bing's Big Bang Pack (Memory Revival): Spare Bombs, rolled once per bomb at the share of the bomb's Critical
        // Strike Chance. group = "<chance %>|<additional damage %>".
        escapist(R"(^spare bombs (\d+) at ([\d.]+)% of crit chance with ([+-]?[\d.]+)% damage$)", [bombLine](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = bombLine(make("SpareBombs", ModType::Base, std::stod(m[1].str())));
            mod.group = m[2].str() + "|" + m[3].str();
            out.push_back(std::move(mod));
        });
        // Artificial Moon: the dummy is always within 10 m of a bomb (owner).
        escapist(R"(^continuously inflicts enemies within [\d.]+ ?m of the bomb with paralysis and slow$)",
                 [bombLine](const std::smatch&, std::vector<Mod>& out) {
                     out.push_back(bombLine(make("InflictParalysis", ModType::Flag, 1.0)));
                     out.push_back(bombLine(make("InflictSlow", ModType::Flag, 1.0)));
                 });
        // Divineshot's magazine (owner, 2026-11-08; docs/review/divineshot-questions.md 1-5). Every Projectile Skill use
        // takes one ammo; the magazine is emptied, then reloaded whole (Lethal Flash: so many ammo a step). SkillDps works
        // out the share of the time spent firing.
        escapist(R"(^projectile skills consume ammo$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("ConsumesAmmo", ModType::Flag, 1.0)); });
        escapist(R"(^\+?(\d+) initial magazine capacity$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MagazineCapacity", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^base reloading time is ([\d.]+) ?s$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ReloadTime", ModType::Base, std::stod(m[1].str()))); });
        // Auto-reloading (Ranger of Glory, Lethal Flash): the reload runs between shots, and a shot interrupts it.
        escapist(R"(^always auto-reloading ammo; reloading can be interrupted\.?$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("AutoReload", ModType::Flag, 1.0)); });
        escapist(R"(^reload quantity (\d+) with reload time ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make("AutoReload", ModType::Flag, 1.0));
            out.push_back(make("ReloadQuantity", ModType::Base, std::stod(m[1].str())));
            out.push_back(make("ReloadTime", ModType::Base, std::stod(m[2].str())));
        });
        // Ranger of Glory: the larger of the increased Attack Speed and Cast Speed (owner's clips: additional does not count).
        escapist(R"(^([\d.]+)% of the max bonus to attack speed or cast speed is also applied to reload speed$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ReloadSpeedFromSpeed", ModType::Base, std::stod(m[1].str()))); });
        // Shadow Magazine (Lethal Flash's tree).
        escapist(R"(^\+?([\d.]+)% reload speed for every 1% projectile speed$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ReloadSpeedPerProjectileSpeed", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^\+?(\d+) to reload quantity for every ([\d.]+)% projectile speed$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("ReloadQuantityPerProjectileSpeed", ModType::Base, std::stod(m[1].str()));
            mod.group = m[2].str();
            out.push_back(std::move(mod));
        });
        // Zealot of War: +3 for each +1 Projectile Quantity from outside the skill and its linked supports.
        escapist(R"(^magazine capacity (\d+) per outside projectile quantity$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MagazinePerQuantity", ModType::Base, std::stod(m[1].str()))); });
        // Special Ammo (owner, 2026-11-08; divineshot-questions.md 6-10): each ammo rolls on reload to be special, at the
        // chance lines plus Crushing Gale's share of the larger increased Attack or Cast Speed (as the base trait's).
        escapist(R"(^\+?([\d.]+)% chance to reload special ammo$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("SpecialAmmoChance", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^([\d.]+)% of the increase/decrease on attack and cast speed is also applied to reload chance of special ammo$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("SpecialAmmoChanceFromSpeed", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^reload special ammo slots in order$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("SpecialAmmoInOrder", ModType::Flag, 1.0)); });
        // "+47% additional damage dealt by this Projectile Skill if a Special Ammo is consumed": its own multiplier.
        escapist(R"(^\+?([\d.]+)% additional damage dealt by this projectile skill if a special ammo is consumed$)",
                 [](const std::smatch& m, std::vector<Mod>& out) {
                     Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                     mod.conditions.push_back({"special ammo consumed"});
                     out.push_back(std::move(mod));
                 });
        // Magic Shot: group = "<duration s>|<interval s>".
        escapist(R"(^magic shot chance (\d+) for ([\d.]+) interval ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("MagicShotChance", ModType::Base, std::stod(m[1].str()));
            mod.group = m[2].str() + "|" + m[3].str();
            out.push_back(std::move(mod));
        });
        escapist(R"(^special ammo chance ([\d.]+) with magic shot duration ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make("SpecialAmmoChance", ModType::Base, std::stod(m[1].str())));
            out.push_back(make("MagicShotDuration", ModType::Increased, std::stod(m[2].str())));
        });
        escapist(R"(^\+?([\d.]+)% magic shot duration$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MagicShotDuration", ModType::Increased, std::stod(m[1].str()))); });
        escapist(R"(^magic shot consumes the whole magazine$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("MagicShotWholeMagazine", ModType::Flag, 1.0)); });
        escapist(R"(^magic shot extended ([\d.]+) per special ammo$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MagicShotExtension", ModType::Base, std::stod(m[1].str()))); });
        // Heat Up (owner, 2026-11-08; divineshot-questions.md 11-15). A stack for each ammo consumed, up to the magazine;
        // Blank Firing when it is empty (no ammo bonuses, no stacks gained), forced to reload after 10 s of Overheated,
        // which drops the stacks. SkillDps works out the cycle.
        escapist(R"(^gains heat up for every ammo consumed$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("HeatUpGain", ModType::Flag, 1.0)); });
        escapist(R"(^allows blank firing$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BlankFiring", ModType::Flag, 1.0)); });
        escapist(R"(^forced to reload once overheated has been active for ([\d.]+) ?s$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("OverheatedReload", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^\+?([\d.]+)% heat up effect$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("HeatUpEffect", ModType::Increased, std::stod(m[1].str()))); });
        escapist(R"(^\+?([\d.]+)% additional heat up effect$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("HeatUpEffect", ModType::Additional, std::stod(m[1].str()))); });
        // Self-Imposed Shackles: "+30% additional Heat Up Effect after stopping movement. Lasts 8s", a Config switch (owner,
        // 2026-11-08), off unless ticked.
        escapist(R"(^\+?([\d.]+)% additional heat up effect after stopping movement\.? lasts [\d.]+ ?s$)",
                 [](const std::smatch& m, std::vector<Mod>& out) {
                     Mod mod = make("HeatUpEffect", ModType::Additional, std::stod(m[1].str()));
                     mod.conditions.push_back({"stopped movement recently"});
                     out.push_back(std::move(mod));
                 });
        // Vendetta's Sting (owner, 2026-11-08; vendetta-questions.md 1-6). Vendetta triggers the main skill; SkillDps blends
        // those casts ("triggered by vendetta", which are triggered skills) with your own.
        auto vendettaDamage = [](double v) {
            Mod mod = make("Damage", ModType::Additional, v);
            mod.requiredTags = bit(SkillTag::Attack);
            mod.conditions.push_back({"triggered by vendetta"});
            return mod;
        };
        escapist(R"(^\+?([\d.]+)% additional attack damage for skills triggered by vendetta$)",
                 [vendettaDamage](const std::smatch& m, std::vector<Mod>& out) { out.push_back(vendettaDamage(std::stod(m[1].str()))); });
        escapist(R"(^vendetta skill area ([\d.]+) with triggered attack damage ([\d.]+)$)", [vendettaDamage](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make("VendettaArea", ModType::Increased, std::stod(m[1].str())));
            out.push_back(vendettaDamage(std::stod(m[2].str())));
        });
        // Vendetta's Skill Area: its share of your Skill Area bonuses, up to the cap. group = cap.
        escapist(R"(^([\d.]+)% of the bonuses to skill area is also applied to vendetta, up to ([\d.]+)%$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("VendettaAreaShare", ModType::Base, std::stod(m[1].str()));
            mod.group = m[2].str();
            out.push_back(std::move(mod));
        });
        // Twinblade Onslaught: dual wielding's +10% additional Attack Speed and +30% Attack Block are replaced, by additional
        // Attack Damage and by a share of Life and Shield Regain turned into Restoration Over Time (Defence.cpp).
        escapist(R"(^dual wielding attack speed becomes ([\d.]+)% additional attack damage$)", [](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make("NoDualWieldSpeed", ModType::Flag, 1.0));
            Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
            mod.requiredTags = bit(SkillTag::Attack);
            mod.conditions.push_back({"dual wielding"});
            out.push_back(std::move(mod));
        });
        escapist(R"(^dual wielding block becomes ([\d.]+)% of regain as restoration over time$)", [](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make("NoDualWieldBlock", ModType::Flag, 1.0));
            Mod mod = make("RegainToRestoration", ModType::Base, std::stod(m[1].str()));
            mod.conditions.push_back({"dual wielding"});
            out.push_back(std::move(mod));
        });
        // Its extra trigger and excess-crit damage, from Vendetta's own crit chance (owner). value = the step; group: the damage.
        escapist(R"(^vendetta extra trigger per ([\d.]+) effective crit$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("VendettaExtraTrigger", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^vendetta excess crit damage ([\d.]+) per ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("VendettaExcessDamage", ModType::Base, std::stod(m[2].str()));
            mod.group = m[1].str();
            out.push_back(std::move(mod));
        });
        // Regain (tlidb Regain manual): on hit, a share of missing Life or Energy Shield at once, up to 30%, every 0.5 s.
        // No DPS effect; Defence.cpp shows it (Twinblade Onslaught turns a share into Restoration Over Time).
        escapist(R"(^\+?([\d.]+)% (life|energy shield) regain$)", [](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make(m[2].str() == "life" ? "LifeRegain" : "ShieldRegain", ModType::Base, std::stod(m[1].str())));
        });
        // Rebirth (core talent): "Converts 50% of Life Regain and Energy Shield Regain to Restoration Over Time". Its share
        // and Twinblade Onslaught's add (owner, 2026-11-08: both together convert 100%, leaving no Regain on hit).
        escapist(R"(^converts ([\d.]+)% of life regain and (?:energy )?shield regain to restoration over time$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("RegainToRestoration", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^\+?([\d.]+)% life regain and energy shield regain$)", [](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make("LifeRegain", ModType::Base, std::stod(m[1].str())));
            out.push_back(make("ShieldRegain", ModType::Base, std::stod(m[1].str())));
        });
        escapist(R"(^([+-]?[\d.]+)% additional (life |energy shield |shield )?regain interval$)", [](const std::smatch& m, std::vector<Mod>& out) {
            const std::string kind = m[2].str();
            out.push_back(make(kind.empty() ? "RegainInterval" : kind == "life " ? "LifeRegainInterval" : "ShieldRegainInterval",
                               ModType::Additional, std::stod(m[1].str())));
        });
        // Leisurely Stroll: with Hasten (only from a line that grants it; owner), Vendetta has no cooldown and its own
        // additional Attack Speed; your own casts deal -80% while Incisive is up (for its uptime).
        escapist(R"(^vendetta has no cooldown with hasten and ([\d.]+)% attack speed$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod none = make("VendettaNoCooldown", ModType::Flag, 1.0);
            none.conditions.push_back({"hasten"});
            out.push_back(std::move(none));
            if (const double v = std::stod(m[1].str()); v > 0.0) {
                Mod speed = make("AttackSpeed", ModType::Additional, v);
                speed.skillScope = "Vendetta";
                speed.conditions.push_back({"hasten"});
                out.push_back(std::move(speed));
            }
        });
        escapist(R"(^manual main skill damage ([+-]?[\d.]+)% with incisive$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
            mod.requiredTags = bit(SkillTag::Main);
            mod.conditions.push_back({"skill triggered", true});
            mod.per = PerStat{.var = "incisive uptime", .per = 1.0, .exact = true};
            out.push_back(std::move(mod));
        });
        // Swift Stalk: every Vendetta is Endless Vendetta's, so its triggered casts all get this (the dummy is an Elite).
        escapist(R"(^endless vendetta triggered damage ([\d.]+)%$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
            mod.conditions.push_back({"triggered by vendetta"});
            out.push_back(std::move(mod));
        });
        // Vengeful Night Wraith: Phantom Vendettas a Vendetta cast (1 for every 3), each triggering your main skill.
        escapist(R"(^vendetta phantom (\d+) casting (\d+) every (\d+) casts$)", [](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make("VendettaPhantom", ModType::Base, std::stod(m[1].str()) * std::stod(m[2].str()) / std::stod(m[3].str())));
        });
        escapist(R"(^\+?([\d.]+)% additional phantom damage$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("PhantomDamage", ModType::Additional, std::stod(m[1].str()))); });
        // Incisive (tlidb hover: up to +20% additional Attack Damage at 2 m, 3 s): SkillDps adds it, for its uptime.
        escapist(R"(^gains incisive after casting vendetta$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("IncisiveSource", ModType::Flag, 1.0)); });
        escapist(R"(^incisive duration ([\d.]+) with incisive effect ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
            out.push_back(make("IncisiveDuration", ModType::Additional, std::stod(m[1].str())));
            out.push_back(make("IncisiveEffect", ModType::Increased, std::stod(m[2].str())));
        });
        // Mortal Gambit: Incisive also makes the enemy take more at 2 m (the player stands that close; owner, ruling 4),
        // for Incisive's uptime and scaled by its effect.
        escapist(R"(^incisive gains an additional base effect: within [\d.]+ ?m, damage taken increases the closer you are to the enemy, up to \+?([\d.]+)% additional damage taken at [\d.]+ ?m$)",
                 [](const std::smatch& m, std::vector<Mod>& out) {
                     Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                     mod.effectStat = "IncisiveEffect";
                     mod.per = PerStat{.var = "incisive uptime", .per = 1.0, .exact = true};
                     out.push_back(std::move(mod));
                 });
        // Ceasefire: you sit at max stacks and Blank Fire all the time (owner).
        escapist(R"(^starts with max stacks of heat up but does not reload ammo at the beginning$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("HeatUpStartsMax", ModType::Flag, 1.0)); });
        escapist(R"(^overheated never forces a reload$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("OverheatedNoReload", ModType::Flag, 1.0)); });
        // Extreme Heat: Burning Red (tlidb hover: 10 s, +100% Heat Up Effect, no reload while it lasts) at max stacks.
        escapist(R"(^at max heat up stacks, enter burning red instead of overheated$)", [](const std::smatch&, std::vector<Mod>& out) {
            out.push_back(make("BurningRed", ModType::Flag, 1.0));
            Mod effect = make("HeatUpEffect", ModType::Increased, 100.0);
            effect.conditions.push_back({"burning red"});
            out.push_back(std::move(effect));
        });
        // Anger (Berserker Rehan; owner, 2026-11-09, anger-questions.md). SkillDps works out the Berserk cycle from these:
        // Rage from Melee Attack uses while not Berserk, Berserk at Max Rage (per-Rage lines at twice Max Rage), its drain,
        // and Burst, triggered on hit while Berserk, every 0.3 s at most.
        escapist(R"(^when not in the berserk state, each melee attack skill generates ([\d.]+) rage$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("RagePerMeleeUse", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^when not in the berserk state, each stack of melee attack skill channeled generates ([\d.]+) rage$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("RagePerChannelStack", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^enter berserk automatically at max rage$)",
                 [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BerserkSource", ModType::Flag, 1.0)); });
        escapist(R"(^while berserk is active, ([\d.]+) rage is consumed per second$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BerserkDrain", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^attacks trigger burst once on hit while berserk is active\. cooldown: ?([\d.]+) ?s$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BurstCooldown", ModType::Base, std::stod(m[1].str()))); });
        // Righteous Fury: Berserk gains Rage instead of draining it, and each Burst costs some.
        escapist(R"(^generates ([\d.]+) rage per second instead of consuming rage while berserk is active$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BerserkRageGain", ModType::Base, std::stod(m[1].str()))); });
        escapist(R"(^when triggering burst, consumes ([\d.]+) rage$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BurstRageCost", ModType::Base, std::stod(m[1].str()))); });
        // Frenzy Furious: Rage from Burst crits, at most once per interval (group).
        escapist(R"(^when burst lands a critical strike, generates ([\d.]+) rage(?:\. interval: ?([\d.]+) ?s)?$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("BurstCritRage", ModType::Base, std::stod(m[1].str()));
            mod.group = m[2].matched ? m[2].str() : "0.03";   // the interval, cut off before this rule on the card's line
            out.push_back(std::move(mod));
        });
        // Artificial Moon: Cooldown Recovery Speed for Burst alone, for whole steps of Rage.
        escapist(R"(^([+-]?[\d.]+)% burst cooldown recovery speed(?: for every (\d+) rage)?$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("CooldownRecoverySpeed", ModType::Increased, std::stod(m[1].str()));
            mod.conditions.push_back({"burst skill"});
            if (m[2].matched) mod.per = PerStat{.var = "rage", .per = std::stod(m[2].str())};
            out.push_back(std::move(mod));
        });
        // Tunnel Vision: every skill but Burst.
        escapist(R"(^([+-]?[\d.]+)% additional damage for non-burst skills$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
            mod.conditions.push_back({"burst skill", true});
            out.push_back(std::move(mod));
        });
        // Rampaging: a share of your Attack Speed bonuses (increased and each additional) as Burst's Cooldown Recovery Speed.
        escapist(R"(^([\d.]+)% of the bonus and additional bonus to attack speed is also applied to burst's cooldown recovery speed$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BurstCdrFromAttackSpeed", ModType::Base, std::stod(m[1].str()))); });
        // Uncontrolled Anger: Burst's area (the Sheet's radius, no DPS effect) and damage for whole 2% steps of Skill Area.
        escapist(R"(^([+-]?[\d.]+)% additional burst area$)",
                 [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BurstArea", ModType::Additional, std::stod(m[1].str()))); });
        escapist(R"(^for every \+?([\d.]+)% skill area, \+?([\d.]+)% additional burst damage, up to \+?([\d.]+)%$)", [](const std::smatch& m, std::vector<Mod>& out) {
            Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
            mod.conditions.push_back({"burst skill"});
            mod.per = PerStat{.var = "skill area", .per = std::stod(m[1].str()), .limit = std::stod(m[3].str())};
            out.push_back(std::move(mod));
        });
        // Spell Burst (owner, 2026-10-30). The game's Chinese text: "when activating Spell Burst, if at least 4 stacks of
        // Spell Burst Charge are consumed, damage is Lucky", so Lucky for casts by Spell Burst at that Max Spell Burst.
        r.push_back(Rule{re(R"(^damage becomes lucky and at least (\d+) stacks? of spell burst charge (?:is|are) consumed when spell burst is activated$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("LuckyDamage", ModType::Flag, 1.0);
                             mod.conditions.push_back({"cast by spell burst"});
                             mod.conditions.push_back({{}, false, "max spell burst", std::stod(m[1].str())});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Charge on each cast, on top of the recharge: chance x stacks (SkillDps).
        r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to immediately gain (\d+) stacks? of spell burst charge when using a skill$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SpellBurstChargeOnCast", ModType::Base,
                                                std::stod(m[1].str()) / 100.0 * std::stod(m[2].str())));
                             return true;
                         }});
        // ASSUMED: an odd Max Spell Burst rounds down (owner unsure, 2026-10-30).
        r.push_back(Rule{re(R"(^halves spell burst upper limit$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("HalveMaxSpellBurst", ModType::Flag, 1.0));
                             return true;
                         }});
        // One stack per charge consumed (owner, 2026-10-30); SkillDps counts the charges consumed in the stacks' duration.
        r.push_back(Rule{re(R"(^when activating spell burst, \+?([\d.]+)% spell critical strike rating for every 1 spell burst charge stacks? consumed\.? lasts ([\d.]+) ?s\.? stacks up to (\d+) times?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("CritRating", ModType::Increased, std::stod(m[1].str()));
                             mod.requiredTags = bit(SkillTag::Spell);
                             mod.per = PerStat{.var = "spell burst charges consumed in " + m[2].str() + " s", .maxSteps = std::stod(m[3].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Warcry's enemy count: the dummy's 5 plus this (owner, 2026-10-30); read in SkillDps.
        r.push_back(Rule{re(R"(^\+?([\d.]+) to the minimum number of enemies affected by warcry$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("WarcryMinEnemies", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // "You can apply 1 additional Tangle(s) to enemies": one more Tangle attaches to a target (owner, 2026-10-30).
        r.push_back(Rule{re(R"(^you can apply ([\d.]+) additional tangles?(?:\(s\))? to enemies$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("TangleAttach", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(?:\+?[\d.]+% chance to gain \d+ fervor rating on hit|gains fervor when there are enemies nearby)$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("FervorSource", ModType::Flag, 1.0));
                             return true;
                         }});
        // Thrice Lucky: "Very Lucky Damage" (tlidb hover: "Roll damage three times and take the most favorable result").
        r.push_back(Rule{re(R"(^(?:deals )?very lucky damage$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("VeryLuckyDamage", ModType::Flag, 1.0));
                             return true;
                         }});
        // Immolating World: "Replaces the Main Skill with Lv. 23 True Flame Immolation". The loader puts that skill, at
        // that level, in the main skill's slot (group = the skill's name).
        r.push_back(Rule{re(R"(^replaces the main skill with lv\. (\d+) (.+?)\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("ReplaceMainSkill", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "Main Skill is supported by Lv. 39 Cataclysm" (gear): the loader adds that support to the main skill.
        // Follower Origin mods with two parts (owner, 2026-11-03: always up while the follower uses the skill).
        // "Inflicts Frail on enemies and +50% Frail Effect taken by enemies when casting this skill".
        r.push_back(Rule{re(R"(^inflicts frail on enemies and \+?([\d.]+)% frail effect taken by enemies when casting this skill$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("InflictFrail", ModType::Flag, 1.0));
                             out.push_back(make("FrailEffect", ModType::Increased, std::stod(m[1].str())));
                             return true;
                         }});
        // "This skill will grant +5% Warcry Effect to allies for every time a Warcry Skill was cast recently. Stacks up to
        // 6 times": the follower's own Warcries, at max stacks (ASSUMED: it casts them often enough).
        r.push_back(Rule{re(R"(^this skill will grant \+?([\d.]+)% warcry effect to allies for every time a warcry skill was cast recently\. stacks up to (\d+) times?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("WarcryEffect", ModType::Increased, std::stod(m[1].str()) * std::stod(m[2].str())));
                             return true;
                         }});
        // Eruption supports: "When the supported skill drops Comets, if Spell Burst is at max stacks, you can consume
        // Spell Burst. +100% additional Hit Damage for this wave of Comets for each stack consumed" (Fire Bombs, Torrents,
        // Currents, Area Damage). Owner, 2026-11-03: each eruption (wave) that finds Spell Burst full spends it, and the
        // part the card names takes the bonus per stack: all a wave's Comets, the Fire Bombs, the Torrents, the
        // Thunderstrike; "Area Damage" is all of it. Group: that part (SkillDps).
        r.push_back(Rule{re(R"(^when the supported skill (?:drops comets|erupts fire bombs|erupts torrents|generates currents|deals area damage), )"
                            R"(if spell burst is at max stacks, you can consume spell burst\. \+?([\d.]+)% additional hit damage for )"
                            R"((?:this wave of (comet)s|these (fire bomb)s|these (torrent)s|this (thunderstrike)|this area damage) for each stack consumed$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("WaveSpellBurst", ModType::Base, std::stod(m[1].str()));
                             for (int i = 2; i <= 5; ++i)
                                 if (m[i].matched) mod.group = m[i].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Double, Triple and Quadruple Damage (owner, 2026-11-03): "+5% chance to deal Triple Damage for Attack Skills"
        // (rolled first), "For every 1% overflown Double Damage Chance, there is a 1% chance to deal Quadruple Damage
        // instead", "+100% chance to deal Double Damage after inflicting 10 stack(s) of Deterioration. Lasts for 10s" (up
        // while the build inflicts that many in 10 s), "+4% Attack and Cast Speed when dealing Double Damage recently, up
        // to +4 stack(s)" (a stack per Double Damage hit of the last 4 s). SkillDps.
        r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to deal (double|triple) damage for (\w+) skills( when holding a two-handed weapon)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& error) {
                             const auto tag = skillTagFromString(m[3].str());
                             if (!tag) {
                                 error = "unknown skill tag '" + m[3].str() + "'";
                                 return false;
                             }
                             Mod mod = make(m[2].str() == "triple" ? "TripleDamageChance" : "DoubleDamageChance", ModType::Base,
                                            std::stod(m[1].str()));
                             mod.requiredTags = bit(*tag);
                             if (m[4].matched) mod.conditions.push_back({"holding a two-handed weapon"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to deal triple damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("TripleDamageChance", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^for every 1% overflown double damage chance, there is a 1% chance to deal quadruple damage instead$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("QuadrupleFromOverflow", ModType::Flag, 1.0));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to deal double damage after inflicting (\d+) stacks? of deterioration\. lasts for ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("DoubleDamageChance", ModType::Base, std::stod(m[1].str()));
                             mod.conditions.push_back({"", false, "deterioration stacks in " + m[3].str() + " s", std::stod(m[2].str())});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% attack and cast speed when dealing double damage recently, up to \+?(\d+) stacks?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
                                 Mod mod = make(stat, ModType::Increased, std::stod(m[1].str()));
                                 mod.per = PerStat{.var = "double damage hits recently", .per = 1.0, .maxSteps = std::stod(m[2].str())};
                                 out.push_back(std::move(mod));
                             }
                             return true;
                         }});
        // Gear that supports other skills (owner, 2026-11-03: these gain level bonuses like a socketed support; "first"
        // and "last" are the Skills tab's slot order). Lonesome: "If only 1 Ring is equipped, the Main Skill is supported
        // by a Lv. 10 Added Cold Damage". Headless Crown: "The first 2 Passive Skill slots are supported by Lv. 40 Precise:
        // Restrain" ("last 2", "All Passive Skill slots"). "Demolisher Skills are supported by Lv. 35 Quick Return".
        r.push_back(Rule{re(R"(^if only 1 ring is equipped, the main skill is supported by (?:a )?lv\. (\d+) (.+?)\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("SupportMainSkill", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             mod.conditions.push_back({"only 1 ring equipped"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(?:the )?(first (\d+)|last (\d+)|all) passive skill slots are supported by (?:a )?lv\. (\d+) (.+?)\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("SupportPassiveSlots", ModType::Base, std::stod(m[4].str()));
                             const std::string which = m[2].matched ? "first " + m[2].str() : m[3].matched ? "last " + m[3].str() : "all";
                             mod.group = which + "|" + m[5].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(\w+) skills are supported by (?:a )?lv\. (\d+) (.+?)\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& error) {
                             const auto tag = skillTagFromString(m[1].str());
                             if (!tag) {
                                 error = "unknown skill tag '" + m[1].str() + "'";
                                 return false;
                             }
                             Mod mod = make("SupportTaggedSkills", ModType::Base, std::stod(m[2].str()));
                             mod.group = m[3].str();
                             mod.requiredTags = bit(*tag);
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^(?:the |your )?main skill is supported by (?:a )?lv\. (\d+) (.+?)\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("SupportMainSkill", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Magmaskull (owner, 2026-10-28): "Affliction gains an additional effect: +29% additional Hit Fire Damage taken, up
        // to +160%": scaled by Affliction Effect up to the cap. group = "hit|<cap>" or "|<cap>".
        r.push_back(Rule{re(std::string(R"(^affliction gains an additional effect: ?\+? ?([\d.]+)% additional )") + kQual +
                            R"(damage taken, up to \+?([\d.]+)%$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                             if (!applyQualifiers(m[2].str(), mod, err)) return false;
                             const bool hit = mod.stat == "HitDamageTaken";
                             mod.stat = "AfflictionExtraTaken";
                             mod.type = ModType::Base;
                             mod.group = std::string(hit ? "hit" : "") + "|" + m[3].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Sentries (tlidb Sentry manual, owner 2026-10-30). Max Sentry Quantity is how many are up at once (Multifaceted
        // Guard's "+1 Max Sentries that can be deployed at the same time": the Chinese reads 数量上限); "Sentries that can
        // be deployed at a time" is how many one cast places (一次能够放置), which only fills them faster.
        r.push_back(Rule{re(R"(^(?:max sentry quantity \+?(\d+)|\+?(\d+) (?:to )?max sentries that can be deployed at the same time)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("MaxSentryQuantity", ModType::Base, std::stod(m[m[1].matched ? 1 : 2].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?(\d+) max stalker stacks$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("MaxStalkerStacks", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^multistrike max count chance ([\d.]+)% per speed$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("MultistrikeMaxCountChance", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^speed to attack damage share ([\d.]+)% cap ([\d.]+)%$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("MovementSpeedAttackDamageShare", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Lone Vanguard: "The supported skill can only deploy 1 Sentry(ies)".
        r.push_back(Rule{re(R"(^can only deploy (\d+) sentr(?:y|ies|y\(ies\))$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SentryLimit", ModType::Override, std::stod(m[1].str())));
                             return true;
                         }});
        // Arrow Einherjar's Advancement: "+5 buff stack upper limit for Sentries deployed by the supported skill" (the
        // card's buff, at max).
        r.push_back(Rule{re(R"(^\+?(\d+) buff stack upper limit$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SkillBuffMaxStacksBonus", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^([+-]?\d+) base projectile quantity$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BaseProjectileQuantity", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Ghost Blade Einherjar: "Sentries placed by this skill can only attack again 1 s after launching a Multistrike".
        r.push_back(Rule{re(R"(^sentries placed by this skill can only attack again ([\d.]+) ?s after launching a multistrike$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SentryMultistrikeLockout", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Iron Sentry: "Enemies within 8m Nearby Sentries receive Lv. 20 Timid Curse": a curse like a triggered one
        // (ASSUMED: the dummy stands by the Sentries).
        r.push_back(Rule{re(R"(^enemies within [\d.]+ ?m nearby sentries receive lv\. (\d+) (.+?)(?: curse)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("TriggeredSkill", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?(\d+) sentries that can be deployed at a time$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SentriesPerCast", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Co-resonance: "Cast Speed bonus and 50% of additional bonus are also applied to Spell Sentries' Cast Frequency"
        // (the attack version for Attack Sentries): like Play Safe, all the increased bonuses and that share of the
        // additional ones.
        r.push_back(Rule{re(R"(^(attack|cast) speed bonus and ([\d.]+)% of additional bonus are also applied to (?:attack|spell) sentries' cast frequency$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make(m[1].str() == "attack" ? "AttackSpeedToSentryFrequency" : "CastSpeedToSentryFrequency",
                                            ModType::Base, std::stod(m[2].str()));
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Ill Omen (the game's Help, owner 2026-10-30): an enemy cursed by Ominous gains a stack each time the Damage
        // Over Time it takes adds up to 5% of its Max Life (Elites); at 10 stacks all are consumed for True Damage equal
        // to 20% of its Max Life (SkillDps).
        // Evil Heart Armor's "Elite enemies within 15m have at least 4 stack(s) of Ill Omen".
        r.push_back(Rule{re(R"(^elite enemies within [\d.]+ ?m have at least (\d+) stacks? of ill omen$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("IllOmenMinStacks", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Black Hole's Endless Malice: "Within Black Hole, inflicts 1 stack of Ill Omen when an enemy has 8 stacks of Ill
        // Omen" (ASSUMED: the dummy stays in the Black Hole): a round skips that stack.
        r.push_back(Rule{re(R"(^within black hole, inflicts 1 stack of ill omen when an enemy has (\d+) stacks of ill omen$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("IllOmenExtraStackAt", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Reap Purification: "Ill Omen Effect is converted to: Enemies take True Damage equal to 2.5% of Max Life when
        // gaining 1 stack of Ill Omen".
        r.push_back(Rule{re(R"(^ill omen effect is converted to: enemies take true damage equal to ([\d.]+)% of max life when gaining 1 stacks? of ill omen(?:\(max active divinity: \d+\))?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("IllOmenPerStack", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Ultimate Nether King: "Ill Omen gains an additional effect: +2% additional damage taken": for each stack the
        // enemy has (the game's Help: "each stack of Ill Omen can gain additional Base Effects"). SkillDps sets the
        // average stacks, not a whole number, so the steps are thousandths of a stack.
        r.push_back(Rule{re(R"(^ill omen gains an additional effect: ?\+?([\d.]+)% additional damage taken$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()) / 1000.0);
                             mod.per = PerStat{.var = "ill omen stacks", .per = 0.001};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "Changes the initially inflicted Affliction to 100" (Magmaskull).
        r.push_back(Rule{re(R"(^changes the initially inflicted affliction to (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("AfflictionInitial", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Cataclysm: "When the supported skill deals Damage Over Time, it inflicts 8 Affliction on the enemy. Effect
        // Cooldown: 1 s" (8 per cooldown, as Affliction per second) and "Affliction grants an additional 45.5% effect to the
        // supported skill" (additional Affliction Effect).
        r.push_back(Rule{re(R"(^when the supported skill deals damage over time, it inflicts (\d+(?:\.\d+)?) affliction on the enemy\. effect cooldown: ?([\d.]+) ?s\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("AfflictionPerSecond", ModType::Base, std::stod(m[1].str()) / std::stod(m[2].str())));
                             return true;
                         }});
        // Cataclysm's card writes its even levels "+36%" and its odd ones "35.5%".
        r.push_back(Rule{re(R"(^affliction grants an additional \+?(\d+(?:\.\d+)?)% effect(?: to the supported skill)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("AfflictionEffect", ModType::Additional, std::stod(m[1].str())));
                             return true;
                         }});
        // Ishtar Chant of Conquest's letter: "+50% effect for Spell Aggression applied by the Follower". The follower gives
        // you Spell Aggression ("The Follower and allies have Spell Aggression"). ASSUMED: you have no other source.
        r.push_back(Rule{re(R"(^\+?([\d.]+)% effect for spell aggression applied by the follower$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SpellAggressionEffect", ModType::Increased, std::stod(m[1].str())));
                             return true;
                         }});
        // The follower's Lightning Beam: "5% additional Spell Damage taken by enemies (multiplies) for each time this
        // skill hits recently. Stacks up to 2 time(s)". A follower debuff with no cooldown is always up (owner): full
        // stacks unless the Config sets "follower hits recently".
        r.push_back(Rule{re(R"(^\+?([\d.]+)% additional spell damage taken by enemies (?:\(multiplies\) )?for each time this skill hits recently\. stacks up to (\d+) times?(?:\(s\))?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags = bit(SkillTag::Spell);
                             mod.per = PerStat{"follower hits recently", 1.0, std::nullopt, true, std::stod(m[2].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // True Flame (core talent): "When an enemy is Ignited, 65% of the additional bonus to Damage Over Time taken from
        // Affliction is also applied to your Fire Hit Damage" (SkillDps).
        r.push_back(Rule{re(R"(^when an enemy is ignited, ([\d.]+)% of the additional bonus to damage over time taken from affliction is also applied to your fire hit damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("AfflictionToFireHit", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Depicted Ward Ring: "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 0.2 s". The loader
        // loads a triggered curse like a slotted one (group = the skill), always up on a dummy taking damage.
        // Evil Heart Armor: "Nearby enemies within 15 m are cursed by Lv. 20 Ominous": the same, the dummy always nearby.
        // Onslaughter's Dirge: "Enemies within 15m are cursed by Lv. 25 Timid Curse while you are wielding a Two-Handed
        // weapon" (owner, 2026-11-01: the dummy is always cursed, taking a curse slot).
        r.push_back(Rule{re(R"(^(?:nearby )?enemies within [\d.]+ ?m are cursed by lv\. (\d+) (.+?)(?: curse)?(?: while (.+))?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("TriggeredSkill", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             if (m[3].matched) mod.conditions.push_back({canonicalFlag(m[3].str())});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Nether King's Divinity: "... when you or your Minions deal damage to enemies. Cooldown: 0.2 s" (the same).
        r.push_back(Rule{re(R"(^triggers lv\. (\d+) (.+?)(?: curse)? (?:upon dealing|when you or your minions deal) damage to enemies(?:\. cooldown: ?[\d.]+ ?s)?\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("TriggeredSkill", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Gear that triggers skills (owner, 2026-11-01): "+80% chance to trigger Lv. 20 Bull's Rage and Burst of Anger on
        // hit. Cooldown: 4s", "Trigger Lv. 20 Corruption Curse on hit. Cooldown: 1 s.", "Triggers Lv. 20 Fearless Warcry
        // when hitting an enemy. Interval: 8s", "Triggers Lv. 30 Secret Origin Unleash every 6s". The dummy is hit all the
        // time, so a chance on hit fires as soon as the cooldown allows. Each named skill is a TriggeredSkill (value =
        // level); TriggeredSkillInterval holds the trigger's cooldown or interval (Build.cpp).
        auto triggered = [](const std::string& names, double level, const std::string& interval, std::vector<Mod>& out,
                            const std::string& condition = "") {
            static const std::regex kAnd = re(R"( and )");
            for (std::sregex_token_iterator it(names.begin(), names.end(), kAnd, -1), end; it != end; ++it) {
                std::string name = it->str();
                if (name.ends_with(" curse")) name.erase(name.size() - 6);
                Mod mod = make("TriggeredSkill", ModType::Base, level);
                mod.group = name;
                if (!condition.empty()) mod.conditions.push_back({condition});
                out.push_back(mod);
                if (!interval.empty()) {
                    Mod every = make("TriggeredSkillInterval", ModType::Base, std::stod(interval));
                    every.group = name;
                    out.push_back(std::move(every));
                }
            }
            return true;
        };
        r.push_back(Rule{re(R"(^minions trigger lv\. (\d+) (.+)$)"),
                         [triggered](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             return triggered(m[2].str(), std::stod(m[1].str()), "", out, "has minions");
                         }});
        r.push_back(Rule{re(R"(^(?:\+?[\d.]+% chance to )?triggers? lv\. (\d+) (.+?) (?:on hit|when hitting an enemy|upon inflicting damage)(?:\. (?:cooldown|interval): ?([\d.]+) ?s)?\.?$)"),
                         [triggered](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             return triggered(m[2].str(), std::stod(m[1].str()), m[3].str(), out);
                         }});
        r.push_back(Rule{re(R"(^triggers lv\. (\d+) (.+?) every ([\d.]+) ?s$)"),
                         [triggered](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             return triggered(m[2].str(), std::stod(m[1].str()), m[3].str(), out);
                         }});
        // Boom Gloves, Frozen Sight: like the other gear triggers, their own damage is not counted (owner, 2026-11-03).
        r.push_back(Rule{re(R"(^triggers lv\. (\d+) (.+?) (?:when inflicting paralysis|if you have inflicted frostbite recently)(?:\. cooldown: ?([\d.]+) ?s)?$)"),
                         [triggered](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             return triggered(m[2].str(), std::stod(m[1].str()), m[3].str(), out);
                         }});
        // Triggered by a Mobility Skill or by moving (owner, 2026-11-03): only while the Config's "used mobility skill
        // recently" / "moved recently" is on, like other gear triggers otherwise. (The interval was rewritten to a cooldown.)
        r.push_back(Rule{re(R"(^triggers lv\. (\d+) (.+?) when using a mobility skill(?:\. cooldown: ?([\d.]+) ?s)?$)"),
                         [triggered](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             return triggered(m[2].str(), std::stod(m[1].str()), m[3].str(), out, "used mobility skill recently");
                         }});
        r.push_back(Rule{re(R"(^triggers lv\. (?:\(?)?(\d+)(?:[-–]\d+\))? (.+?) when moving(?:\. cooldown: ?([\d.]+) ?s)?$)"),
                         [triggered](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             return triggered(m[2].str(), std::stod(m[1].str()), m[3].str(), out, "moved recently");
                         }});
        r.push_back(Rule{re(R"(^when moving, triggers a lv\. (\d+) (.+?) every ([\d.]+) ?s$)"),
                         [triggered](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             return triggered(m[2].str(), std::stod(m[1].str()), m[3].str(), out, "moved recently");
                         }});
        // "Gaining Tenacity Blessing triggers Lv. 25 Scorch. Interval: 0.2 s" (Fiery Oath): the Scorch curse (owner,
        // 2026-11-03), while the build gains Tenacity Blessing (Build.cpp).
        r.push_back(Rule{re(R"(^gaining tenacity blessing triggers lv\. (\d+) (.+?)(?:\. cooldown: ?[\d.]+ ?s)?$)"),
                         [triggered](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             return triggered(m[2].str(), std::stod(m[1].str()), "", out, "gains tenacity blessing");
                         }});
        // --- The owner's rulings of 2026-11-03 (docs/review/coverage-questions.md) ---
        auto flagMod = [](const char* stat, std::vector<Mod>& out, const std::string& condition = "") {
            Mod mod = make(stat, ModType::Flag, 1.0);
            if (!condition.empty()) mod.conditions.push_back({condition});
            out.push_back(std::move(mod));
            return true;
        };
        // Moving and Mobility Skills: only with the Config's "moved recently" / "used mobility skill recently".
        r.push_back(Rule{re(std::string(R"(^if you have recently moved more than [\d.]+ ?m, )") + kNum +
                            R"(% additional damage dealt by mobility skills$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags = bit(SkillTag::Mobility);
                             mod.conditions.push_back({"moved recently"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(std::string("^") + kNum + R"(% attack horizontal projectile speed and )" + kNum +
                            R"(% additional attack horizontal projectile damage within [\d.]+ ?s after using a mobility skill$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             const TagMask tags = bit(SkillTag::Attack) | bit(SkillTag::Horizontal) | bit(SkillTag::Projectile);
                             Mod speed = make("ProjectileSpeed", ModType::Increased, std::stod(m[1].str()));
                             Mod damage = make("Damage", ModType::Additional, std::stod(m[2].str()));
                             for (Mod* mod : {&speed, &damage}) {
                                 mod->requiredTags = tags;
                                 mod->conditions.push_back({"used mobility skill recently"});
                             }
                             out.push_back(std::move(speed));
                             out.push_back(std::move(damage));
                             return true;
                         }});
        // "Every 1m moved adds +20% damage to the next auto used supported skill, up to +65%": at its cap while the
        // player moves (a Mobility Skill covers the distance, owner), for a triggered cast.
        r.push_back(Rule{re(std::string(R"(^every [\d.]+ ?m moved adds )") + kNum + R"(% damage to the next auto used supported skill, up to )" +
                            kNum + R"(% ?\..*$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Increased, std::stod(m[2].str()));
                             mod.conditions.push_back({"moved recently"});
                             mod.conditions.push_back({"skill triggered"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Returning Projectiles that "hit the enemies on their path again" (owner, 2026-11-03): each landing projectile
        // comes back as a new projectile and hits the dummy again, the returning ones with their own Shotgun falloff
        // (SkillDps); "Returning Projectile Damage" scales only those hits.
        r.push_back(Rule{re(R"(^(?:normal projectiles will return after reaching their max range and will hit enemies on their path again|)"
                            R"(after reaching their max range, projectiles will return and travel an additional [\d.]+% of that distance, hitting the enemies on their path again|)"
                            // Firebird's card. Any return means the projectiles hit again (owner, 2026-11-03).
                            R"(projectiles fired by this skill will return after reaching their max range)$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("ReturningProjectiles", out); }});
        // "14% chance for Attack Horizontal Projectiles to return" (the Nether King): that share of them hit again (owner,
        // 2026-11-03: a return chance means the projectiles return).
        r.push_back(Rule{re(std::string("^") + kNum + R"(% chance for attack horizontal projectiles to return$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("ReturnChance", ModType::Base, std::stod(m[1].str()));
                             mod.requiredTags = bit(SkillTag::Attack) | bit(SkillTag::Horizontal) | bit(SkillTag::Projectile);
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(std::string("^") + kNum + R"(% additional returning projectile damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ReturningProjectileDamage", ModType::Additional, std::stod(m[1].str())));
                             return true;
                         }});
        // Beams (owner, 2026-11-03): one beam hits the dummy; "+N Beams" counts only through lines that read it.
        r.push_back(Rule{re(std::string("^") + kNum + R"( (?:additional )?beams(?: for the supported beam skill)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("Beams", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Destructive Light Cannon: "For every 1 Beam(s), this skill 21.5% additional damage". ASSUMED: it counts the
        // "+N Beams" bonuses (its own beams are not affected by bonuses).
        r.push_back(Rule{re(std::string(R"(^for every (\d+) beams?(?:\(s\))?, this skill )") + kNum + R"(% additional damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
                             mod.per = PerStat{"additional beams", std::stod(m[1].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Synthetic Troops (owner, 2026-11-03): more of them adds to the Module's "summons up to N" (Build.cpp).
        r.push_back(Rule{re(std::string("^(?:") + kNum + R"( to max summonable synthetic troops|max synthetic troop quantity )" + kNum + ")$"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("MaxSyntheticTroops", ModType::Base, std::stod(m[1].matched ? m[1].str() : m[2].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^the number of max synthetic troops in map is fixed at (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SyntheticTroopsFixed", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Mechanical Modification: "Halve the max number of Synthetic Troop Minions that can be summoned by you, rounding
        // up to at least 1. This effect will take effect once" (Build.cpp halves the troop count).
        r.push_back(Rule{re(R"(^halve the max number of synthetic troop minions that can be summoned by you\b.*$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("HalveSyntheticTroops", ModType::Flag, 1.0));
                             return true;
                         }});
        // Command (tlidb Synthetic Troop manual; owner, 2026-11-03: worked out from its sources, Build.cpp). Gains a second
        // and the cap ("-20 Max Command"). Maniacal Army: "Whenever a Minion summoned by the supported skill deals damage,
        // gains 15 Command per second for 5 s. Interval: 1 s": the troops always hit the dummy, so ASSUMED one 15 a second,
        // refreshed (not five overlapping ones).
        r.push_back(Rule{re(std::string("^") + kNum + R"( command per second$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("CommandPerSecond", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^whenever a minion summoned by the supported skill deals damage, gains ([\d.]+) command per second for [\d.]+ ?s\.?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("CommandPerSecond", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // "Gains 8 Command every second for 3 s when Minions land a Critical Strike": the troops land crits all the time,
        // so ASSUMED a steady 8 a second, as Maniacal Army. "Gains 19.5 Command" (Dark Gate's Euphoria) is a burst once
        // per its cooldown (owner, 2026-11-03; Build.cpp reads the Euphoria).
        r.push_back(Rule{re(R"(^gains ([\d.]+) command every second for [\d.]+ ?s when minions land a critical strike$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("CommandPerSecond", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^gains ([\d.]+) command$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("CommandBurst", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Activation Media that trigger the skill every few seconds ("Triggers the supported skill on the closest enemy within
        // 20m every 0.5s", Rhythm): read for Synthetic Troop skills, whose troops it resummons (SkillDps); "Synthetic Troop
        // Minions summoned at a time +1" (Rally) resummons more at once (owner, 2026-11-03).
        r.push_back(Rule{re(R"(^triggers the supported skill (?:on the closest enemy within [\d.]+ ?m )?every ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("TriggerEvery", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Moto's Order Calling: "The cooldown of Modularization Skills is reduced to 0.1s" (the Modules' 4 s, owner
        // 2026-11-04).
        r.push_back(Rule{re(R"(^the cooldown of modularization skills is reduced to ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ModuleCooldownSet", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Moto's Overload (owner, 2026-11-04; SkillDps "Synthetic Troops"): a buff on Minions, 4 s at base.
        auto addBase = [](const char* stat, ModType type, int group) {
            return [stat, type, group](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                out.push_back(make(stat, type, std::stod(m[group].str())));
                return true;
            };
        };
        r.push_back(Rule{re(R"(^within ([\d.]+) ?s after a summon skill is cast, all your minions will gain overload\. cooldown: ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("OverloadOnSummon", ModType::Base, std::stod(m[2].str())));
                             out.push_back(make("OverloadWindow", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^overload grants \+?([\d.]+)% additional damage$)"), addBase("OverloadGrantsDamage", ModType::Base, 1)});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% additional damage when minions have overload(?: and are not at low life)?$)"),
                         addBase("OverloadDamage", ModType::Additional, 1)});
        r.push_back(Rule{re(R"(^minions \+?([\d.]+)% attack and cast speed when they have overload$)"),
                         addBase("OverloadSpeed", ModType::Increased, 1)});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% additional overload effect when a minion gains overload for the first time$)"),
                         addBase("OverloadFirstEffect", ModType::Additional, 1)});
        r.push_back(Rule{re(R"(^gains overload for ([\d.]+) ?s after a synthetic troop minion is spawned$)"),
                         addBase("OverloadOnSpawn", ModType::Base, 1)});
        r.push_back(Rule{re(R"(^synthetic troop minions will be defeated ([\d.]+) ?s after spawning$)"),
                         addBase("TroopLifetime", ModType::Base, 1)});
        // Spirit Magi (owner, 2026-11-04: as Synthetic Troops; Build.cpp loadMagus). Their damage, the Enhanced chance, and
        // the Stage lines of Harvest Time. "Prepare the Empower Skill every 5 s" stays out until ruled.
        auto magusMod = [](const char* stat, ModType type, int stage, std::optional<std::string> per) {
            return [=](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                Mod mod = make(stat, type, std::stod(m[1].str()));
                mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                if (stage > 0) {
                    Condition c;
                    c.var = "spirit magus stage";
                    c.atLeast = stage;
                    mod.conditions.push_back(c);
                }
                if (per) mod.per = PerStat{*per, 1.0};
                out.push_back(mod);
                return true;
            };
        };
        r.push_back(Rule{re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional spirit magus skill damage$)"), magusMod("Damage", ModType::Additional, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional spirit magi damage for every spirit magus you have$)"),
                         magusMod("Damage", ModType::Additional, 0, "spirit magi")});
        r.push_back(Rule{re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% chance for spirit magi to use an enhanced skill$)"), magusMod("EnhancedSkillChance", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^when minions summoned by the supported skill are at stage 2 or higher, \+?\(?(?:[\d.]+–)?([\d.]+)\)?% chance to use an enhanced skill$)"),
                         magusMod("EnhancedSkillChance", ModType::Base, 2, std::nullopt)});
        r.push_back(Rule{re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional damage for every 1 points? of growth minions summoned by the supported skill have$)"),
                         magusMod("Damage", ModType::Additional, 0, "spirit magus growth")});
        r.push_back(Rule{re(R"(^when minions summoned by the supported skill are at stage 3 or higher and empowered, \+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional damage for them$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("MagusEmpoweredDamage", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?(\d+) to max summonable minions(?: for the supported skill| for)?$)"), addBase("MaxSummonableMinions", ModType::Base, 1)});
        // "You can only deal Cold Damage" (Extreme Coldness), "Only Fire Damage can be dealt" (Scorching Tempo): damage of any
        // other type is lost after conversion (owner's rule of 2026-11-03: a restriction removes what it names).
        r.push_back(Rule{re(R"(^(?:you can only deal|only) (fire|cold|lightning|physical|erosion) damage(?: can be dealt)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("OnlyDealDamage", ModType::Flag, 1.0);
                             mod.group = m[1].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Cage (Iced Drinker's Cage's hover card): +14% additional Cold Damage (multiplies), up to 4 stacks for 5 s, a stack a
        // second at most while Frostbite is inflicted: ASSUMED at max on the dummy, like other buffs.
        r.push_back(Rule{re(R"(^gains \d+ stacks?(?:\(s\))? of cage when inflicting frostbite(?:\. cooldown: ?[\d.]+ ?s)?$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, (std::pow(1.14, 4.0) - 1.0) * 100.0);
                             mod.damageTypes = bit(DamageType::Cold);
                             mod.conditions.push_back({"frostbitten"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Flying Bird: only with the Config's "moved recently" (owner, 2026-11-03).
        r.push_back(Rule{re(R"(^if you have recently moved more than [\d.]+ ?m, \+?([\d.]+)% additional mobility damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags |= bit(SkillTag::Mobility);
                             mod.conditions.push_back({"moved recently"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Varagon's Lament, against the dummy's Frostbite Rating; Broken Dream, while Biting Cold is on it (SkillDps).
        r.push_back(Rule{re(R"(^inflicts cold infiltration when dealing damage to enemies with a frostbite rating of (\d+) or above$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("InflictColdInfiltration", ModType::Flag, 1.0);
                             mod.conditions.push_back({"", false, "frostbite rating", std::stod(m[1].str())});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^inflicts cold infiltration on enemies cursed by biting cold$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("InflictColdInfiltration", ModType::Flag, 1.0);
                             mod.conditions.push_back({"cursed by biting cold"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Growth (owner, 2026-11-04): every Magus starts at 100, items and Empower Skills add to it (Build.cpp loadMagus).
        // Troublemaker's Mini and Big Tough Guy: the Growth counts; Physique and immunity deal no damage.
        r.push_back(Rule{re(R"(^all spirit magi \+?(\d+) initial growth, [+-]\d+% physique, and gain immunity to damage while reconjuring$)"),
                         magusMod("MagusGrowth", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)? initial growth for spirit magi$)"), magusMod("MagusGrowth", ModType::Base, 0, std::nullopt)});
        // Iris's Growing Breeze (owner, 2026-11-04; SkillDps works out the share of uses with Nourishment).
        r.push_back(Rule{re(R"(^grant (\d+) additional stack of nourishment to all spirit magi when casting a trait skill$)"), magusMod("NourishmentGain", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^when a spirit magus casts a skill, \+?([\d.]+)% chance for it to lose 1 stack of nourishment$)"), magusMod("NourishmentLoss", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^for every stack of nourishment a spirit magus has, when it uses a skill, \+?([\d.]+)% chance for it to lose a stack of nourishment$)"),
                         magusMod("NourishmentLossPerStack", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^([\d.]+)% of your empower skill effect bonus is also applied to spirit magi's nourishment$)"), magusMod("NourishmentEmpowerShare", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^([\d.]+)% of the bonus applied to origin of spirit magus is also applied to spirit magi's nourishment$)"), magusMod("NourishmentOriginShare", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^after gaining a total of (10) stacks of nourishment, spirit magi enter full bloom for [\d.]+ ?s$)"), magusMod("FullBloom", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% spirit magus ultimate cooldown recovery speed$)"), magusMod("UltimateCooldownRecovery", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^\+(\d+) to max spirit magi in map$)"), magusMod("MaxSpiritMagi", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^max summonable spirit magi of spirit magus skills \+(\d+)$)"), magusMod("MagusSummonable", ModType::Base, 0, std::nullopt)});
        r.push_back(Rule{re(R"(^the chance for spirit magi to use an enhanced skill is fixed at (0)%$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("EnhancedChanceZero", ModType::Base, 1.0);
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^spirit magi do not lose nourishment when casting non-ultimates but do not gain nourishment bonuses$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("NoNourishmentBonus", ModType::Base, 1.0);
                             mod.requiredTags |= bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             out.push_back(mod);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^for every 1% fire, cold, lightning resistance, or erosion resistance, or every (\d+) armor, \+1% chance for the corresponding spirit magi to use an enhanced skill, up to \+(\d+)%$)"),
                         [magusMod](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             if (!magusMod("WorldWithinArmor", ModType::Base, 0, std::nullopt)(m, out, err)) return false;
                             Mod cap = out.back();
                             cap.stat = "WorldWithinCap";
                             cap.value = std::stod(m[2].str());
                             out.push_back(cap);
                             return true;
                         }});
        r.push_back(Rule{re(R"(^if you have recently moved more than \(?(?:[\d.]+–)?[\d.]+\)? ?m, spirit magi \+?\(?(?:[\d.]+–)?([\d.]+)\)? initial growth$)"),
                         [magusMod](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                             if (!magusMod("MagusGrowth", ModType::Base, 0, std::nullopt)(m, out, err)) return false;
                             out.back().conditions.push_back({"moved recently"});
                             return true;
                         }});
        // "For every 20 Growth a Spirit Magus has, it deals +1% additional damage, up to +10% additional damage"; "For
        // every 100 Growth ..., it deals +18% additional damage and -3% additional Attack and Cast Speed".
        r.push_back(Rule{re(R"(^for every (\d+) growth a spirit magus has, it deals \+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional damage)"
                            R"((?:, up to \+?([\d.]+)% additional damage| and ([+-]?[\d.]+)% additional attack and cast speed)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             const TagMask tags = bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
                             PerStat per{"spirit magus growth", std::stod(m[1].str())};
                             if (m[3].matched) per.limit = std::stod(m[3].str());
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
                             mod.requiredTags |= tags;
                             mod.per = per;
                             out.push_back(mod);
                             if (m[4].matched) {
                                 Mod speed = make("Speed", ModType::Additional, std::stod(m[4].str()));
                                 speed.requiredTags |= tags;
                                 speed.per = PerStat{"spirit magus growth", std::stod(m[1].str())};
                                 out.push_back(speed);
                             }
                             return true;
                         }});
        // Moto1_Test's minion lines (owner, 2026-11-04), read in SkillDps "Synthetic Troops". Each is the minions' (Minion
        // tag). Machine Army: "For each Minion on the field, all Minions +4.4% additional damage" (its troops; its
        // "Stacks up to 7" never binds at the map's 6).
        auto minionDamage = [](std::optional<std::string> var) {
            return [var](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                mod.requiredTags |= bit(SkillTag::Minion);
                if (var) mod.per = PerStat{*var, 1.0};
                out.push_back(mod);
                return true;
            };
        };
        r.push_back(Rule{re(R"(^for each minion on the field, all minions \+?([\d.]+)% additional damage\.?$)"),
                         minionDamage("minions on the field")});
        // Reflection: "Minions +6% additional damage for each type of Aura they are affected by" (the auras affecting
        // them, owner 2026-11-04; ASSUMED: yours, Config "auras").
        r.push_back(Rule{re(R"(^minions \+?([\d.]+)% additional damage for each type of aura they are affected by$)"),
                         minionDamage("auras")});
        // Steel Vanguard: "Minions deal 8% additional damage to Life" (ASSUMED: the dummy has no Energy Shield).
        r.push_back(Rule{re(R"(^minions deal \+?([\d.]+)% additional damage to life$)"), minionDamage(std::nullopt)});
        // Summon Spider Tank: "+3% additional Spider Tank Damage for every Spider Tank summoned by this skill".
        r.push_back(Rule{re(R"(^\+?([\d.]+)% additional ([a-z ]+) damage for every \2 summoned by this skill$)"),
                         minionDamage("troops summoned")});
        // Mechanical Throne, Winter Darer: "+20% Minion Attack and Cast Speed for 4 s when your Synthetic Troops deal
        // Double Damage": up for its share of the time (SkillDps).
        r.push_back(Rule{re(R"(^\+?([\d.]+)% minion attack and cast speed for ([\d.]+) ?s when your synthetic troops?(?: minions)? deal double damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("SpeedOnTroopDoubleDamage", ModType::Increased, std::stod(m[1].str()));
                             mod.castBuffSeconds = std::stod(m[2].str());
                             out.push_back(mod);
                             return true;
                         }});
        // Radiation Field: "+10% additional Attack and Cast Speed when you or your Minions are affected by an Aura".
        r.push_back(Rule{re(R"(^\+?([\d.]+)% additional attack and cast speed when you or your minions are affected by an aura$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
                                 Mod mod = make(stat, ModType::Additional, std::stod(m[1].str()));
                                 mod.conditions.push_back({"", false, "auras", 1.0});
                                 out.push_back(mod);
                             }
                             return true;
                         }});
        r.push_back(Rule{re(std::string(R"(^synthetic troop minions summoned at a time )") + kNum + "$"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("TroopsSummonedAtATime", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(std::string("^") + kNum + R"( max command$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("MaxCommand", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Blur sources (owner, 2026-11-03): a Terra Skill's cast with a Terra skill in the build; Reaping when the build
        // reaps; moving with the Config's "moved recently".
        r.push_back(Rule{re(R"(^\+?[\d.]+% chance to gain blur when casting a terra skill$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("BlurSource", out, "has terra skill"); }});
        r.push_back(Rule{re(R"(^\+?[\d.]+% chance to gain blur when reaping$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("BlurSourceReaping", out); }});
        r.push_back(Rule{re(R"(^gains [\d.]+ points? of blur rating for every [\d.]+ ?m of movement$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("BlurSource", out, "moved recently"); }});
        // "When Focus Skills are equipped in the Passive Skill Slot: -70% additional Focus Skill Damage, +70% Focus Buff
        // Effect" (and the Active Skill Slot form): while a Focus skill sits in that kind of slot (Build.cpp).
        r.push_back(Rule{re(R"(^when focus skills are equipped in the (passive|active) skill slot: ([+-]?[\d.]+)% additional focus skill damage, ([+-]?[\d.]+)% focus buff effect$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             const std::string slot = "focus skill in " + m[1].str() + " slot";
                             Mod damage = make("Damage", ModType::Additional, std::stod(m[2].str()));
                             damage.requiredTags = bit(SkillTag::Focus);
                             Mod effect = make("FocusEffect", ModType::Increased, std::stod(m[3].str()));
                             for (Mod* mod : {&damage, &effect}) mod->conditions.push_back({slot});
                             out.push_back(std::move(damage));
                             out.push_back(std::move(effect));
                             return true;
                         }});
        // Focus skills, set 2 (owner, 2026-11-03). "+30 Focus Pts required to trigger the supported skill": what a strike
        // spends (SkillDps).
        r.push_back(Rule{re(R"(^([+-]?[\d.]+) focus pts required to trigger(?: the supported skill)?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("FocusPtsRequired", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // "+40% additional Thunder Focus Damage": that Focus skill's strikes (and its Precise form's).
        r.push_back(Rule{re(R"(^([+-]?[\d.]+)% additional (acuteness|corrosion|ice|thunder|flame) focus damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             std::string name = m[2].str();
                             name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                             for (const std::string& skill : {name + " Focus", "Precise: " + name + " Focus"}) {
                                 Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                                 mod.skillScope = skill;
                                 out.push_back(std::move(mod));
                             }
                             return true;
                         }});
        // Mortal's Reverie: Transcendence for 4 s per N Focus Pts one skill spends; its "while Transcendence is active"
        // lines and the extra trigger chance (SkillDps works out the uptime per Focus skill).
        r.push_back(Rule{re(R"(^for every ([\d.]+) focus pts of the same skill consumed, gain transcendence for ([\d.]+) ?s$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("TranscendencePer", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% additional focus speed and \+?[\d.]+% focus skill area while transcendence is active$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("FocusSpeed", ModType::Additional, std::stod(m[1].str()));
                             mod.conditions.push_back({"transcendence"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^\+?([\d.]+)% additional damage for focus skills while transcendence is active$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.requiredTags = bit(SkillTag::Focus);
                             mod.conditions.push_back({"transcendence"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^in transcendence, when a focus skill is triggered, there is a ([\d.]+)% chance to trigger it an additional time\. )"
                            R"(([\d.]+)% of the focus speed bonus is also applied to the additional trigger chance$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("TranscendenceRetrigger", ModType::Base, std::stod(m[1].str()));
                             mod.group = m[2].str();
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "For every 100 Focus Pts gained by the supported skill recently, +3.3% additional damage. Stacks up to 20 times"
        // (its Pts of the last 4 s) and "For every 10 Focus Pts consumed by the supported skill, +4% additional damage"
        // (what one strike spends): vars SkillDps sets for the strike.
        r.push_back(Rule{re(R"(^for every ([\d.]+) focus pts gained(?: by the supported skill)? recently, \+ ?([\d.]+)% additional damage\.? stacks up to (\d+) times?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
                             mod.per = PerStat{.var = "focus pts gained recently", .per = std::stod(m[1].str()),
                                               .maxSteps = std::stod(m[3].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^for every ([\d.]+) focus pts consumed(?: by the supported skill)?, \+?([\d.]+)% additional damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
                             mod.per = PerStat{.var = "focus pts consumed", .per = std::stod(m[1].str())};
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Flame Focus: Flint: Melting Strike in place of the explosion, set off by other skills' hits (Build.cpp).
        r.push_back(Rule{re(R"(^(?:the supported skill )?no longer causes explosions, but will cast melting strike on enemies instead$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("MeltingStrike", out); }});
        r.push_back(Rule{re(R"(^when the supported skill's focus pts reach 100 ?, other skills consume 100 focus pts on hit and trigger the supported skill$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("FocusOnHit", out); }});
        // tlidb runs the two together with a literal backslash-n on the support's card.
        r.push_back(Rule{re(R"(^(?:the supported skill )?no longer causes explosions, but will cast melting strike on enemies instead\\n)"
                            R"(when the supported skill's focus pts reach 100 ?, other skills consume 100 focus pts on hit and trigger the supported skill$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             return flagMod("MeltingStrike", out) && flagMod("FocusOnHit", out);
                         }});
        // Lich's Stab In The Back: a Main Skill cast while Blur is active spends it for its bonus. How many casts get it
        // depends on how Blur comes back (owner, 2026-11-03; SkillDps).
        r.push_back(Rule{re(R"(^while blur is active, loses blur after casting a main skill, and \+?([\d.]+)% additional damage for that cast$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("StabInTheBack", ModType::Base, std::stod(m[1].str()));
                             mod.requiredTags = bit(SkillTag::Main);
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "Weaken Nearby enemies when Blur is removed": Blur ends or is refreshed every cycle, so the dummy is Weakened
        // while the build has Blur (SkillDps).
        r.push_back(Rule{re(R"(^weaken nearby enemies when blur is removed$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("WeakenOnBlurEnd", out); }});
        // Folklore of Locking Fingers: lines for one ring slot (Build.cpp keeps them only in that slot).
        r.push_back(Rule{re(R"(^grants ([\d.]+) blur rating per second$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BlurRatingPerSecond", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^grants blur ([\d.]+) ?s after losing blur$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BlurRegainAfterLoss", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Fervor Rating gains (owner, 2026-11-03): a Fervor source for a build that has none; at max Fervor they add
        // nothing more, and losing it while the skill is unused never happens on the dummy.
        r.push_back(Rule{re(R"(^gains [\d.]+ (?:points? of )?fervor rating (?:on a critical strike|for non-critical strikes|on critical strikes?)$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("FervorSource", out); }});
        r.push_back(Rule{re(R"(^this unit and nearby allies gain fervor for [\d.]+ ?s when this skill launches a steep strike$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("FervorSource", out); }});
        // "The supported skill +5% additional damage every 0.2 s when you have at least 50 Fervor Rating, stacking up to
        // 10 time(s)": full stacks while the rating holds.
        r.push_back(Rule{re(std::string("^(?:the supported skill )?") + kNum +
                            R"(% additional damage every [\d.]+ ?s when you have at least (\d+) fervor rating, stacking up to (\d+) times?(?:\(s\))?$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()) * std::stod(m[3].str()));
                             mod.conditions.push_back({"", false, "fervor rating", std::stod(m[2].str())});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "While having 100 Fervor Rating, +8% additional damage for the supported skill every time it is used. Stacks
        // up to 6 time(s). The damage bonus is lost when Fervor Rating is lower than 50": full stacks at 100.
        r.push_back(Rule{re(std::string(R"(^while having (\d+) fervor rating, )") + kNum +
                            R"(% additional damage (?:for the supported skill )?every time it is used\. stacks up to (\d+) times?(?:\(s\))?\..*$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()) * std::stod(m[3].str()));
                             mod.conditions.push_back({"", false, "fervor rating", std::stod(m[1].str())});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Shadowdancer: "+2% additional damage of a skill for every 7 points of Fervor Rating when the skill is triggered".
        r.push_back(Rule{re(std::string("^") + kNum +
                            R"(% additional damage of a skill for every (\d+) points? of fervor rating when the skill is triggered$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                             mod.per = PerStat{"fervor rating", std::stod(m[2].str())};
                             mod.conditions.push_back({"skill triggered"});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // Focused Slash: Fervor: "The supported skill's Steep Strike consumes 5 Fervor Rating to make the skill deal +65%
        // additional damage". ASSUMED: the rating stays at its max (the Fervor source refills it).
        r.push_back(Rule{re(std::string(R"(^the supported skill's steep strike consumes [\d.]+ fervor rating to make the skill deal )") +
                            kNum + R"(% additional damage$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("SteepStrikeDamage", ModType::Additional, std::stod(m[1].str())));
                             return true;
                         }});
        // A follower's "+20% Fervor Effect for nearby allies for 4s when casting the supported skill": you are its ally.
        // ASSUMED: always up (the follower keeps casting).
        r.push_back(Rule{re(std::string("^") + kNum + R"(% fervor effect for nearby allies for [\d.]+ ?s when casting the supported skill$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("FervorEffect", ModType::Increased, std::stod(m[1].str())));
                             return true;
                         }});
        // Scorch in place of Ignite (owner, 2026-11-03): it counts as Ignite for everything and also lowers the enemy's
        // resistances by 20% (SkillDps).
        r.push_back(Rule{re(R"(^(?:inflicts scorch instead of ignite|the ignite inflicted is replaced with scorch)$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("ScorchIgnite", out); }});
        r.push_back(Rule{re(R"(^the inflicted ignite is replaced with scorch while having at least (\d+) stacks?(?:\(s\))? of tenacity blessing.*$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("ScorchIgnite", ModType::Flag, 1.0);
                             mod.conditions.push_back({"", false, "tenacity blessing", std::stod(m[1].str())});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        // "Fixed at" sets the base value; bonuses still scale it (owner, 2026-11-03: Demons' Touch, Death's Touch).
        r.push_back(Rule{re(R"(^the critical strike rating is fixed at (\d+) for the weapon$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("WeaponFixedCritRating", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^weapon attack speed is fixed at ([\d.]+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("WeaponFixedAttackSpeed", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // "Projectile Quantity is fixed at 1": that many; Projectile Quantity bonuses add none (owner, 2026-11-03).
        r.push_back(Rule{re(R"(^(?:the )?projectile quantity (?:of the supported skill )?is fixed at (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("BaseProjectilesFixed", ModType::Base, std::stod(m[1].str())));
                             return true;
                         }});
        // Restrictions (owner, 2026-11-03): each removes what it names.
        r.push_back(Rule{re(R"(^unable to inflict ignite, numbed, wilt,? and trauma$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             for (const char* f : {"CannotInflictIgnite", "CannotInflictNumbed", "CannotInflictWilt", "CannotInflictTrauma"})
                                 flagMod(f, out);
                             return true;
                         }});
        r.push_back(Rule{re(std::string(R"(^the base main stat no longer additionally increases damage\. )") + kNum +
                            R"(% additional (strength|dexterity|intelligence) and (strength|dexterity|intelligence)$)"),
                         [flagMod](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             flagMod("NoMainStatDamage", out);
                             for (int i : {2, 3}) out.push_back(make(capitalised(m[i].str()), ModType::Additional, std::stod(m[1].str())));
                             return true;
                         }});
        // Dragon Breath Armor: "You cannot deal Fire Damage unless you are Ignited"; its "You always receive Ignite Damage
        // when there are enemies nearby" Ignites you on the dummy (Build.cpp sets "you are ignited").
        r.push_back(Rule{re(R"(^you cannot deal fire damage unless you are ignited$)"),
                         [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                             Mod mod = make("Damage", ModType::Additional, -100.0);
                             mod.damageTypes = bit(DamageType::Fire);
                             mod.conditions.push_back({"you are ignited", true});
                             out.push_back(std::move(mod));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^you always receive \+?[\d.]+ ignite damage when there are enemies nearby$)"),
                         [flagMod](const std::smatch&, std::vector<Mod>& out, std::string&) { return flagMod("SelfIgnited", out); }});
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
        // Precise: Cruelty's stacks at max (rewritten in preprocess): one additional Aura Effect multiplier.
        r.push_back(Rule{re(R"(^aura buff stacks ([\d.]+) (\d+)$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("AuraEffect", ModType::Additional, std::stod(m[1].str()) * std::stod(m[2].str())));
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
        // Bottle"; its Ingredients are kept with that skill in the build.
        r.push_back(Rule{re(R"(^obtain a basic scent bottle,.* the (second|third) active skill slot is treated as the basic scent bottle$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("ScentBottleSlot", ModType::Base, m[1].str() == "second" ? 2.0 : 3.0));
                             return true;
                         }});
        r.push_back(Rule{re(R"(^elixir skills from (?:basic|any) scent bottle can be equipped with \d+ (?:additional )?ingredients?.*$)"),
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
                 // Entangled Pain: the enemy's Damage Over Time taken (the player's own is IncomingDotDamage).
                 std::pair{R"(^cursed enemies [+-]?[\d.]+% additional damage over time taken\.?$)",
                           "enemy Damage Over Time taken is not modelled yet"},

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
        // "Inflicts 2 additional stack(s) of Numbed": faster to max stacks, where the dummy is assumed to sit already
        // (owner), so no DPS effect unless the Config sets fewer "numbed stacks".
        r.push_back(Rule{re(std::string("^inflicts ") + kNum + R"( additional stacks? of numbed$)"),
                         [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             out.push_back(make("NumbedExtraStacks", ModType::Base, std::stod(m[1].str())));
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
        return r;
    }();
    return kRules;
}

bool tryFixed(const std::string& s, ParseResult& result, const std::string& source) {
    auto it = flagLines().find(s);
    if (it == flagLines().end()) return false;
    Mod mod = make(it->second, ModType::Flag, 1.0);
    mod.source = source;
    if (s.ends_with(" to ignited enemies")) mod.conditions.push_back(Condition{"ignited"});
    result.mods.push_back(std::move(mod));
    result.ok = true;
    return true;
}

} // namespace

std::string canonicalVar(std::string v) {
    v = trim(normalizeText(v));
    if (v.size() > 6 && v.compare(v.size() - 6, 6, " owned") == 0) v.resize(v.size() - 6);
    // Precise: Safety in Numbers: "for each ally affected by the supported skill" (Build.cpp counts minions and the
    // follower).
    if (v.starts_with("ally affected") || v.starts_with("allies affected")) return "allies affected";
    // Prophet's Dirge: "for each damage type among Physical/Elemental/Erosion dealt recently" (SkillDps counts them).
    if (v == "damage type among physical/elemental/erosion dealt recently") return "damage types dealt";
    // Enemies around or affected right now ("for each enemy affected", "for each enemy within 8 m", "for every enemy in
    // Proximity"): an Elite counts as 5 (owner), set in SkillDps. Defeats, enemies with an ailment and the like are not
    // this count.
    static const std::regex kEnemyCount = re(
        R"(^enem(?:y|ies) (?:affected(?: by (?:warcry|this skill|the skill))?|the skill affects|affected by this skill|)"
        R"(within [\d.]+ ?m(?: nearby)?|in the area of effect|hit(?: with this skill| by .+)?|in the holy domain|)"
        R"(inside realm of mercury|nearby|in proximity|inside the nether terra's central area)$)");
    // Warcry counts the dummy (5) plus "+N to the minimum number of enemies affected by Warcry" (owner, 2026-10-30).
    if (v == "enemy affected by warcry" || v == "enemies affected by warcry") return "enemies affected by warcry";
    // Divineshot's Heat Up (SkillDps sets the stacks in each pass of its cycle).
    if (v == "stack of heat up" || v == "stacks of heat up") return "heat up stacks";
    // Rehan's Rage (SkillDps sets it in each part of the Berserk cycle): "for every 1 Rage you have", "every 5 points of Rage".
    if (v == "rage" || v == "rage you have" || v == "points of rage" || v == "points of rage you have") return "rage";
    // "For every stack of Max Spell Burst" (SkillDps reads Max Spell Burst).
    if (v == "stack of max spell burst" || v == "stacks of max spell burst") return "max spell burst";
    // Sentries (SkillDps): the ones up, the Max Sentry Quantity bonus, and how many one cast places.
    // Forking Thunder (SkillDps): "for each Projectile generated by this skill recently", "for each remaining fork".
    if (contains(v, "projectile generated by this skill recently") || contains(v, "projectiles generated by this skill recently"))
        return "projectiles generated recently";
    if (v == "remaining fork" || v == "remaining forks") return "remaining forks";
    if (v == "total max sentry quantity") return "max sentry quantity";
    if (contains(v, "max sentry quantity")) return "max sentry quantity bonus";
    if (contains(v, "deployable sentry quantity")) return "sentries per cast";
    static const std::regex kSentries =
        re(R"(^(?:\d+ )?(?:nearby )?sentr(?:y|ies|y\(ies\))(?: within [\d.]+ ?m| deployed by this skill| placed by this skill)?$)");
    if (std::regex_match(v, kSentries)) return "sentries";
    if (v == "nearby" || v == "enemies nearby" || v == "enemy nearby") return "enemies nearby";
    // "Recently" counts from the build's own rates (owner, 2026-11-01): Mobility Skills (SkillDps), Warcries (Build.cpp),
    // the supported skill's hits (SkillDps).
    if (v == "mobility skill cast recently" || v == "mobility skills cast recently") return "mobility skills cast recently";
    if (v == "warcry cast recently" || v == "warcries cast recently") return "warcries cast recently";
    if (v == "hit by the supported skill recently") return "hits recently";
    // A follower's Steep Strikes and Sweep Slashes (its editor counts them, owner 2026-11-01).
    if (v == "follower steep strike recently") return "follower steep strikes recently";
    if (v == "follower sweep slash recently") return "follower sweep slashes recently";
    // Omni-Elixir Notes: "for every Elixir Skill cast recently" (SkillDps counts the casts of the last 4 s).
    if (v == "elixir skill cast recently" || v == "elixir skills cast recently") return "elixir skills cast recently";
    if (v == "in proximity" || v == "enemies in proximity" || v == "enemy in proximity") return "enemies in proximity";
    if (std::regex_match(v, kEnemyCount)) return "enemy count";
    // Channelling: "for every +1 additional Max Channeled Stack(s)", "for every channeled stack", "for every 1 s spent
    // channeling".
    if (contains(v, "additional max channeled stack")) return "additional max channeled stacks";
    // "for every 1 excess stack of Min Channeled Stacks", "at least 3 excess stack(s) of Min Channeled Stacks".
    if (contains(v, "excess stack") && contains(v, "min channeled stack")) return "excess min channeled stacks";
    // Defences worked out by Defence.cpp: "for every 100 Max Mana", "for every 1000 Max Mana you have".
    for (const char* stat : {"max life", "max mana", "max energy shield"})
        if (v == stat || v == std::string(stat) + " you have") return stat;
    // Scorching Beam: Shockwave: "for every explosion generated by the supported skill recently".
    if (contains(v, "explosion generated by the supported skill recently")) return "explosions recently";
    if (v == "channeled stack" || v == "channeled stacks" || contains(v, "channeled stack of the supported skill"))
        return "channeled stacks";
    if (contains(v, "spent channeling")) return "seconds channeling";
    if (contains(v, "highest blessing")) return "highest blessing";
    if (contains(v, "focus blessing")) return "focus blessing";
    if (contains(v, "agility blessing")) return "agility blessing";
    if (contains(v, "tenacity blessing")) return "tenacity blessing";
    if (contains(v, "fervor rating")) return "fervor rating";
    if (contains(v, "blur rating")) return "blur rating";
    // "for every 5 m moved recently", "for every 8 m of movement made recently".
    static const std::regex kMovedRecently = re(R"(^m (?:moved|of movement(?: made)?) recently$)");
    if (std::regex_match(v, kMovedRecently)) return "metres moved recently";
    if (contains(v, "elemental ailment") && contains(v, "type")) return "elemental ailment types";
    // Ailment Termination ("for every type of Ailment on enemy", the only card worded so) does not count Freeze:
    // owner's dummy runs, 2026-11-08 (asdasd: x1.09 with Frostbite alone and with Frostbite + Freeze; Dirty Tricks
    // counts Freeze, x1.246 for two types).
    if (v == "type of ailment on enemy") return "ailment types without freeze";
    if (contains(v, "ailment") && contains(v, "type")) return "ailment types";
    if (contains(v, "unfired frost bolt")) return "unfired bolts";
    if (contains(v, "tangle") && (contains(v, "activ"))) return "activated tangles";
    if (contains(v, "aura")) return "auras";
    if (v == "evasion you have") return "evasion";
    if (contains(v, "different warcry")) return "different warcries cast";
    if (v == "levels" || v == "level") return "character level";
    if (v == "type of infiltration effect the enemy has") return "infiltration effects";
    if (contains(v, "combo point") && contains(v, "consumed")) return "combo points consumed";
    if (contains(v, "terra charge") && contains(v, "consumed")) return "terra charges consumed";
    if (v == "stack of buffs" || v == "stack of buff" || v == "stacks of buffs") return "skill buff stacks";
    if (v == "stack(s) of stalker" || v == "stacks of stalker" || v == "stack of stalker") return "stalker stacks";
    if (v == "jump" || v == "jumps") return "jumps";
    if (v == "sentry you and your followers have") return "sentries with follower";
    if (v == "curse affecting them" || v == "curses affecting them") return "curses on enemy";
    if (contains(v, "remaining energy")) return "remaining energy";
    // Mass Effect: "for every +1 Charge" counts the skill's +Max Charges bonuses (its own, talents), not its base
    // charge (owner, 2026-10-25).
    if (v == "charge" || v == "charges") return "max charges";
    return v;
}

std::string canonicalFlag(std::string f) {
    f = trim(normalizeText(f));
    if (contains(f, "frozen")) return "frozen";
    if (contains(f, "cursed") || contains(f, "curse")) return "cursed";
    if (contains(f, "affected by ailment")) return "affected by ailments";
    for (const char* type : {"focus", "agility", "tenacity"}) {
        if (!contains(f, std::string(type) + " blessing")) continue;
        if (contains(f, "the highest")) return std::string(type) + " blessing max highest";
        if (contains(f, "at max")) return std::string(type) + " blessing at max";
        return std::string(type) + " blessing active";
    }
    if (contains(f, "fervor")) return "fervor";
    if (f == "berserk is active" || f == "berserk" || f == "in the berserk state") return "berserk";
    // "while you are wielding a Two-Handed weapon" (Onslaughter's Dirge): the worn weapon's switch.
    if (f == "you are wielding a two-handed weapon" || f == "wielding a two-handed weapon") return "holding a two-handed weapon";
    if (f == "blur" || f == "blur is active" || f == "having blur") return "blur";
    if (contains(f, "spell aggression")) return "spell aggression";
    if (contains(f, "night feather")) return "night feather";
    if (contains(f, "sealed mana") && contains(f, "life")) return "sealed mana and life";
    if (contains(f, "selves of all realms")) return "selves of all realms active";
    if (contains(f, "elixir skill") && contains(f, "active")) return "elixir skill active";
    if (contains(f, "blocked recently")) return "blocked recently";
    // "after using a Mobility Skill", "if you have used a Mobility Skill recently": one Config switch (owner); an
    // Attack Mobility Skill is set from it when the equipped Mobility Skill is an Attack.
    if (contains(f, "attack mobility skill")) return "used attack mobility skill recently";
    if (contains(f, "mobility skill") && (contains(f, "used") || contains(f, "recently"))) return "used mobility skill recently";
    // Movement (owner, 2026-10-27): two Config switches, "standing still while attacking" and "moved recently".
    if (contains(f, "standing still")) return "standing still while attacking";
    if (contains(f, "moved recently") || contains(f, "moving recently")) return "moved recently";
    if (f == "moving" || f == "you are moving" || f.starts_with("moving for more than")) return "moving while attacking";
    if (contains(f, "no elite") || contains(f, "non-elite")) return kNotElite;
    if (contains(f, "elite")) return "an elite is nearby";
    return f;
}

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
        return r;
    }();
    return rules;
}

static ParseResult parseUncached(std::string_view line, const std::string& source) {
    ParseResult result;
    result.line = std::string(line);
    // Iris's Nourishment: two sentences each, which preprocess() would part (Growing Breeze; SkillDps works out its uptime).
    {
        static const std::regex kGain = re(R"(^grants (\d+) stack\(s\) of nourishment to all spirit magi when using trait skills\. cooldown: ([\d.]+) ?s$)");
        static const std::regex kBloomCooldown = re(R"(^when a spirit magus casts the ultimate while having full bloom, \+?([\d.]+)% additional ultimate cooldown recovery speed for every stack of nourishment$)");
        static const std::regex kUltimateDamage = re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional spirit magus ultimate damage and ailment damage dealt by ultimate\.?$)");
        static const std::regex kDamage = re(R"(^nourishment: when using a skill, \+?([\d.]+)% additional damage dealt by this skill\. lasts [\d.]+ ?s and stacks up to (\d+) time\(s\)\.?$)");
        const std::string whole = normalizeText(std::string(line));
        std::smatch nm;
        for (const Rule& rule : vigilantRules())
            if (std::regex_match(whole, nm, rule.pattern)) {
                result.ok = rule.build(nm, result.mods, result.error);
                for (Mod& mod : result.mods) mod.source = std::string(source);
                return result;
            }
        // Shamed, Ruinous Star and Heart of the Storm (owner, 2026-11-05): SkillDps works out each from the casts a second.
        static const std::regex kMomentum = re(
            R"(^(?:\[momentum\] )?\+?([\d.]+)% additional attack damage for the next main skill every ([\d.]+) ?s\. refreshes the interval on defeat\.?$)");
        if (std::regex_match(whole, nm, kMomentum)) {
            Mod mod = make("MomentumDamage", ModType::Base, std::stod(nm[1].str()));
            mod.group = nm[2].str();
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        static const std::regex kObliterate = re(R"(^every ([\d.]+) ?s, your next non-channeled main skill is enhanced by obliterate$)");
        static const std::regex kWindfield = re(R"(^automatically generates a windfield centered on yourself for ([\d.]+) ?s\. cooldown: ?([\d.]+) ?s$)");
        static const std::regex kStormEffect = re(R"(^for each attack horizontal projectile skill used recently, \+?([\d.]+)% storm effect\. stacks up to (\d+) times?(?:\(s\))?$)");
        static const std::regex kDeteriorationTicks = re(
            R"(^deterioration no longer deals true damage when it expires\. instead, it deals true damage once every ([\d.]+) ?s while it lasts\. the damage gains a ([\d.]+)% additional damage increment each time, up to (\d+) times?(?:\(s\))?$)");
        static const std::regex kNeedsObliterate = re(R"(^skills not enhanced by obliterate cannot inflict deterioration$)");
        static const std::regex kGainStorm = re(R"(^you gain storm while inside the windfield$)");
        if (std::regex_match(whole, nm, kObliterate)) {
            Mod mod = make("ObliterateInterval", ModType::Base, std::stod(nm[1].str()));
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        if (std::regex_match(whole, nm, kWindfield) || std::regex_match(whole, nm, kStormEffect)) {
            const bool windfield = whole.find("windfield") != std::string::npos;
            Mod mod = make(windfield ? "WindfieldDuration" : "StormEffectPerUse", ModType::Base, std::stod(nm[1].str()));
            mod.group = nm[2].str();
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        if (std::regex_match(whole, nm, kDeteriorationTicks)) {
            Mod mod = make("DeteriorationTicks", ModType::Base, std::stod(nm[2].str()));
            mod.group = nm[1].str() + "|" + nm[3].str();
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        const bool needsObliterate = std::regex_match(whole, nm, kNeedsObliterate);
        if (needsObliterate || std::regex_match(whole, nm, kGainStorm)) {
            Mod mod = make(needsObliterate ? "DeteriorationNeedsObliterate" : "StormSource", ModType::Flag, 1.0);
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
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
        static const std::regex kEvasions = re(R"(^for every 1 evasions?(?:\(s\))? in the last 10 ?s, \+?([\d.]+)% additional damage \(multiplies\)\. stacks up to (\d+) times?(?:\(s\))?$)");
        if (std::regex_match(whole, nm, kEvasions)) {
            Mod mod = make("Damage", ModType::Additional, std::stod(nm[1].str()));
            mod.per = PerStat{.var = "evasions in the last 10 s", .per = 1.0, .multiplies = true, .maxSteps = std::stod(nm[2].str())};
            return single(std::move(mod));
        }
        // Quantum Convergence: the Life its own line consumes counts as lost, and the damage is the troops'.
        static const std::regex kTroopConsume = re(R"(^consumes ([\d.]+)% of current life when synthetic troop minions use skills$)");
        if (std::regex_match(whole, nm, kTroopConsume)) return single(make("TroopLifeConsume", ModType::Base, std::stod(nm[1].str())));
        static const std::regex kTroopLost = re(R"(^for every 5% life lost by a synthetic troop minion in the last second, \+?([\d.]+)% additional damage\. stacks up to (\d+) times?(?:\(s\))?$)");
        if (std::regex_match(whole, nm, kTroopLost)) {
            Mod mod = make("Damage", ModType::Additional, std::stod(nm[1].str()));
            mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SyntheticTroop);
            mod.per = PerStat{.var = "troop life lost", .per = 5.0, .maxSteps = std::stod(nm[2].str()), .exact = true};
            return single(std::move(mod));
        }
        // Awakening Skull: from the Life consumed recently, the skill's costs included (SkillDps).
        static const std::regex kLifeConsumed = re(R"(^\+?([\d.]+)% armor dmg mitigation penetration for attack skills if you have consumed more than ([\d.]+)% of max life recently$)");
        if (std::regex_match(whole, nm, kLifeConsumed)) {
            Mod mod = make("ArmorPenetration", ModType::Base, std::stod(nm[1].str()));
            mod.requiredTags = bit(SkillTag::Attack);
            mod.conditions.push_back({"", false, "life consumed recently", std::stod(nm[2].str()) + 1e-6});
            return single(std::move(mod));
        }
        static const std::regex kLifeCost = re(R"(^(?:\[arcane\] )?converts 100% of mana cost to life cost$)");
        if (std::regex_match(whole, nm, kLifeCost)) return single(make("ManaCostToLife", ModType::Flag, 1.0));
        static const std::regex kSkillCostShare = re(R"(^([+-]?[\d.]+)% (additional )?skill cost$)");
        if (std::regex_match(whole, nm, kSkillCostShare))
            return single(make("SkillCost", nm[2].matched ? ModType::Additional : ModType::Increased, std::stod(nm[1].str())));
        static const std::regex kSkillCostFlat = re(R"(^([+-]?[\d.]+) skill cost$)");
        if (std::regex_match(whole, nm, kSkillCostFlat)) return single(make("SkillCost", ModType::Base, std::stod(nm[1].str())));
        // Cover the Sun: the Blessing is on the enemy, which a Curse keeps at its max stacks. ASSUMED: each stack has the cut,
        // and the enemy's Max Fire Resistance is not reached. Config "tenacity blessing on enemy" sets the stacks.
        static const std::regex kEnemyTenacity = re(R"(^tenacity blessing applied gains an additional effect: -([\d.]+)% fire resistance, -[\d.]+% max fire resistance$)");
        if (std::regex_match(whole, nm, kEnemyTenacity)) {
            Mod mod = make("Penetration", ModType::Base, std::stod(nm[1].str()));
            mod.damageTypes = bit(DamageType::Fire);
            mod.group = kEnemyDebuffGroup;
            mod.conditions.push_back({"cursed"});
            mod.per = PerStat{.var = "tenacity blessing on enemy"};
            return single(std::move(mod));
        }
        // Grasp of Truth: enemies within reach gain it, by Config "metres from the dummy" (in reach unless set).
        static const std::regex kEnemyGains = re(R"(^\+?([\d.]+)% elemental resistance for enemies within ([\d.]+) ?m$)");
        if (std::regex_match(whole, nm, kEnemyGains)) {
            Mod mod = make("Penetration", ModType::Base, -std::stod(nm[1].str()));
            mod.damageTypes = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
            mod.group = kEnemyDebuffGroup;
            mod.conditions.push_back({"", true, "metres from the dummy", std::stod(nm[2].str()) + 1e-6});
            return single(std::move(mod));
        }
        // Warden's Breastpin: X% of your totals on top of the minions' own; a restriction removes what it names.
        static const std::regex kCritShare = re(R"(^([\d.]+)% of critical strike rating and critical strike damage are also applied to minions$)");
        if (std::regex_match(whole, nm, kCritShare)) return single(make("MinionCritShare", ModType::Base, std::stod(nm[1].str())));
        static const std::regex kMinionsOnly = re(R"(^your minions can only deal (physical|elemental|erosion) damage$)");
        if (std::regex_match(whole, nm, kMinionsOnly)) {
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
        static const std::regex kCritGrowth = re(R"(^gains [\d.]+ growth for [\d.]+ ?s when minions land a critical strike, up to ([\d.]+)\.?$)");
        if (std::regex_match(whole, nm, kCritGrowth)) return single(make("MagusGrowth", ModType::Base, std::stod(nm[1].str())));
        // Evil Heart Armor: cuts the "Adds X - Y Base Ailment Damage" lines, not the share of added Flat Damage beside it.
        static const std::regex kBaseAilmentCut = re(R"(^adds -([\d.]+)% additional base ailment damage$)");
        if (std::regex_match(whole, nm, kBaseAilmentCut)) return single(make("AilmentBaseMore", ModType::Additional, -std::stod(nm[1].str())));
        // Steel Stagnation: replaces every other Restoration Speed line.
        static const std::regex kRestoreSet = re(R"(^demolisher charge's restoration speed is set to ([\d.]+)% of the default value$)");
        if (std::regex_match(whole, nm, kRestoreSet)) return single(make("DemolisherRestoreFixed", ModType::Base, std::stod(nm[1].str())));
        // Combo Lightning (tlidb hover): "Reduces enemy Lightning Resistance by 10% on hit for 8s, dealing minor damage". ASSUMED:
        // an attacking build keeps it up, it does not stack, and its minor damage is not counted (a gear trigger).
        static const std::regex kComboLightning = re(R"(^[\d.]+% for attacks chance to trigger combo lightning$)");
        if (std::regex_match(whole, nm, kComboLightning)) {
            Mod mod = make("Penetration", ModType::Base, 10.0);
            mod.damageTypes = bit(DamageType::Lightning);
            mod.group = kEnemyDebuffGroup;
            mod.requiredTags = bit(SkillTag::Attack);
            return single(std::move(mod));
        }
        // Solid River: automates Spell Burst, which the engine already has used as it charges.
        static const std::regex kBurstAutomation = re(R"(^when burst charge recovery speed is at least .* triggers the main skill .*$)");
        if (std::regex_match(whole, nm, kBurstAutomation)) return passOver();
        // Hekate's Vision: the enemy carries at most this many Curses.
        static const std::regex kCurseCap = re(R"(^you can only cast ([\d.]+) curses?$)");
        if (std::regex_match(whole, nm, kCurseCap)) return single(make("CurseCap", ModType::Base, std::stod(nm[1].str())));
        // Mad Doctor's Silver-Plated Lung: averaged over the Defensive Skill's cooldown (Build.cpp).
        static const std::regex kFallingEffect = re(R"(^when casting a defensive skill, \+?([\d.]+)% empower skill effect and elixir skill effect\. the effect gradually falls off to 0 within ([\d.]+) ?s$)");
        if (std::regex_match(whole, nm, kFallingEffect)) {
            Mod mod = make("DefensiveCastEffect", ModType::Base, std::stod(nm[1].str()));
            mod.group = nm[2].str();
            return single(std::move(mod));
        }
        // Illusory Chimera: the buffs under this header share the time (Build.cpp addLines).
        static const std::regex kByTurns = re(R"(^gains the following buffs by turns\. each buff lasts for [\d.]+ ?s:.*$)");
        if (std::regex_match(whole, nm, kByTurns)) return passOver();
        if (whole == "damage dealt is guaranteed to inflict wilt while an elixir skill is active")
            return parseUncached("100% chance to inflict Wilt while an Elixir Skill is active", source);
        if (whole == "lightning damage has luck effect against ignited enemies") {
            Mod mod = make("LuckyDamage", ModType::Flag, 1.0);
            mod.damageTypes = bit(DamageType::Lightning);
            mod.conditions.push_back({"ignited"});
            return single(std::move(mod));
        }
        // Kragol's Roar: each different Warcry in the build counts, as it is cast within the 8 s.
        static const std::regex kWarcryMinimum = re(R"(^for each different warcry cast, \+?(\d+) to the minimum number of enemies affected by warcry for [\d.]+ ?s$)");
        if (std::regex_match(whole, nm, kWarcryMinimum)) {
            Mod mod = make("WarcryMinEnemies", ModType::Base, std::stod(nm[1].str()));
            mod.per = PerStat{.var = "different warcries cast"};
            return single(std::move(mod));
        }
        // Torturer's Touch: a Reap takes this much Affliction away, which has to build up again (addAilments).
        static const std::regex kReapRemoves = re(R"(^reaping removes (?:enemy's affliction|([\d.]+)% affliction from enemies)$)");
        if (std::regex_match(whole, nm, kReapRemoves))
            return single(make("ReapRemovesAffliction", ModType::Base, nm[1].matched ? std::stod(nm[1].str()) : 100.0));
        // Fire Lord's Pyric Stride: "Stacks up to 200% time(s)" caps the bonus.
        static const std::regex kResistTerra = re(R"(^(\+?[\d.]+% terra charge recovery speed) for every \+?([\d.]+)% fire resistance\. stacks up to ([\d.]+)% times?(?:\(s\))?$)");
        if (std::regex_match(whole, nm, kResistTerra)) {
            ParseResult recovery = parseUncached(nm[1].str(), source);
            for (Mod& mod : recovery.mods)
                mod.per = PerStat{.var = "fire resistance", .per = std::stod(nm[2].str()), .limit = std::stod(nm[3].str()), .exact = true};
            return recovery;
        }
        // Iron and Bloom (owner, 2026-11-07): a proc gives that attack the damage of the chain's last strike (SkillDps).
        static const std::regex kCommandProc = re(R"(^whenever you have 1 command, \+?([\d.]+)% chance for that attack of synthetic troop minions to deal damage equal to the max multistrike count$)");
        if (std::regex_match(whole, nm, kCommandProc)) {
            Mod mod = make("MaxMultistrikeProc", ModType::Base, std::stod(nm[1].str()));
            mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SyntheticTroop);
            mod.per = PerStat{.var = "command"};
            return single(std::move(mod));
        }
        static const std::regex kGrowthProc = re(R"(^\+?([\d.]+)% chance for this attack to deal damage equal to the max multistrike count for every (\d+) growth that spirit magi have$)");
        if (std::regex_match(whole, nm, kGrowthProc)) {
            Mod mod = make("MaxMultistrikeProc", ModType::Base, std::stod(nm[1].str()));
            mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus);
            mod.per = PerStat{.var = "spirit magus growth", .per = std::stod(nm[2].str())};
            return single(std::move(mod));
        }
        // Beam Length (owner, 2026-11-07): only Lightning Beam's and the troops' beams read it, as Skill Area.
        static const std::regex kBeamLength = re(R"(^([+-]?[\d.]+)% (additional )?beam length(?: for the supported beam skill)?$)");
        if (std::regex_match(whole, nm, kBeamLength))
            return single(make("BeamLength", nm[2].matched ? ModType::Additional : ModType::Increased, std::stod(nm[1].str())));
        static const std::regex kBeamToArea = re(R"(^([\d.]+)% of the bonuses and additional bonuses for the skill's beam length is also applied to the skill's skill area$)");
        if (std::regex_match(whole, nm, kBeamToArea)) return single(make("BeamLengthToArea", ModType::Base, std::stod(nm[1].str())));
        // Shadow Dance: the Wilt is on you and hurts you (owner, 2026-11-06).
        static const std::regex kWiltOnYou = re(R"(^gains 1 stack of wilt with \d+ base damage every [\d.]+ ?s when there is an elite in proximity$)");
        if (std::regex_match(whole, nm, kWiltOnYou)) return passOver();
        // Wind Chasers: the skill Aim's duration (owner, 2026-11-06).
        static const std::regex kAimDuration = re(R"(^\+?([\d.]+)% aiming skill duration\.?$)");
        if (std::regex_match(whole, nm, kAimDuration)) {
            Mod mod = make("SkillEffectDuration", ModType::Increased, std::stod(nm[1].str()));
            mod.skillScope = "Aim";
            return single(std::move(mod));
        }
        // Banishment: Provision (tlidb hover): the Elixir's effects go to the minions (SkillDps elixirEffects).
        if (whole == "non-restorative elixir effects apply to minions instead of yourself") return single(make("ElixirsToMinions", ModType::Flag, 1.0));
        // Golden Touch (owner, 2026-11-05): the Elixir still needs its charges, this only automates it, and the engine already
        // has Elixirs used as they charge.
        static const std::regex kGoldenTouch = re(R"(^triggers the elixir skill in the second slot when casting a main skill\. interval: ?[\d.]+ ?s$)");
        if (std::regex_match(whole, nm, kGoldenTouch)) {
            result.ok = true;
            result.inert = true;
            return result;
        }
        // Hot Night's Embrace (tlidb hover; owner, 2026-11-05): SkillDps works out Ash's share of the time.
        static const std::regex kAsh = re(R"(^every (\d+) times?(?:\(s\))? a fire skill is cast, gains ash for ([\d.]+) ?s$)");
        if (std::regex_match(whole, nm, kAsh)) {
            Mod mod = make("AshEvery", ModType::Base, std::stod(nm[1].str()));
            mod.group = nm[2].str();
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Realm Beyond Reach (tlidb hovers; owner, 2026-11-05): Build.cpp counts the stacks. group = the constellation.
        static const std::regex kConstellation = re(
            R"(^gains 1 stack of (aquarius|hercules|scutum) for each corrosion affix on equipped legendary gear\. gains \1 flash when having at least (\d+) stacks?(?:\(s\))? of \1$)");
        if (std::regex_match(whole, nm, kConstellation)) {
            Mod mod = make("Constellation", ModType::Base, std::stod(nm[2].str()));
            mod.group = nm[1].str();
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Crimson Gash and Heart of Animitta (owner, 2026-11-05): SkillDps works out each over the casts.
        static const std::regex kGash = re(R"(^when consuming terra charge, gains (\d+) stacks?(?:\(s\))? of gash for every (\d+) stacks?(?:\(s\))? of terra charge consumed$)");
        if (std::regex_match(whole, nm, kGash)) {
            Mod mod = make("GashPerTerraCharge", ModType::Base, std::stod(nm[1].str()));
            mod.group = nm[2].str();
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        static const std::regex kFinisherPoints = re(R"(^gains (\d+) combo points?(?:\(s\))? on critical strike from combo finishers\..*$)");
        if (std::regex_match(whole, nm, kFinisherPoints)) {
            Mod mod = make("ComboPointOnFinisherCrit", ModType::Base, std::stod(nm[1].str()));
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Legendary Soldier Spectacles (tlidb hovers; owner, 2026-11-05): Build.cpp adds Notoriety and Renown. Giantism is only size.
        static const std::regex kArena = re(R"(^creates an arena after using a mobility skill\. interval: ?[\d.]+ ?s$)");
        static const std::regex kRenown = re(R"(^gains 1 stack of renown every [\d.]+ ?s while inside the arena\. renown lasts for [\d.]+ ?s$)");
        static const std::regex kRenownArmor = re(R"(^ignores enemy armor when you have at least (\d+) stacks?(?:\(s\))? of renown$)");
        // Ralph's Dreadcrest (tlidb hover; owner, 2026-11-05): SkillDps works out Laceration.
        static const std::regex kLaceration = re(R"(^gains 1 stack of laceration when inflicting trauma$)");
        static const std::regex kLacerationEffect = re(R"(^\+?([\d.]+)% laceration effect for each stack of trauma$)");
        if (whole == "enemies with notoriety have giantism") {
            result.ok = true;
            result.inert = true;
            return result;
        }
        const bool arena = std::regex_match(whole, nm, kArena), renown = !arena && std::regex_match(whole, nm, kRenown);
        if (arena || renown || std::regex_match(whole, nm, kLaceration)) {
            Mod mod = make(arena ? "ArenaSource" : renown ? "RenownSource" : "LacerationSource", ModType::Flag, 1.0);
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        if (std::regex_match(whole, nm, kRenownArmor)) {
            Mod mod = make("IgnoreEnemyArmor", ModType::Flag, 1.0);
            mod.conditions.push_back({"", false, "renown stacks", std::stod(nm[1].str())});
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        if (std::regex_match(whole, nm, kLacerationEffect)) {
            Mod mod = make("LacerationEffectPerTrauma", ModType::Base, std::stod(nm[1].str()));
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Supreme Throne (tlidb hover): Throne is +1% additional Channeled Skill Damage per stack. ASSUMED: at max on the dummy.
        static const std::regex kThrone = re(R"(^gains \d+ (?:stacks? of )?throne (?:at max channeled stacks|every [\d.]+ ?s when channeling), up to (\d+) stacks$)");
        if (std::regex_match(whole, nm, kThrone)) {
            Mod mod = make("Damage", ModType::Additional, std::stod(nm[1].str()));
            mod.requiredTags = bit(SkillTag::Channeled);
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Frozen Will: like the other gear triggers, Shattering's own damage is not counted (owner, 2026-11-03).
        static const std::regex kShattering = re(R"(^hitting a frostbitten enemy triggers shattering\. interval: ?[\d.]+ ?s$)");
        if (std::regex_match(whole, nm, kShattering)) {
            result.ok = true;
            result.inert = true;
            return result;
        }
        // The Three Saints (tlidb hover; owner, 2026-11-05): SkillDps works out the levels, the pick and the forced conversion.
        static const std::regex kSaintsLevels = re(R"(^cold, lightning,? and fire skill levels no longer provide skill level bonuses\.?$)");
        static const std::regex kSaintsDamage = re(
            R"(^\+?([\d.]+)% additional spell hit damage of the corresponding element for every 1 cold, lightning,? or fire skill level(?:\(s\))? \(multiplies\)\. stacks up to 9 times?(?:\(s\))?$)");
        static const std::regex kSaintsPick = re(R"(^when casting a spell, randomly chooses an element and forcibly converts all hit damage to that elemental damage\..*$)");
        static const std::regex kSaintsResistance = re(R"(^\+1 to corresponding elemental skill level for every ([\d.]+)% effective elemental resistance you have$)");
        const bool saintsLevels = std::regex_match(whole, nm, kSaintsLevels), saintsPick = !saintsLevels && std::regex_match(whole, nm, kSaintsPick);
        if (saintsLevels || saintsPick) {
            Mod mod = make(saintsLevels ? "ElementalLevelsNoBonus" : "SaintsConversion", ModType::Flag, 1.0);
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        const bool saintsDamage = std::regex_match(whole, nm, kSaintsDamage);
        if (saintsDamage || std::regex_match(whole, nm, kSaintsResistance)) {
            Mod mod = make(saintsDamage ? "SaintsDamage" : "SaintsLevelPerResistance", ModType::Base, std::stod(nm[1].str()));
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Silent Monologue (tlidb hover; owner, 2026-11-05): Extremity's hits deal only their highest or lowest value.
        // ASSUMED: Reap What You Sow's Unlucky Damage is always up, as a Min Damage hit comes well within its 8 s. Piece for
        // the Crown changes Evade only.
        static const std::regex kExtremity = re(R"(^has extremity when evasion is no less than (\d+)$)");
        static const std::regex kReap = re(R"(^while having extremity, gains unlucky damage when dealing min damage\. lasts [\d.]+ ?s$)");
        static const std::regex kCrown = re(R"(^while having extremity, gains lucky evading and -[\d.]+% evade upper limit when dealing max damage\. lasts [\d.]+ ?s$)");
        if (std::regex_match(whole, nm, kCrown)) {
            result.ok = true;
            result.inert = true;
            return result;
        }
        const bool extremity = std::regex_match(whole, nm, kExtremity);
        if (extremity || std::regex_match(whole, nm, kReap)) {
            Mod mod = make(extremity ? "Extremity" : "UnluckyDamage", ModType::Flag, 1.0);
            mod.conditions.push_back({"", false, "evasion", extremity ? std::stod(nm[1].str()) : 100000.0});
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Precise: Rejuvenation (Kismet: Deeproot and gear) only regenerates Life, and counts as an Aura affecting you
        // (owner, 2026-11-05).
        static const std::regex kRejuvenation = re(R"(^(?:obtain|has) a? ?lv\. \d+ precise: rejuvenation(?: buff| (while standing still))$)");
        if (std::regex_match(whole, nm, kRejuvenation)) {
            Mod mod = make("ExtraAura", ModType::Flag, 1.0);
            if (nm[1].matched) mod.conditions.push_back({"standing still while attacking"});
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Magmaskull (owner, 2026-11-05): SkillDps works out when the enemy is at Max Affliction.
        static const std::regex kMaxAffliction = re(R"(^\+?([\d.]+)% additional hit fire damage to enemies with max affliction$)");
        if (std::regex_match(whole, nm, kMaxAffliction)) {
            Mod mod = make("MaxAfflictionHitDamage", ModType::Additional, std::stod(nm[1].str()));
            mod.damageTypes = bit(DamageType::Fire);
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        // Vajra Handguards (owner, 2026-11-05): the Infiltrations add up, +25% each is +75% with all three. Exact: one that
        // is up part of the time counts for that share.
        static const std::regex kVajra = re(R"(^\+?([\d.]+)% additional combo finisher damage to an enemy for every infiltration effect the enemy has$)");
        if (std::regex_match(whole, nm, kVajra)) {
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
        static const std::regex kContained = re(
            R"(^the max minion quantity for each synthetic troop skill is 1, but \+?([\d.]+)% additional synthetic troop minion damage for each synthetic troop minion \(multiplies\)$)");
        if (std::regex_match(whole, nm, kContained)) {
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
        const bool bloom = std::regex_match(whole, nm, kBloomCooldown);
        if (bloom || std::regex_match(whole, nm, kUltimateDamage)) {
            Mod mod = make(bloom ? "FullBloomUltimateCooldown" : "Damage", bloom ? ModType::Base : ModType::Additional, std::stod(nm[1].str()));
            mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | (bloom ? 0 : bit(SkillTag::Ultimate));
            mod.source = std::string(source);
            result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
        const bool gain = std::regex_match(whole, nm, kGain);
        if (gain || std::regex_match(whole, nm, kDamage)) {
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
    }
    std::string s = preprocess(line, result);
    if (s.empty()) {
        result.error = "empty line";
        return result;
    }
    // A Spirit Magus' own Enhanced Skill damage (before the fixed patterns, which would stop at "enhanced").
    static const std::regex kSpiritMagusEnhanced = re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional (?:\w+ )?spirit magus enhanced skill damage\b.*$)");
    if (std::smatch em; std::regex_match(s, em, kSpiritMagusEnhanced)) {
        Mod mod = make("Damage", ModType::Additional, std::stod(em[1].str()));
        mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | bit(SkillTag::EnhancedSkill);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (tryFixed(s, result, source)) return result;
    // Whole lines with no DPS effect whose later sentence would otherwise parse on its own. Centralize: "Consumes half
    // of current Fervor Rating when hit. -0.8% additional damage per 1 point consumed" (the dummy never hits you).
    // Brisk Wind and Stoneskin are Defensive skills (tlidb: Evasion and Movement Speed; absorbing damage taken) triggered
    // by moving, which the dummy test never does; mobility skill charges only change how often one can be used.
    static const std::regex kInertWhole = re(
        // Harmonious Field facts the loader reads (Build.cpp: Empower buffs); follower mods for the follower's own skill.
        R"(^(?:follower's own skill only|[+-]?[\d.]+% additional empower effect(?: for this skill)? for every 1 channeled stack|)"
        R"(if the channeling of this skill stops at max channeled stacks, \+[\d.]+ ?s duration for sentries in this area\.?|consumes half of current fervor rating when hit\b.*|)"
                                             R"(triggers lv\. [\d.]+ (?:brisk wind|stoneskin) (?:upon starting to move|when moving)\b.*|)"
                                             R"([\d.]+ damaged absorbed damage\b.*|gains a stack of buff for each evasion\b.*|)"
                                             R"(mobility skills gain [\d.]+ charges? for every [\d.]+ times?(?:\(s\))? you channel\b.*|)"
                                             // Arrow Einherjar: only fills its buff sooner; every Sentry is up with it at
                                             // max (owner, 2026-10-30).
                                             R"([+-]?[\d.]+% interval for every \d+ sentr(?:y|ies|y\(ies\)) placed by this skill|)"
                                             // Forking Thunder's card facts the loader reads.
                                             R"((?:electric spear )?forks up to \d+ times?(?:\(s\))?|forks into \d+ projectiles?(?:\(s\))? by default|)"
                                             R"(bonuses to projectile quantity apply to the number of secondary projectiles for each fork, up to \+\d+|)"
                                             R"(secondary projectiles launched by this skill cannot return or be recalled\.?)$)");
    // Coverage pass, 2026-11-03: whole lines the owner's dummy rules already settle.
    static const std::regex kDummyRules = re(
        // The dummy is never defeated (owner): effects that only start on a defeat.
        R"(^(?:[+-]?[\d.]+% additional damage for the explosions generated when the supported skill defeats an enemy|)"
        R"([+-]?[\d.]+% additional damage for the next focus skill triggered for each enemy defeated\b.*|)"
        R"((?:the supported skill )?gains [\d.]+ focus pts (?:for each enemy defeated|upon defeating an enemy)\b.*|)"
        R"([+-]?[\d.]+% chance to (?:gain attack aggression|gain blur|refresh duration) on defeat(?: while the skill lasts)?|)"
        R"([+-]?[\d.]+% current cooldown (?:for this skill )?upon defeating an enemy\b.*|)"
        R"(after defeating enemies, projectiles fired by this skill .*|)"
        R"(for every \+?1 max frostbite rating, [\d.]+% chance (?:for the supported skill )?to trigger the supported skill upon defeating an enemy|)"
        R"([+-]?\d+ jumps?(?:\(s\))? for the skill when the supported skill defeats an enemy|)"
        R"(loses \d+ points?(?:\(s\))? of order on defeat|)"
        R"(when defeating (?:an enemy|the enemies), this skill .*|when defeating the enemies, [+-]?[\d.]+% chance to be triggered again .*|)"
        R"(when the supported skill(?:'s clones)? defeats? an enemy, .*|)"
        // The dummy never attacks or hits you (owner): evading, being hit, taking damage, losing Life to damage.
        R"([+-]?[\d.]+% chance to gain blur when evading|)"
        R"([+-]?[\d.]+% chance to (?:be traumatized|wilt) when (?:you are )?hit by a cursed enemy|)"
        R"([+-]?[\d.]+% vigilance effect gained by the supported skill if damage was taken in the last [\d.]+ ?s|)"
        R"(gains \d+ stacks?(?:\(s\))? of buff for every [\d.]+% of max life lost to damage|)"
        R"(when hit while having at least \d+ stacks?(?:\(s\))? of agility blessing, .*deflection\b.*|)"
        // Effects on you: Crowd Control and ailments you receive, damage you deal to yourself.
        R"(effects of control effects received [+-]?[\d.]+%|[+-]?[\d.]+% (?:ignite|numbed|paralysis) effect received|)"
        R"(inflicts trauma that deals [\d.]+ damage on yourself on critical strike|takes [\d.]+ true damage every [\d.]+ ?s|)"
        // Area and radius do nothing on one target (owner); projectile spread waits for a shotgun setting (owner,
        // 2026-10-27); aiming and targeting.
        R"([+-]?[\d.]+% (?:additional )?(?:warcry|explosion) area(?: for the supported skill)?|)"
        R"([+-]?[\d.]+% base radius for (?:each explosion|the explosions(?:'s| of the supported skill's) projectiles)|)"
        R"(for each stack of debuff, [+-]?[\d.]+% base radius for explosions generated by the supported skill|)"
        R"(when a projectile(?: of the supported skill)? hits, for every 1 frostbite rating the enemy has, [\d.]+% base radius for the generated explosion\b.*|)"
        R"(when at stage \d+ or higher, [+-]?[\d.]+% base radius for the skill|)"
        R"([+-]?[\d.]+% (?:jump radius and tracking radius|mechanical part pick-up radius|turmoil radius|spread radius)\b.*|)"
        R"(the supported skill's (?:projectile and explosion area are larger\b|falling star area can move forward$).*|)"
        R"(the ice spikes generated by the supported skill will no longer deviate|)"
        R"(the landing points(?:'s| of the supported skill's) projectiles are more focused after splitting|)"
        R"((?:while the buff is active, )?[+-]?[\d.]+ ?° (?:max )?projectile spreading angle(?: for the supported skill)?|)"
        R"(the supported skill's projectiles (?:are guaranteed to aim at enemies|will aim at different targets in front of you)|)"
        // Penetrate, Jump, Return and Recall do nothing on one dummy (owner).
        R"((?:the )?projectiles (?:fired by|from|of) this skill cannot (?:penetrate|jump|return|recall|, |,? or )+|)"
        R"((?:secondary moonblades|small fireballs) launched by this skill cannot return or be recalled|)"
        R"(projectiles (?:fired by this skill|from the supported skill) always penetrate|)"
        R"(always penetrates|[+-]?[\d.]+% additional returning projectile speed|)"   // Stray Bird: nothing on one dummy
        R"([+-]?\d+ penetration for the small fireballs split off from this skill|)"
        R"([+-]?\d+ projectile penetrations?(?:\(s\))? for the skill when having fervor|)"
        R"(when nether king: projection reaches max stacks, horizontal projectiles always penetrate targets|)"
        R"((?:while (?:stasis vault|this) is active, )?projectile skills supported by clockwork ?core always penetrate|)"
        // Moving the character or its summons: the dummy test is fought standing (owner).
        R"(charges forward [\d.]+ ?m\b.*|(?:move|jump) forward [\d.]+ ?m|blinks to an enemy when casting an attack skill\b.*|)"
        R"(after being teleported, all spirit magus will switch targets\b.*|moves in the target direction when casting \w[\w ]*|)"
        R"((?:the supported skill )?cannot change directions|)"
        // Defence.
        R"(gains immunity to (?:elemental ailment|wilt and trauma) for [\d.]+ ?s after casting the supported skill|)"
        R"(elemental shield absorption rate: [\d.]+%|elemental shield is restored [\d.]+ ?s after it is broken|)"
        R"(you gain an elemental shield that absorbs up to [\d.]+ elemental damage|)"
        R"(creates a bastion centered on you\. you take [+-]?[\d.]+% additional damage from enemies outside the bastion|)"
        R"(affected allies take [+-]?[\d.]+% additional elemental damage\b.*|)"
        R"([+-]?[\d.]+% max elemental and erosion resistances to affected allies\b.*|)"
        R"(blocking is not guaranteed|when they differ, the higher one gains lucky block|)"
        // Pactspirit farming events.
        R"(after revealing a bounty order, .*|during the surgical preparation phase, .*|in the paint phase of each round, .*|)"
        R"(must be carried at all times in shelley's operating theater\)?|)"
        R"(.*torture instrument refresh count.*|when entering the (?:first level of the overrealm|tarot path), .*|)"
        R"(when strumming, .*replicating their drops\b.*)\.?$)");
    // The owner's rulings of 2026-11-03: lines they settle as having no effect on the dummy.
    static const std::regex kRulings = re(
        // Card labels the loader reads from the card ("Cooldown: 3s").
        R"(^(?:cooldown: [\d.]+ ?s\.?(?: unaffected by charges)?|)"
        // Mobility Skills are cast just often enough for their effects (their Cooldown and speed do not matter).
        R"([+-]?[\d.]+% (?:additional )?(?:mobility skill )?cooldown recovery speed (?:for mobility skills|if this skill is cast recently)|)"
        R"([+-]?[\d.]+% additional attack speed for mobility skills if .*|)"
        R"((?:this )?skill (?:and some mobility skills share the same cooldown|shares cooldown with certain mobility skills)\.?|)"
        R"(shares cooldown with certain mobility skills|)"
        // Beams: one hits the dummy (unless they can hit the same enemy); the others, their direction and what bonuses
        // reach their count do nothing.
        R"(additionally generates a beam that shoots in the opposite direction when channeling the supported skill|)"
        R"(the beam quantity of this skill is not affected by the number of beams|)"
        R"(the beams fired by the skill are not affected by beam quantity bonuses\.?|)"
        R"(the number of beams generated by this skill is not affected by quantity bonuses|)"
        R"(beams fired by the skill are not affected by any bonuses\.?|)"
        R"(every 1 beam reflections of this skill will be converted into 2 projectile jumps|)"
        R"([+-]?[\d.]+% chance for the combo finisher of the supported skill to fire an additional beam per \+1 beams?\b.*|)"
        R"(the beams fired (?:and explosions caused )?by the skill can hit the same enemy\.?|)"   // read by Build.cpp
        // The minions' own damage and attacks are not counted.
        // Losing Fervor Rating when the skill is unused: the main skill is always in use.
        R"(if the supported skill is not used within [\d.]+ ?s, lose [\d.]+ fervor rating every [\d.]+ ?s|)"
        // Curses on you have no damage effect (none of the items counts them yet).
        R"(you are cursed with a lv\. \d+ \w+|)"
        // "Fixed at" values that do nothing on one dummy.
        R"(the max flying range of projectiles after jumping is fixed at [\d.]+ ?m|)"
        R"(the time before combo sequence resets is fixed at [\d.]+ ?s|)"
        R"(the supported skill's chain lightning jumps are fixed at 0|)"
        // Build restrictions (what can support or trigger what).
        R"(this skill cannot be triggered|this skill cannot be supported by activation medium skills\.?|)"
        R"(this skill cannot support summon skills\.?|main skills cannot be supported by activation medium|)"
        R"(spirit magi cannot use the ultimate\. [+-]?[\d.]+% additional ultimate damage|)"
        // Ailment and debuff spreading does nothing on one dummy (owner).
        R"([+-]?[\d.]+% chance for damage over time to spread to targets in proximity|)"
        R"(when ignite is inflicted, it spreads to enemies within [\d.]+ ?m|)"
        R"(damage over time statuses inflicted by the supported skill can't spread \(excludes ailments\)|)"
        R"(on hit, spreads the serpent bind from the target to other enemies within [\d.]+ ?m|)"
        // Focus skills' Focus Pts and strikes: card facts Build.cpp reads (focusStrike).
        R"((?:this skill |the skill )?gains [\d.]+ focus pts (?:on melee hits|when dealing damage to frostbitten enemies)\b.*|)"
        R"(every [\d.]+ ?s, the skill gains [\d.]+ focus pts|for every [\d.]+ ?m moved, the skill gains [\d.]+ focus pts|)"
        R"(after this skill reaches 100 focus pts, .*|upon reaching 100 focus pts, creates an ice storm .*|)"
        R"(when corrosion orb is active, casting other skills will consume [\d.]+ focus pts .*|)"
        R"(for every 1% focus speed, \+1% focus pts gained, up to \+[\d.]+%.*|projectile duration: [\d.]+ ?s|)"
        // "+30 Max Focus Pts" comes with "+30 Focus Pts required" (Dull Pain, Piercing Agony, Overflow): only that counts.
        R"([+-]?[\d.]+ max focus pts(?: for the supported skill)?|)"
        // Flint ends the defeat trigger (the dummy never dies anyway).
        R"((?:the supported skill )?no longer consumes focus pts or triggers the supported skill upon defeating an enemy|)"
        // More Numbed stacks: the dummy already sits at its max 10 (owner).
        R"((?:for every [\d.]+ focus pts consumed by the supported skill, (?:the supported skill )?)?inflicts [\d.]+ additional stacks? of numbed on hit|)"
        // Follower Origin mods that only change the follower's own skill (its damage is not counted; its buffs are always
        // up while it uses the skill, owner 2026-11-03).
        R"(black hole now affects four directions: front, back, left, and right|this skill fires projectiles in a ring|)"
        R"(steep strikes from this skill (?:affect 8 directions simultaneously|hit \d+ additional areas?)|)"
        R"(\+[\d.]+ ?s cooldown(?: for this skill)?, and it cannot trigger spell burst|this skill explodes after [\d.]+ ?s|)"
        R"((?:silences|disarms) this unit for [\d.]+ ?s after casting this skill\. .*|)"
        R"(when casting this skill, there is a [\d.]+% chance to trigger it one additional time.*|)"
        R"(projectiles from this skill return to the caster and always penetrate|)"
        R"(\+\d+ max projectile amplification stacks|projectile amplification gains an additional base effect: .*|)"
        R"(followers gain \+[\d.]+% reaping duration for every .*|triggers a random follower warcry when casting this skill|)"
        R"(adds [\d.]+-[\d.]+ ailment base damage(?: to this skill)?|)"
        // Flame Focus strikes only on a defeat.
        R"(this skill gains [\d.]+ focus pts when inflicting ignite\b.*|)"
        // The dummy is an Elite: effects that only pick Elites as targets.
        R"(massive fangs only target elites)$)");
    if (std::regex_match(s, kInertWhole) || std::regex_match(s, kDummyRules) || std::regex_match(s, kRulings)) {
        result.ok = true;
        result.inert = true;
        return result;
    }
    for (const Rule& rule : wholeLineRules()) {
        std::smatch wm;
        if (!std::regex_match(s, wm, rule.pattern)) continue;
        if (!rule.build(wm, result.mods, result.error)) return result;
        for (Mod& mod : result.mods) {
            mod.source = source;
            // A Blessing source's rate: "<trigger>|0|<stacks>" -> "<trigger>|<interval>|<stacks>".
            if (const auto bar = mod.group.find("|0|"); result.interval > 0 && mod.stat.find("BlessingSource") != std::string::npos &&
                                                        bar != std::string::npos)
                mod.group.replace(bar, 3, std::format("|{:g}|", result.interval));
        }
        // "..., the supported skill deals ..." in the middle of the line.
        if (s.find("the supported skill") != std::string::npos) result.supportScoped = true;
        result.ok = true;
        return result;
    }

    std::vector<Condition> conditions;
    std::smatch m;

    // "+35% additional damage for Projectile and Beam Skills": skills with either tag.
    TagMask anyTags = 0;
    static const std::regex kForTwoKinds = re(R"(^(.*) for (\w+) and (\w+) skills$)");
    if (std::regex_match(s, m, kForTwoKinds)) {
        const auto a = skillTagFromString(m[2].str()), b = skillTagFromString(m[3].str());
        if (a && b) {
            anyTags = bit(*a) | bit(*b);
            s = std::string(m[1].str());
        }
    }
    // "+8% additional damage for Channeled Skills" -> "+8% additional channeled damage";
    // "+14% Elemental Resistance Penetration for Spell Skills" -> "+14% spell elemental resistance penetration";
    // "+80% Critical Strike Rating for Melee Skills" -> "+80% melee critical strike rating";
    // "+3% Attack and Cast Speed for Channeled Skills" -> "+3% channeled attack and cast speed".
    static const std::regex kForKind = re(
        R"(^(.*?% (?:additional )?)(.*?)(damage|resistance penetration|penetration|critical strike rating|attack and cast speed|)"
        R"(attack speed|cast speed) for (\w+) skills$)");
    // Cast Speed for Sentry Skills only places Sentries (owner, 2026-10-30): left for its inert rule.
    if (std::regex_match(s, m, kForKind) && !(m[4].str() == "sentry" && m[3].str().ends_with("speed")))
        s = m[1].str() + m[4].str() + " " + m[2].str() + m[3].str();
    // "Damage penetrates 35% Elemental Resistance of Frostbitten enemies": a condition on the target.
    static const std::regex kPenOf = re(R"(^(damage penetrates .*resistance) of (\w+) enemies$)");
    if (std::regex_match(s, m, kPenOf)) s = m[1].str() + " against " + m[2].str() + " enemies";

    // Vow's Grasp (owner, 2026-11-05): exactly 1 Aura.
    static const std::regex kOneAura = re(R"( when the character is only affected by 1 aura$)");
    if (std::regex_search(s, m, kOneAura)) {
        conditions.push_back({"", false, "auras", 1.0});
        conditions.push_back({"", true, "auras", 2.0});
        s = trim(m.prefix().str());
    }
    // Strayed Healer's Waistguard (owner, 2026-11-05): true unless the build has a Restoration Skill (Build.cpp).
    static const std::regex kNoRestoration = re(R"( if you haven't used any restoration skills recently$)");
    if (std::regex_search(s, m, kNoRestoration)) {
        conditions.push_back({"used restoration skill recently", true});
        s = trim(m.prefix().str());
    }

    // "for combo <stage>", left by preprocess wherever it sits in the line: true while that stage is worked out.
    static const std::regex kComboStage = re(R"( for combo (starter \d|starter|finisher)\b)");
    if (std::regex_search(s, m, kComboStage)) {
        conditions.push_back({"combo " + m[1].str()});
        s = trim(m.prefix().str() + m.suffix().str());
    }

    // Reap sources: "Reaps 0.3 s of Damage Over Time when the skill hits. The effect has a 6 s Recovery
    // Time against the same target". Matched before the generic condition clauses, which would read
    // "against the same target" as a condition. Mod value = seconds reaped; group = "<trigger>|<recovery s>".
    static const std::regex kReap = re(
        R"(^reaps (\d+(?:\.\d+)?) ?s of (?:all )?damage over time (when (?:the|this) skill hits|when dealing damage over time|)"
        R"(from nearby enemies within \d+ ?m that have full affliction)(?:\.? the effect has an? (\d+(?:\.\d+)?) ?s )"
        R"(recovery time against the same target)?(?:\..*)?$)");
    // Beams: "Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time." and the card's "Cooldown: 1.25s"
    // joined on (Wilting Beam): the cooldown is the reap's recovery time.
    static const std::regex kReapBeam = re(R"(^reaps enemies within the \w+ area, dealing (\d+(?:\.\d+)?) ?s of damage over time)"
                                           R"((?:\.? cooldown: ?(\d+(?:\.\d+)?) ?s)?$)");
    // Cutthroat: "Reaps 0.039 s of Damage Over Time when the supported skill hits. Only Reaps Trauma Damage" (rewritten
    // in preprocessing); group "hit||trauma".
    static const std::regex kReapOne = re(R"(^reaps (\d+(?:\.\d+)?) s of (trauma|ignite|wilt) on hit$)");
    // Belts: "Reaps 0.2 s of Damage Over Time when inflicting Ignite" (or "an Ailment") reaps every DoT on the target,
    // triggered by inflicting that ailment; weapons: "Reaps 0.16 s of Ignite Damage when dealing Damage Over Time"
    // reaps only that ailment (owner, 2026-10-29). Groups "inflict:<ailment or any>|<s>" and "dot|<s>|<ailment>".
    static const std::regex kReapInflict = re(R"(^reaps (\d+(?:\.\d+)?) ?s of damage over time when inflicting )"
                                              R"((trauma|ignite|wilt|an ailment)\.? the effect has an? (\d+(?:\.\d+)?) ?s )"
                                              R"(recovery time against the same target$)");
    static const std::regex kReapTyped = re(R"(^reaps (\d+(?:\.\d+)?) ?s of (trauma|ignite|wilt) damage when dealing damage )"
                                            R"(over time\.? the effect has an? (\d+(?:\.\d+)?) ?s recovery time against the same target$)");
    if (std::regex_match(s, m, kReapInflict) || std::regex_match(s, m, kReapTyped)) {
        const bool inflict = s.find("when inflicting") != std::string::npos;
        const std::string ailment = m[2].str() == "an ailment" ? "any" : m[2].str();
        Mod mod = make("ReapSource", ModType::Base, std::stod(m[1].str()));
        mod.group = inflict ? "inflict:" + ailment + "|" + m[3].str() : "dot|" + m[3].str() + "|" + ailment;
        mod.source = source;
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Standing still (owner, 2026-10-29), under the Config's "standing still while attacking" (on by default). Hammers:
    // "+33% additional Attack Damage after standing still for 0.1s. -15% additional Attack Speed": the damage while
    // standing still, the Attack Speed always. The Brave: Static: "+12% additional damage every 0.25s while standing
    // still, up to +48% additional damage": at its cap.
    static const std::regex kStillHammer = re(R"(^([+-]?\d+(?:\.\d+)?)% additional attack damage after standing still for )"
                                              R"([\d.]+ ?s\.? ([+-]?\d+(?:\.\d+)?)% additional attack speed$)");
    static const std::regex kStillStacking = re(R"(^[+-]?\d+(?:\.\d+)?% additional damage every [\d.]+ ?s while standing still, )"
                                                R"(up to ([+-]?\d+(?:\.\d+)?)% additional damage$)");
    if (std::regex_match(s, m, kStillHammer) || std::regex_match(s, m, kStillStacking)) {
        const bool hammer = m.size() == 3;
        ParseResult still = parseModLine(m[1].str() + (hammer ? "% additional attack damage" : "% additional damage"), source);
        ParseResult always;
        if (hammer) always = parseModLine(m[2].str() + "% additional attack speed", source);
        else always.ok = true;
        if (still.ok && always.ok) {
            for (Mod mod : still.mods) {
                mod.conditions.push_back({"standing still while attacking"});
                result.mods.push_back(std::move(mod));
            }
            for (Mod mod : always.mods) result.mods.push_back(std::move(mod));
            result.ok = true;
            return result;
        }
    }
    // "+16% Trauma Reaping Duration" lengthens the Trauma part of every reap (owner). "Reaping Recovery Speed is fixed at
    // 375% of the default value"; "When Reaping, +10% additional Reaping Duration for each type of Damaging Ailment the
    // enemy has" (Ignite, Wilt, Trauma).
    static const std::regex kReapTypedDuration =
        re(R"(^([+-]?\d+(?:\.\d+)?)% (additional )?(trauma|ignite|wilt) reaping duration$)");
    static const std::regex kReapFixed = re(R"(^reaping recovery speed is fixed at (\d+(?:\.\d+)?)% of the default value$)");
    static const std::regex kReapPerAilment = re(R"(^when reaping, ([+-]?\d+(?:\.\d+)?)% additional reaping duration for each )"
                                                 R"(type of damaging ailment the enemy has$)");
    if (std::regex_match(s, m, kReapTypedDuration) || std::regex_match(s, m, kReapFixed) ||
        std::regex_match(s, m, kReapPerAilment)) {
        Mod mod;
        if (m.size() == 4) {
            mod = make("ReapingDuration", m[2].matched ? ModType::Additional : ModType::Increased, std::stod(m[1].str()));
            mod.group = m[3].str();
        } else {
            mod = make(s.starts_with("when") ? "ReapingDurationPerAilmentType" : "ReapingRecoveryFixed", ModType::Base,
                       std::stod(m[1].str()));
        }
        mod.source = source;
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (std::regex_match(s, m, kReapOne)) {
        Mod mod = make("ReapSource", ModType::Base, std::stod(m[1].str()));
        mod.group = "hit||" + m[2].str();
        mod.source = source;
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (std::regex_match(s, m, kReap) || std::regex_match(s, m, kReapBeam)) {
        const bool beam = m.size() == 3;
        std::string trigger = beam ? "channel" : (m[2].str().find("hits") != std::string::npos ? "hit"
                                              : m[2].str().find("affliction") != std::string::npos ? "affliction" : "dot");
        Mod mod = make("ReapSource", ModType::Base, std::stod(m[1].str()));
        mod.group = trigger + "|" + (beam ? (m[2].matched ? m[2].str() : "") : m[3].matched ? m[3].str() : "");
        mod.source = source;
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }

    // Sources with numbers in them.
    static const std::regex kFervorGain = re(R"(^gains \d+ fervor rating when .*hits?(?: an enemy)?$)");
    static const std::regex kIntimidateNear = re(R"(^enemies within \d+ ?m are intimidated$)");
    static const std::regex kDivineBlessing = re(R"(^gain a divine blessing every [\d.]+ ?s in the following order: .*$)");
    for (auto [pattern, flags] : {std::pair{&kFervorGain, std::vector<std::string>{"FervorSource"}},
                                  std::pair{&kIntimidateNear, std::vector<std::string>{"InflictIntimidated"}},
                                  std::pair{&kDivineBlessing, std::vector<std::string>{"FocusBlessingSource", "AgilityBlessingSource", "TenacityBlessingSource"}}}) {
        if (!std::regex_match(s, *pattern)) continue;
        for (const std::string& f : flags) {
            Mod mod = make(f, ModType::Flag, 1.0);
            mod.source = source;
            result.mods.push_back(std::move(mod));
        }
        result.ok = true;
        return result;
    }

    // "Fervor gains an additional base effect: +3% additional Attack Damage for every 4 Fervor Rating":
    // a player buff while Fervor (Blur) is active, scaled by Fervor (Blur) Effect (confirmed).
    std::string effectStat, effectFlag;
    static const std::regex kGainsEffect = re(R"(^(fervor|blur|torment) gains an additional (?:base )?effect: (.+)$)");
    if (std::regex_match(s, m, kGainsEffect)) {
        effectFlag = m[1].str();
        effectStat = effectFlag == "fervor" ? "FervorEffect" : effectFlag == "blur" ? "BlurEffect" : "TormentEffect";
        s = m[2].str();
        result.playerBuff = true;
    }
    // "While having Fervor, ... for the supported skill. This effect is affected by Fervor Effect" (Focused Fervor).
    static const std::regex kAffectedByEffect = re(R"(^(.+)\. this effect is affected by (fervor|blur) effect$)");
    if (std::regex_match(s, m, kAffectedByEffect)) {
        effectStat = m[2].str() == "fervor" ? "FervorEffect" : "BlurEffect";
        s = m[1].str();
    }
    // Ghost Slaughter: "+1% additional Attack and Ailment Damage for every 1 Fervor Rating" is two lines, attack damage and
    // ailment damage, each with the per clause.
    static const std::regex kAttackAndAilment = re(R"(^([+-]?[\d.]+%) (additional )?attack and ailment damage\b)");
    s = std::regex_replace(s, kAttackAndAilment, "$1 $2attack damage and $1 $2ailment damage");

    // Multistrike. Matched before the condition and per clauses, which would misread "for every attack
    // made during Multistrike" and "when performing Multistrikes". Attack speed during Multistrike does not
    // grow per strike (confirmed): both speed wordings are one flat bonus on the extra attacks.
    static const std::regex kMsChance = re(R"(^\+?(-?\d+(?:\.\d+)?)% (?:multistrike chance|chance to (?:trigger )?multistrike)$)");
    static const std::regex kMsIncrement = re(R"(^multistrikes deal (-?\d+(?:\.\d+)?)% increasing damage$)");
    static const std::regex kMsMoreIncrement = re(R"(^\+?(-?\d+(?:\.\d+)?)% additional multistrike damage increment$)");
    static const std::regex kMsSpeedPerAttack = re(R"(^\+?(-?\d+(?:\.\d+)?)% attack speed for every attack made during multistrike$)");
    static const std::regex kMsSpeed = re(R"(^\+?(-?\d+(?:\.\d+)?)% attack speed when performing multistrikes$)");
    // "+3% additional Attack Speed when performing Multistrikes", "... when the supported skill launches Multistrikes".
    static const std::regex kMsMoreSpeed = re(
        R"(^\+?(-?\d+(?:\.\d+)?)% additional attack speed when (?:performing multistrikes|(?:the supported skill )?launch(?:es)? multistrikes)$)");
    // Ghost Blade Einherjar: "Multistrikes deal 15% increasing damage for every 1 Sentry(ies) deployed by this skill".
    // Its Heroes support: "+12% additional Multistrike Damage Increment for every 1 Sentry(ies) deployed by the supported
    // skill".
    static const std::regex kMsPerSentry = re(
        R"(^(?:multistrikes deal (-?\d+(?:\.\d+)?)% increasing damage|\+?(-?\d+(?:\.\d+)?)% (additional) multistrike damage increment))"
        R"( for every (\d+) sentr(?:y|ies|y\(ies\)) deployed(?: by this skill)?$)");
    if (std::regex_match(s, m, kMsPerSentry)) {
        Mod mod = make("MultistrikeIncrement", m[3].matched ? ModType::Additional : ModType::Base,
                       std::stod(m[m[1].matched ? 1 : 2].str()));
        mod.source = source;
        mod.per = PerStat{.var = "sentries", .per = std::stod(m[4].str())};
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    // Bladerunner's Dirge: "Multistrikes deal 40% increasing damage while wielding a Sword": that weapon's switch.
    static const std::regex kMsWielding = re(R"(^(.+) while (wielding (?:an? \w+|claws))$)");
    std::string wielding;
    if (std::smatch wm; std::regex_match(s, wm, kMsWielding) && wm[1].str().starts_with("multistrike")) {
        wielding = wm[2].str();
        s = wm[1].str();
    }
    for (auto [pattern, stat, type] : {std::tuple{&kMsChance, "MultistrikeChance", ModType::Base},
                                       std::tuple{&kMsIncrement, "MultistrikeIncrement", ModType::Base},
                                       std::tuple{&kMsMoreIncrement, "MultistrikeIncrement", ModType::Additional},
                                       std::tuple{&kMsSpeedPerAttack, "MultistrikeAttackSpeed", ModType::Base},
                                       std::tuple{&kMsSpeed, "MultistrikeAttackSpeed", ModType::Base},
                                       std::tuple{&kMsMoreSpeed, "MultistrikeAttackSpeed", ModType::Additional}}) {
        if (!std::regex_match(s, m, *pattern)) continue;
        Mod mod = make(stat, type, std::stod(m[1].str()));
        mod.source = source;
        if (!wielding.empty()) mod.conditions.push_back({wielding});
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return result;
    }
    if (!wielding.empty()) s += " while " + wielding;   // not a Multistrike line after all

    // Buffs a support grants the player, e.g. Periodic Burst: "Gains a stack of buff when using the
    // supported skill every 6s: +34.5% Attack and Cast Speed after using a Mobility Skill".
    static const std::regex kBuffOnUse = re(R"(^gains a stack of buff when using the supported skill every [\d.]+ ?s: (.+?) after using an? (\w+) skill$)");
    if (std::regex_match(s, m, kBuffOnUse)) {
        conditions.push_back({"used " + m[2].str() + " skill recently"});
        s = m[1].str();
        result.playerBuff = true;
        result.supportScoped = false;
    }

    // Leading conditions.
    static const std::regex kWhileFor = re(R"(^while (.+?) is active and for \d+s after its effect ends, (.*)$)");
    static const std::regex kWhilePrefix = re(R"(^while (.+?), (.*)$)");
    static const std::regex kTargetPrefix = re(R"(^upon dealing damage to an? (\w+) target, (.*)$)");
    static const std::regex kEnemyPrefix = re(R"(^(cursed|frozen) enemies (.*)$)");
    if (std::regex_match(s, m, kEnemyPrefix)) {
        // Keep "enemies" so the line still reads as an enemy debuff.
        conditions.push_back({canonicalFlag(m[1].str())});
        s = "enemies " + m[2].str();
    } else if (std::regex_match(s, m, kWhileFor) || std::regex_match(s, m, kWhilePrefix) ||
               std::regex_match(s, m, kTargetPrefix)) {
        conditions.push_back({canonicalFlag(m[1].str())});
        s = m[2].str();
    }
    if (tryFixed(s, result, source)) {
        for (Mod& mod : result.mods) mod.conditions = conditions;
        return result;
    }

    // Swift Claw: "For every 4 stack(s) of Numbed inflicted on the enemy, +2% Movement Speed, +3% additional damage, and
    // +7% Feline Figure Area. Stacks up to 10 time(s). Lasts for 10 s". Each proc refreshes the duration, so with
    // Numbed inflicted it sits at max stacks (owner).
    std::optional<double> maxStacks;
    static const std::regex kPerNumbedInflicted = re(
        R"(^for every \d+ stacks? of numbed inflicted on the enemy, (.+?)\. stacks up to (\d+) times?(?:\. lasts for [\d.]+ ?s)?$)");
    if (std::regex_match(s, m, kPerNumbedInflicted)) {
        conditions.push_back({"numbed"});
        maxStacks = std::stod(m[2].str());
        s = m[1].str();
    }

    // "Stacks up to N times": the value counts once per stack.
    static const std::regex kStacks = re(R"(^(.*?)(?:(?:,|\.)? (?:stacking|stacks)|,) up to (\d+) times?$)");
    if (!maxStacks && std::regex_match(s, m, kStacks)) {
        // A leading count with only ", up to N time(s)": the cap must not stand in for a count the engine does not
        // work out. Scorching Beam: Shockwave's explosions recently are worked out (owner).
        static const std::regex kStackWord = re(R"((stacking|stacks) up to)");
        if (m[1].str().starts_with("for every ") && !std::regex_search(s, kStackWord) &&
            !m[1].str().starts_with("for every explosion generated by the supported skill recently, ")) {
            result.error = "leading count capped by \"up to N times\", not modelled";
            return result;
        }
        maxStacks = std::stod(m[2].str());
        s = trim(m[1].str());
    }

    std::optional<double> limit;
    // "0.5% Elemental Resistance per 3000 Armor. Stacks up to 6%": a cap on the value, not a stack count.
    static const std::regex kStacksPercent = re(R"(^(.*?)\. stacks up to \+?(\d+(?:\.\d+)?)%$)");
    if (std::regex_match(s, m, kStacksPercent)) {
        limit = std::stod(m[2].str());
        s = m[1].str();
    }
    static const std::regex kLimit = re(R"(^(.*?),? \(?up to \+?(\d+(?:\.\d+)?)%?\)?$)");
    // "..., up to +50% additional damage": the cap restates the stat (Indifference).
    static const std::regex kLimitRestated = re(R"(^(.*?),? up to \+?(\d+(?:\.\d+)?)% additional damage$)");
    if (std::regex_match(s, m, kLimit) || std::regex_match(s, m, kLimitRestated)) {
        limit = std::stod(m[2].str());
        s = m[1].str();
    }
    // A leading Block Chance, Knockback distance, Max Life/Mana/Energy Shield or Shockwave explosion count scaling clause (Crosser, Endless Frenzy): "For every +3% Attack or Spell Block Chance, +2% additional
    // damage" reads as "+2% additional damage for every +3% Attack or Spell Block Chance". Only values the engine
    // computes: other leading "for every" clauses stay unsupported until their value is modelled.
    static const std::regex kLeadingPer =
        re(R"(^for every (\+?[\d.]+% (?:(?:attack or spell |attack |spell )block chance|knockback distance)|)"
           R"(explosion generated by the supported skill recently|[\d.]+ max (?:life|mana|energy shield)(?: you have)?|)"
           // "For every 1% Fire Resistance, +3% Critical Strike Damage, up to +600%": the uncapped total (owner, 2026-11-02).
           R"([\d.]+% (?:fire|cold|lightning|erosion) resistance), ([+-]?\d.*)$)");
    if (std::regex_match(s, m, kLeadingPer)) s = m[2].str() + " for every " + m[1].str();

    // Trailing conditions, repeatedly ("... against Frozen enemies for ..." etc.).
    // "when having at least 3 ...", "when you have at least 8 stack(s) of Agility Blessing".
    static const std::regex kAtLeast =
        re(R"(^(.*) when (?:having|you have|there are) at least (\d+) (?:stacks? of )?(.+)$)");
    static const std::regex kOrMore = re(R"(^(.*) when affected by (\d+) or more (.+)$)");
    static const std::regex kWhenHaving = re(R"(^(.*) when (?:having|you have) (.+)$)");
    static const std::regex kWhile = re(R"(^(.*) while (not )?(.+)$)");
    // "+12% Spell Damage when holding a Shield": a Config switch, like "dual wielding".
    static const std::regex kWhenHolding = re(R"(^(.*) when holding an? (shield|one-handed weapon|two-handed weapon)$)");
    // Prophet: Mind Blade's "Adds 30% Physical Damage as Cold Damage when not wielding a Wand or Tin Staff" and "+25%
    // additional Cold Damage when wielding a Wand or Tin Staff": the worn weapon's switch (Build.cpp).
    static const std::regex kWhenWieldingWand = re(R"(^(.*) when (not )?wielding a wand or tin staff$)");
    // "+10% additional Base Damage for Two-Handed Weapons": the same switch as "when holding a two-handed weapon".
    static const std::regex kForTwoHanded = re(R"(^(.*) for two-handed weapons?$)");
    // "+25% additional damage for Main-Hand Weapons", "Adds 92 - 122 Physical Damage to the Main-Hand Weapon",
    // "+25% Main-Hand Weapon Attack Speed": only that hand's swings (owner: the sheet shows each hand's crit).
    static const std::regex kForHand = re(R"(^(.*?) (?:for|to) (?:the )?(main|off)-hand weapons?$)");
    static const std::regex kHandPrefix = re(R"(^([+-]?\d+(?:\.\d+)?% )(main|off)-hand weapon (.+)$)");
    // "+4% Cast Speed when Focus Blessing is active": the same as "while ... is active".
    static const std::regex kWhenActive = re(R"(^(.*) when (.+ is active)$)");
    static const std::regex kAgainstAffected = re(R"(^(.*) against enemies affected by (.+)$)");
    static const std::regex kAgainst = re(R"(^(.*) (?:against|to) (\w+) (?:enemies|targets?)$)");
    // "+20% additional Erosion Area Damage against Elites": the dummy is an Elite (owner); see kNotElite.
    static const std::regex kAgainstElites = re(R"(^(.*) against elites?$)");
    static const std::regex kIfCursed = re(R"(^(.*) if affected by curses.*$)");
    // "when unarmed": set when the build holds no weapon. "to enemies with Elemental Ailments": while the target has
    // one. "when no enemies are nearby": a Config switch, off against the dummy. "for manually used supported skill":
    // not a triggered cast (Config "skill triggered" off).
    static const std::regex kUnarmed = re(R"(^(.*) when unarmed$)");
    // "+(120–150)% Lightning Damage when your off-hand weapon slot is empty" (Thunder Branch): set from the worn gear.
    static const std::regex kOffHandEmpty = re(R"(^(.*) when your off-hand weapon slot is empty$)");
    // "When an Attack Skill is equipped in the second slot, +10% damage": the active skill slots in order (owner,
    // 2026-11-01); set from the build's skills. ASSUMED: the bonus is for every skill, not only that one.
    static const std::regex kSlotEquipped =
        re(R"(^when an? (attack|spell|empower) skill is equipped in the (second|third|fourth|fifth) slot, (.+)$)");
    static const std::regex kElementalAilments = re(R"(^(.*) to enemies with elemental ailments$)");
    static const std::regex kNoEnemiesNearby = re(R"(^(.*) when no enemies are (nearby|in proximity)$)");
    static const std::regex kWhenElite = re(R"(^(.*) when (?:there is )?an elite is (nearby|in proximity)$)");
    static const std::regex kLoneEnemy = re(R"(^(.*) near a lone enemy$)");
    static const std::regex kManuallyUsed = re(R"(^(.*) for manually used supported skill$)");
    // Life consumed recently (owner, 2026-11-01: worked out from the build's Life costs, SkillDps): "if you have consumed
    // more than 100% Life recently", "... more than +100% of Max Life recently", "if more than 15000 Life has been
    // consumed recently". Var "life consumed recently" is % of Max Life.
    static const std::regex kLifeConsumedPct =
        re(R"(^(.*) if you have consumed more than \+?([\d.]+)% (?:of max )?life recently$)");
    static const std::regex kLifeConsumedPoints = re(R"(^(.*) if more than ([\d.]+) life has been consumed recently$)");
    // "+50% Numbed Effect if Agility Blessing was consumed recently" (owner, 2026-11-03: up while something consumes that
    // Blessing; SkillDps sets the flag).
    static const std::regex kBlessingConsumed = re(R"(^(.*) if (focus|agility|tenacity) blessing was consumed recently$)");
    static const std::regex kBlessingConsumedFirst = re(R"(^if (focus|agility|tenacity) blessing was consumed recently, (.*)$)");
    static const std::regex kIfYouHave = re(R"(^(.*) if you have (.+)$)");
    static const std::regex kComboConsumed =
        re(R"(^(.*) if the combo finisher cast recently consumes at least (\d+) combo points?$)");
    // Never true for the main skill, which is cast, not triggered.
    static const std::regex kTriggered = re(R"(^(.*) when this skill is triggered$)");
    // "+20% additional Hit Damage for (the supported) skills cast by Spell Burst", "... for skills cast by
    // Spell Burst during the next 2 Spell Burst(s) activated after casting the supported skill".
    static const std::regex kCastByBurst = re(
        R"(^(.*) (?:for|to|dealt by) skills cast by (?:your )?spell burst)"
        R"((?: during the next \d+ spell burst activated after casting the supported skill)?((?: for every| for each| per) .+)?$)");
    // "+45% additional damage for 5 s after using Mobility Skills": a config switch, like Periodic Burst's buff.
    static const std::regex kAfterUsing = re(R"(^(.*) for [\d.]+ ?s after using (?:an? )?(\w+) skills?$)");
    // "+(110–150)% Attack Damage when Attack Block Chance is greater than 60%": a threshold on a computed value.
    static const std::regex kGreaterThan = re(R"(^(.*) when (.+) is greater than \+?(\d+(?:\.\d+)?)%?$)");
    // "+20% Sentry Damage when moving", "+27% additional damage ... after moving for more than 2 s".
    static const std::regex kMoving = re(R"(^(.*) (?:when moving|after moving for more than [\d.]+ ?s)$)");
    // "+15% Skill Effect Duration when on the Tide": a Config switch ("on the tide").
    static const std::regex kWhenOnThe = re(R"(^(.*) when on the (\w+)$)");
    // Demolisher: "+215% additional Hit Damage when the skill consumes Demolisher Charge", "... when Demolisher Charge is
    // consumed", "When consuming Demolisher Charge, this skill deals +90% additional Hit Damage". The engine applies
    // them to the share of casts that consume a charge.
    static const std::regex kConsumesDemolisher =
        re(R"(^(.*?)(?: for this skill)? when (?:the skill consumes|this skill consumes|consuming) demolisher charge$|)"
           R"(^(.*?)(?: for this skill)? when demolisher charge is consumed$)");
    static const std::regex kConsumingDemolisherFirst = re(R"(^when consuming demolisher charge, (?:this skill deals )?(.+)$)");
    if (std::regex_match(s, m, kConsumingDemolisherFirst)) {
        conditions.push_back({"consuming demolisher charge"});
        s = m[1].str();
    }
    // Caged Fury: "If you have moved 12m or more in the last 1s, ..." / "If you have moved less than 12m in the last
    // 1s, ...": a Config switch, "moved 12 m in the last 1 s", off by default (owner, 2026-10-28).
    static const std::regex kMovedInLast =
        re(R"(^if you have moved (?:(\d+(?:\.\d+)?) ?m or more|less than (\d+(?:\.\d+)?) ?m) in the last ([\d.]+) ?s, (.+)$)");
    if (std::regex_match(s, m, kMovedInLast)) {
        const bool less = m[2].matched;
        conditions.push_back({"moved " + (less ? m[2].str() : m[1].str()) + " m in the last " + m[3].str() + " s", less});
        s = m[4].str();
    }
    // Life, Mana and Energy Shield states (owner, 2026-11-02): Config switches worked out from the seals (Build.cpp).
    // "+20% Spell Damage at Low Mana", "... when not at Full Mana", "... when the Energy Shield is not low",
    // "... against Low Life enemies", "... against enemies at Low Life or Full Life".
    static const std::regex kLifeState = re(R"(^(.*?),? (?:when |while |if you are )?(not )?(?:at|on) (full|low) (life|mana|energy shield)$)");
    static const std::regex kShieldNotLow = re(R"(^(.*?),? when (?:the )?energy shield is (not )?low$)");
    static const std::regex kEnemyLowLife =
        re(R"(^(.*?) (?:against|to) (?:low life enemies|enemies at low life( or full life)?)$)");
    for (bool changed = true; changed;) {
        changed = false;
        if (std::regex_match(s, m, kLifeState)) {
            conditions.push_back({m[3].str() + " " + m[4].str(), m[2].matched});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kShieldNotLow)) {
            conditions.push_back({"low energy shield", m[2].matched});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kEnemyLowLife)) {
            conditions.push_back({m[2].matched ? "enemy at low life or full life" : "enemy at low life"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kConsumesDemolisher)) {
            conditions.push_back({"consuming demolisher charge"});
            s = m[1].matched ? m[1].str() : m[2].str();
            changed = true;
        } else if (std::regex_match(s, m, kWhenOnThe)) {
            conditions.push_back({"on the " + m[2].str()});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kMoving)) {
            conditions.push_back({"moving while attacking"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kGreaterThan)) {
            const double above = std::stod(m[3].str());
            conditions.push_back({{}, false, canonicalVar(m[2].str()), std::nextafter(above, above + 1.0)});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kAfterUsing)) {
            conditions.push_back({"used " + m[2].str() + " skill recently"});
            s = std::string(m[1].str());
            changed = true;
        } else if (std::regex_match(s, m, kCastByBurst)) {
            conditions.push_back({"cast by spell burst"});
            s = m[1].str() + m[2].str();   // a per clause after it stays
            changed = true;
        } else if (std::regex_match(s, m, kAtLeast) || std::regex_match(s, m, kOrMore)) {
            conditions.push_back({{}, false, canonicalVar(m[3].str()), std::stod(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kWhenHaving)) {
            conditions.push_back({canonicalFlag(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kWhile)) {
            conditions.push_back({canonicalFlag(m[3].str()), m[2].matched});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kForHand)) {
            conditions.push_back({m[2].str() + " hand"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kHandPrefix)) {
            conditions.push_back({m[2].str() + " hand"});
            s = m[1].str() + m[3].str();
            changed = true;
        } else if (std::regex_match(s, m, kForTwoHanded)) {
            conditions.push_back({"holding a two-handed weapon"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kWhenHolding)) {
            conditions.push_back({"holding a " + m[2].str()});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kWhenWieldingWand)) {
            conditions.push_back({"wielding a wand or tin staff", m[2].matched});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kWhenActive)) {
            conditions.push_back({canonicalFlag(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kAgainstAffected)) {
            conditions.push_back({canonicalFlag("affected by " + m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kAgainstElites)) {
            conditions.push_back({kNotElite, true});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kAgainst) && !m[1].str().ends_with(" chance")) {  // not "chance to Ignite targets"
            conditions.push_back({canonicalFlag(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kIfCursed)) {
            conditions.push_back({"cursed"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kUnarmed)) {
            conditions.push_back({"unarmed"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kSlotEquipped)) {
            conditions.push_back({m[1].str() + " skill in " + m[2].str() + " slot"});
            s = m[3].str();
            changed = true;
        } else if (std::regex_match(s, m, kOffHandEmpty)) {
            conditions.push_back({"off-hand slot empty"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kElementalAilments)) {
            conditions.push_back({{}, false, "elemental ailment types", 1.0});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kNoEnemiesNearby)) {
            conditions.push_back({m[2].str() == "nearby" ? kNotNearby : kNotInProximity});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kLoneEnemy)) {
            // A check for one enemy: the dummy counts as one (owner), while the player is nearby.
            conditions.push_back({kNotNearby, true});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kWhenElite)) {
            conditions.push_back({kNotElite, true});
            conditions.push_back({m[2].str() == "nearby" ? kNotNearby : kNotInProximity, true});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kManuallyUsed)) {
            conditions.push_back({"skill triggered", true});
            result.supportScoped = true;
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kComboConsumed)) {
            conditions.push_back({{}, false, "combo points consumed", std::stod(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kTriggered)) {
            conditions.push_back({"skill triggered"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kBlessingConsumed)) {
            conditions.push_back({m[2].str() + " blessing consumed recently"});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kBlessingConsumedFirst)) {
            conditions.push_back({m[1].str() + " blessing consumed recently"});
            s = m[2].str();
            changed = true;
        } else if (std::regex_match(s, m, kLifeConsumedPct)) {
            conditions.push_back({{}, false, "life consumed recently", std::stod(m[2].str()) + 1e-6});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kLifeConsumedPoints)) {
            conditions.push_back({{}, false, "life points consumed recently", std::stod(m[2].str()) + 1e-6});
            s = m[1].str();
            changed = true;
        } else if (std::regex_match(s, m, kIfYouHave)) {
            conditions.push_back({canonicalFlag(m[2].str())});
            s = m[1].str();
            changed = true;
        }
    }

    std::optional<PerStat> per;
    static const std::regex kPer = re(R"(^(.*) (?:for every|for each|per) \+?(\d+(?:\.\d+)?)?(%?) ?(.+)$)");
    if (std::regex_match(s, m, kPer) && m[4].str() != "second") {   // "per second" is a rate, not a scaling clause
        PerStat p;
        p.per = m[2].matched ? std::stod(m[2].str()) : 1.0;
        p.exact = !m[3].str().empty();
        p.var = canonicalVar(m[4].str());
        // Counts worked out from the build's rates are averages over time (0.5 Warcries cast recently: one, half the
        // time), so they count their fractions.
        if (p.var == "warcries cast recently" || p.var == "hits recently" || p.var == "mana consumed recently" || p.var == "mobility skills cast recently" ||
            p.var == "follower steep strikes recently" || p.var == "follower sweep slashes recently")
            p.exact = true;
        p.limit = limit;
        p.multiplies = result.multiplies;
        if (p.var == "metres moved recently" && !maxStacks && !limit) {   // fully on when moved recently: needs a cap
            result.error = "distance moved recently with no stack cap";
            return result;
        }
        p.maxSteps = maxStacks;   // "Stacks up to N times" stops the steps at N
        per = p;
        s = m[1].str();
    } else if (maxStacks) {
        PerStat p;
        p.var = "stacks";
        p.limit = limit;
        p.multiplies = result.multiplies;
        p.maxStacks = maxStacks;
        per = p;
    } else if (limit) {
        // A cap without a scaling clause belongs to rules like the Clockwork Core one, which build
        // their own PerStat; it is applied after parsing.
    }
    s = trim(s);

    // Compound lines: "+180 Spell Critical Strike Rating and +18% additional damage on Critical Strike", or two
    // sentences: "+230 Dexterity. -100 Strength and Intelligence" (the second with its sign, so "Lv. 20" stays whole),
    // or two parts joined by ";" ("-90% additional Sweep Slash Damage; +160% additional Steep Strike Damage").
    std::vector<std::string> cores;
    static const std::regex kAnd = re(R"(^(.+?)(?: and ([+-]?\d.*)|\. ([+-]\d.*)|; ([+-]?\d.*))$)");
    if (std::regex_match(s, m, kAnd)) {
        cores = {trim(m[1].str()), trim(m[m[2].matched ? 2 : m[3].matched ? 3 : 4].str())};
    } else {
        cores = {s};
    }
    // Lists: "-10% additional Attack Speed, -30% Attack Block Chance, and +55% additional Melee Damage".
    static const std::regex kListItem = re(R"(^([+-]?\d.+?),(?: and)? ([+-]\d.*)$)");
    for (std::size_t i = 0; i < cores.size(); ++i) {
        std::string c = cores[i];
        while (!c.empty() && c.back() == ',') c.pop_back();
        cores[i] = trim(c);
        if (std::regex_match(cores[i], m, kListItem)) {
            const std::string rest = trim(m[2].str());
            cores[i] = trim(m[1].str());
            cores.insert(cores.begin() + static_cast<std::ptrdiff_t>(i) + 1, rest);
            --i;   // the first part may hold another item
        }
    }

    std::vector<Mod> all;
    std::size_t inertCores = 0;
    for (const std::string& core : cores) {
        bool matched = false;
        std::string firstError;
        // A flag phrase as one part of a line ("Lucky Damage and +60% additional Max Damage").
        if (const auto flag = flagLines().find(core); flag != flagLines().end()) {
            all.push_back(make(flag->second, ModType::Flag, 1.0));
            continue;
        }
        for (const Rule& rule : rules()) {
            if (!std::regex_match(core, m, rule.pattern)) continue;
            std::vector<Mod> mods;
            std::string err;
            if (!rule.build(m, mods, err)) {
                if (firstError.empty()) firstError = err;
                continue;
            }
            all.insert(all.end(), mods.begin(), mods.end());
            matched = true;
            break;
        }
        // Penetration is never defence, whatever "resistance" in the wording suggests: a player penetration line
        // nothing matched is reported, not passed over (minions' own penetration stays inert).
        // ("+2 Penetration(s)" is a projectile passing through enemies, not this.)
        const bool penetration = contains(core, "penetrat") && contains(core, "resistance") && !contains(core, "minion");
        // Sealed Mana Compensation changes seals (Defence.cpp): a form nothing matched is reported, not passed over.
        const bool compensation = contains(core, "sealed mana compensation");
        if (!matched) {
            // A part with no DPS effect is passed over; the line's other parts still count ("-5% Physique and +8%
            // additional damage").
            // A rule that matched and failed with a reason wins over the inert keyword list.
            const bool inert = !penetration && !compensation && std::ranges::any_of(inertPatterns(), [&](const std::regex& r) {
                                   return std::regex_search(core, r);
                               });
            if (inert) {
                ++inertCores;
                continue;
            }
            result.error = firstError.empty() ? "no matching pattern for '" + core + "'" : firstError;
            return result;
        }
    }
    if (inertCores == cores.size()) {
        result.ok = true;
        result.inert = true;
        return result;
    }

    for (Mod& mod : all) {
        mod.conditions.insert(mod.conditions.end(), conditions.begin(), conditions.end());
        // "Adds X - Y Physical Damage to the Main-Hand Weapon" (Death's Touch) joins that weapon's base flat damage, so
        // the weapon's "% Gear Physical Damage" scales it (owner).
        const bool handed = std::any_of(mod.conditions.begin(), mod.conditions.end(),
                                        [](const Condition& c) { return c.flag == "main hand" || c.flag == "off hand"; });
        if (handed && mod.stat == "AddedDamageMin") mod.stat = "HandAddedMin";
        if (handed && mod.stat == "AddedDamageMax") mod.stat = "HandAddedMax";
        // "+15% Main-Hand Weapon Attack Speed" raises that weapon's own speed before the hands are averaged (owner's
        // sheet: Severed Wrist 1.5 x 1.15 = 1.72 with a 1.5 off hand shows 1.77 on both hands).
        if (handed && mod.stat == "AttackSpeed" && mod.type == ModType::Increased) mod.stat = "HandAttackSpeed";
        // An Elite nearby or targeted is always true on the dummy (owner): such lines count unless the Config says
        // the fight is not against an Elite, or (for "nearby") that the player stands further than 6 m away.
        bool nearbyToo = false;
        for (Condition& c : mod.conditions)
            if (c.flag == "an elite is nearby" && !c.negate) {
                c.flag = kNotElite;
                c.negate = true;
                nearbyToo = true;
            }
        if (nearbyToo) mod.conditions.push_back({kNotNearby, true});
        mod.anyTags |= anyTags;
        if (per) {
            if (mod.per) {
                result.error = "two scaling clauses";
                return result;
            }
            mod.per = per;
        } else if (limit && mod.per) {
            mod.per->limit = limit;
        }
        mod.source = source;
        mod.critBuffSeconds = result.critBuffSeconds;
        mod.castBuffSeconds = result.castBuffSeconds;
        if (!effectStat.empty()) {
            mod.effectStat = effectStat;
            mod.conditions.push_back({effectFlag});
        }
    }
    result.mods = std::move(all);
    result.ok = true;
    return result;
}

// Parsing is a pure function of the line text, and the UI reloads the whole build on every edit, so
// results are cached by line; only the source label differs between uses.
// Lines for the minions a skill summons (owner, 2026-11-03: player lines reach minions only when they say so). The text
// the line has without its minion words, or nothing: "+15% additional Physical Damage for Minions summoned by this
// skill" is its minions' "+15% additional Physical Damage", "Converts 100% of Physical Damage dealt by Minions summoned
// by this skill to Fire Damage" their conversion, "+29% Minion Max Life" their Max Life.
static std::optional<std::string> minionLine(const std::string& s) {
    static const std::regex kConvert =
        re(R"(^converts ([\d.]+)% of (\w+) damage dealt by (?:the )?minions summoned by (?:this|the supported) skill to (\w+) damage$)");
    static const std::regex kSummoned = re(R"(^(.+) for (?:the )?minions summoned by (?:this|the supported) skill((?: .+)?)$)");
    static const std::regex kLife = re(R"(^([+-]?[\d.]+% (?:additional )?)minion max life$)");
    static const std::regex kDouble = re(R"(^(\+?[\d.]+%) chance for (?:synthetic troop )?minions to deal double damage(.*)$)");
    static const std::regex kWhenDeal = re(R"(^when minions (?:summoned by this skill )?deal damage, ([+-]?[\d.]+% .+)$)");
    // Lines for every minion: their Penetration, added and converted damage, "+30% additional damage for Minions when ...".
    static const std::regex kForMinions = re(R"(^(.+ (?:penetration|additional damage|as \w+ damage)) for minions((?: when .+)?)$)");
    static const std::regex kMinionConvert = re(R"(^(converts [\d.]+% of )minion (\w+ damage to \w+ damage)((?: and adds .+ as \w+ damage)?)(?: for minions)?$)");
    std::smatch m;
    if (std::regex_match(s, m, kMinionConvert)) return m[1].str() + m[2].str() + m[3].str();
    // Banishment: Provision: affected while an Elixir is up. Vortex Heart: the full value, as your own line of this wording.
    static const std::regex kElixirMinions = re(R"(^(.+ additional damage) for minions affected by elixir effect$)");
    static const std::regex kMinionArea = re(R"(^minions' (area skills deal up to .+)$)");
    if (std::regex_match(s, m, kElixirMinions)) return m[1].str() + " while an elixir skill is active";
    if (std::regex_match(s, m, kMinionArea)) return m[1].str();
    if (std::regex_match(s, m, kForMinions)) return m[1].str() + m[2].str();
    if (std::regex_match(s, m, kConvert)) return "converts " + m[1].str() + "% of " + m[2].str() + " damage to " + m[3].str() + " damage";
    if (std::regex_match(s, m, kSummoned)) {
        // "14.75% additional Life" is their Max Life; "Attack, Cast, and Movement Speed" their speeds (Movement does
        // nothing on the dummy).
        static const std::regex kOwnLife = re(R"(^\+?([\d.]+)% (additional )?life$)");
        std::string own = m[1].str() + m[2].str();
        if (std::smatch lm; std::regex_match(own, lm, kOwnLife)) own = "+" + lm[1].str() + "% " + lm[2].str() + "max life";
        static const std::regex kSpeeds = re(R"(attack, cast, and movement speed)");
        own = std::regex_replace(own, kSpeeds, "attack and cast speed");
        return own;
    }
    if (std::regex_match(s, m, kLife)) return m[1].str() + "max life";
    if (std::regex_match(s, m, kDouble)) return m[1].str() + " chance to deal double damage" + m[2].str();
    if (std::regex_match(s, m, kWhenDeal)) return m[1].str();
    return std::nullopt;
}

ParseResult parseModLine(std::string_view line, const std::string& source) {
    static std::mutex mutex;
    static std::unordered_map<std::string, ParseResult> cache;
    ParseResult result;
    const std::string key(line);
    bool cached = false;
    {
        std::lock_guard lock(mutex);
        if (const auto it = cache.find(key); it != cache.end()) {
            result = it->second;
            cached = true;
        }
    }
    if (!cached) {   // parsed outside the lock, so threads ranking builds do not wait on each other's lines
        result = parseUncached(line, {});
        // A minion line's mods need the Minion tag, which only the minions' skills carry (SkillDps).
        if (const std::optional<std::string> own = minionLine(normalizeText(key))) {
            // Illusory Chimera's "Converts ... and adds ... for Minions" is two lines in one.
            const std::size_t joined = own->find(" and adds ");
            ParseResult minion = parseUncached(own->substr(0, joined), {});
            if (joined != std::string::npos && minion.ok) {
                const ParseResult added = parseUncached(own->substr(joined + 5), {});
                minion.ok = added.ok;
                minion.mods.insert(minion.mods.end(), added.mods.begin(), added.mods.end());
            }
            if (minion.ok && !minion.inert) {
                for (Mod& mod : minion.mods) mod.requiredTags |= bit(SkillTag::Minion);
                minion.line = result.line;
                result = std::move(minion);
            }
        }
        // "... you and your Minions" / "you or your Minions" (Radiation Field): yours, and your minions' with the auras
        // affecting them (owner, 2026-11-04; ASSUMED: the auras affecting you).
        if (const std::string text = normalizeText(key); result.ok && !result.inert &&
                                                          (text.find("you and your minions") != std::string::npos ||
                                                           text.find("you or your minions") != std::string::npos)) {
            const std::size_t n = result.mods.size();
            for (std::size_t i = 0; i < n; ++i) {
                // Its damage and speed lines; a trigger "when you or your Minions deal damage" is yours once.
                if (result.mods[i].stat != "Damage" && result.mods[i].stat != "AttackSpeed" && result.mods[i].stat != "CastSpeed") continue;
                Mod mod = result.mods[i];
                mod.requiredTags |= bit(SkillTag::Minion);
                result.mods.push_back(std::move(mod));
            }
        }
        // A cut to the enemy's resistance read as Penetration ("-35% Elemental Resistance for enemies within 20m") is a
        // debuff on the enemy, so it reaches minions' hits too (owner, 2026-11-03); "Damage penetrates ..." is yours.
        if (const std::string text = normalizeText(key); text.find("resistance") != std::string::npos &&
                                                          text.find("penetrat") == std::string::npos &&
                                                          (text.find("enem") != std::string::npos || text.find("the target") != std::string::npos))
            for (Mod& mod : result.mods)
                if (mod.stat == "Penetration" && mod.group.empty()) mod.group = kEnemyDebuffGroup;
        // The per clause in front, when nothing reads the line as written: "For every +40% Spell Burst Charge Speed,
        // +30% additional Hit Damage for skills cast by Spell Burst, up to +180%" is read as "+30% additional ... for
        // every +40% spell burst charge speed, up to +180%"; a cap that repeats the stat ("up to +16% additional Spell
        // Damage") keeps its number.
        static const std::regex kForEveryFirst =
            re(R"(^for every ([^,]+?) ?, ([+-]?[\d.]+% [^,]+?)(?: ?, up to ([+-]?[\d.]+%)(?: [a-z ]+)?)?\.?$)");
        const std::string text = normalizeText(key);
        // "+50% Critical Strike Rating and Critical Strike Damage if ...": one line, two stats, the same qualifiers.
        if (const auto both = text.find("critical strike rating and critical strike damage");
            !result.ok && both != std::string::npos) {
            const std::string head = text.substr(0, both), tail = text.substr(both + 49);
            ParseResult rating = parseUncached(head + "critical strike rating" + tail, {});
            ParseResult damage = parseUncached(head + "critical strike damage" + tail, {});
            if (rating.ok && damage.ok) {
                rating.mods.insert(rating.mods.end(), damage.mods.begin(), damage.mods.end());
                result = rating;
            }
        }
        // Keep It Up: "When triggering a Critical Strike, gains the following buff for the next 4s: +7% additional damage
        // and -25% Critical Strike Rating on Critical Strike. Interval: 0.5s". tlidb /cn/: 暴击时，在接下来的 4 秒内获得增益：
        // 暴击时额外 +7% 伤害，-25% 暴击值 ("on crit" belongs to the damage). Each crit, at most one per interval, adds a
        // stack with its own 4 s, and the stacks add into one multiplier (owner, 2026-11-01): up to 8 stacks, x1.56.
        static const std::regex kCritBuffPair =
            re(R"(^when triggering a critical strike, gains the following buff for the next ([\d.]+) ?s: (.+?) and (.+?) on critical strike)"
               R"((?:\.? ?interval: ?([\d.]+) ?s)?(?: ?\(max active divinity: \d+\))?\.?$)");
        if (std::smatch cm; !result.ok && std::regex_match(text, cm, kCritBuffPair)) {
            const std::string buff = "gains a buff on critical strike: ", seconds = " for " + cm[1].str() + " s";
            ParseResult first = parseUncached(buff + cm[2].str() + " on critical strike" + seconds, {});
            ParseResult second = parseUncached(buff + cm[3].str() + seconds, {});
            if (first.ok && second.ok) {
                first.mods.insert(first.mods.end(), second.mods.begin(), second.mods.end());
                if (cm[4].matched)
                    for (Mod& mod : first.mods) mod.critBuffInterval = std::stod(cm[4].str());
                first.line = result.line;
                result = first;
            }
        }
        if (std::smatch fm; !result.ok && std::regex_match(text, fm, kForEveryFirst)) {
            ParseResult moved = parseUncached(fm[2].str() + " for every " + fm[1].str() +
                                                  (fm[3].matched ? ", up to " + fm[3].str() : ""), {});
            if (moved.ok) result = moved;
        }
        std::lock_guard lock(mutex);
        cache.emplace(key, result);
    }
    for (Mod& mod : result.mods) mod.source = source;
    return result;
}

std::vector<ParseResult> parseModText(std::string_view text, const std::string& source) {
    std::vector<ParseResult> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!normalizeText(line).empty()) out.push_back(parseModLine(line, source));
        start = end + 1;
    }
    return out;
}

} // namespace tob
