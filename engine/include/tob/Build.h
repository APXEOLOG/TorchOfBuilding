#pragma once

#include "tob/Calc.h"
#include "tob/ModDB.h"

// Only names json; the .cpp files that use it include <nlohmann/json.hpp> (keeps the engine build fast).
#include <nlohmann/json_fwd.hpp>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace tob {

struct GameData;

// One modifier line from the build and what the parser made of it (feeds the coverage report).
struct LineReport {
    std::string source;
    std::string line;
    bool ok = false;
    bool inert = false;
    std::string error;
};

// The damaging skill being calculated, with the facts read from its tlidb card.
struct MainSkill {
    std::string name;
    TagMask tags = 0;
    int level = 20;
    DamageType damageType = DamageType::Physical;
    double baseMin = 0.0;           // level-20 base damage; higher levels use the per-level multiplier
    double baseMax = 0.0;
    double manaCost = 0.0;          // the card's Mana Cost x its supports' Mana Cost Multipliers (fixed at every level, owner, 2026-11-06)
    double baseCastSpeed = 1.0;
    double addedDamageEffectiveness = 1.0;  // multiplies flat "Adds X - Y Damage" (level-20 card value)
    std::vector<std::string> mainStats;
    bool clockworkCore = false;     // supported by Clockwork Core: hits are multiplied by Tangle count
    bool spellTangle = false;       // supported by Spell Tangle: cast as Tangles too, which sit on minions
    bool autoCast = false;          // cast by an Activation Medium (not Still Attack / Motionless), not by hand
    bool neverByHand = false;       // its slot's "Cast by hand" box is off: only triggers cast it (owner, 2026-12-04)
    bool triggerCanBurst = false;   // its medium (Burst Activation) still lets it activate Spell Burst
    std::string medium;             // the Activation Medium it is slotted on, if any

    // Attacks: one entry per hit component ("Icy Lances: Deals 407% Weapon Attack Damage"). Conversions are mods
    // ("ConvertDamage"), from the card like any other line.
    // Combo skills (tag Combo): the components are the stages "combo starter 1", "combo starter 2" and "combo
    // finisher", used one after the other.
    struct AttackComponent {
        std::string name;           // lowercase, e.g. "icy lances", "explosion"
        double weaponDamagePct = 0.0;
        double hits = 1.0;          // "Deals 6 hit(s) of damage in total"
        int hitsPerPointCap = 0;    // Finisher: one more hit (or Clone) per Combo Point consumed, up to this many
        int baseExtraHits = 0;      // extra hits before any points (Spectral Slash always has 1 Clone)
        double extraHitFalloffPct = 0.0;   // those extra hits' shotgun falloff ("Clones' Shotgun Effect is 70%")
        bool inflictsMark = false;  // "On hit, inflicts Mark to the enemy" (Spectral Slash's Starter 1)
    };
    std::vector<AttackComponent> attackComponents;

    // Spells: every labelled "Deals X-Y ... Damage" part ("Fire Beam:", "Fire Explosion:"), lowercase names. The first
    // is baseMin/baseMax; channelled skills give the others their own rate (SkillDps).
    struct SpellPart {
        std::string name;
        double min = 0.0;
        double max = 0.0;
    };
    std::vector<SpellPart> spellParts;
    // The skill's own damage over time: "Deals 981 Spell Erosion Damage every second" (level-20 card value, of
    // damageType). One instance, refreshed while the skill keeps it up (SkillDps).
    double dotPerSecond = 0.0;
    double dotDuration = 0.0;   // > 0: each cast's damage over time lasts this long (Melting Strike's 1 s), refreshed

    struct Projectiles {
        // Projectiles (owner, 2026-10-27): base count from the card ("fires 2 Projectiles in its base state"), +1 per +1
        // Projectile Quantity unless the card says the skill's projectiles ignore it (or the skill counts its own: see
        // SkillDps). shotgunFalloffPct > 0 or hasShotgun: later projectiles also hit the same target.
        double base = 1.0;
        std::string component;   // the attack part the card's projectiles belong to (Frost Spike's "icy blade")
        bool quantityApplies = false;
        bool hasShotgun = false;
        // "The beams fired by the skill can hit the same enemy" (High Energy Beam, Scorching Beam): every beam hits the dummy,
        // later ones at the Shotgun falloff (owner, 2026-11-03), so "+N Beams" adds hits.
        bool beamsHitSame = false;
        bool cannotReturn = false;   // "Projectiles from this skill cannot return" and the like (the card)
        // "... cannot Penetrate, Jump, Return, or Recall" (Psionic Missile): Recall is its own keyword, and some
        // Projectiles that cannot return can still be Recalled (owner, 2026-11-10).
        bool cannotRecall = false;

