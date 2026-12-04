#pragma once
// The state of one DPS calculation. calculateOnce (SkillDps.cpp) makes a CalcContext from the build and runs its steps in
// order (CalcContext::run). Each step is a member function in its mechanic family's file under mechanics/; the members
// below are the values the steps share, grouped by the file of the step that sets them. A step sees every Config write
// and built-in mod of the steps before it: docs/engine/calc-pipeline.md lists what each step reads and writes.

#include "NoInline.h"
#include "tob/SkillDps.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <deque>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <vector>

namespace tob::calc {

using namespace constants;

// Iris's Vigilant Breeze (tlidb hover; owner, 2026-11-07): Breeze is +16% additional damage a stack, the stacks adding. Spirit
// Magi regenerate 4% of Max Life a second (owner). Reconjuring's own rate is written nowhere (owner, 2026-11-07): worked out from
// the owner's clip, a fit over 81 frames heals 34.1% a second in all and drains 16.05% (20 less the 4), so Reconjuring adds 30%.
constexpr double kBreezeDamage = 16.0, kMagusLifeRegen = 4.0, kReconjuringHeal = 30.0;

// A Multistrike attack's damage multiplier at a Multistrike Count: the increments add, 1 + count x increment (owner,
// 2026-11-22, from the game's manual, "the second attack receives the bonus once, the third twice", and dummy clips: at
// 209% the hits of a chain read 1 : 3.1 : 5.3 : 7.4). The increment itself is the sum of its sources times the
// additional increments.
inline double multistrikeMultiplier(double increment, double count) { return 1.0 + increment * count; }

inline Mod builtin(std::string stat, ModType type, double value, std::string source) {
    Mod m;
    m.stat = std::move(stat);
    m.type = type;
    m.value = value;
    m.source = std::move(source);
    return m;
}

inline PerStat perVar(std::string var, bool multiplies = false) {
    PerStat p;
    p.var = std::move(var);
    p.multiplies = multiplies;
    return p;
}

// Sheet rows with their sources from a given ModDB: a Synthetic Troop's or Spirit Magus' sheet (owner, 2026-11-07), whose
// numbers come from the minions' own sums. Values read as fillSheet's in calculateOnce.
struct SheetRows {
    std::vector<SheetStat>& rows;
    using Filter = std::function<bool(const Mod&)>;

