#pragma once

#include "tob/Build.h"
#include "tob/Calc.h"
#include "tob/Defence.h"

#include <string>
#include <vector>

namespace tob {

namespace constants {
inline constexpr double kBaseSpellCritRating = 500.0;     // confirmed via the character sheet
inline constexpr double kMainStatDamagePerPoint = 0.5;    // % additional damage per main-stat point (confirmed)
inline constexpr double kLevelDamageTo30 = 1.10;          // per level 21..30 (confirmed)
inline constexpr double kLevelDamageAbove30 = 1.08;       // per level above 30 (confirmed)
inline constexpr double kBaseFrostbiteRating = 10.0;
inline constexpr double kFrostbiteRatingCap = 120.0;
inline constexpr double kFrozenAt = 100.0;   // Frozen at a Frostbite Rating of 100 or more (owner, 2026-10-25)
// Frozen non-boss enemies are Frost-Sealed for 1 s every 3 s (in-game tooltip; seen on the dummy, 2026-10-25).
inline constexpr double kFrostSealDuration = 1.0;
// Rosa | Unsullied Blade's Max Mercury Pts (owner, 2026-11-01; not on tlidb). Config "max mercury pts" overrides it.
inline constexpr double kDefaultMaxMercuryPts = 100.0;
inline constexpr double kFrostSealInterval = 3.0;
inline constexpr double kBaseMaxBlessings = 4.0;
inline constexpr double kBaseMovementSpeed = 6.5;   // metres a second (tlidb Movement Speed manual)
inline constexpr double kRecentlySeconds = 4.0;     // "recently" = the last 4 s (owner)
// Channelled skills' own rates (cards, owner's dummy tests 2026-10-27; see SkillDps.cpp).
inline constexpr double kThundercloudMaxFrequencyStacks = 9.0;   // "Attack Frequency reaches max at 9 channeled stacks"
inline constexpr double kRingOfBladesMaxBlades = 5.0;            // "up to 5 Projectile(s)"
inline constexpr double kHowlingGaleFrequency = 1.5;             // "Base Attack Frequency: 1.5"
inline constexpr double kElectricFieldSeconds = 2.0;    // Charged Pummel: "The Electric Field lasts 2s."
inline constexpr double kElectricFieldPerStack = 0.2;   // "Each channeled stack grants +0.2s Electric Field Duration."
inline constexpr double kElectricFieldTick = 0.3;       // "The Electric Field deals damage once every 0.3s"
inline constexpr double kEliteEnemyCount = 5.0;     // an Elite counts as 5 enemies for enemy counts (owner)
inline constexpr double kMaxBlurRating = 100.0;       // gaining Blur gives 100 Rating, the max (tlidb Blur manual)
inline constexpr double kBlurDecayPerSecond = 10.0;   // Rating lost per second; Blur ends at 0 (tlidb Blur manual)
inline constexpr double kBaseMaxTangles = 2.0;
inline constexpr double kMaxTangleCap = 4.0;
inline constexpr double kDualWieldAttackBlock = 30.0;
inline constexpr double kDualWieldAttackSpeed = 10.0;   // additional
inline constexpr double kMarkDamageTaken = 30.0;       // Spectral Slash's Mark: additional damage taken from the skill
inline constexpr double kFerocityPhysical = 10.0;      // Ferocity: +10% additional Physical Damage (tlidb)
inline constexpr double kShadowLaterHit = 0.3;        // Shadows after the first on one enemy: -70% additional (tlidb)
inline constexpr double kMarkCritDamageTaken = 10.0;   // Mark (owner): +10% additional Critical Strike Damage taken
inline constexpr double kScorchResistanceCut = 20.0;   // Scorch in place of Ignite (owner, 2026-11-03): -20% resistances
inline constexpr int kUnfiredBoltHoldCap = 10;
inline constexpr double kRippleInterval = 0.03;   // Spell Ripple's "Interval: 0.03s": one timer for all Pulses (owner)
inline constexpr double kMaxActionsPerSecond = 30.0;   // the game's attack and cast speed cap (owner)
// The game's damage cap (owner): 3T per player in every 6 frames, at 30 frames a second, so 15T a second.
inline constexpr int kFramesPerSecond = 30;
inline constexpr int kDamageCapFrames = 6;
inline constexpr double kDamageCapPerWindow = 3e12;
inline constexpr double kDamageCapPerSecond = kDamageCapPerWindow * kFramesPerSecond / kDamageCapFrames;
inline constexpr double kMultistrikeAttackSpeed = 20.0;      // increased attack speed for the extra attacks
inline constexpr double kSpellBurstRechargeSeconds = 2.0;   // full recharge at base speed, any Max Spell Burst
// Ill Omen (the game's Help): an Elite gains a stack per 5% of its Max Life in Damage Over Time taken; 10 stacks deal
// True Damage equal to 20% of its Max Life.
inline constexpr double kMaxSentries = 4.0;   // Sentries up at once in a map (tlidb Sentry manual)
// Stalker (tlidb keyword): "+13% additional damage during Multistrike for every stack of Stalker. Initial max stacks: 3".
// Youga: the Spacetime Illusion casts the main skill once every 1.5 s; Torment (tlidb keyword) is +5% additional
// Damage Over Time per stack, up to 3.
inline constexpr double kIllusionInterval = 1.5;
inline constexpr double kTormentPerStack = 5.0;
inline constexpr double kTormentMaxStacks = 3.0;
inline constexpr double kStalkerBaseStacks = 3.0;
inline constexpr double kStalkerDamagePerStack = 13.0;
inline constexpr double kIllOmenEliteThreshold = 5.0;
inline constexpr double kIllOmenMaxStacks = 10.0;
inline constexpr double kIllOmenTrueDamage = 20.0;
inline constexpr double kIllOmenMaxEfficiency = 100.0;   // Cumulative Efficiency's maximum (the game's Help)
// Escapist (tlidb hovers): Whimsy Signal +20% additional Spell Damage taken; a Whimsy Explosion takes 100 Whimsy Essence
// and restores 25 Ingenuity Essence; Ingenuity Overload takes 100 and casts the Main Skill with +200% additional Max
// Spell Burst (3x). Contingency Inspiration Machines last 5 s (hover "Unable to move for 5s"; the owner's clip).
inline constexpr double kWhimsySignalBase = 20.0;
inline constexpr double kWhimsyExplosionCost = 100.0;
inline constexpr double kIngenuityPerExplosion = 25.0;
inline constexpr double kIngenuityOverloadCost = 100.0;
inline constexpr double kOverloadBurstMultiple = 3.0;
inline constexpr double kContingencyMachineSeconds = 5.0;
} // namespace constants

struct DpsFactor {
    std::string name;
    double value;
};

// One part of a multi-part attack (e.g. Ice Shot's lances and explosion).
struct ComponentDps {
    std::string name;
    double dps = 0.0;
    bool included = true;   // config flag "exclude <name>" leaves it out of the total
};

// Damage over time from a damaging ailment (Ignite, Wilt, Trauma).
struct AilmentDps {
    std::string name;
    double dps = 0.0;
    double stacks = 0.0;        // average active stacks (Ignite/Trauma: uptime of their single stack)
    double baseDamage = 0.0;    // per stack per second, before scaling
};

// One row of the character sheet: a total as the in-game sheet shows it, and every source behind it.
struct SheetSource {
    std::string source;   // "Gear: Belt: Arcanist Girdle", "Base"
    std::string value;    // "+52% bonus", "+15% additional", "+80"
};
struct SheetStat {
    std::string group;    // "Attributes", "Damage", "Critical Strike", ...
    std::string name;
    std::string value;
    std::vector<SheetSource> sources;
};

struct SkillDpsResult {
    std::vector<ComponentDps> components;
    std::vector<SheetStat> sheet;   // character-sheet totals for the main skill, in display order
    DamageByType sheetRanges{};     // attacks: the main hand's hit per type at 100% weapon damage, before crit and the enemy
    std::vector<AilmentDps> ailments;
    // Vendetta's Sting: the gap between Vendetta casts and the time one takes (s), 0 without it.
    double vendettaInterval = 0.0, vendettaCastTime = 0.0;
    // Vendetta's own crit chance (uncapped, 0-1+), the main-skill casts each Vendetta triggers (1 + Feline Fury's extra
    // trigger chance), and the triggered casts' average excess-crit damage multiplier.
    double vendettaCrit = 0.0, vendettaTriggers = 1.0, vendettaExcessFactor = 1.0;
    // Vengeful Night Wraith: Phantom Vendettas a Vendetta cast, and their triggered casts' damage multiplier. Endless
    // Vendetta: the burst's length (s) and casts.
    double vendettaPhantoms = 0.0, vendettaPhantomFactor = 1.0, endlessBurst = 0.0;
    int endlessCasts = 0;
    double hitDps = 0.0;        // dps = hitDps + ailment DPS + reapingDps + explosionDps + deteriorationDps (+ illOmenDps)
    double reapingDps = 0.0;
    double explosionDps = 0.0;  // Burning Shot's explosion: a share of the Ignite DPS, once per cooldown
    double rippleDps = 0.0;     // Spell Ripple's Pulses: a share of the hits' final damage
    double deteriorationDps = 0.0;
    double baptismDps = 0.0;    // Rosa's Mercury Baptism: the recorded share of Elemental attack hits, as True Damage
    double realmUptime = 0.0;   // Rosa's Realm of Mercury: share of the time it is up
    double turbulenceDps = 0.0; // Youga's Spacetime Turbulence: the recorded share of DoT and Reaping, as True Damage
    double coldPulseDps = 0.0;  // Gemma's Cold Pulse (Frostbitten Heart): its own hits, in dps
    // Rehan's Anger: Burst's DPS (for Berserk's share of the time, in dps), its cooldown (s) and Bursts a second while
    // Berserk; Max Rage, the build-up to it (s), Berserk's length (s; 0 when it never ends) and its share of the time.
    double burstDps = 0.0, burstCooldown = 0.0, burstsPerSecond = 0.0;
    double maxRage = 0.0, rageBuildUp = 0.0, berserkDuration = 0.0, berserkUptime = 0.0;
    // Burst's own calculation (sheet, breakdown), its DPS and rates over the whole time (Berserk's share), for the app to
    // show as a skill of its own (owner, 2026-11-09). Its dps is burstDps; dps above includes it.
    std::shared_ptr<const SkillDpsResult> burst;
    // Seething Silhouette's Seething Spirit: its DPS over the whole time (it attacks while Berserk; dps above includes it)
    // and its own calculation, shown as a skill of its own as Burst is (owner, 2026-11-09).
    double seethingSpiritDps = 0.0;
    std::shared_ptr<const SkillDpsResult> seethingSpirit;
    std::string seethingSpiritSkill;   // the skill it casts
    // The main skill's Life costs (skillCosts): a flat Life cost per cast (Life points), and "consumes X% of current Life"
    // per cast and per second (%). Seething Silhouette's Life swing reads them (owner, 2026-11-09).
    double lifeCostPerCast = 0.0, lifeConsumedPerCast = 0.0, lifeConsumedPerSecond = 0.0;
    double focusDps = 0.0;      // Focus skills' strikes (Acute Strike, Glacial Spikes, ...), in dps
    double illOmenDps = 0.0;    // Ill Omen's True Damage on an Elite; in dps only with Config "ill omen" (the dummy never stacks it)
    double dps = 0.0;
    double uncappedDps = 0.0;       // dps before the game's damage cap (equal unless Config "damage cap" lowers dps)
    double averageHit = 0.0;        // one projectile, after every factor
    double castsPerSecond = 0.0;
    double magusEnhancedPerSecond = 0.0;   // a Spirit Magus' Enhanced Skill uses a second (each Magus)
    double magusUltimatePerSecond = 0.0;   // its Ultimates a second
    double magusUsesPerSecond = 0.0;       // all its skill uses a second (Savage Growth counts them)
    double hitsPerCast = 0.0;       // after shotgun falloff
    double tangles = 1.0;
    double projectiles = 1.0;       // whole projectiles per cast or attack
    double actionsPerSecond = 0.0;  // casts or attacks landing a second, Spell Burst casts included (0: castsPerSecond)
    double critChance = 0.0;
    double critMultiplier = 1.0;
    double critHitRatio = 1.0;      // a crit hit over a non-crit one (crit multiplier x "on crit" multipliers)
    double doubleDamageChance = 0.0;
    double tripleDamageChance = 0.0;     // rolled before Double Damage (owner, 2026-11-03)
    double quadrupleShare = 0.0;         // of the Double Damage hits, the share that deal Quadruple instead
    double deteriorationStacksPerSecond = 0.0;
    double cappedWindows = 0.0;     // share of 0.2 s windows over the damage cap (Config "damage cap per window")
    double unfiredBolts = 0.0;
    double multistrikeAttacks = 1.0;     // expected attacks per Multistrike chain (1 = no Multistrike)
    double spellBurstsPerSecond = 0.0;   // activations; each casts the spell Max Spell Burst times
    double spellBurstCasts = 0.0;        // casts per activation
    double frostbiteRating = 0.0;
    double igniteChance = 0.0;      // per hit, 0-1 (Flame Focus gains Focus Pts per Ignite inflicted)
    double blurRating = 0.0;   // time-average Blur Rating (or the Config value)
    double blurCycle = 0.0;    // seconds between Blur ending or being refreshed (0 = no Blur)
    bool blurRefreshed = false;   // Valerie's refresh: lost and gained each cycle, never gone
    std::vector<DpsFactor> factors; // every multiplier on the hit, for breakdowns and tests
    Breakdown breakdown;
    Defences defences;   // Max Life, Mana, Energy Shield and seals (not shown in the app yet)
};

// Hit DPS of the build's main skill against the configured enemy.
SkillDpsResult calculateMainSkillDps(const BuildState& build);

// Full DPS (owner, 2026-10-31): the main skill plus every other active skill marked "full_dps" on the Skills tab, for
// builds whose damage comes from skills that are not the main skill (a main skill kept to trigger a Pactspirit like
// Kitty Express). ASSUMED: each included skill is worked out as if it were the main skill, with the rest of the build
// as it is, and the skills' DPS add up.
struct FullDpsPart {
    std::string skill;
    double dps = 0.0;
    bool main = false;
    SkillDpsResult result;   // the skill's whole calculation (sheet, breakdown) as the main skill
};
struct FullDpsResult {
    double dps = 0.0;
    std::vector<FullDpsPart> parts;   // the main skill first, then the included skills in slot order
};
// `mainResult` is the main skill's result when the caller already has it.
FullDpsResult calculateFullDps(const GameData& data, const nlohmann::json& build, const SkillDpsResult* mainResult = nullptr);

// Config "damage cap": the game's 3T per 6 frames, on the average or per window; Ill Omen's True Damage is left uncapped.
SkillDpsResult withDamageCap(SkillDpsResult r, const Config& cfg);

// Whether calculateMainSkillDps reads this stat. Parsed mods of other stats are recognised but not
// modelled yet (e.g. weapon-local stats until attack DPS exists); the coverage report shows them.
bool isModelledStat(std::string_view stat);

// x1.10 per level 21..30 and x1.08 per level above 30.
double skillLevelDamageMultiplier(int level);

} // namespace tob