        // Homing Frost Bolt style multi-projectile casts (0 = not used).
        double extraPer = 0.0;    // +1 projectile per this much Projectile Quantity
        int extraCap = 0;
        double shotgunFalloffPct = 0.0;     // later projectiles hitting the same target deal (100 - this)%
        double condensationTime = 0.0;      // seconds; > 0 enables the unfired-bolt model
        double condensationCastSpeedEfficiency = 0.0;
        // Forking skills (Forking Thunder): a hit forks into forkProjectiles (+ Projectile Quantity, up to forkQuantityCap),
        // each of which forks again, `forks` times in all. The forked ones miss the dummy (owner); lines count them.
        int forks = 0;
        double forkProjectiles = 0.0;
        double forkQuantityCap = 0.0;
        // Thunder Core: "If the player is within 10m from the Sentry, the skills cast by the Sentry can Jump at the same enemy
        // repetitively" (the player stands by it): each Jump hits the dummy again.
        bool jumpsRepeat = false;
    };
    Projectiles projectiles;

    struct Terra {
        // Terra skills (tlidb Terra manual, owner 2026-10-28). Card facts: the Terra's duration, the base max Terra Charge
        // stacks and the seconds to restore one. Eruption skills (Fallen Star, Tidewell, Haunting Abomination, Storm Field)
        // hit every eruptionInterval s, shortened by Cast Speed (and additional Cast Speed when eruptionMoreCastSpeed),
        // eruptionHits at a time (0 = the skill's projectile count).
        double duration = 0.0;
        double chargeMax = 0.0;
        double chargeRestore = 0.0;
        double eruptionInterval = 0.0;
        double eruptionHits = 0.0;
        double barrageWaveToHit = 0.0;      // Fallen Star: share of "damage increase per wave" its Comets' hits take
        bool eruptionMoreCastSpeed = false;
        bool eruptionFixed = false;         // Nether Grasp: Cast Speed does not shorten the interval (owner)
    };
    Terra terra;

    struct Sentry {
        // Sentry skills (tlidb Sentry manual): each Sentry casts every `interval` s ("Deals damage once every 1s"), or at
        // the weapons' attack speed (Einherjars), sped up by Cast Frequency; the card's base Sentry quantity.
        double interval = 0.0;
        bool weaponSpeed = false;
        double baseQuantity = 0.0;
    };
    Sentry sentry;

    // Each level past 20 multiplies the damage by (1 + this), in place of the usual per-level multiplier (0: the usual).
    // Burst (owner, 2026-11-09): +10% additional a level.
    double levelDamageStep = 0.0;
    double cardCooldown = 0.0;          // the card's "Cooldown", seconds before Cooldown Recovery Speed
    // "Cooldown cannot be reduced below 0.2s" / "cannot be increased above 24s" (the card; owner, 2026-11-03: applied).
    double cooldownFloor = 0.0, cooldownCeiling = 0.0;   // 0: none
    // The attack part that comes once per Multistrike chain, on its last attack (Ghost Blade's "explosion").
    std::string chainEndComponent;
    // Other hits landing with each hit of the skill, each taking added damage like it: Flame Jet's Fire Bombs, Storm
    // Field's Thunderstrike (only when Currents hit at least minTargets targets).
    struct ExtraHit {
        std::string name;
        double min = 0.0, max = 0.0, count = 1.0;
        double minTargets = 0.0;
    };
    std::vector<ExtraHit> extraHits;
    bool dotRandomRoll = false;         // Voltaic Ripple: the DoT rolls 50%-150% each time
    // True Flame Immolation: the hit's damage is per Focus and Tenacity Blessing stack consumed; after each cast it
    // grants this share of their max stacks for every 1% Cooldown Recovery Speed.
    bool damagePerBlessingConsumed = false;
    double blessingRefillPerRecovery = 0.0;