    static std::string pct(double v) { return std::abs(v) >= 1000.0 ? std::format("{:.0f}%", v) : std::format("{:.4g}%", v); }
    static std::string compact(double v) {
        static const std::pair<double, const char*> kUnits[] = {{1e12, "T"}, {1e9, "B"}, {1e6, "M"}, {1e3, "K"}};
        for (const auto& [unit, suffix] : kUnits)
            if (std::abs(v) >= unit) return std::format("{:.1f}{}", v / unit, suffix);
        return std::format("{:.0f}", v);
    }
    SheetStat& add(const std::string& group, const std::string& name, const std::string& value) {
        rows.push_back({group, name, value, {}});
        return rows.back();
    }
    // Lists the sources and returns the total of their values (Base and Increased add).
    double sources(SheetStat& row, const ModDB& db, ModType type, std::initializer_list<std::string_view> stats, const EvalContext& c,
                   bool percent, const Filter& only = {}) {
        double total = 0.0;
        for (const auto& x : db.contributions(type, stats, c)) {
            if (only && !only(*x.mod)) continue;
            total += x.value;
            std::string v = type == ModType::Increased ? std::format("{:+.4g}%", x.value)
                            : type == ModType::Base     ? (percent ? std::format("{:+.4g}%", x.value) : std::format("{:+.4g}", x.value))
                                                        : std::format("{:+.4g}% additional", x.value);
            if ((type == ModType::Additional || type == ModType::Bucket) && !x.mod->group.empty() && !(x.mod->per && x.mod->per->multiplies))
                v += " (" + x.mod->group + ")";
            row.sources.push_back({x.mod->source, std::move(v)});
        }
        return total;
    }
    void bonus(const std::string& group, const std::string& name, const ModDB& db, ModType type,
               std::initializer_list<std::string_view> stats, const EvalContext& c, const Filter& only = {}) {
        SheetStat& row = add(group, name, "");
        row.value = pct(sources(row, db, type, stats, c, true, only));
    }
    void additional(const std::string& group, const std::string& name, const ModDB& db, std::initializer_list<std::string_view> stats,
                    const EvalContext& c, const Filter& only = {}) {
        SheetStat& row = add(group, name, pct((db.more(stats, c, only) - 1.0) * 100.0));
        sources(row, db, ModType::Additional, stats, c, true, only);
        sources(row, db, ModType::Bucket, stats, c, true, only);
    }
    // Only stats the build has, from `first` on: a row with nothing behind it (or only its base), or a percentage at 0, is left
    // out unless `always` keeps it.
    void keepUsed(std::size_t first, const std::function<bool(const SheetStat&)>& always) {
        std::vector<SheetStat> kept(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(first));
        for (std::size_t i = first; i < rows.size(); ++i) {
            const SheetStat& row = rows[i];
            const bool zero = row.value == "0%" || row.value == "-0%";
            if (always(row) || (!zero && std::ranges::any_of(row.sources, [](const SheetSource& x) { return x.source != "Base"; })))
                kept.push_back(row);
        }
        rows = std::move(kept);
    }
};

// Passes over the whole calculation (SkillDps.cpp unless named), shared with the family files.
SkillDpsResult calculateFiring(const BuildState& build);
void scaleDps(SkillDpsResult& r, double share);
// A weighted mix of passes: rates by `share`, DPS figures by share x factor (a damage multiplier the pass leaves out).
struct MixPart {
    double share;
    double factor;
    const SkillDpsResult* result;
};
SkillDpsResult mixResults(const std::vector<MixPart>& parts);
// Each count a Numbed cycle holds, and its share of the time, most stacks first (Ailments.cpp).
std::vector<std::pair<double, double>> numbedShares(const BuildState::NumbedCycle& c);
// Life swinging under self-damage and Life costs, with Regain giving it back (LifeSwing.cpp). Life points; shares in %.
struct LifeLoad {
    double selfDamageShare = 0.0, selfDamageInterval = 0.0;   // % of current Life, every interval (s)
    double casts = 0.0;                                       // uses a second
    double perCastFlat = 0.0, perCastShare = 0.0;             // a flat Life cost, and % of current Life, each use
    double spiritCasts = 0.0;                                 // the Seething Spirit's casts a second (they cost your Life)
    double spiritPerCastFlat = 0.0, spiritPerCastShare = 0.0; // the same costs for each of its casts
    double perSecondShare = 0.0;                              // % of current Life a second
    bool regains = true;                                      // Regain comes (your hits, or Split Form's passive Regain)
    double spiritDelay = 0.0;                                 // the Spirit's casts begin this long into the part (s)
    double restoreShare = 0.0, restoreEvery = 0.0;            // % of the missing Life restored, every interval (s)
};
struct LifeSwing {
    double missingPercent = 0.0;       // average Missing Life, % of Max Life (sealed Life counts as missing)
    double averageLife = 0.0;          // average current Life
    double consumedPerSecond = 0.0;    // Life consumed a second (costs; not self-damage)
    double selfDamagePerSecond = 0.0;  // Life taken by self-damage a second
    double lowShare = 0.0;             // share of the time at Low Life (under 35% of Max Life)
    double fullShare = 0.0;            // share of the time at Full Life (95% of Max Life or more)
};
LifeSwing lifeSwing(const Defences& d, const LifeLoad& load);
// The Berserk cycle's two parts, one after the other, as one swing: {build-up, Berserk}.
std::pair<LifeSwing, LifeSwing> lifeCycle(const Defences& d, const LifeLoad& a, double secondsA, const LifeLoad& b, double secondsB);
// The same swing over a dummy run (the Dummy tab), from full Life at the start of `a`: Life at the end of each frame
// (`fps` a second). `a` lasts `secondsA`, then `b` `secondsB`, over and over; a part of 0 s is skipped.
// `firstA`: the first `a`'s length (Rage starts at 90, so the first build-up is short).
std::vector<double> lifeTimeline(const Defences& d, const LifeLoad& a, double secondsA, const LifeLoad& b, double secondsB,
                                 double seconds, int fps, double firstA);
SkillDpsResult calculateMainOnly(const BuildState& build);
SkillDpsResult calculateWithCastShares(const BuildState& build);
void blendShares(SkillDpsResult& r, const std::vector<std::pair<double, SkillDpsResult>>& parts);
SkillDpsResult calculateMagazine(const BuildState& build);   // Magazine.cpp
SkillDpsResult calculateUncapped(const BuildState& build);   // Vendetta.cpp
SkillDpsResult magusGrowthAveraged(const BuildState& build);   // Magi.cpp

// Free functions of the family files.
double skillLevelDamage(const MainSkill& s);   // Hit.cpp
std::pair<double, double> trinityHit(const DamageByType& raw, const std::array<double, kDamageTypeCount>& typeHit,
                                     const std::array<double, kDamageTypeCount>& typeCrit, double mult);   // Hit.cpp
double nourishedShare(double usesPerSecond, double interval, int gain, int maxStacks, double loss, double perStack, double* averageStacks = nullptr);   // Magi.cpp
double demolisherShare(double restore, double cycle, bool checkAtRelease);   // Sentries.cpp
std::vector<Mod> elixirEffects(const BuildState& build, Config& cfg, Breakdown& breakdown);   // Elixirs.cpp

inline constexpr auto characterOnly = [](const Mod& m) { return m.skillScope.empty(); };

// The burst fires on the first cast after the recharge completes; a cast landing exactly as it completes bursts
// (owner, 2026-10-30).
inline constexpr auto burstsFor = [](double recharge, double casts) {
    return casts > 0.0 ? casts / std::max(1.0, std::ceil(recharge * casts - 1e-9)) : 0.0;
};

struct CalcContext {
    explicit CalcContext(const BuildState& b) : build(b) {}
    SkillDpsResult run();   // SkillDps.cpp: the steps, then what the Dummy reads of them (recentRamps)
    SkillDpsResult runSteps();
    // --- Context.cpp: for the Dummy -------------------------------------------------------------------------------------
    void recentRamps(SkillDpsResult& out);
    bool readsVar(std::string_view var);
    // A debuff on the dummy, always up while the build has it: a full row on the Dummy's Debuff Timeline.
    void debuffRow(const std::string& label) {
        if (std::ranges::none_of(r.coldRamps, [&](const ColdRamp& c) { return c.label == label; }))
            r.coldRamps.push_back({"", label, 1.0, 0.0, 0.0, 1.0, true, "Enemy debuffs"});
    }

    struct IllOmenRound {
        double dotStacks = 0.0;   // stacks the DoT has to add per round
        double extra = 0.0;       // stacks added for free per round
        double held = 0.0;        // stacks the enemy holds on average
    };

    struct BlessingTriggerTiming {
        double timer = 0.0, speed = 0.0, interval = 0.0, frames = 0.0;
    };

    struct AilmentDef {
        const char* name;
        const char* damageStat;
        DamageType type;
        double duration;
        double maxStacks;
    };

    struct EscapistRates { double whimsyEssence = 0.0, flash = 0.0, explosions = 0.0, ingenuity = 0.0, overloads = 0.0; };

    struct Strike {
        double damage = 0.0, erosion = 0.0, time = 0.0;   // per attack
        double elemental = 0.0;   // the Fire, Cold and Lightning part (Mercury Baptism records it)
        double speedInc = 0.0;
        double critChance = 0.0;  // the main hand's
    };

    static constexpr double kUnbounded = std::numeric_limits<double>::infinity();
    static constexpr AilmentDef kAilments[] = {
        {"ignite", "IgniteDamage", DamageType::Fire, 4.0, 1.0},
        {"wilt", "WiltDamage", DamageType::Erosion, 1.5, 30.0},
        {"trauma", "TraumaDamage", DamageType::Physical, 4.0, 1.0},
    };

    const BuildState& build;
    SkillDpsResult r;
    const MainSkill& s = build.main;
    // False when Full DPS works out another skill in the main skill's place: "Main Skill" lines are not its own.
    const bool isMain = (s.tags & bit(SkillTag::Main)) != 0;
    ModDB db = build.mods;          // copy: the engine's built-in buffs and debuffs are added below
    Config cfg = build.config;

    // --- Elixirs.cpp ----------------------------------------------------------------------------------------
    std::vector<Mod> elixirs;
    void applyElixirs();