    // Synthetic Troop skills (tlidb Summon and Synthetic Troop manuals; owner, 2026-11-03): the damage is the troops',
    // each casting its minion skills on its own (minions.json). A minion skill deals "X% of Base Damage", the Synthetic
    // Troop table's damage at the skill's level (it stops changing above Lv. 20, where the level multiplier takes over).
    struct MinionSkill {
        std::string name;
        TagMask tags = 0;
        DamageType damageType = DamageType::Physical;
        double baseDamagePct = 0.0;
        double castSpeed = 1.0;
        double cooldown = 0.0;
        double addedDamageEffectiveness = 1.0;
        // Hits per use: with a Shotgun Effect all the card's waves or projectiles hit, later ones at the falloff;
        // without one, a single projectile hits (owner, 2026-11-03).
        double hits = 1.0;
        double rolls = 1.0;              // hits landing a use, each rolling for ailments (the waves or projectiles)
        std::vector<Mod> buffs;          // "Gains a buff when casting this skill: ...", castBuffSeconds its duration
        double nextBonusPct = 0.0;       // Blitz Strike: "+100% additional damage for the next Burst Hammer cast ..."
        std::string nextSkill;
        std::vector<Mod> own;            // the card's own conversion and ailment lines (Frostclaw, Sin of the Fallen)
        bool withSummon = false;         // cast when you cast the troop skill (Grim Phantom's Destructive Light Cannon)
        bool selfDestruct = false;       // Moto's Charge Calling: each troop explodes once per summon (Troops.cpp)
        std::vector<std::string> mainStats;   // the card's Main Stat: yours add damage, as to your own skills
        bool persistent = false;         // "Deals Persistent Fire Damage": that much a second (Pyromania, owner 2026-11-03)
        double persistentSeconds = 0.0;  // an Empower Skill's: only while its buff lasts (0: while it is cast)
        bool enhanced = false;           // a Spirit Magus' Enhanced Skill, its Base Skill's use by the Enhanced chance
        bool ultimate = false;           // a Spirit Magus' Ultimate, cast only in Full Bloom or by a Merged Magus (Vigilant)
        bool empower = false;            // a Spirit Magus' Empower Skill
        double sharedHits = 1.0;         // an Enhanced Skill's hits a use: back-to-back procs share one use (dummy clips, ASSUMED)
        // Frost Release's Euphoria: the next N hits of the Magus' other skills deal +X% additional Hit Damage, Y less each.
        int euphoriaUses = 0;
        double euphoriaPct = 0.0;
        double euphoriaStep = 0.0;
        double euphoriaSeconds = 0.0;
    };
    struct Minions {
        std::vector<MinionSkill> skills;
        // A support on the troop skill applies to the minions' skills by their tags (owner, 2026-11-04): by its source, the
        // tag its "Supports Projectile Skills." names.
        std::map<std::string, TagMask> troopSupportTags;
        double baseDamage = 0.0;
        double critRating = 0.0;     // the table's "Critical strike rating" (500)
        double critDamage = 150.0;   // its "Critical strike damage", the crit multiplier in % (150)
        int troops = 0;                    // troops summoned, after Max Summonable, the map's 6 and halving
        bool troopsAutoSummon = false;     // "automatically summons" (Grim Phantom): recasts never resummon them
        int magusStage = 0;                // a Spirit Magus' Stage from its Growth (0: not a Spirit Magus)
    };
    Minions minions;
};

// A weapon after its own (local) modifiers, per the confirmed rules:
//   damage  = (base + "Adds ... to the gear") x (1 + "% Gear <type> Damage") per damage type
//   speed   = base attack speed x (1 + "% gear Attack Speed")
//   crit    = base crit rating x (1 + "% Critical Strike Rating for this gear")
// Global modifiers apply on top of these in the DPS calculation.
struct WeaponStats {
    std::string slot;
    DamageByType damage{};
    std::array<double, kDamageTypeCount> gearDamageScale{1, 1, 1, 1, 1};   // 1 + "% Gear <type> Damage", for hand-added damage
    double attackSpeed = 0.0;
    double baseAttackSpeed = 0.0, gearAttackSpeedInc = 0.0;   // attackSpeed = base x (1 + gear inc / 100)
    double critRating = 0.0;
};

// Energy to unlock each support skill slot, slots 1-5 (owner's screenshot).
inline constexpr double kActiveSupportSlotEnergy[5] = {0, 10, 15, 50, 100};
inline constexpr double kPassiveSupportSlotEnergy[5] = {10, 10, 15, 50, 100};