    // --- SpellBurst.cpp -------------------------------------------------------------------------------------
    std::optional<double> otherUsesCache;
    double waveBurst = 1.0;
    std::string waveBurstPart;
    bool bursts{};
    double burstRecharge = 0.0;
    double castsPerBurst = 0.0;
    void halveSpellBurst();
    void waveBursts();
    void spellBurst();
    void spellBurstTiming();
    void squidnovaSource();
    void squidnovaBuff();
    void burstCritRating();
    void burstCasts();
    double otherUses();
    double waveBurstFor(std::string part);
    std::pair<double, double> burstTiming(double extraMore);

    // --- Escapist.cpp ---------------------------------------------------------------------------------------
    bool throwsBombs{};
    double bombCritChance = 0.0;
    double overloadsPerSecond = 0.0;
    double machineCasts = 0.0;
    void escapistBombs();
    void whimsySignal();
    void contingencyMachines();
    void machineHits();
    double bombThrowsPerSecond(const EvalContext& c);
    double bombsPerThrow(const EvalContext& c);
    std::pair<double, double> spareBombs(const EvalContext& c);
    std::pair<double, std::string> groupOf(std::string_view stat);
    EscapistRates escapistRates(double burstsPerSecond, double casts, double overloads);

    // --- Context.cpp ----------------------------------------------------------------------------------------
    VarResolver resolver;
    EvalContext ctx;
    double jumps{};
    bool stalker{};
    double stalkerStacks{};
    double movementSpeed{};
    EvalContext character;
    double characterRecovery{};
    void situationDefaults();
    void varResolver();
    void regainedRecently();
    void movementAndStacks();
    void attributes();
    void weaponSituation();
    void characterTiming();
    void skillCosts();
    double base(std::string_view stat);
    bool flagSet(std::string_view stat);
    std::pair<bool, double> timeShared(std::string_view stat, const EvalContext& c);
    double attribute(std::string_view stat);
    double mainStatPoints(const std::vector<std::string>& stats);   // the main stats that add damage
    double characterDuration(double seconds);

    // --- Hit.cpp --------------------------------------------------------------------------------------------
    double mainStatPerPoint{};
    bool physicalTakenAsLightning{};
    bool physicalTakenAsFire{};
    bool duringMultistrike = false;   // "... during Multistrike" (Devouring Tide): on for a chain's attacks with a count
    std::vector<Conversion> conversions;
    double trinity{};
    EvalContext hitCtx;
    double addedMin{};
    double addedMax{};
    double perHitBase{};
    double baseAvg{};
    double mainStat = 0.0;
    double inc{};
    std::vector<std::pair<double, DamageTypeMask>> hitShares;
    double onCrit{};
    double castsLanding{};
    double castDamage{};
    void enemySide();
    void damageRolls();
    void collectConversions();
    void trinityPenetration();
    void erosionPenFromElemental();
    void mainHandForSpells();
    void spellHit();
    void hitPortions();
    void spellCrit();
    void spellDps();
    double enemyArmor(const ModDB& d, DamageType t, const EvalContext& c);
    double enemyRes(const ModDB& d, const EvalContext& c);
    DamageType mitigatedAs(DamageType t);
    double luckyCrit(double chance);
    double rollShare(const EvalContext& c, bool hit = false);
    double rollAverage(double min, double max, const EvalContext& c);
    std::vector<DamagePortion> withGained(std::vector<DamagePortion> portions);
    bool skillDeals(DamageType type);
    std::vector<DamagePortion> dealtPortions();   // skillDeals' units of each type dealt
    DamageType baptismInfiltrationType();         // Rosa.cpp
    void factor(std::string name, double v);
    double baseAverage(const EvalContext& c);

    // --- Sentries.cpp ---------------------------------------------------------------------------------------
    bool sentry{};
    double sentries{};
    void sentryCounts();
    void spellSentries();
    double demolisherSpeed();
    double sentryFrequency(const EvalContext& c, double speedInc, double speedMore);
    double sentryDemolisher(double castRate);

    // --- IllOmen.cpp ----------------------------------------------------------------------------------------
    bool illOmen{};
    bool illOmenCounted{};
    IllOmenRound omenRound;
    void illOmenRounds();
    void addTurbulence();
    void addIllOmen();

    // --- Tangles.cpp ----------------------------------------------------------------------------------------
    bool tangled{};
    void tangleCount();

    // --- Blessings.cpp --------------------------------------------------------------------------------------
    bool hasReaping{};
    bool nonCrits{};
    std::optional<double> hitsPerSecond;
    std::optional<double> castsPerSecond;
    double critChance{};
    bool tenacityToAgility{};
    bool agilityToTenacity{};
    double agilityBonus{};
    double tenacityBonus{};
    double focusBonus{};
    double desecrationMax = 3.0;
    void desecration();   // Blessings.cpp
    void addDepravity();   // IllOmen.cpp
    const Mod* fixedMax{};
    double maxFocus{};
    double maxAgility{};
    double maxTenacity{};
    double focus{};
    double agility{};
    double tenacity{};
    double blessingsConsumed = 0.0;
    double triggerInc = 0.0;
    double triggerMore{};
    std::optional<BlessingTriggerTiming> triggerTiming;   // for the Sheet: the interval and its breakpoints
    void blessingSources();
    void blessingCounts();
    void blessingEffects();
    double blessingEffect(const std::string& type);
    void blessingTriggers();
    double generation(const std::string& t);
    bool hasSource(const std::string& t);
    double blessingStacks(const std::string& t, double max, bool canGain, const std::string& alsoFrom = {});
    bool sourceWorks(std::string_view need);
    double blessingMax(const std::string& t);
    double chainChance();   // the Multistrike chance a chain of the main skill has (0 when it cannot Multistrike)
    void spendBonuses(const std::string& t, double rate, double spentPerCast, double regular, bool configured);
    void veryLuckySpend(const std::string& t, double rate, double regular, bool configured);
    void multistrikeMaxSpeed();
    double blessingSpends = 0.0;   // stacks of the type being counted spent a second, for "consumed recently"

    // --- Channelling.cpp ------------------------------------------------------------------------------------
    bool channelled{};
    double maxChannel{};
    bool spendsChannel{};
    double channelRounds{};
    double barrageWaves = 0.0;
    double firstHits{};
    double extraDamage = 0.0;   // other parts, in first-part hits per second
    double extraHits = 0.0;   // their hits per second
    double extraAilmentHits = 0.0;   // the same weighted by the Shotgun falloff, for ailments
    void channelling();
    void barrageWaveBonus(double fixed);   // the Barrage rule: chance waves, damage increase per wave
    void castWaves();
    double waveGap();   // seconds between a Barrage spell's waves
    void tides();   // Tides.cpp
    void holyDomain();   // HolyDomain.cpp
    void channelledParts();
    void channelledSpell();

    // --- Speed.cpp ------------------------------------------------------------------------------------------
    double loopShare = 1.0;   // the main skill's share of the time
    double jumpFrameScale = 1.0;   // Wrathful Vault's jump: the sheet's rate over the whole frames' rate (Speed.cpp)
    bool mainCastByHand();     // Speed.cpp
    double mobilityInterval = 0.0;   // seconds between Mobility casts, 0 = none
    double castInc{};
    double castMore{};
    void mobilitySkills();
    void castRate();
    void fixedCooldownCasts();
    double bardSongTicks();
    void bardSong(double speed);
    void triggeredCasts();
    double triggeredMainCasts(bool note);   // the main skill's triggered casts a second (attackRate adds them too)
    void attackSpeedFalloff();
    bool attackSpeedFallsOff();   // Gale Slash's Mobility falloff
    double weaponsSpeed() const;
    double increasedAttackSpeed(double speedInc);   // attacks a second before the additional bonuses
    double handAttackRate(double speedInc, double more);   // attacks a second by hand, all bonuses and the falloff in
    double jumpRate(double sheetRate);   // Wrathful Vault's jumps a second, whole frames, at the sheet's rate
    double extraComboPoints(int starters);   // Attacks.cpp
    void windWake();