// Command's sources (owner, 2026-11-10), for the Dummy to step it tick by tick: gains a second that are always up (gear,
// talents, slates), gains only while the troops fight (Maniacal Army, on a minion crit: group "combat"), bursts (amount,
// seconds between: Dark Gate's Euphoria), the cap, the average the calculation used, and the Command values where a line
// that reads Command steps (thresholds and "for every N Command").
struct CommandGains {
    double idle = 0.0, combat = 0.0, cap = 100.0, average = 0.0;
    std::vector<std::pair<double, double>> bursts;
    std::vector<std::string> burstSkills;   // the skill whose cast gives each burst
    std::vector<double> steps;
};

// A value the calculation filled in instead of reading it from the build (2026-12-04, for tools that show its numbers
// and must tell a read value from a default). `field` is the value's place in the build JSON
// ("skills.active[0].supports[2].level"), `name` the skill or support, `used` the value taken. `reason`: "absent" (the
// build has no value there) or "guessed" (the build has one but marks it as a guess, e.g. a level the game's log cut
// off on import: "level_guessed": true).
struct FilledValue {
    std::string field, name, used, reason;
};

struct BuildState {
    ModDB mods;
    Config config;
    MainSkill main;
    std::vector<WeaponStats> weapons;        // main hand first
    std::vector<std::string> activeSkills;   // names, including the main skill
    // Each skill's level with its "+X Skill Level" modifiers, as the calculation uses it (the Skills tab shows it):
    // active and passive skills by name, supports as "<skill>|<support>".
    std::map<std::string, int> skillLevels;
    // What each of those levels is made of, for the Sheet: the gem's own level, the tags its "+X Skill Level" lines
    // are asked with, and whether gear fixed it ("Main Skill is supported by Lv. 25 ...": modifiers do not raise it).
    struct LevelMakeup {
        int gem = 20;
        TagMask tags = 0;
        bool fixed = false;
    };
    std::map<std::string, LevelMakeup> skillLevelMakeup;
    // Core talents in effect (looseKey names). The same core talent from a second source does not stack (owner,
    // 2026-10-31): a talent page's, a slate's and a belt's Blending Ritual count once.
    std::set<std::string> coreTalents;
    // The equipped Mobility Skill other than the main skill (an Attack one first), cast to keep "used a Mobility Skill
    // recently" effects up (owner, 2026-10-28).
    struct MobilitySkill {
        std::string name;
        TagMask tags = 0;
        double castSpeed = 1.0;   // the card's Cast Speed (spells)
    };
    std::optional<MobilitySkill> mobility;
    // Elixir skills (Sage): each is cast whenever a charge is ready and its Elixir Effect is up for its duration; the
    // calculation turns charges, duration and Elixir Skill Effect into the share of time each effect is up.
    struct ElixirSkill {
        std::string name;
        TagMask tags = 0;
        bool scentBottle = false;          // the Basic Scent Bottle's skill (Ingredients, Pungent Stimulant Salt)
        bool specialBottle = false;        // the Special Scent Bottle's skill (Licorice Tincture Blend's Ingredient)
        double duration = 3.0;             // "Lasts for 3s", before Skill Effect Duration
        double cooldown = 0.0;
        std::vector<Mod> effects;          // the Elixir Effect's lines and Ingredients' base effects, at full value
        std::vector<Mod> fixedEffects;     // Ingredients' effects "not affected by the effects of Elixir Skills"
        double huskProgress = 0.0, huskInterval = 0.0;                 // Husk: progress per Critical Strike
        double sporeValue = 0.0, sporeStacks = 0.0, sporeDuration = 0.0;   // Scattered Spore
    };
    std::vector<ElixirSkill> elixirs;
    std::vector<std::string> installedCurses;   // Curse skills in the Active Skill slots (Pungent Stimulant Salt)
    std::vector<std::string> installedEmpowers; // Empower skills in the Active Skill slots (Pungent Stimulant Salt)
    std::vector<std::string> curses;            // every Curse on the enemy: slotted and triggered (the curse limit)
    // A Curse's card timing ("Lasts 5s.", "Cooldown: 8 s") and what casts it, for its uptime (SkillDps.cpp curseUptime).
    struct CurseTiming {
        enum class By { Hand, Medium, Trigger };
        std::string name;
        TagMask tags = 0;
        double duration = 0.0, cooldown = 0.0;
        By by = By::Hand;               // slotted with no Activation Medium, slotted on one, or a gear or talent line's trigger
        double triggerCooldown = 0.0;   // a triggering line's "Cooldown: N s" (0: none)
        double cardCastSpeed = 0.0;     // a hand cast's animation: the card's Cast Speed (0: none)
        std::string medium;             // the Activation Medium it is slotted on, if any
    };
    std::vector<CurseTiming> curseTimings;
    // Tangles attach to a target once each by default; I Am the Ultimate One lets every Tangle attach (owner).
    bool tanglesAlwaysAttach = false;
    struct Vendetta {
        // Vendetta's Sting (owner, 2026-11-08): Vendetta sits in the third active slot and triggers the main skill; its card's
        // cooldown (s). 0 without the tree.
        double cooldown = 0.0;
        double radius = 0.0;
        // Swift Stalk: Endless Vendetta in Vendetta's place (owner, 2026-11-08): its cooldown (s), the repeat limit (the casts in
        // all), and the additional Attack Speed of its first cast and per repeat (%). 0 repeats without it.
        double endlessCooldown = 0.0, endlessStart = 0.0, endlessStep = 0.0;
        int endlessRepeats = 0;   // its card's "within 9m" (owner, 2026-11-08: the radius Skill Area scales)
    };
    Vendetta vendetta;
    std::vector<std::string> externalAilments;
    // Enemy debuffs other active skills apply ("Inflict..." flags from their cards and supports: Paralysis, Frail, the
    // Infiltrations, Mark, Intimidated, Desecration); they stay on the dummy for the skill being worked out (owner).
    std::set<std::string> externalDebuffs;
    // "Precise: Swiftness gains an additional effect: +120% Attack and Cast Speed" (Goddess of Hunting's Dirge): lines an
    // Aura gains, keyed by the Aura's looseKey, added with its own lines (and its Aura Effect) when it is in use.
    std::multimap<std::string, std::string> auraExtras;
    // Empower Skills' buffs on the caster (Aim's Euphoria) and the share of the time each is up.
    struct BuffUptime {
        std::string name;
        double uptime;
        double duration;    // seconds, after Skill Effect Duration
        double cooldown;    // seconds, after Cooldown Recovery Speed
        // Cast by hand (owner, 2026-11-10), and the seconds its cast animation takes (0: none). The Dummy casts these one at
        // a time; the app's uptime does not count the cast (owner, 2026-11-10: dummy only).
        bool handCast = false;
        double castSeconds = 0.0;
        std::string medium;   // the Activation Medium it is slotted on, if any (SkillDps renews event Media)
    };
    std::vector<BuffUptime> buffUptimes;
    std::optional<CommandGains> command;   // with Synthetic Troops, unless the Config sets Command
    std::vector<double> summonCycles;   // seconds between casts of the Summon skills cast on their cooldowns (Dark Gate)
    std::vector<std::string> summonSkills;   // their names, in the same order
    // Defences (Defence.cpp). Character level: the Config tab's, else the build's (Talents tab, game-log import),
    // else 100.
    int characterLevel = 100;
    // Passive skills that seal Mana: the card's "Sealed Mana" % and each support's "Mana Cost Multiplier" (owner: they
    // multiply the seal; Off The Beaten Track fixes each at 95%).
    struct SealedSkill {
        std::string name;
        TagMask tags = 0;
        double sealedPct = 0.0;
        std::vector<double> supportMultipliers;   // 1.1 for "110.0%"
    };
    std::vector<SealedSkill> sealedSkills;
    struct Enemy {
        double resistance = 30.0;
        double armorPhysical = 50.0;
        double armorNonPhysical = 30.0;
    };
    Enemy enemy;
    std::vector<LineReport> lines;
    std::vector<FilledValue> filled;   // values filled in, not read (load/Filled.cpp)
    // Gemma's Cold Pulse (Frostbitten Heart): the build with Cold Pulse as the skill worked out, cast only by its
    // trigger; its DPS is added to the main skill's. Empty without the trait, and in Full DPS's other-skill passes.
    std::shared_ptr<const BuildState> coldPulse;
    // A main skill not cast by hand with a Mobility skill that is (owner, 2026-12-04: a Rehan who only jumps with
    // Groundshaker: Wrathful Vault and lets Banishment: Shadow Strike cast Frost Spike): the build with the Mobility skill
    // as the skill worked out, cast by hand all the time; SkillDps casts the main skill only by the Mobility skill's
    // triggers and adds both. Empty otherwise, and in other-skill passes.
    std::shared_ptr<const BuildState> handMobility;
    // Rehan's Anger (owner, 2026-11-09): the build with Burst as the skill worked out, triggered by your hits while Berserk;
    // its DPS is added for Berserk's share of the time (SkillDps). Empty without the trait, and in other-skill passes.
    std::shared_ptr<const BuildState> burst;
    // Rehan's Berserk cycle (Anger, Seething Silhouette): SkillDps blends the build-up and Berserk. False without a trait
    // that enters Berserk, and in other-skill passes.
    bool berserkCycle = false;
    // The Config's own Low Life / Full Life (its switches, or "life lost"): SkillDps then leaves them as they are instead
    // of setting them from the Berserk cycle's Life swing.
    bool lowLifeSet = false, fullLifeSet = false;
    // Seething Silhouette (owner, 2026-11-09): the build with the skill the Seething Spirit casts worked out as the main
    // skill, "seething spirit" and "berserk" on ("disarmed" too with Ritual of Offering); SkillDps adds it while Berserk.
    std::shared_ptr<const BuildState> seethingSpirit;
    // The other Attacks you use (the skills ticked for Full DPS), each worked out as the main skill: the one with the most
    // hits a second triggers Burst (owner, 2026-11-09: Rehan builds often trigger it with a skill that is not the main one),
    // and the Melee Attack gaining the most Rage a second fills it.
    std::vector<std::shared_ptr<const BuildState>> burstTriggers;
    // Ranger of Glory's Special Ammo (owner, 2026-11-08): the supports in the build's slots ("traits.special_ammo") and,
    // for every set of them a shot can carry, the build with those supports on the main skill and "special ammo consumed"
    // on (SkillDps blends them). Empty without picks, and in these passes themselves.
    struct SpecialAmmo {
        std::vector<int> slotSupport;        // per filled slot: index into `supports`, -1 when it adds nothing (already linked)
        std::vector<std::string> supports;   // the distinct supports that apply
        std::vector<std::shared_ptr<const BuildState>> states;   // by bit mask over `supports` (0: consumed, no support)
    };
    std::shared_ptr<const SpecialAmmo> specialAmmo;
    // "Chance to gain Spell Burst Charge when using a skill" (owner, 2026-11-03): the other skills ticked for Full DPS
    // (and the build's main skill, in another skill's pass) are used too. Each is the build with that skill worked out,
    // for its casts a second (SkillDps). Empty without such a line, and in these passes themselves.
    std::vector<std::shared_ptr<const BuildState>> otherSkillUses;
    // The Numbed stacks each other skill ticked for Full DPS keeps on the enemy by its own lines (its card and supports:
    // Thunder Spike's True Body, Thunder Spike: Numb), at that skill's own strength a stack (Thunder Spike: Tremble raises
    // only its own stacks; owner, 2026-11-11). Worked out once when the build loads, each in its own calculation; every
    // calculation adds them to the dummy's Numbed (Ailments.cpp numbed).
    struct NumbedCycle {
        double seconds = 0.0;                                // its length; 0: no dips
        std::vector<std::pair<double, double>> steps;        // from this time (s), these stacks are held
    };
    struct PublishedNumbed {
        std::string skill;
        double stacks = 0.0;
        double perStack = 0.0;   // % additional damage taken a stack
        double hitStacks = 0.0;  // of them, its hits' Numb (1 + additional stacks), the stack every skill's hits keep up
        bool lightningOnly = true;
        NumbedCycle cycle;       // its stacks over time, when its trigger's beat leaves gaps (Ailments.cpp numbCycle)
    };
    std::vector<PublishedNumbed> fullDpsNumbed;
    struct Magi {
        // A Spirit Magus with an Empower Skill's Growth (Nourishment of Life), which drops when it runs out (owner,
        // 2026-11-04): this state is the build with it down, and the DPS is averaged over the time up and down. An average
        // Growth would miss the Stage thresholds. Empty without such a skill.
        std::shared_ptr<const BuildState> empowerDown;
        double empowerUptime = 1.0;
        // Iris's Vigilant Breeze (owner, 2026-11-07): the Merged Magi's Life loop sets their Breeze stacks and the time they are
        // Reconjuring (no skills). `vigilantPlain` is the build with the Magi not Merged (Elemental Duo's second Magus without
        // Happiest Reunion).
        bool vigilant = false;
        std::shared_ptr<const BuildState> vigilantPlain;
        // The Spirit Magus summon you are Merged with: the build's "merged" choice, else the first Magus in Skill Slot order
        // (Active slots, then Passive), as the Trait Skill picks. Only it is Merged, unless Happiest Reunion merges them all.
        std::string merged;
        double maxLife = 0.0;   // the Spirit Magus table's Life at its level, with Minion Max Life lines
        // Spirit Magi in the map (owner, 2026-11-07): 2 across all summon skills, +1 per "Max Spirit Magi In Map" line. Each skill
        // has the count you choose (its slot's "magi_out"), else as many as it can summon, in Skill Slot order (Active, then Passive),
        // until the cap is reached. (skill, Magi out) in slot order.
        std::vector<std::pair<std::string, int>> inMap;
        int cap = 0;
        // Growth that comes and goes (owner, 2026-11-07): Vigilant Breeze's stacks (Artificial Moon) and Savage Growth's buff. Each
        // Stage that extra Growth reaches is a state of its own, loaded at the first extra Growth of that Stage; SkillDps sets the
        // Growth inside it and averages over the time. Empty without such Growth, or with Config "spirit magus growth".
        std::vector<std::pair<double, std::shared_ptr<const BuildState>>> growthStages;   // (first extra Growth, state)
        double growthBase = 0.0;       // Growth with no Breeze or buff (Config "spirit magus growth" when set)
        double growthPerBreeze = 0.0;  // Artificial Moon's +6 Growth a stack
        bool growthSet = false;
        // The Empower Skill whose Growth comes and goes (Nourishment of Life) and the Growth it gives while it lasts.
        std::string empowerGrowthSkill;
        double empowerGrowth = 0.0;
    };
    Magi magi;
    // Focus skills (tlidb Focus manual; owner, 2026-11-03): each gains Focus Pts its own way, read from its card, and
    // spends them on a strike that is the Focus skill's own damage (its card, level and supports). `state` is the build
    // with the Focus skill as the skill worked out; SkillDps sets how often it strikes from the main skill's result.
    struct FocusStrike {
        std::string name;
        std::string gain;          // "melee hit", "frostbitten hit", "time" or "moving"
        double pts = 0.0;          // Focus Pts gained per `per`
        double per = 1.0;          // seconds between gains (a hit's interval, or time), or metres moved
        double cost = 100.0;       // Focus Pts each strike spends
        std::string trigger;       // "melee hit", "storm", "cast" or "attack": what sets the strike off
        double minInterval = 0.0;  // strikes come no more often than this
        double gainCap = 0.0;      // Ice Focus: Focus Speed raises Focus Pts gained by up to this much (2 = +200%)
        std::shared_ptr<const BuildState> state;
    };
    std::vector<FocusStrike> focusStrikes;
};