    // --- Ailments.cpp ---------------------------------------------------------------------------------------
    bool noElementalAilments{};
    std::vector<std::string> minionAilments;
    std::set<std::string> ailments;
    double fight{};
    std::optional<Mod> explosion;
    void elementalAilments();
    void frostbite();
    void iceCage();
    void ignite();
    void ailmentsOnEnemy();
    bool skillNumbs{};             // a skill of yours Numbs the dummy (ailmentsOnEnemy)
    bool ownHitNumbs{};            // this skill's own hits Numb (ailmentsOnEnemy)
    double felineNumbStacks{};
    double ownNumbStacks{};        // the stacks this skill's own lines keep up (otherNumbStacks)     // Feline Figure's own stacks held, with Charging Equation
    bool dealsLightning{};         // the skill's damage is or becomes Lightning
    double otherNumbStacks();
    double trueBodyNumbStacks(double stacks, double interval, double seconds);
    double numbSeconds() const;   // a Numb's duration
    BuildState::NumbedCycle numbCycle(double hitStacks);
    BuildState::NumbedCycle numbedOnDummy(double raw, double fromSkills);
    bool trueBodyOwn{};   // True Body is this skill's own line
    double trueBodyEach{}, trueBodyInterval{}, trueBodyHeld{};   // True Body's stacks a landing, its interval and average
    void numbed();
    double felineCritNumbed(double stacks);
    void ailmentTypeCounts();
    void ailmentDefs();
    void burningShot();
    void afflictionEffect();
    void maxAffliction();
    void trueFlame();
    double frostbiteEffect(const EvalContext& c);
    double groupSum(std::string_view stat, const std::string& group);
    double ailmentRollFactor(const std::string& ailment, double hitCritChance);
    double rampAverage(double rampTime);
    void addAilments(double hitsPerSec, double flatAddedAvg, double shotgunShare = 1.0);
    void addDeterioration(double erosionHitDps, double hitRate);

    // --- Legendaries.cpp ------------------------------------------------------------------------------------
    bool saints{};
    std::array<std::pair<DamageType, double>, 3> saintsPick;
    void saintsPicks();
    void threeSaints();
    void sagesInsight();

    // --- EnemyDebuffs.cpp -----------------------------------------------------------------------------------
    std::map<DamageType, double> infiltrations;
    bool infiltrationsSet{};
    void frail();
    void infiltrationTypes();
    void infiltrationEffects();
    void crowdControl();
    void condensedFrost();
    void firstFlake();
    bool enemyGets(std::string_view stat);
    bool dealsInfiltrationType(DamageType type);
    void hasInfiltration(DamageType type, double up);

    // --- Buffs.cpp ------------------------------------------------------------------------------------------
    double terraCastRate = 0.0;
    void warcry();
    void fervor();
    void blur();
    void playerBuffs();
    void hasten();
    void ferocity();
    void stackBuffs();
    void auraBuffStacks();
    void mysticSpread();
    void skillBuffStacks();
    void critBuffStates();
    // Publishes a chance-based state for the Dummy (one per var: a later pass's replaces it).
    void addChanceState(ChanceState state) {
        std::erase_if(r.chanceStates, [&](const ChanceState& c) { return c.var == state.var; });
        r.chanceStates.push_back(std::move(state));
    }

    // --- Chains.cpp ----------------------------------------------------------------------------------------
    void chainsOfEnslavement();
    void governance();

    // --- SpacetimeIllusion.cpp ------------------------------------------------------------------------------
    double illusionWeight = 1.0;
    void spacetimeIllusion();

    // --- Projectiles.cpp ------------------------------------------------------------------------------------
    double projectiles{};
    double firedProjectiles{};   // fired a cast, landing on the dummy or not (all reach Stasis Vault's edge)
    double partProjectileHits = 1.0;
    double multipleDamage{};
    double laterHit{};
    bool shotgunOn{};   // projectileCount: the skill has a Shotgun Effect (its own, a support's or Blitz Strike's)
    double blitzShare{};   // Blitz Strike: share of the time with its Shotgun Effect (projectileCount)
    void projectileCount();
    double multipleDamageNow();   // Double / Triple / Quadruple Damage under the current Config (a combo stage's)
    void projectileHits();
    double recalledPasses();
    void forkingThunder();
    void castsRecently();

    // --- ShadowStrike.cpp -----------------------------------------------------------------------------------
    double shadowShare = 0.0;   // the Shadows' part of a cast's damage (for Mirage)
    double shadowCount = 0.0;
    void shadowAttacks();