BuildState loadBuild(const GameData& data, const nlohmann::json& build);

// A Vorax limb's grafts (its "craft" "organ" "lines", in order) that are inactive among the worn `items`: a graft is
// inactive while its legendary is worn, except a Pantheon's Elegy Dirge whose god no worn Pantheon's Elegy has (owner,
// 2026-11-01) and, ASSUMED, Pantheon's Elegy's other lines. Empty for an item without grafts.
std::vector<bool> inactiveGrafts(const nlohmann::json& items, const nlohmann::json& item);

// Activation Medium line groups: one per line a medium rolls, matched across its tiers with numbers and signs
// blanked; with a "<Cooldown Recovery Speed or Duration Bonus>" choice, both bonus lines are one group.
struct MediumGroup {
    std::string key;
    std::string example;               // the line at the first tier that has it
    std::vector<std::string> tiers;    // tiers that have it, in the card's order (best last)
};
std::vector<MediumGroup> mediumGroups(const nlohmann::json& card);
struct MediumLine {
    int group;          // index in mediumGroups, -1 for a medium without tiers
    std::string text;   // with its ranges, "(12–19)"
};
// A medium support's lines for a build entry ("line_tiers", or one "tier", and "bonus"), ranges not yet rolled.
std::vector<MediumLine> mediumTemplate(const nlohmann::json& card, const nlohmann::json& sup);
// The same lines with the entry's "values" rolled in (the top of each range when missing).
std::vector<std::string> activationMediumLines(const nlohmann::json& card, const nlohmann::json& sup);
// A Noble or Magnificent support's "+X% additional damage for the supported skill" from its stars (1-5).
double canvasStarDamage(int stars);
BuildState loadBuildFile(const GameData& data, const std::string& path);

} // namespace tob