    // --- Troops.cpp -----------------------------------------------------------------------------------------
    bool magus{};
    ModDB troopDb;
    double command{};
    double levelFactor{};
    TagMask troopTags{};
    double recasts = 0.0;
    double life{};
    double selfDestructRate(bool report);   // Troops.cpp
    double alive = 1.0;
    std::size_t n{};
    std::vector<double> perSecond;
    std::vector<double> speeds;
    std::vector<double> magusCycle;
    double overloadUp{};          // troopOverload: the share of the time Overload is up
    double overloadSpeed{};       // troopOverload: its increased speed while up (averaged into troopDb as overloadUp x it)
    double overloadUpDamage = 1.0;    // troopOverload: its damage multiplier while up, and on average (troopDb holds the average)
    double overloadAverageDamage = 1.0;
    std::vector<double> overloadPairing;   // rotate: x on each skill's hits for Overload's speed and damage coming together
    struct MagusSpeedBuff {
        Mod averaged;       // as added to troopDb: its value x its uptime
        double uptime{};
    };
    std::vector<MagusSpeedBuff> magusSpeedBuffs;   // troopRotation: a Magus' Empower Skill speed buffs, for rotate
    double magusFramedSpeed(const MainSkill::MinionSkill& ms, const EvalContext& mc, std::string_view speedStat, double speedInc,
                            double speedMore);
    std::vector<ModDB> skillDbs;
    double critShare{};
    double yourRating{};
    double yourCritDamage{};
    double perTroop = 0.0;
    std::vector<double> sheetHit;
    std::vector<double> sheetCritChance;
    std::vector<double> sheetCritMultiplier;
    SkillDpsResult troopsAndMagi();
    void troopMods();
    void commandSteps();
    void troopUses();
    void troopOverload();
    void troopRotation();
    void troopSkillMods();
    void troopHits();
    void troopAilments();
    void troopSheet();
    double useHits(const MainSkill::MinionSkill& ms);
    double useRolls(const MainSkill::MinionSkill& ms);
    EvalContext skillCtx(const MainSkill::MinionSkill& ms);
    void rotate(bool report);
    double mainStatFactor(const MainSkill::MinionSkill& ms);

    // --- Magi.cpp -------------------------------------------------------------------------------------------
    EvalContext magusCtx;
    bool merged{};
    bool tango{};
    bool cannotUseUltimate{};
    double softStorm{};
    double worldWithin = 0.0;
    double enhancedChance{};
    double magusCastings = 1.0;   // the Fire Magus' castings an Enhanced cast makes, on average (Double/Triple Casting)
    void sweepingFury();   // Projectiles.cpp
    double miraculousGains();   // Blessings.cpp: Miraculous Gain's triggers a second
    void miraculousSkills();   // Blessings.cpp: its Empower and Defensive skills' lines, by the Gains a second
    void miraculousStates(double gains);   // Blessings.cpp: its picks, rolled per Gain in the Dummy
    double godOfWarUp = 0.0;   // Miraculous Gain's 5 stacks of God of War's Blessing: share of time up (blessingCounts)
    double ultimateBonus = 0.0;
    void magusTraits();
    void magusNourishment();
    void fullBloom();
    void euphoria();
    double magusStat(const char* stat);
    double nourishInterval();

    // --- Attacks.cpp ----------------------------------------------------------------------------------------
    std::vector<WeaponStats> weapons;
    Config mainCfg;
    Config offCfg;
    double pct = 100.0;
    Strike plain;
    double msDamage = 1.0;
    double msTime = 1.0;
    double msAtMax = 1.0;
    double msChance{};
    double increment{};
    double msFull{};
    double msExtraChance{};
    double msSteepShare = -1.0;   // Thunder Slash: the damage share of its Steep Strikes from Multistrikes (-1: none)
    EvalContext allTypes;
    double flat{};
    double attacksPerSecond{};
    double mirage = 1.0;
    double mirageHits = 1.0;
    double dpsAt100{};
    double includedHits = 0.0;
    SkillDpsResult attackDps();
    void weaponHands();
    double offHandMerge();   // the off-hand's share joined to the main hand, 0 when both hands attack
    void attackStrike();
    void multistrike();
    SkillDpsResult comboAttack();
    void attackRate();
    void attackParts();
    void attackResults();
    void mercuryBaptism();   // a share of the Elemental hit DPS while Realm of Mercury is up
    Strike strike(bool log);
    double multistrikeGain(double without);
    double multistrikeSteepShare(double every, const std::function<double(double, double)>& attack);
    double extraTime(double speedInc);
    double multistrikeCountStacks(double count);
    double multistrikeCountShot(double count);
    double multistrikeChainTime(double length);
    double playedTime(const std::string& stage, bool lastFinisher, double seconds) const;

    // --- Rosa.cpp -------------------------------------------------------------------------------------------
    void unsulliedBlade();
    void mysticMercury();
    double skillCostPerCast();   // Context.cpp: the main skill's Mana Cost a cast (0 when it costs Life)
    struct MercuryCycle {
        double mysticSeconds = 0.0, realmSeconds = 0.0, averagePts = 0.0;
        double realmMana = 1.0;      // Mana held inside Realm, a share of Unsealed Max Mana, averaged over its attacks
        std::vector<float> frames;   // Pts each 1/30 s of one cycle (Realm never ends: the fill, then the max)
        double consumedPerSecond = 0.0;   // Mana consumed a second over the cycle (Mystic Mercury, and costs with Utmost Devotion)
        std::vector<float> mana;          // current Mana each 1/30 s from a Mystic phase's start
        bool manaRepeats = true;          // the Mana frames are one cycle; false: Realm never ends, the tail repeats
        std::size_t manaTail = 0;         // Realm never ends: the last frames, Realm settled, repeat after the cycle
    };
    MercuryCycle mercuryCycle(double maxPts, double aps);
    // Realm of Mercury's attacks, one by one, as shares of Unsealed Max Mana: what each attack spends (its `cost` and `pctMana` %
    // of current Mana, with Utmost Devotion) and Mystic Mercury's retained take, and the Mana held after each.
    struct RealmMana {
        double share = 1.0;           // Mana held after each attack, averaged over the attacks
        double spentPerAttack = 0.0;  // cost and % of current Mana an attack (Utmost Devotion's Mana spent)
        double takenPerAttack = 0.0;  // Mystic Mercury's retained take an attack
        std::vector<double> held;     // after each attack, the first ones (up to kRealmAttacksKept)
        std::vector<double> dipped;   // the same attacks' Mana after their spending, before Realm's restore (Dummy only)
    };
    RealmMana realmMana(double start, double attacks, double cost, double pctMana);
    double rosaManaPerSecond = -1.0;   // mysticMercury: Mana consumed a second by Rosa's cycle; skillCosts reads it
    void baptismSpeed(double mysticSeconds, double realmSeconds, double realmShare);

    // --- BonusShares.cpp ------------------------------------------------------------------------------------
    void bonusShares();
    void rhythmMovement();
    void projectileSpeedShares();

    // --- Anger.cpp ------------------------------------------------------------------------------------------
    void angerBurst();

    // --- Vendetta.cpp ---------------------------------------------------------------------------------------
    void vendettaSting();

    // --- Dirges.cpp -----------------------------------------------------------------------------------------
    void damageTypesDealt();
    void lowestAttributeDirge();

    // --- Terra.cpp ------------------------------------------------------------------------------------------
    void terra();
    void eruptions();

    // --- Sheet.cpp ------------------------------------------------------------------------------------------
    void fillSheet();
    void spellSheetRanges();   // r.sheetRanges for a spell
    // fillSheet's sections, each at its place in the in-game sheet's order; each writes only what the build uses.
    void sheetMultistrike(SheetRows& w);   // Damage, after the speed rows
    void sheetAdventure(SheetRows& w, bool readsSealedMana);   // Other: Movement Speed, Duration, CDR, Skill Area, Sealed Mana
    void sheetBattle(SheetRows& w);        // Other: ailment chances, Max Sentry Quantity
    void sheetEngineOnly(SheetRows& w, const std::string& group);   // DoT, ailment, Affliction, Reaping and Numbed rows
    bool appliedLineReads(std::string_view name);   // an applied line's "per" or condition names a var with this in it
    bool appliesStat(std::string_view stat);   // an applied line has this stat
};

} // namespace tob::calc
