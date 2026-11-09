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

namespace tob {

// Keeps a lambda or block out of its caller: MSVC's optimizer is superlinear in a function's size, and calculateOnce
// inlined whole would take minutes to compile in Release.
#if defined(_MSC_VER)
#define TOB_NOINLINE __declspec(noinline)
#else
#define TOB_NOINLINE __attribute__((noinline))
#endif

namespace {
// Iris's Vigilant Breeze (tlidb hover; owner, 2026-11-07): Breeze is +16% additional damage a stack, the stacks adding. Spirit
// Magi regenerate 4% of Max Life a second (owner). Reconjuring's own rate is written nowhere (owner, 2026-11-07): worked out from
// the owner's clip, a fit over 81 frames heals 34.1% a second in all and drains 16.05% (20 less the 4), so Reconjuring adds 30%.
constexpr double kBreezeDamage = 16.0, kMagusLifeRegen = 4.0, kReconjuringHeal = 30.0;

Mod builtin(std::string stat, ModType type, double value, std::string source) {
    Mod m;
    m.stat = std::move(stat);
    m.type = type;
    m.value = value;
    m.source = std::move(source);
    return m;
}

PerStat perVar(std::string var, bool multiplies = false) {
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

} // namespace

bool isModelledStat(std::string_view stat) {
    if (stat.starts_with("SealedManaCompensationFor:")) return true;   // Defence.cpp, per named skill
    if (stat.starts_with("AuraEffectFor:")) return true;               // ModDB::effectScale, per named aura
    static const std::set<std::string, std::less<>> kUsed = {
        "MaxMultistrikeProc", "BeamLength", "BeamLengthToArea", "TroopLifeConsume", "ManaCostToLife", "SkillCost", "MinionLuckyOnCrit", "AilmentBaseMore",
        "DemolisherRestoreFixed", "CurseCap", "DefensiveCastEffect", "ReapRemovesAffliction", "ElixirsToMinions", "MinionCritShare",
        "MinionOnlyDealDamage",
        "Damage", "HitDamage", "DamageTaken", "CritRating", "CritDamage", "CritHitDamage", "CritDamageTaken", "CastSpeed", "Speed",
        "Penetration", "ArmorPenetration", "DoubleDamageChance", "ExtraHitChance", "Intelligence", "Strength", "Dexterity", "SkillLevel",
        "ProjectileQuantity", "ProjectileSpeed", "SkillEffectDuration", "ConvertDamage", "CooldownRecoverySpeed", "SealedManaCompensation",
        "AuraEffect", "CurseEffect", "FrostbiteEffect", "FrostbiteRating", "ColdInfiltrationEffect",
        "SpellAggressionEffect", "NightFeatherEffect", "SelvesEffect", "ParalysisEffect", "CrowdControlEffect", "AttackBlock", "SpellBlock", "MaxTangle", "TangleAttach", "FixedFervorRating", "WarcryMinEnemies", "WarcryEffect", "SpellBurstChargeOnCast", "HalveMaxSpellBurst", "CanActivateSpellBurst",
        "IllOmen", "IllOmenEfficiency", "IllOmenMinStacks", "IllOmenPerStack", "IllOmenExtraStackAt",
        "MaxSentryQuantity", "SentryLimit", "StalkerSource", "MaxStalkerStacks", "SpacetimeIllusion", "IllusionUnlimited", "CannotCastMainSkill", "IllusionCastFrequency", "IllusionFrequencyPerRecovery", "IllusionDamageFromCastSpeed", "IllusionDamagePerFrequency", "SpacetimeIllusionLimit", "SpacetimeIllusionDamage", "TwistedSpacetime", "TormentSource", "TurbulenceRecord", "TurbulenceRecordBonus", "Jumps", "LassoBolts", "SentryDemolisherInterval", "SentryUnbroken", "DetonationDamagePerChance", "MultistrikeInitialCount", "MultistrikeMaxCountChance", "MovementSpeedAttackDamageShare", "MovementSpeedAttackSpeedShare", "MaxDamageToDot", "TriggeredSkillInterval", "MainSkillTriggerInterval", "ColdPulseInterval", "ColdPulseFrostbiteInterval", "ColdPulseFrostbite", "FrostbiteRatingCap", "FrostbiteRatingPerAffliction", "InflictWeaken", "InflictSlow", "InflictBlind", "InflictTaunt", "DormantEntanglement", "TangleOnMinions", "LosesFervor", "MinionAilmentBase", "MinionAilmentChance", "EnemyArmor", "DeemEnemyLowLife", "NonFullLifeIsLow", "SpellTangle", "MainStatDamageRatio", "BarrageWaveDamage", "BarrageExtraWaves", "WarcryDurationPerEnemy", "LifeConsumedPerCast", "LifeConsumedPerSecond", "TormentOnReap", "TormentEffect", "BlurRatingPerSecond", "FixedBlurRating", "DoubleMaxWarcryStacks", "ErosionToDeterioration", "FocusSpeedMovementSpeedShare", "MovementSpeed", "SkillBuffMaxStacksBonus", "BaseProjectileQuantity", "SentriesPerCast", "SentryCastFrequency", "CastSpeedToSentryFrequency",
        "AttackSpeedToSentryFrequency", "SentrySpellBurst", "SentryMultistrike", "SentryMultistrikeLockout", "MultistrikeExtraDamage",
        "MaxFocusBlessing", "AddedDamageMin", "AddedDamageMax", "GrantSkill", "InflictFrostbite",
        "InflictColdInfiltration", "InflictDealtInfiltration", "OnlyDealDamage", "SpellHitResistanceCut", "EnemyResistanceIncrease", "IgnoreEnemyResistance", "IgnoreEnemyArmor", "OneMinionPerTroopSkill", "NonMainTroopEmptySlotDamage", "InflictFireInfiltration", "FireInfiltrationEffect", "InflictLightningInfiltration",
        "InflictLightningInfiltrationOnCrit", "LightningInfiltrationEffect", "CannotInflictIgnite",
        "CannotInflictFrostbite", "UnluckyDamage", "InflictFrail", "InflictParalysis", "GainSpellAggression", "GainAttackAggression", "AttackAggressionEffect", "Hasten",
        "NightFeatherSource", "FocusBlessingSource", "LuckyCrit", "UnluckyCrit", "GuaranteedCrit", "NoMainStatDamage", "PhysicalTakenAsLightning", "HastenEffect", "LowestAttributeDamage", "Conspire", "JoinedForces", "AttackSpeed",
        // Weapon-local stats build the weapon used by attack skills.
        "WeaponBaseMin", "WeaponBaseMax", "WeaponAddedMin", "WeaponAddedMax", "WeaponDamage", "WeaponAttackSpeed",
        "WeaponCritRating",
        // Ailments and damage over time.
        "AilmentBaseMin", "AilmentBaseMax", "AilmentFromFlatMin", "AilmentFromFlatMax", "AilmentChance", "AilmentDuration",
        "AfflictionPerSecond", "AfflictionEffect", "DotDamage", "AilmentDamage", "IgniteDamage", "WiltDamage", "TraumaDamage",
        "ReapSource", "ReapingDuration", "ReapingRecoverySpeed", "ReapingRecoveryFixed", "ReapingDurationPerAilmentType",
        "CannotReap",
        "DeteriorationChance", "DeteriorationExtraStacks", "DeteriorationDamage", "DeteriorationDuration",
        "MaxSpellBurst", "SpellBurstChargeSpeed",
        "MultistrikeChance", "MultistrikeIncrement", "MultistrikeAttackSpeed",
        "AshEvery", "CannotCrit", "Constellation", "GashPerTerraCharge", "ComboPointOnFinisherCrit", "ArenaSource", "RenownSource", "LacerationSource", "LacerationEffectPerTrauma", "MomentumDamage", "ObliterateInterval", "DeteriorationNeedsObliterate", "DeteriorationTicks", "WindfieldDuration", "StormSource", "StormEffectPerUse", "SaintsConversion", "SaintsDamage", "SaintsLevelPerResistance", "ElementalLevelsNoBonus", "Extremity", "MultistrikeGainAs", "MaxAfflictionHitDamage", "ExtraAura", "FervorSource", "FervorEffect", "AgilityBlessingSource", "MaxAgilityBlessing", "BlurSource", "BlurEffect", "KnockbackDistance", "BaseMaxChanneledStacks", "MaxChanneledStacks", "MinChanneledStacks", "DemolisherInterval", "DemolisherRestorationSpeed", "PummelDemolisherDamage", "SteepStrikeChance", "NoSteepStrikeChance", "NoSteepStrike", "SteepStrikeDamage", "SweepSlashDamage", "SteepStrikeDamagePerChance", "SkillArea", "SkillAreaToSteepStrike", "SteepStrikeAttemptOnFrozen", "SolarRing", "ShotgunFalloff", "ShotgunSubsequent", "WeaponBaseDamage", "HandAddedMin", "HandAddedMax", "HandAttackSpeed", "TerraChargeMax", "TerraChargeSpeed", "TerraChargeBonus", "TerraChargeFromSpellBurst", "TerraDurationFromCritRating", "TerraRecastReap", "CrimsonShadePer", "CrimsonShadeMax", "CrimsonShadeDamage", "DanceStep", "TerraMedium", "CrimsonTide", "TerraCurse", "BarrageWaveInterval", "InflictMark", "InflictMarkOnCrit", "MarkEffect", "ProjectileSpeedToDamage", "ShadowQuantity", "ShadowDamage", "SkillBuffMaxStacks", "OwnProjectileQuantity", "RecourseBonus", "RecourseHits",
        "MirageInterval", "Ferocity", "MobilityShadowTriggers", "ProjectileSpeedDamageShare", "FervorExtraEffect", "SkillBuffReplaced", "ShadowHitAttackSpeed", "BlurRegainAfterLoss", "BlurRefreshInterval", "BlurEndDamage",
        "InflictIntimidated", "IntimidatingEffect", "LuckyDamage", "VeryLuckyDamage", "OffHandMerge", "ReplaceMainSkill", "SupportMainSkill", "HitDamageTaken", "AfflictionExtraTaken", "AfflictionInitial", "AfflictionToFireHit", "TriggeredSkill", "MaxCurses", "MysticSpread", "CastSpeedToBurstCharge", "ElixirEffect", "ElixirDuration", "ElixirChargingProgress", "ElixirEffectFromLife", "ScentBottleSlot", "PreparesSkill", "PreparedEffectShare", "PrepareInterval", "MaxDamage", "MinDamage", "GainAs",
        "ComboFinisherAmplification", "ComboPointsPerStarter", "ComboFinisherCharges", "MaxEnergy",
        "EmpowerEffect", "OriginEffect", "MaxCharges", "InflictEnhancedMark", "InflictNumbedOnLightningHit",
        "FocusBlessingSourceTangle", "FocusBlessingSourceSpellBurst",
        // Defences (Defence.cpp), read by "for every 100 Max Mana" style lines.
        "MaxLife", "MaxMana", "MaxEnergyShield", "GearEnergyShield", "LifeToEnergyShield", "SealsLife",
        "SealedManaToEnergyShield", "SealedLifeToEnergyShield", "FixedSupportManaMultiplier", "Armor", "Evasion",
        "ArmorNonPhysicalRate", "FireResistance", "ColdResistance", "LightningResistance", "ErosionResistance",
        "MaxFireResistance", "MaxColdResistance", "MaxLightningResistance", "MaxErosionResistance", "BlockRatio",
        "MaxBlockRatio", "IncomingDamage", "IncomingHitDamage", "IncomingDotDamage", "ManaBeforeLife", "TakenConversion",
        "EnergyShieldBypass", "CritDamageMitigation", "AvoidDamage", "NoSpellEvasionPenalty", "SpellEvasion",
        // No DPS effect on their own (owner): the effects they lengthen or widen are counted as always up.
        "CurseDuration", "FervorDuration", "NumbedDuration", "TangleDuration", "AuraArea", "HolyDomainRadius",
        "WarcryCooldownRecoverySpeed", "NumbedEffect", "FrailEffect", "FelineStimulantSource", "MaxFelineStimulant", "PenFromMinElementalResistance", "SpellDamageAlsoAttack", "TrinityMultiplier", "MysticMercurySource", "RealmDrain", "MysticRetain", "BaptismRecord", "BaptismPts", "BaptismInfiltration", "MysticMercuryEffect", "RealmOfMercuryEffect", "PureHeartSource", "MaxPureHeart", "NumbedBase", "InflictNumbedOnCrit",
        "NumbedExtraStacks", "CannotInflictElementalAilments", "AilmentLimit", "AilmentExtraStacks",
        "IgniteExplosion", "ExplosionDamage", "ExplosionIgniteDamageTaken", "NoExplosion", "RippleChance", "RipplePercent",
        "MaxTenacityBlessing", "TenacityBlessingSource", "TenacityBase", "AllBlessingBase", "AllBlessingTaken", "BlessingMaxFixed",
        // Blessings gained only in ways a dummy test never triggers: no stacks unless set in the Config.
        "FocusBlessingSourceOffDummy", "AgilityBlessingSourceOffDummy", "TenacityBlessingSourceOffDummy",
        "AgilityBlessingSourceSpellBurst", "TenacityBlessingSourceSpellBurst", "FocusBlessingSourceFrostbite",
        "AgilityBlessingSourceFrostbite", "TenacityBlessingSourceFrostbite", "FocusBlessingSourceReaping",
        "AgilityBlessingSourceReaping", "TenacityBlessingSourceReaping", "FocusBlessingSourceCurse",
        "AgilityBlessingSourceCurse", "TenacityBlessingSourceCurse", "FocusBlessingSourceNonCrit",
        "AgilityBlessingSourceNonCrit", "TenacityBlessingSourceNonCrit", "AdditionalFocusBlessing",
        "AdditionalAgilityBlessing", "AdditionalTenacityBlessing", "TenacityMaxBonusToFocus", "BiggestMaxBonusToFocus",
        "CannotGainAgilityBlessing", "BlessingCastBonus", "BlessingPeriodicConsume", "BanquetLoss", "GodsBoon", "GodsBoonBuff",
        "GodsBoonExtraStacks", "GodsBoonRecovery", "IceCage", "DivineRealm", "DivineRealmConvertOutside", "DivineRealmConvertInside",
        "DivineRealmMaxShareOutside", "DivineRealmMaxShareInside", "InflictDesecration", "BlessingToDesecration",
        "ExtremeDesecration", "BlessingTrigger",
        // The owner's rulings of 2026-11-03; MaxSyntheticTroops, SyntheticTroopsFixed and SelfIgnited are read in Build.cpp.
        "NourishmentGain", "NourishmentCooldown", "NourishmentLoss", "NourishmentLossPerStack", "NourishmentDamage",
        "NourishmentMaxStacks", "NourishmentEmpowerShare", "NourishmentOriginShare", "MaxSpiritMagi", "MagusSummonable",
        "EnhancedChanceZero", "NoNourishmentBonus", "WorldWithinArmor", "WorldWithinCap", "FullBloom", "FullBloomUltimateCooldown",
        "UltimateCooldownRecovery", "VigilantBreeze", "VigilantDrain", "BreezeGain", "BreezeGainCap", "BreezeLoss",
        "MergedUltimateNoCooldown", "UltimateLifeCost", "UltimateBreeze", "WhisperLife", "WhisperInterval", "WhisperCap", "AllMerged",
        "MergedDamagePerMagus", "WarmestPer", "WarmestPerCap", "MergingStream", "SoftStormEvery", "MagiCannotUseUltimate",
        "BlowingPer", "BlowingPerCap", "ReconjuringRegen", "SavageGrowthUses", "SavageGrowthSeconds", "SavageGrowthFrom", "SavageGrowthTo", "NurturingRegenShare", "LifeRegenPct", "LifeRegenFlat", "LifeRegenSpeed",
        "EnhancedSkillChance", "MaxSummonableMinions", "MagusEmpoweredDamage", "MagusGrowth", "ReturningProjectiles", "ReturningProjectileDamage", "ReturnChance", "StabInTheBack", "Beams", "MaxSyntheticTroops", "SyntheticTroopsFixed", "HalveSyntheticTroops", "CommandPerSecond", "MaxCommand", "CommandBurst", "TriggerEvery", "TroopsSummonedAtATime", "ModuleCooldownSet", "OverloadOnSummon", "OverloadWindow",
        "OverloadGrantsDamage", "OverloadDamage", "OverloadSpeed", "OverloadFirstEffect", "OverloadOnSpawn", "TroopLifetime",
        "OverloadDuration", "OverloadEffect", "SpeedOnTroopDoubleDamage",
        "BlurSourceReaping", "WeakenOnBlurEnd", "ScorchIgnite", "BaseProjectilesFixed", "CannotInflictWilt",
        "CannotInflictTrauma", "CannotInflictNumbed", "NoCritDamage", "NoPhysicalConversion", "NoEmpowerSkills", "SelfIgnited",
        "WiltDurationBelow", "WeaponFixedAttackSpeed", "WeaponFixedCritRating",
        "FocusSpeed", "FocusEffect", "FocusPtsRequired", "TranscendencePer", "TranscendenceRetrigger", "MeltingStrike", "FocusOnHit", "GrantFocusBuff", "GrantOrigin", "SupportPassiveSlots", "SupportTaggedSkills", "TripleDamageChance", "QuadrupleFromOverflow", "BlessingConsumePerCast", "WaveSpellBurst",
        // Escapist: Whimsy and Ingenuity (owner, 2026-11-07).
        "WhimsySignalSource", "WhimsySignalBase", "WhimsySignalEffect", "WhimsyEffect", "IngenuityOverload", "WhimsyEssenceRegen", "WhimsyEssenceRecovery",
        "WhimsyOnBurst", "WhimsyPerBurstCharges", "FlashWhimsyChance", "IngenuityKeepChance", "IngenuityRestoration", "HyperResonance", "ContingencyMachines",
        // Escapist: Blast Nova's bombs (owner, 2026-11-07).
        "BombsPerThrow", "MaxBombs", "BombThrowRate", "AttackSpeedToBombSpeed", "BombThrowSpeed", "BombQuantityChance", "BombsAimed", "SpareBombs",
        // Divineshot's magazine (owner, 2026-11-08; calculateUncapped).
        "ConsumesAmmo", "AutoReload", "MagazineCapacity", "ReloadTime", "ReloadQuantity", "ReloadSpeedFromSpeed", "ReloadSpeedPerProjectileSpeed",
        "ReloadQuantityPerProjectileSpeed", "MagazinePerQuantity", "SpecialAmmoChance", "SpecialAmmoChanceFromSpeed",
        "SpecialAmmoInOrder", "MagicShotChance", "MagicShotDuration", "MagicShotWholeMagazine", "MagicShotExtension",
        "HeatUpGain", "BlankFiring", "VendettaNoCooldown", "VendettaPhantom", "PhantomDamage", "NoDualWieldSpeed", "NoDualWieldBlock", "RegainToRestoration", "LifeRegain", "ShieldRegain", "RegainInterval", "LifeRegainInterval", "ShieldRegainInterval", "VendettaExtraTrigger", "VendettaExcessDamage", "IncisiveSource", "IncisiveEffect", "IncisiveDuration", "VendettaArea", "VendettaAreaShare", "OverheatedReload", "HeatUpEffect", "HeatUpStartsMax", "OverheatedNoReload", "BurningRed", "RagePerMeleeUse", "RagePerChannelStack", "BerserkSource", "BerserkDrain", "BurstCooldown", "BerserkRageGain", "BurstRageCost", "BurstCritRage", "BurstCdrFromAttackSpeed", "BurstArea", "RageGained",   // Focus skills' Focus Pts (their strikes, calculateMainSkillDps)
    };
    return kUsed.contains(stat);
}

double skillLevelDamageMultiplier(int level) {
    const int to30 = std::clamp(level, 20, 30) - 20;
    const int above30 = std::max(0, level - 30);
    return std::pow(constants::kLevelDamageTo30, to30) * std::pow(constants::kLevelDamageAbove30, above30);
}

// A skill's own step when its card has one (Burst: x1.1 a level past 20, owner 2026-11-09), else the usual.
static double skillLevelDamage(const MainSkill& s) {
    if (s.levelDamageStep > 0.0) return std::pow(1.0 + s.levelDamageStep, std::max(0, s.level - 20));
    return skillLevelDamageMultiplier(s.level);
}

namespace {
// The share of a Magus' uses that have Nourishment: `gain` stacks every `interval` seconds, up to `maxStacks`, and each use at
// n stacks loses one at chance `loss` + n x `perStack`, after it has dealt its damage. Stepped use by use on the chance of each
// stack count, so it is the same every time.
double nourishedShare(double usesPerSecond, double interval, int gain, int maxStacks, double loss, double perStack, double* averageStacks = nullptr) {
    if (usesPerSecond <= 0.0 || interval <= 0.0 || maxStacks <= 0 || gain <= 0) return 0.0;
    std::vector<double> stacks(static_cast<std::size_t>(maxStacks) + 1, 0.0), next(stacks.size(), 0.0);
    stacks[0] = 1.0;
    constexpr int kWarmup = 2000, kUses = 8000;
    double clock = 0.0, nourished = 0.0, held = 0.0;
    for (int use = 0; use < kWarmup + kUses; ++use) {
        clock += 1.0 / usesPerSecond;
        for (; clock >= interval; clock -= interval) {
            std::ranges::fill(next, 0.0);
            for (int k = 0; k <= maxStacks; ++k) next[static_cast<std::size_t>(std::min(maxStacks, k + gain))] += stacks[static_cast<std::size_t>(k)];
            stacks.swap(next);
        }
        if (use >= kWarmup) {
            nourished += 1.0 - stacks[0];
            for (int k = 1; k <= maxStacks; ++k) held += k * stacks[static_cast<std::size_t>(k)];
        }
        std::ranges::fill(next, 0.0);
        next[0] = stacks[0];
        for (int k = 1; k <= maxStacks; ++k) {
            const double chance = std::min(1.0, loss + perStack * k);
            next[static_cast<std::size_t>(k - 1)] += stacks[static_cast<std::size_t>(k)] * chance;
            next[static_cast<std::size_t>(k)] += stacks[static_cast<std::size_t>(k)] * (1.0 - chance);
        }
        stacks.swap(next);
    }
    if (averageStacks) *averageStacks = held / kUses;
    return nourished / kUses;
}


// Demolisher Charge (tlidb manual, owner 2026-10-27): a charge restores in `restore` seconds, counted only while the
// skill has none. Each cycle (a cast, or a channel and its release) can consume one at its start; a release-checked
// channel that found none at its start checks again when released. Share of cycles that consume a charge.
double demolisherShare(double restore, double cycle, bool checkAtRelease) {
    if (restore <= 0.0) return 1.0;
    if (cycle <= 0.0) return 0.0;
    // Counted after a warm-up, so the charge the fight starts with does not count.
    constexpr int kWarmup = 1000, kCycles = 12000;
    double readyAt = 0.0;
    int used = 0;
    for (int k = 0; k < kWarmup + kCycles; ++k) {
        const double start = k * cycle;
        bool consumed = false;
        if (start >= readyAt - 1e-9) {
            readyAt = start + restore;
            consumed = true;
        } else if (checkAtRelease && start + cycle >= readyAt - 1e-9) {
            readyAt = start + cycle + restore;
            consumed = true;
        }
        if (consumed && k >= kWarmup) ++used;
    }
    return static_cast<double>(used) / kCycles;
}

// Elixir skills (Sage, owner 2026-10-28). Each Elixir gains its Charging Progress per second in full (15 make a charge)
// and is cast whenever a charge is ready (Perpetual Motion), no faster than its cooldown; a recast refreshes the
// duration, so its Elixir Effect is up min(1, casts/s x duration) of the time. Elixir Skill Effect scales everything an
// Elixir gives, its Ingredients' base effects included. Husk adds progress on Critical Strike (the main skill's crits,
// from the second pass). Pungent Stimulant Salt's prepared skill is the only installed Curse (owner). Returns the
// effects averaged over time; sets the "elixir skills cast recently" var.
// ASSUMED: the time-averaged value stands in for an effect that is on and off; Husk's crits count up to one per
// interval; "the bonus applied to Max Life or Max Mana" is the larger of their Increased bonuses; the "Skill Effect Bonus
// applied to Elixir Skills" shared with the prepared Curse is the Scent Bottle Elixir's whole multiplier above 1, as
// Increased Curse Effect, while that Elixir is up.
std::vector<Mod> elixirEffects(const BuildState& build, Config& cfg, Breakdown& breakdown) {
    std::vector<Mod> out;
    if (build.elixirs.empty()) return out;
    const ModDB& db = build.mods;
    const EvalContext character{0, 0, &cfg, "", nullptr};
    double totalCasts = 0.0, bottleScale = 1.0, bottleUptime = 0.0, downtime = 1.0;
    std::vector<double> casts;
    for (const auto& e : build.elixirs) {
        const EvalContext ectx{e.tags, 0, &cfg, e.name, nullptr};
        double progress = db.sum(ModType::Base, {"ElixirChargingProgress"}, ectx);
        if (e.huskProgress > 0.0) {
            const double crits = cfg.var("hits per second").value_or(0.0) * cfg.var("crit chance").value_or(0.0);
            progress += e.huskProgress * std::min(e.huskInterval > 0.0 ? 1.0 / e.huskInterval : crits, crits);
        }
        for (const auto& c : db.contributions(ModType::Base, {"ElixirChargingProgress"}, ectx))
            breakdown.add("Buffs", std::format("{}: +{:g} Charging Progress per second ({})", e.name, c.value, c.mod->source));
        if (e.huskProgress > 0.0)
            breakdown.add("Buffs", std::format("{}: Husk, +{:g} Charging Progress per Critical Strike, one per {:g} s",
                                               e.name, e.huskProgress, e.huskInterval));
        double rate = progress / 15.0;
        if (e.cooldown > 0.0) rate = std::min(rate, 1.0 / e.cooldown);
        casts.push_back(rate);
        totalCasts += rate;
    }
    if (!cfg.var("elixir skills cast recently")) cfg.vars["elixir skills cast recently"] = totalCasts * constants::kRecentlySeconds;
    // "if you have cast an Elixir Skill recently" (owner, 2026-11-06): on while one gets cast.
    if (!cfg.flags.contains("cast an elixir skill recently")) cfg.flags["cast an elixir skill recently"] = totalCasts > 0.0;
    const double lifeBonus = std::max(db.sum(ModType::Increased, {"MaxLife"}, character),
                                      db.sum(ModType::Increased, {"MaxMana"}, character));
    for (std::size_t i = 0; i < build.elixirs.size(); ++i) {
        const auto& e = build.elixirs[i];
        const EvalContext ectx{e.tags, 0, &cfg, e.name, nullptr};
        const double duration = e.duration *
                                (1.0 + db.sum(ModType::Increased, {"SkillEffectDuration", "ElixirDuration"}, ectx) / 100.0) *
                                db.more({"SkillEffectDuration", "ElixirDuration"}, ectx);
        const double uptime = std::min(1.0, casts[i] * duration);
        double increased = 0.0, more = 1.0;
        for (const Mod& m : db.mods()) {
            if (!db.applies(m, ectx)) continue;
            if (m.stat == "ElixirEffectFromLife") {
                increased += std::min(m.group.empty() ? 1e9 : std::stod(m.group), m.value / 100.0 * lifeBonus);
                continue;
            }
            if (m.stat != "ElixirEffect") continue;
            if (m.group == "bottle" && !e.scentBottle) continue;
            double v = db.effectiveValue(m, ectx);
            if (m.group.starts_with("max|") && static_cast<double>(build.elixirs.size()) > std::stod(m.group.substr(4))) continue;
            if (m.group.starts_with("after|")) {
                const std::string rest = m.group.substr(6);
                const double n = std::stod(rest.substr(0, rest.find('|'))), t = std::stod(rest.substr(rest.find('|') + 1));
                v *= std::min(1.0, t * totalCasts / n);
            }
            if (m.type == ModType::Increased) increased += v;
            else if (m.type == ModType::Additional) more *= 1.0 + v / 100.0;
        }
        const double scale = (1.0 + increased / 100.0) * more;
        breakdown.add("Buffs", std::format("{}: {:.2f} casts/s, lasts {:.2f} s, up {:.0f}% of the time, Elixir Skill Effect "
                                           "+{:.1f}% x{:.3f} additional = x{:.3f}{}", e.name, casts[i], duration,
                                           uptime * 100.0, increased, more, scale, e.scentBottle ? " (Basic Scent Bottle)" : ""));
        for (Mod m : e.effects) {
            m.value *= scale * uptime;
            if (db.flag("ElixirsToMinions", character)) m.requiredTags |= bit(SkillTag::Minion);
            out.push_back(std::move(m));
        }
        if (e.sporeValue > 0.0) {
            const double stacks = std::min(e.sporeStacks, casts[i] * e.sporeDuration);
            Mod m = builtin("DamageTaken", ModType::Additional, e.sporeValue * scale * stacks, "Scattered Spore");
            breakdown.add("Enemy damage taken", std::format("Scattered Spore: {:.2f} stacks of +{:g}% additional damage taken, "
                                                            "x{:.3f} Elixir Skill Effect", stacks, e.sporeValue, scale));
            out.push_back(std::move(m));
        }
        if (e.scentBottle) {
            bottleScale = scale;
            bottleUptime = uptime;
        }
        downtime *= 1.0 - uptime;
    }
    // "While an Elixir Skill is active": on when one is up at least half of the time (ASSUMED).
    if (!cfg.flags.contains("elixir skill active")) cfg.flags["elixir skill active"] = downtime <= 0.5;
    // Pungent Stimulant Salt's Empower share: its own multiplier on each installed Empower skill's effect (owner,
    // 2026-10-30). ASSUMED, like the Curse share: prepared while the Scent Bottle Elixir is up, whichever skill the
    // random pick takes.
    for (const Mod& share : db.mods()) {
        if (share.stat != "PreparedEffectShare" || !share.group.starts_with("empower|") || !db.applies(share, character)) continue;
        bool prepares = false;
        for (const Mod& m : db.mods()) prepares = prepares || (m.stat == "PreparesSkill" && db.applies(m, character));
        if (!prepares || bottleUptime <= 0.0) break;
        const double cap = std::stod(share.group.substr(8));
        const double bonus = std::min(cap, share.value / 100.0 * (bottleScale - 1.0) * 100.0);
        for (const std::string& empower : build.installedEmpowers) {
            Mod m = builtin("EmpowerEffect", ModType::Additional, bonus * bottleUptime, "Pungent Stimulant Salt");
            m.skillScope = empower;
            breakdown.add("Buffs", std::format("Pungent Stimulant Salt: {} prepared, +{:.1f}% additional Empower Effect ({:g}% of the "
                                               "Scent Bottle's +{:.1f}%, up to +{:g}%)", empower, bonus * bottleUptime,
                                               share.value, (bottleScale - 1.0) * 100.0, cap));
            out.push_back(std::move(m));
        }
    }
    for (const Mod& share : db.mods()) {
        if (share.stat != "PreparedEffectShare" || !share.group.starts_with("curse|") || !db.applies(share, character)) continue;
        bool prepares = false;
        for (const Mod& m : db.mods()) prepares = prepares || (m.stat == "PreparesSkill" && db.applies(m, character));
        if (!prepares || bottleUptime <= 0.0) break;
        const double cap = std::stod(share.group.substr(6));
        const double bonus = std::min(cap, share.value / 100.0 * (bottleScale - 1.0) * 100.0);
        // Only the installed Curse it prepares, not gear-triggered ones (owner, 2026-10-29: Mia's ring's Timid).
        for (const std::string& curse : build.installedCurses) {
            Mod m = builtin("CurseEffect", ModType::Increased, bonus * bottleUptime, "Pungent Stimulant Salt");
            m.skillScope = curse;
            breakdown.add("Buffs", std::format("Pungent Stimulant Salt: {} prepared, +{:.1f}% Curse Effect ({:g}% of the Scent "
                                               "Bottle's +{:.1f}%, up to +{:g}%)", curse, bonus * bottleUptime, share.value,
                                               (bottleScale - 1.0) * 100.0, cap));
            out.push_back(std::move(m));
        }
    }
    return out;
}

// Law of Trinity (Trinity chest; tlidb hover, owner 2026-10-31): a hit with Elemental Damage deals only one Elemental type,
// picked at random, at `mult` (5x; Edict of Trinity 6x); no other type deals damage and nothing converts. Fire, Cold and
// Lightning are always the candidates, even a type the hit does not have (owner: one type alone deals next to nothing),
// weighted against their share of the flat damage: chance (1 - share) / 2, a third each at equal shares. ASSUMED: that
// weighting, which fits both of the owner's examples.
std::pair<double, double> trinityHit(const DamageByType& raw, const std::array<double, kDamageTypeCount>& typeHit,
                                     const std::array<double, kDamageTypeCount>& typeCrit, double mult) {
    constexpr DamageType kElements[] = {DamageType::Fire, DamageType::Cold, DamageType::Lightning};
    double flat = 0.0;
    for (DamageType t : kElements) flat += (raw[index(t)].min + raw[index(t)].max) / 2.0;
    if (flat <= 0.0) return {0.0, 0.0};
    double hit = 0.0, crit = 0.0;
    for (DamageType t : kElements) {
        const double chance = (1.0 - (raw[index(t)].min + raw[index(t)].max) / 2.0 / flat) / 2.0;
        hit += chance * typeHit[index(t)];
        crit += chance * typeCrit[index(t)];
    }
    return {mult * hit, mult * crit};
}

SkillDpsResult calculateOnce(const BuildState& build) {
    using namespace constants;
    SkillDpsResult r;
    const MainSkill& s = build.main;
    // False when Full DPS works out another skill in the main skill's place: "Main Skill" lines are not its own.
    const bool isMain = (s.tags & bit(SkillTag::Main)) != 0;
    ModDB db = build.mods;          // copy: the engine's built-in buffs and debuffs are added below
    Config cfg = build.config;
    const std::vector<Mod> elixirs = elixirEffects(build, cfg, r.breakdown);
    for (const Mod& m : elixirs) db.add(m);
    // The other skills' uses a second (owner, 2026-11-03): the casts of the skills ticked for Full DPS, each worked out
    // as the main skill. ASSUMED: a skill is used once per cast. Only builds with "chance to gain Spell Burst Charge when
    // using a skill" have them (BuildState::otherSkillUses).
    std::optional<double> otherUsesCache;
    auto otherUses = [&] {
        if (!otherUsesCache) {
            otherUsesCache = 0.0;
            for (const auto& other : build.otherSkillUses) {
                const SkillDpsResult o = calculateMainSkillDps(*other);
                *otherUsesCache += o.castsPerSecond;
                r.breakdown.add("Spell Burst", std::format("{} used {:.3g} times a second (Full DPS)", other->main.name, o.castsPerSecond));
            }
        }
        return *otherUsesCache;
    };
    // Unsullied Blade: "Bonus and additional bonus to Spell Damage also apply to Attack Damage": every Spell Damage line,
    // increased and additional, counts for attacks too (owner, 2026-10-31).
    if (std::any_of(db.mods().begin(), db.mods().end(), [](const Mod& m) { return m.stat == "SpellDamageAlsoAttack"; })) {
        std::vector<Mod> copies;
        for (const Mod& m : db.mods())
            if ((m.stat == "Damage" || m.stat == "HitDamage") && (m.requiredTags & bit(SkillTag::Spell)) &&
                !(m.requiredTags & bit(SkillTag::Attack))) {
                Mod c = m;
                c.requiredTags = (m.requiredTags & ~bit(SkillTag::Spell)) | bit(SkillTag::Attack);
                c.source += " (Unsullied Blade: also Attack Damage)";
                copies.push_back(std::move(c));
            }
        for (Mod& c : copies) db.add(std::move(c));
    }

    // Enemy counts ("for each enemy affected / within 8 m / in Proximity"): the dummy alone, an Elite counting as 5
    // (owner), or 1 with Config "not fighting an elite". ASSUMED: the dummy is in range of every such area. Config var
    // "enemy count" overrides it.
    if (!cfg.var("enemy count")) cfg.vars["enemy count"] = cfg.flag("not fighting an elite") ? 1.0 : kEliteEnemyCount;
    // Nearby is within 6 m, Proximity within 4 m (owner, 2026-10-28): assumed unless the Config switches say the player
    // stands further away; out of Nearby is out of Proximity too. Enemies counted "nearby" or "in proximity" are the
    // enemy count while in range, none otherwise. Enemies inside a Solar Ring / Corona count as within 3 m (owner).
    if (!cfg.flag("enemy outside the solar ring") &&
        std::any_of(db.mods().begin(), db.mods().end(), [](const Mod& m) { return m.stat == "SolarRing"; })) {
        cfg.flags["not nearby the enemy"] = false;
        cfg.flags["not in proximity of the enemy"] = false;
    }
    [&]() TOB_NOINLINE {
    if (cfg.flag("not nearby the enemy")) cfg.flags["not in proximity of the enemy"] = true;
    if (!cfg.var("enemies nearby"))
        cfg.vars["enemies nearby"] = cfg.flag("not nearby the enemy") ? 0.0 : *cfg.var("enemy count");
    if (!cfg.var("enemies in proximity"))
        cfg.vars["enemies in proximity"] = cfg.flag("not in proximity of the enemy") ? 0.0 : *cfg.var("enemy count");

    // Max Life, Max Mana and Max Energy Shield for "for every 100 Max Mana" style lines; Config can override them.
    if (elixirs.empty()) {
        r.defences = calculateDefences(build);
    } else {
        BuildState withElixirs = build;   // the Elixir Effects' defences (Tenacity Dew's Max Elemental Resistance)
        for (const Mod& m : elixirs) withElixirs.mods.add(m);
        r.defences = calculateDefences(withElixirs);
    }
    for (const auto& [var, value] : {std::pair{"max life", r.defences.maxLife}, {"max mana", r.defences.maxMana},
                                     {"max energy shield", r.defences.maxEnergyShield},
                                     {"life sealed", r.defences.sealedLifePercent},
                                     {"mana sealed", r.defences.sealedManaPercent}})
        if (!cfg.var(var)) cfg.vars[var] = value;
    // "For every 1% Fire Resistance, ...": the uncapped total (owner, 2026-11-02).
    for (const auto& [var, res] : {std::pair{"fire resistance", &r.defences.fire}, {"cold resistance", &r.defences.cold},
                                   {"lightning resistance", &r.defences.lightning}, {"erosion resistance", &r.defences.erosion}})
        if (!cfg.var(var)) cfg.vars[var] = res->total;
    // Double Rainbow (owner, 2026-11-06): each pair of equal uncapped resistances is a step of "every 2 types", so three equal are 3.
    {
        auto steps = [&](std::initializer_list<const char*> kinds) {
            std::vector<double> values;
            for (const char* kind : kinds) values.push_back(cfg.var(kind).value_or(0.0));
            double pairs = 0.0;
            for (std::size_t i = 0; i < values.size(); ++i)
                for (std::size_t j = i + 1; j < values.size(); ++j) pairs += std::abs(values[i] - values[j]) < 1e-9 ? 1.0 : 0.0;
            return 2.0 * pairs;
        };
        if (!cfg.var("types of elemental resistance with identical values"))
            cfg.vars["types of elemental resistance with identical values"] = steps({"fire resistance", "cold resistance", "lightning resistance"});
        if (!cfg.var("types of resistance with identical values"))
            cfg.vars["types of resistance with identical values"] = steps({"fire resistance", "cold resistance", "lightning resistance", "erosion resistance"});
    }
    // Desperation's "for every 5% Life lost": sealed Life counts as lost (owner, 2026-10-31), the rest assumed full;
    // Config "life lost" (%) sets it.
    if (!cfg.var("life lost")) cfg.vars["life lost"] = r.defences.sealedLifePercent;
    // Storm Field's Currents: the dummy and you (owner); minions add more. Tidewell: the dummy sits at 5 Slow stacks.
    if (!cfg.var("currents targets")) cfg.vars["currents targets"] = 2.0;
    if (!cfg.var("slow stacks")) cfg.vars["slow stacks"] = 5.0;
    // Speed Phantom's Euphoria: a stack per enemy hit by a Remnant explosion; 1 Remnant by default (owner, 2026-11-02).
    if (!cfg.var("remnant stacks")) cfg.vars["remnant stacks"] = 1.0;

    // --- Escapist's bombs (Blast Nova; owner, 2026-11-07; docs/review/escapist-questions.md) ------------------------
    // A non-channeled, non-Sentry Main Attack Projectile skill throws bombs instead; each bomb is one use of the skill,
    // its own projectiles fired on detonation. Throws replace the skill's attack rate: 1 a second (the card), raised by
    // all of the Attack Speed bonuses and additional bonuses (100%), and by additional Bomb Throwing Speed; 2 bombs a
    // throw, plus Blast Barrage's chance of 2 more. "Throws bombs" holds the bomb lines (damage, Paralysis and Slow).
    }();
    const EvalContext bombCtx{s.tags, 0, &cfg, s.name, nullptr};
    const bool throwsBombs = db.sum(ModType::Base, {"BombsPerThrow"}, bombCtx) > 0.0 && (s.tags & bit(SkillTag::Attack)) &&
                             (s.tags & bit(SkillTag::Projectile)) && !(s.tags & (bit(SkillTag::Channeled) | bit(SkillTag::Sentry)));
    if (throwsBombs) cfg.flags.try_emplace("throws bombs", true);
    auto bombThrowsPerSecond = [&](const EvalContext& c) {
        const double share = db.sum(ModType::Base, {"AttackSpeedToBombSpeed"}, c) / 100.0;
        const double rate = db.sum(ModType::Base, {"BombThrowRate"}, c) *
                            (1.0 + share * db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, c) / 100.0) *
                            (1.0 + share * (db.more({"AttackSpeed", "Speed"}, c) - 1.0)) * db.more({"BombThrowSpeed"}, c);
        return std::min(kMaxActionsPerSecond, rate);
    };
    auto bombsPerThrow = [&](const EvalContext& c) {
        double extra = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "BombQuantityChance" && db.applies(m, c))
                extra += std::min(1.0, db.effectiveValue(m, c) / 100.0) * std::atof(m.group.c_str());
        return db.sum(ModType::Base, {"BombsPerThrow"}, c) + extra;
    };
    // Bing's Big Bang Pack (owner, 2026-11-07): each bomb (not a Spare one) rolls once, at the line's share of its
    // Critical Strike Chance, for Spare Bombs: more uses of the skill at the line's additional damage, with the bomb
    // lines; they count as bombs thrown recently but not toward Phantom Delivery's limit. {Spare Bombs per bomb, their
    // damage factor}. The attack's crit chance is taken from a first pass (bombCritChance).
    double bombCritChance = 0.0;
    auto spareBombs = [&](const EvalContext& c) {
        double perBomb = 0.0, damage = 1.0;
        for (const Mod& m : db.mods()) {
            if (m.stat != "SpareBombs" || !db.applies(m, c)) continue;
            const auto bar = m.group.find('|');
            const double share = std::atof(m.group.substr(0, bar).c_str()) / 100.0;
            perBomb += db.effectiveValue(m, c) * std::min(1.0, share * bombCritChance);
            if (bar != std::string::npos) damage = 1.0 + std::atof(m.group.substr(bar + 1).c_str()) / 100.0;
        }
        return std::pair{perBomb, damage};
    };

    VarResolver resolver;
    resolver = [&](const std::string& name, const EvalContext& ctx) -> std::optional<double> {
        // Dangerous Runaway: the bombs thrown in the last 4 s. Phantom Delivery: the bombs on the ground when they are set
        // off by moving (Config "bombs before detonating"), the bomb limit by default.
        if (name == "bombs thrown recently" && throwsBombs)
            return cfg.var(name).value_or(bombThrowsPerSecond(ctx) * bombsPerThrow(ctx) * (1.0 + spareBombs(ctx).first) * kRecentlySeconds);
        if (name == "bombs before detonating") return cfg.var(name).value_or(db.sum(ModType::Base, {"MaxBombs"}, ctx));
        if (auto plus = name.find(" + "); plus != std::string::npos)
            return db.varValue(name.substr(0, plus), ctx) + db.varValue(name.substr(plus + 3), ctx);
        if (name == "evasion") return cfg.var(name).value_or(r.defences.evasion);   // Config sets it
        if (name == "projectile speed") return db.sum(ModType::Increased, {"ProjectileSpeed"}, ctx);
        if (name == "knockback distance") return db.sum(ModType::Increased, {"KnockbackDistance"}, ctx);
        // "X% of the increase/decrease on Skill Area". ASSUMED: additional Skill Area is not part of it (Rampage's line names both).
        if (name == "skill area")
            return db.sum(ModType::Increased, {"SkillArea"}, ctx) +
                   db.sum(ModType::Base, {"BeamLengthToArea"}, ctx) / 100.0 * db.sum(ModType::Increased, {"BeamLength"}, ctx);
        // Crosser / Last Stand's "for every +3% Attack or Spell Block Chance": the two added together (owner, 2026-11-01).
        if (name == "attack or spell block chance") return db.sum(ModType::Base, {"AttackBlock", "SpellBlock"}, ctx);
        if (name == "attack block chance") return db.sum(ModType::Base, {"AttackBlock"}, ctx);
        if (name == "spell block chance") return db.sum(ModType::Base, {"SpellBlock"}, ctx);
        if (name == "cooldown recovery speed") return db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx);
        if (name == "skill effect duration") return db.sum(ModType::Increased, {"SkillEffectDuration"}, ctx);
        if (name == "spell burst charge speed") return db.sum(ModType::Increased, {"SpellBurstChargeSpeed"}, ctx);
        if (name == "max spell burst") return std::floor(db.sum(ModType::Base, {"MaxSpellBurst"}, ctx));
        if (name == "sealed mana compensation") {
            // Lone Walker's "+2% Aura Effect per +3% Sealed Mana Compensation" is asked as the aura (its effect scope):
            // that aura's own compensation, with its Restrain, tag and named lines (owner).
            for (const BuildState::SealedSkill& sealed : build.sealedSkills)
                if (sealed.name == ctx.skillName) {
                    EvalContext skillCtx = ctx;
                    skillCtx.skillTags = sealed.tags;
                    return sealedManaCompensation(db, sealed.name, skillCtx);
                }
            return db.sum(ModType::Increased, {"SealedManaCompensation"}, ctx);
        }
        // The skill being asked about (an Empower skill, for its supports' "for every +1 Charge").
        if (name == "max charges") return db.sum(ModType::Base, {"MaxCharges"}, ctx);
        // "per 16 of the lowest stat" (False God's Skin), "of the highest stat among ..." (Royal Cycle): of the three attributes.
        const bool lowest = name == "of the lowest stat", highest = name.starts_with("of the highest stat");
        if (lowest || highest) {
            const double str = db.varValue("strength", ctx), dex = db.varValue("dexterity", ctx), intel = db.varValue("intelligence", ctx);
            return lowest ? std::min({str, dex, intel}) : std::max({str, dex, intel});
        }
        // "when any two of Strength, Dexterity, and Intelligence are equal" (Scale of Original Sin): your whole attributes.
        if (name == "two attributes equal") {
            if (const auto set = cfg.var(name)) return *set;
            const double str = std::floor(db.varValue("strength", ctx) + 1e-9), dex = std::floor(db.varValue("dexterity", ctx) + 1e-9),
                         intel = std::floor(db.varValue("intelligence", ctx) + 1e-9);
            return str == dex || str == intel || dex == intel ? 1.0 : 0.0;
        }
        // "per stack of Blessing" (Gauze of Phantom Sin): every Blessing you hold.
        if (name == "stack of blessing")
            return cfg.var("focus blessing").value_or(0.0) + cfg.var("agility blessing").value_or(0.0) + cfg.var("tenacity blessing").value_or(0.0);
        // "+5 Max Life per 1 levels" (Born in Fire): the character's level.
        if (name == "character level") return cfg.var(name).value_or(static_cast<double>(build.characterLevel));
        // "+1% Fire Damage per 12 Strength": the character's attribute after its bonuses.
        for (const auto& [var, stat] : {std::pair{"strength", "Strength"}, {"dexterity", "Dexterity"}, {"intelligence", "Intelligence"}})
            if (name == var) {
                const EvalContext character{0, 0, ctx.config, "", nullptr};
                return db.sum(ModType::Base, {stat}, character) *
                       (1.0 + db.sum(ModType::Increased, {stat}, character) / 100.0) * db.more({stat}, character);
            }
        return std::nullopt;
    };
    const EvalContext ctx{s.tags, 0, &cfg, s.name, &resolver};
    auto base = [&](std::string_view stat) { return db.sum(ModType::Base, {stat}, ctx); };
    auto flagSet = [&](std::string_view stat) { return db.flag(stat, ctx); };
    // "Demolisher Charge's Restoration Speed is set to 150% of the default value" replaces every other line (owner, 2026-11-06).
    auto demolisherSpeed = [&] {
        const double fixed = base("DemolisherRestoreFixed");
        return fixed > 0.0 ? fixed / 100.0
                           : (1.0 + db.sum(ModType::Increased, {"DemolisherRestorationSpeed"}, ctx) / 100.0) * db.more({"DemolisherRestorationSpeed"}, ctx);
    };
    // An enemy debuff from the main skill or from another active skill (owner, 2026-11-01: any source counts).
    auto enemyGets = [&](std::string_view stat) { return flagSet(stat) || build.externalDebuffs.contains(std::string(stat)); };
    // Frostbite Effect scales the Frostbite bonus (confirmed): its increases add up, "additional" ones (Gemma's First
    // Flake of Strange Snow, -50%) multiply.
    auto frostbiteEffect = [&](const EvalContext& c) {
        return (1.0 + db.sum(ModType::Increased, {"FrostbiteEffect"}, c) / 100.0) * db.more({"FrostbiteEffect"}, c);
    };
    // The enemy's armor mitigation for a damage type, lowered by Juggernaut's "-10% additional Armor" stacks, which add
    // up (owner, 2026-11-02). ASSUMED: the mitigation scales with the Armor (exact at -100%, where it is gone).
    // After Armor Penetration from `d`. "Ignores Armor" (The Coward's Counterfire): the armor counts as 0 and Penetration
    // does nothing (owner, 2026-11-05). It is your own line, so it is not in the troops' `d`.
    auto enemyArmor = [&](const ModDB& d, DamageType t, const EvalContext& c) {
        if (d.flag("IgnoreEnemyArmor", c)) return 0.0;
        return (t == DamageType::Physical ? build.enemyArmorPhysical : build.enemyArmorNonPhysical) *
                   std::max(0.0, 1.0 + db.sum(ModType::Increased, {"EnemyArmor"}, c) / 100.0) -
               d.sum(ModType::Base, {"ArmorPenetration"}, c);
    };
    // The enemy's resistance after Penetration. "-X% Resistance" cuts are read as Penetration, except where a line sets
    // them apart: Sun's Embrace multiplies the resistance after the cuts and before true Penetration (owner, 2026-11-05).
    // "ignores enemy Fire Resistance" (Dragon Breath Armor): it counts as 0 and Penetration does nothing (owner, 2026-11-05;
    // needs a dummy check). Sun's Embrace has no cap (owner, 2026-11-05).
    auto enemyRes = [&](const ModDB& d, const EvalContext& c) {
        if (d.flag("IgnoreEnemyResistance", c)) return 0.0;
        const double all = d.sum(ModType::Base, {"Penetration"}, c);
        const double increase = d.sum(ModType::Base, {"EnemyResistanceIncrease"}, c);
        if (increase == 0.0) return build.enemyResistance - all;
        double cuts = 0.0;
        for (const Mod& m : d.mods())
            if (m.stat == "Penetration" && m.type == ModType::Base && m.group == kEnemyDebuffGroup && d.applies(m, c))
                cuts += d.effectiveValue(m, c);
        return (build.enemyResistance - cuts) * (1.0 + increase / 100.0) - (all - cuts);
    };
    // Goddess of Knowledge's Dirge: "The base main attribute no longer additionally increases damage".
    // Chromatic Shot: Lightchaser's "+25% additional damage ratio granted by the supported skill's main attribute".
    const double mainStatPerPoint =
        flagSet("NoMainStatDamage") ? 0.0 : kMainStatDamagePerPoint * db.more({"MainStatDamageRatio"}, ctx);
    // Shadowdancer's Dirge: "Converts Physical Damage taken by enemies within 10m to Lightning Damage". Physical damage is
    // mitigated as Lightning (resistance, Penetration, the non-physical armor cut, Lightning damage taken) but keeps its
    // Physical bonuses (owner, 2026-11-01).
    const bool physicalTakenAsLightning = flagSet("PhysicalTakenAsLightning");
    auto mitigatedAs = [&](DamageType t) {
        return physicalTakenAsLightning && t == DamageType::Physical ? DamageType::Lightning : t;
    };
    // Sentries (tlidb Sentry manual, owner 2026-10-30): the main skill's Sentries cast on their own, all of them up on
    // the dummy at once: the card's base quantity + Max Sentry Quantity, at most 4 (like Tangles). Each casts at Cast
    // Frequency, worked out like Attack or Cast Speed, which do not count: only Co-resonance's "Cast Speed bonus and
    // 50% of additional bonus are also applied to Spell Sentries' Cast Frequency" carries all of the increased bonus and
    // that share of the additional one.
    const bool sentry = (s.tags & bit(SkillTag::Sentry)) && (s.sentryInterval > 0.0 || s.sentryWeaponSpeed);
    // Lone Vanguard caps how many its skill deploys ("can only deploy 1 Sentry"); its "for every +1 Max Sentry Quantity"
    // counts the card's quantity and the bonuses (ASSUMED: not capped at 4).
    const double maxSentryQuantity = std::max(1.0, s.sentryBaseQuantity) + base("MaxSentryQuantity");
    const Mod* sentryLimit = db.findOverride("SentryLimit", ctx);
    const double sentries =
        sentry ? std::clamp(maxSentryQuantity, 1.0, sentryLimit ? std::max(1.0, sentryLimit->value) : kMaxSentries) : 0.0;
    // Counts lines read: "for every 1 Sentry(ies) deployed by this skill" / "nearby Sentry" (the Sentries up), "for
    // every +1 to Max Sentry Quantity" (the bonus), "for every 1 Deployable Sentry Quantity Each Time" (placed per cast).
    // "Non-Sentry Active Skill damage" lines need the main skill not to be one.
    if (!cfg.var("sentries")) cfg.vars["sentries"] = sentries;
    if (!cfg.var("max sentry quantity bonus")) cfg.vars["max sentry quantity bonus"] = base("MaxSentryQuantity");
    if (!cfg.var("max sentry quantity")) cfg.vars["max sentry quantity"] = maxSentryQuantity;
    if (!cfg.var("sentries per cast")) cfg.vars["sentries per cast"] = 1.0 + base("SentriesPerCast");
    // Origin Tartarus's Bond of Archery: "for each Sentry you and your Followers have": yours and its one.
    if (!cfg.var("sentries with follower")) cfg.vars["sentries with follower"] = sentries + 1.0;
    // Jumps (tlidb Chain manual): none unless a line adds them; Lightning Lasso's skill cannot Jump.
    const double jumps = base("LassoBolts") > 0.0 ? 0.0 : std::max(0.0, base("Jumps"));
    if (!cfg.var("jumps")) cfg.vars["jumps"] = jumps;
    if (!cfg.flags.contains("non-sentry main skill")) cfg.flags["non-sentry main skill"] = !(s.tags & bit(SkillTag::Sentry));
    // Spacetime Elapse's "while Twisted Spacetime lasts": kept up by the Damage Over Time it is cast by (owner, 2026-10-30).
    if (!cfg.flags.contains("twisted spacetime lasts")) cfg.flags["twisted spacetime lasts"] = flagSet("TwistedSpacetime");
    // Wind Stalker's Stalker sits at max stacks (owner, 2026-10-30): 3, + Cat's Vision's Max Stalker Stacks.
    const bool stalker = flagSet("StalkerSource") && cfg.flag("stalker active");
    const double stalkerStacks = stalker ? kStalkerBaseStacks + base("MaxStalkerStacks") : 0.0;
    if (!cfg.var("stalker stacks")) cfg.vars["stalker stacks"] = stalkerStacks;
    // "30% of the bonuses to Focus Speed is also applied to Movement Speed, up to +50%": increased Movement Speed.
    for (const Mod& m : db.mods()) {
        if (m.stat != "FocusSpeedMovementSpeedShare" || !db.applies(m, ctx)) continue;
        db.add(builtin("MovementSpeed", ModType::Increased,
                       std::min(std::stod(m.group), m.value / 100.0 * db.sum(ModType::Increased, {"FocusSpeed"}, ctx)),
                       "Focus Speed"));
    }
    // The sheet's Movement Speed bonus, increased and additional together (Interest, Cat Dive; owner, 2026-10-30).
    const double movementSpeed =
        ((1.0 + db.sum(ModType::Increased, {"MovementSpeed"}, ctx) / 100.0) * db.more({"MovementSpeed"}, ctx) - 1.0) * 100.0;
    auto sentryFrequency = [&](const EvalContext& c, double speedInc, double speedMore) {
        const char* carry = (s.tags & bit(SkillTag::Attack)) ? "AttackSpeedToSentryFrequency" : "CastSpeedToSentryFrequency";
        const double share = db.sum(ModType::Base, {carry}, c) / 100.0;
        const double incShare = share > 0.0 ? 1.0 : 0.0;
        return (1.0 + (db.sum(ModType::Increased, {"SentryCastFrequency"}, c) + incShare * speedInc) / 100.0) *
               db.more({"SentryCastFrequency"}, c) * (1.0 + share * (speedMore - 1.0));
    };
    // Formation Breaker: "Gains Demolisher Charge when using Sentry Skills. Interval: 0.25s": every Sentry cast is a use
    // (owner, 2026-10-30), so one cast in every interval (shortened by Restoration Speed) consumes a charge and takes the
    // "when Demolisher Charge is consumed" bonuses. ASSUMED: the Sentries share the one charge. The factor on a hit's
    // average damage.
    auto sentryDemolisher = [&](double castsPerSecond) TOB_NOINLINE {
        const double every = base("SentryDemolisherInterval");
        if (!sentry || every <= 0.0 || castsPerSecond <= 0.0) return 1.0;
        const double restore = every / demolisherSpeed();
        const double share = std::min(1.0, 1.0 / (restore * castsPerSecond));
        Config demoCfg = cfg;
        demoCfg.flags["consuming demolisher charge"] = true;
        EvalContext demoCtx = ctx;
        demoCtx.config = &demoCfg;
        const double scale = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, demoCtx) / 100.0) /
                             (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, ctx) / 100.0) *
                             db.more({"Damage", "HitDamage"}, demoCtx) / db.more({"Damage", "HitDamage"}, ctx);
        r.breakdown.add("DPS", std::format("Demolisher Charge from Sentry casts every {:.2f} s: {:.0f}% of casts consume it, x{:.3f}",
                                           restore, share * 100.0, scale));
        return 1.0 - share + share * scale;
    };
    // Enemies a Warcry affects: the enemy count plus "+N to the minimum number of enemies affected by Warcry" (owner,
    // 2026-10-30); each line's own stack cap still applies. Config var "enemies affected by warcry" overrides it.
    if (!cfg.var("enemies affected by warcry")) cfg.vars["enemies affected by warcry"] = *cfg.var("enemy count") + base("WarcryMinEnemies");
    // "Doubles Max Warcry Skill Effects" (The Brave: Formless): each per-enemy Warcry line's stack cap doubles (owner,
    // 2026-11-01: 8 -> 16, reached on the dummy through the minimum number of enemies affected).
    if (flagSet("DoubleMaxWarcryStacks"))
        for (Mod& m : db.mutableMods()) {
            if (!m.per || m.per->var != "enemies affected by warcry") continue;
            if (m.per->maxStacks) *m.per->maxStacks *= 2.0;
            if (m.per->maxSteps) *m.per->maxSteps *= 2.0;
            if (m.per->limit) *m.per->limit *= 2.0;
        }
    // Ill Omen: the enemy can gain it when an Ominous curse ("Cursed enemies can gain Ill Omen", scoped to the curse) is
    // on it. ASSUMED: the curse is always up. Non-Elites are eliminated at max stacks, which a dummy fight leaves out.
    // The dummy's life is infinite, so its stack threshold is never reached (owner, 2026-10-30): its DPS leaves Ill Omen
    // out and illOmenDps shows the prediction for an Elite with real life; Config "ill omen" counts it in the DPS.
    const bool illOmen = !cfg.flag("not fighting an elite") &&
                         std::ranges::any_of(db.mods(), [](const Mod& m) { return m.stat == "IllOmen"; });
    const bool illOmenCounted = illOmen && cfg.flag("ill omen");
    // One round of Ill Omen: it climbs from the minimum ("at least N stacks", ASSUMED: each round restarts there) to 9,
    // one stack per share of DoT, and the 10th is consumed at once. Black Hole's Endless Malice adds the stack after 8
    // at once (ASSUMED: also when a round starts on it). Each count held lasts one DoT stack (ASSUMED: evenly).
    struct IllOmenRound {
        double dotStacks = 0.0;   // stacks the DoT has to add per round
        double extra = 0.0;       // stacks added for free per round
        double held = 0.0;        // stacks the enemy holds on average
    } omenRound;
    {
        const int start = static_cast<int>(std::clamp(base("IllOmenMinStacks"), 0.0, kIllOmenMaxStacks - 1.0));
        const double extraAt = base("IllOmenExtraStackAt");
        double sum = 0.0;
        for (int n = start; n < static_cast<int>(kIllOmenMaxStacks); ++n) {
            if (extraAt > 0.0 && n == static_cast<int>(extraAt)) {
                omenRound.extra += 1.0;
                continue;
            }
            omenRound.dotStacks += 1.0;
            sum += n;
        }
        omenRound.held = omenRound.dotStacks > 0.0 ? sum / omenRound.dotStacks : 0.0;
    }
    // Config var "ill omen stacks" overrides the stacks held.
    if (illOmenCounted && !cfg.var("ill omen stacks")) cfg.vars["ill omen stacks"] = omenRound.held;
    // "Halves Spell Burst Upper Limit" (ASSUMED: an odd Max Spell Burst rounds down).
    if (flagSet("HalveMaxSpellBurst"))
        if (const double most = std::floor(base("MaxSpellBurst")); most > 0.0)
            db.add(builtin("MaxSpellBurst", ModType::Base, std::floor(most / 2.0) - base("MaxSpellBurst"), "Halves Spell Burst Upper Limit"));
    // A flag from a random effect (Rat King's Megagon Dice) holds its share of the time as its value (Build.cpp). The
    // effects take turns, so each share is a time of its own beside the flags that are always on.
    auto timeShared = [&](std::string_view stat, const EvalContext& c) {
        std::pair<bool, double> out{false, 0.0};
        for (const Mod& m : db.mods()) {
            if (m.type != ModType::Flag || m.stat != stat || m.value == 0.0 || !db.applies(m, c)) continue;
            if (m.value >= 1.0) out.first = true;
            else out.second += m.value;
        }
        return out;
    };
    // Lucky rolls the crit check twice and keeps the better, Unlucky the worse; both together cancel (owner).
    auto luckyCrit = [&](double chance) {
        auto roll = [chance](bool lucky, bool unlucky) {
            if (lucky == unlucky) return chance;
            return lucky ? 1.0 - (1.0 - chance) * (1.0 - chance) : chance * chance;
        };
        const auto [lucky, luckyShare] = timeShared("LuckyCrit", ctx);
        const auto [unlucky, unluckyShare] = timeShared("UnluckyCrit", ctx);
        const double rest = std::max(0.0, 1.0 - luckyShare - unluckyShare);
        return rest * roll(lucky, unlucky) + luckyShare * roll(true, unlucky) + unluckyShare * roll(lucky, true);
    };
    auto attribute = [&](std::string_view stat) {
        return db.sum(ModType::Base, {stat}, ctx) * (1.0 + db.sum(ModType::Increased, {stat}, ctx) / 100.0) *
               db.more({stat}, ctx);
    };
    // "When Strength is greater than Dexterity": each attribute less each other one.
    for (const char* a : {"Strength", "Dexterity", "Intelligence"})
        for (const char* b : {"Strength", "Dexterity", "Intelligence"}) {
            std::string var = std::string(a) + " over " + b;
            std::ranges::transform(var, var.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (a != b && !cfg.var(var)) cfg.vars[var] = attribute(a) - attribute(b);
        }

    // Where the average damage roll sits in the range: n rolls keeping the best average n/(n+1) of it. Lucky rolls
    // twice (2/3), Very Lucky three times (tlidb hover: "Roll damage three times and take the most favorable result",
    // 3/4, and it replaces Lucky), Unlucky keeps the lower of two (1/3). ASSUMED: Unlucky cancels Lucky, as it does
    // for crits (owner), and cancels Very Lucky the same way.
    // Asked in the hit's context, so a line Lucky only for casts by Spell Burst counts there.
    // Extremity (No Gray Between): a hit deals its highest or lowest value, half each, so the rolls keep the better or worse
    // of those: 1/4 Unlucky, 3/4 Lucky. ASSUMED: 7/8 Very Lucky (three rolls). It is on Hit Damage only.
    auto rollShare = [&](const EvalContext& c, bool hit = false) {
        const bool veryLucky = db.flag("VeryLuckyDamage", c);
        const bool extreme = hit && db.flag("Extremity", c);
        auto share = [veryLucky, extreme](bool lucky, bool unlucky) {
            if (lucky == unlucky) return 0.5;
            if (unlucky) return extreme ? 1.0 / 4.0 : 1.0 / 3.0;
            if (extreme) return veryLucky ? 7.0 / 8.0 : 3.0 / 4.0;
            return veryLucky ? 3.0 / 4.0 : 2.0 / 3.0;
        };
        auto [lucky, luckyShare] = timeShared("LuckyDamage", c);
        lucky = lucky || veryLucky;
        const auto [unlucky, unluckyShare] = timeShared("UnluckyDamage", c);
        const double rest = std::max(0.0, 1.0 - luckyShare - unluckyShare);
        return rest * share(lucky, unlucky) + luckyShare * share(true, unlucky) + unluckyShare * share(lucky, true);
    };
    // Average of one damage roll. "additional Min/Max Damage" scale that end of the range; Lucky damage
    // rolls twice and keeps the higher, which averages min + 2/3 of the range (tlidb, confirmed). Applied to
    // the whole hit, not per damage type (owner unsure). Ailments keep the plain average.
    auto rollAverage = [&](double min, double max, const EvalContext& c) {
        const double lo = min * db.more({"MinDamage"}, c);
        const double hi = std::max(lo, max * db.more({"MaxDamage"}, c));
        return lo + (hi - lo) * rollShare(c, true);
    };
    // "Adds X% of <from> Damage as <to> Damage" (or "to <to> Damage"): extra damage of the new type on top,
    // counting as both types for additional AND increased mods, like converted damage (owner's character-sheet
    // tests with Scarlet Decree: the helmet's gain stayed the same with +41.5% additional Physical, and +81%
    // increased Physical raised the added Fire/Cold/Lightning in one bucket with Damage and Fire Damage Bonus).
    bool duringMultistrike = false;   // "... during Multistrike" (Devouring Tide): on for a chain's attacks with a count
    auto withGained = [&](std::vector<DamagePortion> portions) TOB_NOINLINE {
        const std::size_t original = portions.size();
        for (const Mod& m : db.mods()) {
            if ((m.stat != "GainAs" && !(duringMultistrike && m.stat == "MultistrikeGainAs")) || !db.applies(m, ctx)) continue;
            const auto sep = m.group.find('>');
            const auto from = damageTypeMaskFromString(m.group.substr(0, sep));
            const auto to = damageTypeMaskFromString(m.group.substr(sep + 1));
            if (!from || !to) continue;
            const double share = db.effectiveValue(m, ctx) / 100.0;
            for (DamageType t : kAllDamageTypeList) {
                if (bit(t) != *to) continue;
                for (std::size_t i = 0; i < original; ++i)
                    if (bit(portions[i].type) & *from)
                        portions.push_back({t, static_cast<DamageTypeMask>(portions[i].history | *to),
                                            {portions[i].damage.min * share, portions[i].damage.max * share}});
            }
        }
        // "You can only deal Cold Damage": what is left of any other type is lost, after conversion and gains.
        for (const Mod& m : db.mods()) {
            if (m.stat != "OnlyDealDamage" || !db.applies(m, ctx)) continue;
            const auto only = damageTypeMaskFromString(m.group);
            if (only) std::erase_if(portions, [&](const DamagePortion& p) { return !(bit(p.type) & *only); });
        }
        return portions;
    };
    // Conversions from every source that applies ("ConvertDamage", group "<from>><to>"): the skill's own card, its
    // supports, gear and talents. Converted damage takes increased and additional mods of every type it has been
    // (owner's sheet tests, physical->lightning and lightning->cold); over-conversion is scaled down to 100%.
    std::vector<Conversion> conversions;
    // Law of Trinity / Edict of Trinity: one Elemental type per hit at 5x / 6x (trinityHit).
    const double trinity = base("TrinityMultiplier");
    [&]() TOB_NOINLINE {
    for (const Mod& m : db.mods()) {
        if (m.stat != "ConvertDamage" || !db.applies(m, ctx)) continue;
        const auto sep = m.group.find('>');
        const auto from = damageTypeMaskFromString(m.group.substr(0, sep));
        const auto to = damageTypeMaskFromString(m.group.substr(sep + 1));
        if (!from || !to) continue;
        Conversion c{DamageType::Physical, DamageType::Physical, db.effectiveValue(m, ctx)};
        for (DamageType d : kAllDamageTypeList) {
            if (*from == bit(d)) c.from = d;
            if (*to == bit(d)) c.to = d;
        }
        // "Physical Damage can't be converted to other types of damage" (Shadowdancer, owner 2026-11-03).
        if (c.from == DamageType::Physical && *from == bit(DamageType::Physical) && db.flag("NoPhysicalConversion", ctx)) continue;
        conversions.push_back(c);
    }

    // --- Situational state derived from the build ------------------------------------------------
    // Dual wielding (in game): +30% Attack Block and +10% additional Attack Speed as its own multiplier (owner's
    // sheet: 6% -> 17% Additional Attack Speed). On whenever two weapons are held, also with Conspire / Joined
    // Forces, where the off-hand does not attack (owner).
    if (build.weapons.size() >= 2) cfg.flags["dual wielding"] = true;
    if (build.weapons.empty()) cfg.flags["unarmed"] = true;
    // Twinblade Onslaught (owner, 2026-11-08) replaces each of the two with something else.
    if (cfg.flag("dual wielding")) {
        if (!flagSet("NoDualWieldBlock")) db.add(builtin("AttackBlock", ModType::Base, kDualWieldAttackBlock, "Dual wielding"));
        if (!flagSet("NoDualWieldSpeed")) db.add(builtin("AttackSpeed", ModType::Additional, kDualWieldAttackSpeed, "Dual wielding"));
    }

    // Tangles: Clockwork Core's, or Spell Tangle's (owner, 2026-11-01: base 2, each at your Cast Speed, up to 4).
    }();
    const bool tangled = s.clockworkCore || s.spellTangle;
    [&]() TOB_NOINLINE {
    r.tangles = tangled ? std::min(kMaxTangleCap, kBaseMaxTangles + base("MaxTangle")) : 1.0;
    // Each Tangle attaches to a target once and only one becomes active there; "You can apply 1 additional Tangle(s) to
    // enemies" lets one more attach. I Am the Ultimate One lets every Tangle attach, so the line does nothing for it
    // (owner, 2026-10-30). Spell Tangle's too (owner, 2026-11-02: 1 per target unless Peculiar Vibe or the crafted
    // necklace line adds more), unless the Nether King's "Tangle attaches to Minions instead of enemies" puts them on
    // the build's minions, where every one works.
    const bool onMinions = flagSet("TangleOnMinions") && cfg.flag("has minions");
    if (tangled && !build.tanglesAlwaysAttach && !onMinions) r.tangles = std::min(r.tangles, 1.0 + base("TangleAttach"));
    if (tangled) cfg.vars["activated tangles"] = r.tangles;
    // Dormant Entanglement (tlidb hover): "+40% additional Tangle Damage for each inactivated Tangle", the Tangles past
    // the ones that attach.
    if (tangled && flagSet("DormantEntanglement")) {
        const double inactive = std::min(kMaxTangleCap, kBaseMaxTangles + base("MaxTangle")) - r.tangles;
        if (inactive > 0.0) {
            Mod m = builtin("Damage", ModType::Additional, 40.0 * inactive,
                            std::format("Dormant Entanglement ({:g} inactivated Tangles)", inactive));
            m.requiredTags = bit(SkillTag::Tangle);
            db.add(m);
        }
    }

    // Blessings (tlidb manual): base max 4 stacks, 10 s, every stack refreshed on gaining one. With a source the dummy
    // triggers, the regular stacks sit at max (owner); the Config ("<type> blessing") sets fewer. "Additional" stacks
    // (Arminius Guillotine) are owned on top: they never count towards the max and are never consumed.
    // Owner (confirmed): "Own 1 additional stack" is a permanent stack, owned with no source, and raises the max by 1:
    // with a source 4 + 1, of which only the 4 regular ones can be consumed. So the total counts per stack and for
    // "at least N" conditions, and "at max" means the regular stacks are full.
    // Per stack: Focus +5% additional damage; Agility +4% Attack and Cast Speed and +2% additional damage; Tenacity
    // 4% less damage taken (defensive; Sacrifice changes it to additional damage per stack).
    }();
    const bool hasReaping = std::ranges::any_of(db.mods(), [&](const Mod& m) {
        return (m.stat == "ReapSource" || m.stat == "TerraRecastReap") && db.applies(m, ctx);
    });
    // A Non-Critical Strike source works unless every hit crits (owner); crit chance comes from the first pass.
    const bool nonCrits = cfg.var("crit chance").value_or(0.0) < 1.0;
    // What a source needs besides the dummy, by the suffix after "<Type>BlessingSource".
    auto sourceWorks = [&](std::string_view need) {
        if (need.empty()) return true;
        if (need == "SpellBurst") return base("MaxSpellBurst") > 0;
        // "upon inflicting damage to a Frostbitten enemy": whoever Frostbites it, the main skill, another skill (Girth's
        // Thunder Spike, 2026-11-01) or the Config.
        if (need == "Frostbite")
            return flagSet("InflictFrostbite") || cfg.flag("frostbitten") ||
                   std::ranges::find(build.externalAilments, "Frostbite") != build.externalAilments.end();
        if (need == "Reaping") return hasReaping;
        if (need == "Curse") return cfg.flag("cursed");
        if (need == "NonCrit") return nonCrits;
        if (need == "Tangle") return tangled;   // "when Tangle casts a skill" needs Tangles
        return false;                                    // OffDummy
    };
    // Stacks gained per second: each source's chance per trigger x triggers per second (hits, crits, non-crits, casts
    // or a fixed period), one gain per interval at most, x stacks per gain. The rates come from the first pass; in the
    // first pass, and for a source whose rate is unknown (empty group), it is unbounded.
    const auto hitsPerSecond = cfg.var("hits per second"), castsPerSecond = cfg.var("casts per second");
    const double critChance = cfg.var("crit chance").value_or(0.0);
    // "Each time they were hit by the supported skill recently" (owner, 2026-11-01): the hits of the last 4 s, from the
    // first pass; until then full stacks.
    if (hitsPerSecond && !cfg.var("hits recently")) cfg.vars["hits recently"] = *hitsPerSecond * kRecentlySeconds;
    constexpr double kUnbounded = std::numeric_limits<double>::infinity();
    auto generation = [&](const std::string& t) TOB_NOINLINE {
        double rate = 0.0;
        const std::string prefix = t + "BlessingSource";
        for (const Mod& m : db.mods()) {
            if (m.type != ModType::Flag || m.value == 0.0 || !m.stat.starts_with(prefix) || !db.applies(m, ctx)) continue;
            if (!sourceWorks(std::string_view(m.stat).substr(prefix.size()))) continue;
            const auto bar1 = m.group.find('|'), bar2 = m.group.rfind('|');
            if (m.group.empty() || bar1 == bar2 || !hitsPerSecond || !castsPerSecond) return kUnbounded;
            const std::string trigger = m.group.substr(0, bar1);
            const double interval = std::stod(m.group.substr(bar1 + 1, bar2 - bar1 - 1));
            const double stacks = std::stod(m.group.substr(bar2 + 1));
            double triggers = 0.0;
            if (trigger == "hit") triggers = *hitsPerSecond;
            else if (trigger == "crit") triggers = *hitsPerSecond * critChance;
            else if (trigger == "noncrit") triggers = *hitsPerSecond * (1.0 - critChance);
            else if (trigger == "cast") triggers = *castsPerSecond;
            else if (trigger.starts_with("every ")) triggers = 1.0 / std::stod(trigger.substr(6));
            double gains = triggers * m.value;
            if (interval > 0.0 && gains > 0.0) gains = 1.0 / (interval + 1.0 / gains);
            rate += gains * stacks;
        }
        return rate;
    };
    auto hasSource = [&](const std::string& t) {
        const std::string prefix = t + "BlessingSource";
        return std::ranges::any_of(db.mods(), [&](const Mod& m) {
            return m.type == ModType::Flag && m.value != 0.0 && m.stat.starts_with(prefix) && db.applies(m, ctx) &&
                   sourceWorks(std::string_view(m.stat).substr(prefix.size()));
        });
    };
    // Divine Realm (Thea): up on the dummy; the Config's "inside divine realm" says whether the player stands in it
    // (owner: builds do either). Outside, Tenacity Blessing turns into Agility (and Tenacity's max stack bonuses also
    // raise Agility's); inside the other way round.
    const bool realm = flagSet("DivineRealm");
    const bool inside = realm && cfg.flag("inside divine realm");
    if (realm) cfg.flags["divine realm active"] = true;
    if (inside) cfg.flags["inside divine realm"] = true;
    else cfg.flags["outside divine realm"] = true;
    const bool tenacityToAgility = !inside && flagSet("DivineRealmConvertOutside");
    const bool agilityToTenacity = inside && flagSet("DivineRealmConvertInside");
    double agilityBonus = base("MaxAgilityBlessing"), tenacityBonus = base("MaxTenacityBlessing");
    double focusBonus = base("MaxFocusBlessing");
    if (!inside && flagSet("DivineRealmMaxShareOutside")) agilityBonus += tenacityBonus;
    else if (inside && flagSet("DivineRealmMaxShareInside")) tenacityBonus += agilityBonus;
    if (flagSet("TenacityMaxBonusToFocus")) focusBonus += tenacityBonus;
    if (flagSet("BiggestMaxBonusToFocus")) focusBonus += std::max(agilityBonus, tenacityBonus);
    // Blasphemer (owner): each type's max stack bonuses lower its max instead, and up to 4 of them per type raise
    // Desecration's max (base 3). Extreme Desecration: once every type is at 0, further bonuses convert too, up to its cap.
    const double toDesecration = base("BlessingToDesecration");
    double desecrationMax = 3.0;
    if (toDesecration > 0.0) {
        const double cap = base("ExtremeDesecration");
        const bool allZero = std::min({focusBonus, agilityBonus, tenacityBonus}) >= kBaseMaxBlessings;
        for (double* bonus : {&focusBonus, &agilityBonus, &tenacityBonus}) {
            desecrationMax += cap > 0.0 && allZero ? std::max(0.0, *bonus) : std::clamp(*bonus, 0.0, toDesecration);
            *bonus = -std::max(0.0, *bonus);
        }
        if (cap > 0.0) desecrationMax = std::min(desecrationMax, cap);
    }
    // Divine Grace: "Max stacks of each Blessing: 4" caps every Blessing at 4 (owner, 2026-10-28): lines raising a
    // Blessing's max do nothing, and permanent "additional" stacks count within the cap.
    const Mod* fixedMax = db.findOverride("BlessingMaxFixed", ctx);
    const double maxFocus = fixedMax ? fixedMax->value : std::max(0.0, kBaseMaxBlessings + focusBonus);
    const double maxAgility = fixedMax ? fixedMax->value : std::max(0.0, kBaseMaxBlessings + agilityBonus);
    const double maxTenacity = fixedMax ? fixedMax->value : std::max(0.0, kBaseMaxBlessings + tenacityBonus);
    // Consuming lines (owner: compare the rate of generation with the rate of consumption).
    // Thunderclap / Burst Hammer: each cast spends stacks for its bonus. Casts get it at the rate stacks come back,
    // up to every cast. ASSUMED: when generation falls short, the regular stacks are spent as soon as they come (none
    // held), and permanent "additional" stacks cannot pay for it (they are never consumed).
    // Waiting Attack: every period it takes all regular stacks, +X% per stack for the next period (always up). The
    // stacks taken are what refills in a period, up to the max; between takes the stacks count at their time average
    // (a linear refill).
    // God's Boon (Thea): uses all Focus Blessing whenever it is full and off cooldown, so once per max(cooldown, refill
    // time); its buffs last 10 s of each period. Per consumed stack, counting up to the buff's cap (+1 per "can stack 1
    // additional time"); ASSUMED (owner: the cap counts consumed stacks, not repeated uses).
    // End Night Banquet: losing N Agility stacks at max gives Banquet (+30% Armor Penetration, 2 s, tlidb) each time the
    // N stacks come back; Agility is held at max - N/2 on average (owner).
    // Their cooldowns and durations scale with the character's own Cooldown Recovery Speed and Skill Effect Duration
    // (owner), not with lines for the main skill only. Intervals ("every N s", "Interval: N s") never scale with Cooldown
    // Recovery Speed, and some cooldowns don't either (owner: Ice Puppet's Ice Cage); add those case by case.
    const EvalContext character{0, 0, &cfg, "", &resolver};
    auto characterDuration = [&](double seconds) {
        return seconds * (1.0 + db.sum(ModType::Increased, {"SkillEffectDuration"}, character) / 100.0) *
               db.more({"SkillEffectDuration"}, character);
    };
    cfg.vars["skill effect duration scale"] = characterDuration(1.0);   // timed Pactspirit effects (ModDB)
    const double characterRecovery = (1.0 + db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, character) / 100.0) *
                                     db.more({"CooldownRecoverySpeed"}, character);
    auto blessingStacks = [&](const std::string& t, double max, bool canGain, const std::string& alsoFrom = {}) TOB_NOINLINE {
        std::string var = t;
        var[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(var[0])));
        var += " blessing";
        const bool source = canGain && (hasSource(t) || (!alsoFrom.empty() && hasSource(alsoFrom)));
        const auto configured = cfg.var(var);
        double regular = std::min(max, configured.value_or(source ? max : 0.0));
        const double rate = !source ? 0.0 : generation(t) + (alsoFrom.empty() ? 0.0 : generation(alsoFrom));
        const bool full = regular >= max;   // before consumption, for "at max" (ASSUMED)
        double perCast = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "BlessingCastBonus" && m.group.starts_with(t + "|") && db.applies(m, ctx))
                perCast += std::stod(m.group.substr(t.size() + 1));
        if (perCast > 0.0) {
            const double demand = perCast * castsPerSecond.value_or(0.0);
            const double share = regular <= 0.0 ? 0.0 : (demand <= 0.0 || rate >= demand) ? 1.0 : rate / demand;
            if (!configured && share < 1.0) regular = 0.0;
            for (const Mod& m : db.mods()) {
                if (m.stat != "BlessingCastBonus" || !m.group.starts_with(t + "|") || !db.applies(m, ctx)) continue;
                Mod bonus = builtin("Damage", ModType::Additional, m.value * share, m.source);
                bonus.damageTypes = m.damageTypes;
                db.add(bonus);
            }
            r.breakdown.add("Buffs", std::format("{} Blessing spent per cast: {:.2f} stacks/s gained against {:.2f} needed, "
                                                 "{:.0f}% of casts get the bonus", t, rate, demand, share * 100.0));
        }
        // "Consumes 1 stack of Agility Blessing when casting an Attack Skill": with the gain keeping up, the stacks stay
        // as they are; otherwise each gained stack goes at once (ASSUMED). Any consumption makes "<Type> Blessing was
        // consumed recently" true (owner, 2026-11-03).
        double spentPerCast = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "BlessingConsumePerCast" && m.group == t && db.applies(m, ctx)) spentPerCast += m.value;
        if (spentPerCast > 0.0 && !configured) {
            const double demand = spentPerCast * castsPerSecond.value_or(0.0);
            if (rate < demand) regular = 0.0;
            r.breakdown.add("Buffs", std::format("{} Blessing spent on each cast: {:.2f} stacks/s gained against {:.2f} "
                                                 "spent, {:.2f} held", t, rate, demand, regular));
        }
        bool consumes = spentPerCast > 0.0 || perCast > 0.0 || (t == "Focus" && base("GodsBoon") > 0.0);
        for (const Mod& m : db.mods())
            consumes = consumes || (m.stat == "BlessingPeriodicConsume" && m.group.starts_with(t + "|") && db.applies(m, ctx));
        if (consumes && (rate > 0.0 || regular > 0.0)) {
            std::string flag = t + " blessing consumed recently";
            flag[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(flag[0])));
            cfg.flags.try_emplace(flag, true);
        }
        for (const Mod& m : db.mods()) {
            if (m.stat != "BlessingPeriodicConsume" || !m.group.starts_with(t + "|") || !db.applies(m, ctx)) continue;
            const double period = std::stod(m.group.substr(t.size() + 1));
            const double taken = configured ? regular : std::min(regular, rate * period);
            db.add(builtin("Damage", ModType::Additional, m.value * taken, m.source));
            if (!configured && regular > 0.0) {
                const double fill = regular / rate;   // 0 when the rate is unbounded
                regular = fill < period ? regular * (1.0 - fill / (2.0 * period)) : rate * period / 2.0;
            }
            r.breakdown.add("Buffs", std::format("{} Blessing taken every {:g} s: {:.2f} stacks ({:.2f}/s gained), "
                                                 "{:.2f} held on average", t, period, taken, rate, regular));
        }
        if (t == "Focus" && base("GodsBoon") > 0.0 && regular > 0.0) {
            const double cooldown = base("GodsBoon") / std::max(0.01, db.more({"GodsBoonRecovery"}, ctx) * characterRecovery);
            const double refill = regular / rate;   // 0 when the rate is unbounded
            const double period = std::max(cooldown, refill);
            const double consumed = regular;
            for (const Mod& m : db.mods()) {
                if (m.stat != "GodsBoonBuff" || !db.applies(m, ctx)) continue;
                std::vector<std::string> f;
                for (std::size_t a = 0, b; a <= m.group.size(); a = b + 1) {
                    b = m.group.find('|', a);
                    if (b == std::string::npos) b = m.group.size();
                    f.push_back(m.group.substr(a, b - a));
                }
                const double uptime = std::min(1.0, characterDuration(std::stod(f[2])) / period);
                const double stacks = f[1] == "max" ? 1.0 : std::min(consumed, std::stod(f[3]) + base("GodsBoonExtraStacks"));
                db.add(builtin(f[0], f[0] == "Damage" ? ModType::Additional : ModType::Base, m.value * stacks * uptime, m.source));
            }
            if (!configured) regular *= 1.0 - refill / (2.0 * period);
            r.breakdown.add("Buffs", std::format("God's Boon: every {:.2f} s (cooldown {:.2f} s, Focus refills in {:.2f} s), "
                                                 "{:g} stacks consumed, buffs up {:.0f}% of the time", period, cooldown, refill,
                                                 consumed, std::min(1.0, characterDuration(10.0) / period) * 100.0));
        }
        if (t == "Agility" && base("BanquetLoss") > 0.0 && regular >= max && max > 0.0) {
            const double lost = std::min(max, base("BanquetLoss"));
            const double uptime = std::min(1.0, characterDuration(2.0) * rate / lost);   // one Banquet each time the lost stacks return
            db.add(builtin("ArmorPenetration", ModType::Base, 30.0 * uptime, "Banquet"));
            if (!configured) regular = max - lost / 2.0;
            r.breakdown.add("Buffs", std::format("Banquet: {:g} Agility stacks lost at max, back at {:.2f}/s, up {:.0f}% of the time",
                                                 lost, rate, uptime * 100.0));
        }
        double total = regular + base("Additional" + t + "Blessing");
        if (fixedMax) total = std::min(total, fixedMax->value);
        cfg.vars[var] = total;
        if (total > 0) cfg.flags[var + " active"] = true;
        if (max > 0 && full && regular >= max - 1e-9) cfg.flags[var + " at max"] = true;
        return total;
    };
    const double focus = blessingStacks("Focus", maxFocus, true);
    const double agility = blessingStacks("Agility", maxAgility, !flagSet("CannotGainAgilityBlessing") && !agilityToTenacity,
                                          tenacityToAgility ? "Tenacity" : "");
    const double tenacity = blessingStacks("Tenacity", maxTenacity, !tenacityToAgility, agilityToTenacity ? "Agility" : "");
    // True Flame Immolation (owner, 2026-10-28): each cast consumes the regular Focus and Tenacity stacks (permanent
    // "additional" ones are never consumed) and then grants 2.5% of their max per 1% Cooldown Recovery Speed, so the
    // next cast consumes that refill, up to the max (40% or more refills them). ASSUMED: other Blessing sources do not
    // top them up between casts, and the Blessing buffs count at the stacks held between casts.
    double blessingsConsumed = 0.0;
    [&]() TOB_NOINLINE {
    if (s.damagePerBlessingConsumed) {
        const double recovery = db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, character);
        const double refill =
            s.blessingRefillPerRecovery > 0.0 ? std::clamp(s.blessingRefillPerRecovery * recovery / 100.0, 0.0, 1.0) : 1.0;
        const double regularFocus = std::max(0.0, focus - base("AdditionalFocusBlessing"));
        const double regularTenacity = std::max(0.0, tenacity - base("AdditionalTenacityBlessing"));
        blessingsConsumed = std::min(regularFocus, refill * maxFocus) + std::min(regularTenacity, refill * maxTenacity);
        r.breakdown.add("Hit", std::format("{} Focus and Tenacity Blessing stacks consumed per cast ({:.0f}% of max refilled by "
                                           "{:g}% Cooldown Recovery Speed)", blessingsConsumed, refill * 100.0, recovery));
    }
    cfg.vars["highest blessing"] = std::max({focus, agility, tenacity});
    cfg.vars["total blessing"] = focus + agility + tenacity;
    // Prophecy of Punishment: the two counts are equal.
    if (std::abs(agility - focus) < 0.5) cfg.flags["agility equals focus blessing"] = true;
    // Desecration (tlidb): +15% additional Erosion Damage taken (multiplies) per stack; it builds to the max (owner).
    if (enemyGets("InflictDesecration")) {
        Mod m = builtin("DamageTaken", ModType::Additional, (std::pow(1.15, desecrationMax) - 1.0) * 100.0,
                        std::format("Desecration ({:g} stacks)", desecrationMax));
        m.damageTypes = bit(DamageType::Erosion);
        db.add(m);
    }
    // Providential Grace compares max stacks with max stacks (owner).
    if (maxFocus >= std::max(maxAgility, maxTenacity)) cfg.flags["focus blessing max highest"] = true;
    if (maxAgility >= std::max(maxFocus, maxTenacity)) cfg.flags["agility blessing max highest"] = true;
    if (maxTenacity >= std::max(maxFocus, maxAgility)) cfg.flags["tenacity blessing max highest"] = true;
    if (!cfg.var("tenacity blessing on enemy")) cfg.vars["tenacity blessing on enemy"] = maxTenacity;   // Cover the Sun
    // The Blessings' own effects take the exact (possibly time-averaged) stack count.
    // Divine Grace replaces every Blessing's base effect with +X% additional damage per stack: a Blessing's stacks add
    // up, and the three Blessings multiply each other (owner, 2026-11-02: 4 stacks each is 1.16^3).
    // ASSUMED: it also replaces Sacrifice's Tenacity effect.
    if (const Mod* all = db.findOverride("AllBlessingBase", ctx)) {
        const double stacks = focus + agility + tenacity;
        if (stacks > 0)
            db.add(builtin("Damage", ModType::Additional,
                           ((1.0 + all->value * focus / 100.0) * (1.0 + all->value * agility / 100.0) *
                                (1.0 + all->value * tenacity / 100.0) - 1.0) * 100.0,
                           std::format("Blessings, Divine Grace ({:g} Focus, {:g} Agility, {:g} Tenacity)", focus, agility, tenacity)));
        // Its "-4% additional damage taken (multiplies)": every stack multiplies (owner, 2026-11-02). The defences were
        // worked out before the stacks were known, so again with it.
        if (const Mod* taken = db.findOverride("AllBlessingTaken", ctx); taken && stacks > 0) {
            BuildState graced = build;
            for (const Mod& m : elixirs) graced.mods.add(m);
            graced.mods.add(builtin("IncomingDamage", ModType::Additional,
                                    (std::pow(1.0 + taken->value / 100.0, stacks) - 1.0) * 100.0,
                                    std::format("Blessings, Divine Grace ({:g} stacks)", stacks)));
            r.defences = calculateDefences(graced);
        }
    } else if (focus > 0) {
        db.add(builtin("Damage", ModType::Additional, 5.0 * focus, "Focus Blessing"));
    }
    if (agility > 0 && !db.findOverride("AllBlessingBase", ctx)) {
        for (const char* stat : {"AttackSpeed", "CastSpeed"})
            db.add(builtin(stat, ModType::Increased, 4.0 * agility, "Agility Blessing"));
        db.add(builtin("Damage", ModType::Additional, 2.0 * agility, "Agility Blessing"));
    }
    if (tenacity > 0 && !db.findOverride("AllBlessingBase", ctx)) {
        if (const Mod* sacrifice = db.findOverride("TenacityBase", ctx))
            db.add(builtin("Damage", ModType::Additional, sacrifice->value * tenacity, "Tenacity Blessing (Sacrifice)"));
    }

    // Fervor (owner, confirmed): +2% Critical Strike Rating per point of Fervor Rating, max 100 and no decay
    // by default, so a dummy sits at max. Fervor Effect scales this and every "Fervor gains an additional
    // base effect" line, but not lines that only count Fervor Rating.
    // "Has 80 point(s) of fixed Fervor Rating": the rating stays at that value whatever the Config says, when the build
    // has Fervor or a way to gain it; on its own it gives none (owner, 2026-10-30). ASSUMED: with two such lines the
    // highest holds.
    std::optional<double> fixedFervor;
    for (const Mod& m : db.mods())
        if (m.stat == "FixedFervorRating" && db.applies(m, ctx)) fixedFervor = std::max(fixedFervor.value_or(0.0), m.value);
    // "Loses Fervor at Low Life" (a corroded line, its condition read from the Config's Low Life). A fixed rating stays
    // (owner, 2026-11-02; Girth's Rosa seals 80% of Life, Low Life, and his dummy run matches with its 130 Fervor).
    if ((flagSet("FervorSource") || cfg.flag("fervor")) && (fixedFervor || !flagSet("LosesFervor"))) {
        // A fixed rating holds whatever the Config says, past the usual max of 100 (owner, 2026-10-31: Unmatched Valor's 130).
        const double rating = fixedFervor ? *fixedFervor : std::clamp(cfg.var("fervor rating").value_or(100.0), 0.0, 100.0);
        cfg.vars["fervor rating"] = rating;
        cfg.flags["fervor"] = rating > 0;
        Mod m = builtin("CritRating", ModType::Increased, 2.0, "Fervor");
        m.per = perVar("fervor rating");
        m.effectStat = "FervorBaseEffect";
        db.add(m);
    } else {
        cfg.vars["fervor rating"] = 0.0;
    }

    // "For every N m moved recently" lines (owner): with Config "moved recently" they are fully on, at their stack cap,
    // whatever the distance (a Mobility Skill covers it in a moment). Config var "metres moved recently" sets a distance.
    if (!cfg.var("metres moved recently"))
        cfg.vars["metres moved recently"] = cfg.flag("moved recently") ? std::numeric_limits<double>::max() / 4.0 : 0.0;
    // Beams (owner, 2026-11-03): one beam hits the dummy; "+N Beams" counts only for lines that read it.
    if (!cfg.var("additional beams")) cfg.vars["additional beams"] = std::max(0.0, base("Beams"));

    // Channelling (tlidb manual, owner): channelled without a break on the dummy; one cast (at the skill's cast or attack
    // speed) is one round, +1 stack. Skills that keep their stacks sit at max. Skills that spend them at max (Beams, and
    // Whirlwind: owner) start again from the first round's 1 + Min stacks, so they hold (first + max) / 2 on average and reach max once
    // every max - Min rounds. Config var "channeled stacks" sets the current stacks.
    }();
    const bool channelled = s.tags & bit(SkillTag::Channeled);
    // Path of Flames' card has no "Channels up to" line; its base is 5 (owner), taken for any such card.
    const double baseMaxChannel = base("BaseMaxChanneledStacks") > 0.0 ? base("BaseMaxChanneledStacks") : 5.0;
    const double maxChannel = channelled ? baseMaxChannel + base("MaxChanneledStacks") : 0.0;
    // Min is capped at Max - 1; the rest is excess (owner: +5 Min with Max 5 is 1 excess), read by "excess stack" lines.
    const double rawMinChannel = channelled ? std::max(0.0, base("MinChanneledStacks")) : 0.0;
    const double minChannel = std::min(rawMinChannel, std::max(0.0, maxChannel - 1.0));
    cfg.vars["excess min channeled stacks"] = rawMinChannel - minChannel;
    const bool spendsChannel = channelled && ((s.tags & bit(SkillTag::Beam)) || s.name == "Whirlwind");
    const double channelRounds = std::max(1.0, maxChannel - minChannel);   // rounds per cycle, when spent at max
    // Barrage waves (owner, 2026-11-01): Inexhaustible Barrage drops 1 wave plus one per channeled stack on release, and
    // "+1 to Barrage Skill Total Waves" at its chance (ASSUMED: a chance past 100% adds no more). "+60% damage increase
    // per wave": each wave after the first takes 60% more increased damage than the one before, averaged over the waves.
    double barrageWaves = 0.0;
    [&]() TOB_NOINLINE {
    if (channelled && s.name == "Inexhaustible Barrage") {
        double extra = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "BarrageExtraWaves" && db.applies(m, ctx))
                extra += std::clamp(m.value / 100.0, 0.0, 1.0) * std::stod(m.group);
        barrageWaves = 1.0 + cfg.var("channeled stacks").value_or(maxChannel) + extra;
        const double perWave = db.sum(ModType::Increased, {"BarrageWaveDamage"}, ctx);
        if (perWave != 0.0 && barrageWaves > 1.0)
            db.add(builtin("Damage", ModType::Increased, perWave * (barrageWaves - 1.0) / 2.0, "Damage increase per wave"));
        r.breakdown.add("DPS", std::format("{:.3g} Barrage waves per release, +{:g}% damage per wave", barrageWaves, perWave));
    }
    // Fallen Star (owner, 2026-11-01): each wave of Comets is a fresh wave, so the per-wave increase does not build up;
    // the Comets' hits take the card's 80% of it as increased Hit Damage, a flat bonus on every wave (owner: the card).
    if (s.barrageWaveToHit > 0.0) {
        const double perWave = db.sum(ModType::Increased, {"BarrageWaveDamage"}, ctx);
        if (perWave != 0.0) {
            db.add(builtin("HitDamage", ModType::Increased, s.barrageWaveToHit * perWave, "Damage increase per wave on Comets"));
            r.breakdown.add("DPS", std::format("Comets: +{:g}% Hit Damage ({:g}% of +{:g}% damage increase per wave)",
                                               s.barrageWaveToHit * perWave, s.barrageWaveToHit * 100.0, perWave));
        }
    }
    cfg.vars["additional max channeled stacks"] = channelled ? base("MaxChanneledStacks") : 0.0;
    cfg.vars["seconds channeling"] = channelled ? std::numeric_limits<double>::max() / 4.0 : 0.0;
    if (!cfg.var("channeled stacks")) {
        const double first = std::min(maxChannel, 1.0 + minChannel);
        cfg.vars["channeled stacks"] = spendsChannel ? (first + maxChannel) / 2.0 : maxChannel;
    }
    if (channelled)
        r.breakdown.add("Channelling", std::format("Max {:g}, Min {:g} channeled stacks; {}, {:.2f} on average", maxChannel,
                                                   minChannel,
                                                   spendsChannel ? std::format("spent at max every {:g} rounds", channelRounds)
                                                                 : std::string("held at max"),
                                                   *cfg.var("channeled stacks")));

    // Blur (tlidb manual): gaining it gives 100 Blur Rating, which drops 10 a second, and Blur ends at 0. Gaining Blur
    // again while it is active does nothing; only Valerie's Night Stroll's "Refreshes Blur upon gaining Blur" sets it
    // back to 100 (owner). The rating counts at its time average:
    // - a source that keeps firing (Damage Over Time, Shadow hits, "Has Blur"): Blur runs 100 -> 0 over 10 s and is
    //   gained again at once, 50 on average, ending every 10 s;
    // - with Valerie's refresh as well: back to 100 every refresh interval, so 100 - 10 x interval / 2. A refresh counts
    //   as losing and gaining Blur (owner), so "after Blur ends" lines trigger on every refresh;
    // - "Gains Blur for N s after losing Blur" alone: a 10 + N s cycle, 500 / (10 + N) on average.
    // ASSUMED: those sources fire at least once per refresh interval on the dummy, and lines "while Blur is active"
    // count fully even with a gap of N s per cycle. Config var "blur rating" overrides the average. Blur's own effect
    // is defensive; Blur Effect scales "Blur gains an additional effect" lines only (confirmed).
    [&]() TOB_NOINLINE {
        // "+50% chance to gain Blur when Reaping" is a source while the build reaps (owner, 2026-11-03).
        const bool source = flagSet("BlurSource") || (flagSet("BlurSourceReaping") && hasReaping);
        double regainAfter = std::numeric_limits<double>::infinity();
        for (const Mod& m : db.mods())
            if (m.stat == "BlurRegainAfterLoss" && db.applies(m, ctx)) regainAfter = std::min(regainAfter, m.value);
        double refresh = std::numeric_limits<double>::infinity();
        for (const Mod& m : db.mods())
            if (m.stat == "BlurRefreshInterval" && db.applies(m, ctx)) refresh = std::min(refresh, m.value);
        // Rating gained every second offsets the decay; at the decay rate or more Blur never ends (owner, 2026-11-01).
        const double decay = std::max(0.0, kBlurDecayPerSecond - base("BlurRatingPerSecond"));
        const double lasts = decay > 0.0 ? kMaxBlurRating / decay : std::numeric_limits<double>::infinity();
        double average = 0.0, cycle = 0.0;   // cycle: seconds between Blur ending (or being refreshed)
        bool refreshed = false;
        if (source && !std::isfinite(lasts)) {
            average = kMaxBlurRating;   // never ends
        } else if (source && std::isfinite(refresh)) {
            refreshed = true;
            cycle = std::min(refresh, lasts);
            average = kMaxBlurRating - decay * cycle / 2.0;
        } else if (!std::isfinite(lasts)) {
            average = 0.0;   // nothing gives Blur
        } else if (source || std::isfinite(regainAfter)) {
            cycle = lasts + (source ? 0.0 : regainAfter);
            average = kMaxBlurRating / 2.0 * lasts / cycle;
        }
        double rating = std::clamp(cfg.var("blur rating").value_or(average), 0.0, kMaxBlurRating);
        // "Has 100 point(s) of fixed Blur Rating": that rating whatever the Config says, past the max, with a Blur source.
        double fixedBlur = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "FixedBlurRating" && db.applies(m, ctx)) fixedBlur = std::max(fixedBlur, m.value);
        if (source && fixedBlur > 0.0) {
            rating = fixedBlur;
            cycle = 0.0;
        }
        cfg.vars["blur rating"] = rating;
        cfg.flags["blur"] = rating > 0;
        r.blurRating = rating;
        r.blurCycle = rating > 0 ? cycle : 0.0;
        r.blurRefreshed = rating > 0 && refreshed;
        // Lich's Stab In The Back (owner, 2026-11-03: it depends on how Blur comes back): a Main Skill cast while Blur is
        // active spends it for +30% additional damage. A source on hit, on damage over time or always ("Has Blur") gives
        // it back at once, so every cast has it. ASSUMED: so do the other sources (a Terra cast, Reaping, moving, a fixed
        // rating). With only "Gains Blur for N s after losing Blur", it is back N s after a cast and the next cast takes
        // it: one cast in ceil(N x casts a second). Blur's average rating is left as worked out above.
        if (const double stab = base("StabInTheBack"); stab > 0.0) {
            const double casts = cfg.var("casts per second").value_or(0.0);   // from the first pass
            double share = 0.0;
            if (source || fixedBlur > 0.0) share = 1.0;
            else if (std::isfinite(regainAfter) && casts > 0.0) share = 1.0 / std::max(1.0, std::ceil(regainAfter * casts - 1e-9));
            if (share > 0.0) db.add(builtin("Damage", ModType::Additional, stab * share, "Stab In The Back"));
            r.breakdown.add("Buffs", std::format("Stab In The Back: +{:g}% additional damage on {:.0f}% of casts (Blur spent "
                                                 "and regained)", stab, share * 100.0));
        }
        // "+25% additional damage for 3 s after Blur ends": up its duration out of every cycle.
        for (const Mod& m : db.mods()) {
            if (m.stat != "BlurEndDamage" || !db.applies(m, ctx)) continue;
            const double uptime = cycle > 0.0 ? std::min(1.0, std::stod(m.group) / cycle) : 0.0;
            db.add(builtin("Damage", ModType::Additional, m.value * uptime, m.source));
        }
        if (rating > 0)
            r.breakdown.add("Buffs", std::format("Blur: {:.0f} Rating on average, {} every {:g} s", rating,
                                                 refreshed ? "refreshed (lost and gained)" : "ends", cycle));
    }();

    // Night Feather Entanglement (Witch of the Night): one stack per active Tangle, max 2.
    if (flagSet("NightFeatherSource")) {
        const double stacks = std::min(2.0, r.tangles);
        cfg.vars["night feather"] = stacks;
        cfg.flags["night feather"] = stacks > 0;
        Mod dmg = builtin("Damage", ModType::Additional, 7.0, "Night Feather Entanglement");
        dmg.requiredTags = bit(SkillTag::Tangle);
        dmg.per = perVar("night feather");
        dmg.effectStat = "NightFeatherEffect";
        db.add(dmg);
        Mod cdr = builtin("CooldownRecoverySpeed", ModType::Increased, 3.0, "Night Feather Entanglement");
        cdr.per = perVar("night feather");
        cdr.effectStat = "NightFeatherEffect";
        db.add(cdr);
    }

    // Spell Aggression: additionally +7% cast speed and spell damage, scaled by its effect.
    if (flagSet("GainSpellAggression") || cfg.flag("spell aggression")) {
        cfg.flags["spell aggression"] = true;
        Mod speed = builtin("CastSpeed", ModType::Additional, 7.0, "Spell Aggression");
        speed.effectStat = "SpellAggressionEffect";
        db.add(speed);
        Mod dmg = builtin("Damage", ModType::Additional, 7.0, "Spell Aggression");
        dmg.requiredTags = bit(SkillTag::Spell);
        dmg.effectStat = "SpellAggressionEffect";
        db.add(dmg);
    }
    // Attack Aggression (tlidb hover): additionally +5% Attack Speed and Attack Damage, scaled by its effect.
    if (flagSet("GainAttackAggression") || cfg.flag("attack aggression")) {
        cfg.flags["attack aggression"] = true;
        Mod speed = builtin("AttackSpeed", ModType::Additional, 5.0, "Attack Aggression");
        speed.effectStat = "AttackAggressionEffect";
        db.add(speed);
        Mod dmg = builtin("Damage", ModType::Additional, 5.0, "Attack Aggression");
        dmg.requiredTags = bit(SkillTag::Attack);
        dmg.effectStat = "AttackAggressionEffect";
        db.add(dmg);
    }
    if (stalker)
        db.add(builtin("MultistrikeExtraDamage", ModType::Additional, kStalkerDamagePerStack * stalkerStacks, "Stalker"));
    // Torment (Spacetime Cutting, owner 2026-10-30): a stack each time Damage Over Time is dealt, so at max.
    // Also gained when Reaping, while the build reaps; Torment Effect scales it and its "gains an additional effect"
    // lines (tlidb, owner 2026-11-01).
    if (flagSet("TormentSource") || (flagSet("TormentOnReap") && base("ReapSource") > 0.0)) {
        cfg.flags["torment"] = true;
        Mod torment = builtin("DotDamage", ModType::Additional, kTormentPerStack * kTormentMaxStacks, "Torment");
        torment.effectStat = "TormentEffect";
        db.add(torment);
    }
    // "90% of the bonuses and additional bonuses for Max Damage is also applied to Damage Over Time": each Max Damage
    // line at that share for DoT (owner, 2026-11-01).
    if (const double share = base("MaxDamageToDot") / 100.0; share > 0.0) {
        if (const double inc = db.sum(ModType::Increased, {"MaxDamage"}, ctx); inc != 0.0)
            db.add(builtin("DotDamage", ModType::Increased, share * inc, "Max Damage bonuses"));
        for (const auto& c : db.contributions(ModType::Additional, {"MaxDamage"}, ctx))
            db.add(builtin("DotDamage", ModType::Additional, share * c.value, "Max Damage: " + c.mod->source));
    }
    // "15% of the bonus to Erosion Damage also applied to Deterioration Damage, up to +30%" (owner, 2026-11-01).
    for (const Mod& m : db.mods()) {
        if (m.stat != "ErosionToDeterioration" || !db.applies(m, ctx)) continue;
        EvalContext erosionCtx = ctx;
        erosionCtx.damageTypes = bit(DamageType::Erosion);
        double erosion = 0.0;
        for (const auto& c : db.contributions(ModType::Increased, {"Damage"}, erosionCtx))
            if (c.mod->damageTypes & bit(DamageType::Erosion)) erosion += c.value;
        db.add(builtin("DeteriorationDamage", ModType::Increased, std::min(std::stod(m.group), m.value / 100.0 * erosion),
                       "Erosion Damage bonus"));
        break;
    }
    // Interest: "36% of the increase/decrease on Movement Speed is also applied to additional Attack Damage, up to +54%".
    for (const Mod& m : db.mods()) {
        if (m.stat != "MovementSpeedAttackDamageShare" || !db.applies(m, ctx)) continue;
        Mod dmg = builtin("Damage", ModType::Additional, std::min(std::stod(m.group), m.value / 100.0 * movementSpeed),
                          "Movement Speed");
        dmg.requiredTags = bit(SkillTag::Attack);
        db.add(dmg);
        break;
    }
    // Rumbling Thunder: N% of the increased Movement Speed as additional Attack Speed for the skill, up to its cap.
    for (const Mod& m : db.mods()) {
        if (m.stat != "MovementSpeedAttackSpeedShare" || !db.applies(m, ctx)) continue;
        db.add(builtin("AttackSpeed", ModType::Additional,
                       std::min(std::stod(m.group), m.value / 100.0 * db.sum(ModType::Increased, {"MovementSpeed"}, ctx)),
                       "Movement Speed (Rumbling Thunder)"));
        break;
    }
    // Hasten (tlidb "Quickness"): additionally +8% attack and cast speed.
    if (flagSet("Hasten") || cfg.flag("hasten")) {   // scaled by "+X% Hasten Effect"
        cfg.flags.try_emplace("hasten", true);         // "... when having Hasten"
        for (const char* stat : {"CastSpeed", "AttackSpeed"}) {
            Mod m = builtin(stat, ModType::Additional, 8.0, "Hasten");
            m.effectStat = "HastenEffect";
            db.add(m);
        }
    }
    // Anger's Burst (owner, 2026-11-09; anger-questions.md 4-5): its cooldown (0.3 s) / Cooldown Recovery Speed, Burst's own
    // lines ("burst skill": Artificial Moon's for every 10 Rage) and the build's. Rampaging: its share of your Attack Speed
    // bonus is added, and each additional Attack Speed bonus counts at that share as an additional Cooldown Recovery Speed
    // (Hasten's +8% at 110%: +8.8%). ASSUMED: the Attack Speed is an attack's without the main skill's own supports and
    // lines (Burst's), as Vendetta's.
    if (build.burst && base("BurstCooldown") > 0.0) {
        Config burstCfg = cfg;
        burstCfg.flags["burst skill"] = true;
        const EvalContext burst{bit(SkillTag::Attack) | bit(SkillTag::Melee) | bit(SkillTag::Physical) | bit(SkillTag::Area), 0, &burstCfg,
                                "Burst", &resolver};
        double increased = db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, burst);
        double more = db.more({"CooldownRecoverySpeed"}, burst);
        if (const double share = db.sum(ModType::Base, {"BurstCdrFromAttackSpeed"}, burst) / 100.0; share > 0.0) {
            increased += share * db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, burst);
            for (const auto& c : db.contributions(ModType::Additional, {"AttackSpeed", "Speed"}, burst)) more *= 1.0 + share * c.value / 100.0;
        }
        r.burstCooldown = base("BurstCooldown") / std::max(0.01, (1.0 + increased / 100.0) * more);
    }
    // Vendetta's Sting (owner, 2026-11-08; docs/review/vendetta-questions.md 1-5): Vendetta (Attack, Melee, Area; "Cast
    // Speed 1") is cast whenever its cooldown is up, with Cooldown Recovery Speed; a cast takes 1 s / its Attack Speed
    // bonus. calculateUncapped blends the casts it triggers with your own. ASSUMED: its cooldown runs from the cast, so
    // it is cast every max(cooldown, cast time).
    // Incisive (tlidb hover: "up to +20% additional Attack Damage at 2 m. Lasts for 3s"), gained after each Vendetta: on
    // every attack, scaled by Incisive Effect; the player stands within 2 m (owner); up min(1, duration / that gap), the
    // duration with Skill Effect Duration (owner). Config "incisive uptime" (0-1) sets it.
    if (build.vendettaCooldown > 0.0) [&]() TOB_NOINLINE {
        constexpr double kVendettaCastsPerSecond = 1.0, kIncisiveDamage = 20.0, kIncisiveSeconds = 3.0;
        const EvalContext vendetta{bit(SkillTag::Attack) | bit(SkillTag::Melee) | bit(SkillTag::Area), 0, &cfg, "Vendetta", &resolver};
        const double speed = (1.0 + db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, vendetta) / 100.0) *
                             db.more({"AttackSpeed", "Speed"}, vendetta);
        r.vendettaCastTime = 1.0 / std::max(0.01, kVendettaCastsPerSecond * speed);
        // Vendetta's own crit chance (Feline Fury reads it, not the main skill's; owner): an attack's, from the main hand's
        // rating with your crit bonuses, uncapped (the sheet's "100% (107%)").
        {
            Config hand = cfg;
            hand.flags["main hand"] = true;
            EvalContext vctx = vendetta;
            vctx.config = &hand;
            const double weaponRating = build.weapons.empty() ? 0.0 : build.weapons.front().critRating;
            r.vendettaCrit = std::max(0.0, (weaponRating + db.sum(ModType::Base, {"CritRating"}, vctx)) *
                                               (1.0 + db.sum(ModType::Increased, {"CritRating"}, vctx) / 100.0) *
                                               db.more({"CritRating"}, vctx) * constants::kCritChancePerRating);
            if (flagSet("GuaranteedCrit")) r.vendettaCrit = std::max(r.vendettaCrit, 1.0);
            if (flagSet("CannotCrit")) r.vendettaCrit = 0.0;
            const double effective = std::min(r.vendettaCrit, constants::kMaxCritChance) * 100.0;
            const double excess = std::max(0.0, r.vendettaCrit - constants::kMaxCritChance) * 100.0;
            // "For every 2% Effective Critical Strike Chance, 1% chance to trigger 1 additional time"; "For every 0.6% Excess
            // Critical Strike Chance, 1% chance to +100% additional Attack Damage": % steps count fractions (CLAUDE.md).
            for (const Mod& m : db.mods()) {
                if (!db.applies(m, ctx) || m.value <= 0.0) continue;
                if (m.stat == "VendettaExtraTrigger") r.vendettaTriggers += std::min(1.0, effective / m.value / 100.0);
                if (m.stat == "VendettaExcessDamage" && !m.group.empty())
                    r.vendettaExcessFactor *= 1.0 + std::min(1.0, excess / m.value / 100.0) * std::stod(m.group) / 100.0;
            }
        }
        // Leisurely Stroll: no cooldown with Hasten. Swift Stalk: Endless Vendetta's burst of casts, cast k at (1 + (start +
        // step x k) / 100) times the speed, then its cooldown (owner: it starts after the last cast); its Vendettas come
        // every (burst + cooldown) / casts on average.
        const bool endless = build.endlessRepeats > 0;
        double cooldown = (endless ? build.endlessCooldown : build.vendettaCooldown) / std::max(0.01, characterRecovery);
        if (flagSet("VendettaNoCooldown")) cooldown = 0.0;
        if (endless) {
            double burst = 0.0;
            for (int k = 0; k < build.endlessRepeats; ++k)
                burst += r.vendettaCastTime / std::max(0.05, 1.0 + (build.endlessStart + build.endlessStep * k) / 100.0);
            r.endlessBurst = burst;
            r.endlessCasts = build.endlessRepeats;
            r.vendettaInterval = (burst + cooldown) / build.endlessRepeats;
            r.vendettaCastTime = burst / build.endlessRepeats;
        } else {
            r.vendettaInterval = std::max(cooldown, r.vendettaCastTime);
        }
        r.vendettaPhantoms = base("VendettaPhantom");
        r.vendettaPhantomFactor = db.more({"PhantomDamage"}, ctx);
        if (flagSet("IncisiveSource")) {
            const double lasts = characterDuration(kIncisiveSeconds) *
                                 (1.0 + db.sum(ModType::Increased, {"IncisiveDuration"}, character) / 100.0) *
                                 db.more({"IncisiveDuration"}, character);
            // Endless Vendetta: up through the burst, and for its duration into the cooldown after the last cast.
            const double cycle = r.vendettaInterval * std::max(1, r.endlessCasts);
            const double up = r.endlessCasts > 0 ? (r.endlessBurst + std::min(lasts, cycle - r.endlessBurst)) / cycle : lasts / r.vendettaInterval;
            if (!cfg.var("incisive uptime")) cfg.vars["incisive uptime"] = std::min(1.0, up);
            Mod m = builtin("Damage", ModType::Additional, kIncisiveDamage, "Incisive");
            m.requiredTags = bit(SkillTag::Attack);
            m.effectStat = "IncisiveEffect";
            m.per = PerStat{.var = "incisive uptime", .per = 1.0, .exact = true};
            db.add(m);
            r.breakdown.add("Buffs", std::format("Incisive: lasts {:.2f} s from each Vendetta, cast every {:.2f} s: up {:.0f}% of the time",
                                                 lasts, r.vendettaInterval, *cfg.var("incisive uptime") * 100.0));
        }
    }();
    // "25% of bonuses to Projectile Speed for this skill (up to 200%) also apply to this skill's additional damage"
    // (Rain of Arrows): the increased Projectile Speed bonuses only, not additional Projectile Speed (owner,
    // 2026-10-28); a support can set the share. ASSUMED: the cap is on the speed bonus counted.
    }();
    [&]() TOB_NOINLINE {
    for (const Mod& m : db.mods()) {
        if (m.stat != "ProjectileSpeedDamageShare" || m.type != ModType::Base || !db.applies(m, ctx)) continue;
        const Mod* set = db.findOverride("ProjectileSpeedDamageShare", ctx);
        const double share = set ? set->value : m.value;
        const double speed = std::clamp(db.sum(ModType::Increased, {"ProjectileSpeed"}, ctx), 0.0, std::stod(m.group));
        db.add(builtin("Damage", ModType::Additional, share / 100.0 * speed, "Projectile Speed"));
        r.breakdown.add("Damage", std::format("{:g}% of +{:g}% Projectile Speed: +{:.1f}% additional damage", share, speed,
                                              share / 100.0 * speed));
        break;
    }
    // Blind Vision: "(80–95)% of the Projectile Speed bonus is also applied to Projectile Damage": that share of the
    // increased Projectile Speed as increased damage for Projectile skills (owner, 2026-11-01).
    if (const double share = base("ProjectileSpeedToDamage"); share > 0.0) {
        Mod m = builtin("Damage", ModType::Increased, share / 100.0 * db.sum(ModType::Increased, {"ProjectileSpeed"}, ctx),
                        "Projectile Speed bonus as Projectile Damage");
        m.requiredTags = bit(SkillTag::Projectile);
        db.add(m);
    }
    // Mobility Skills (owner, 2026-10-28). With Config "used mobility skill recently" the player casts the equipped
    // Mobility Skill just often enough to keep its effects up: once per 4 s ("recently"; the "for 4-5 s after using a
    // Mobility Skill" buffs stay up too). Each cast takes its cast time from the main skill; its own damage is not
    // counted. A Mobility main skill counts every cast. Only a main skill cast by hand loses time: not one cast by
    // Clockwork Core, an Activation Medium (other than Still Attack and Motionless) or a Blessing trigger (owner).
    // ASSUMED: an Attack Mobility Skill attacks at the weapons' speed with the build's Attack Speed bonuses (a spell at
    // its card's Cast Speed); Config "mobility cast time" sets the seconds per cast.
    }();
    double loopShare = 1.0;         // the main skill's share of the time
    double mobilityInterval = 0.0;  // seconds between Mobility casts, 0 = none
    [&]() TOB_NOINLINE {
    if (s.tags & bit(SkillTag::Mobility)) {
        cfg.flags["used mobility skill recently"] = true;
        if (s.tags & bit(SkillTag::Attack)) cfg.flags["used attack mobility skill recently"] = true;
    } else if (build.mobility && cfg.flag("used mobility skill recently")) {
        const BuildState::MobilitySkill& m = *build.mobility;
        const bool attack = m.tags & bit(SkillTag::Attack);
        const EvalContext mctx{m.tags, 0, &cfg, m.name, &resolver};
        double castTime = 0.0;
        if (const auto t = cfg.var("mobility cast time")) {
            castTime = std::max(0.0, *t);
        } else {
            double speed = m.castSpeed;
            if (attack && !build.weapons.empty()) {
                speed = 0.0;
                for (const WeaponStats& w : build.weapons) speed += w.attackSpeed / static_cast<double>(build.weapons.size());
            }
            speed *= (1.0 + db.sum(ModType::Increased, {attack ? "AttackSpeed" : "CastSpeed", "Speed"}, mctx) / 100.0) *
                     db.more({attack ? "AttackSpeed" : "CastSpeed", "Speed"}, mctx);
            castTime = speed > 0.0 ? 1.0 / speed : 0.0;
        }
        mobilityInterval = kRecentlySeconds;
        const bool byHand = !tangled && !s.autoCast &&
                            std::none_of(db.mods().begin(), db.mods().end(), [&](const Mod& b) {
                                return b.stat == "BlessingTrigger" && b.value > 0.0 && db.applies(b, ctx);
                            });
        if (byHand) loopShare = std::max(0.0, 1.0 - castTime / mobilityInterval);
        if (attack) cfg.flags["used attack mobility skill recently"] = true;
        r.breakdown.add("Speed", std::format("{} cast every {:g} s for its effects: {:.3f} s each, the main skill keeps "
                                             "{:.1f}% of the time{}", m.name, mobilityInterval, castTime, loopShare * 100.0,
                                             byHand ? "" : " (the main skill is not cast by hand)"));
    }
    // "For every Mobility Skill cast recently" (owner, 2026-11-01: from the build's rates): the one cast every 4 s, or a
    // Mobility main skill's own casts of the last 4 s.
    // With the Config switch on, those lines sit at their stack cap (owner, 2026-11-03).
    if (!cfg.var("mobility skills cast recently")) {
        double recent = 0.0;
        if (cfg.flag("used mobility skill recently")) {
            recent = 1.0;
            for (const Mod& m : db.mods())
                if (m.per && m.per->var == "mobility skills cast recently")
                    recent = std::max({recent, m.per->maxStacks.value_or(1.0), m.per->maxSteps.value_or(1.0)});
        }
        if ((s.tags & bit(SkillTag::Mobility)) && castsPerSecond) recent = std::max(recent, *castsPerSecond * kRecentlySeconds);
        cfg.vars["mobility skills cast recently"] = recent;
    }
    // Ferocity (tlidb): +10% additional Physical Damage.
    if (flagSet("Ferocity")) {
        Mod m = builtin("Damage", ModType::Additional, kFerocityPhysical, "Ferocity");
        m.damageTypes = bit(DamageType::Physical);
        db.add(m);
    }
    // Projectile Amplification (follower): +1.4% additional projectile damage per stack (multiplies).
    if (cfg.var("projectile amplification").value_or(0.0) > 0) {
        Mod m = builtin("Damage", ModType::Additional, 1.4, "Projectile Amplification");
        m.requiredTags = bit(SkillTag::Projectile);
        m.per = perVar("projectile amplification", /*multiplies=*/true);
        db.add(m);
    }

    // Elemental Fusion (owner): the main skill cannot inflict Ignite, Frostbite (so no Freeze) or Numbed. The same
    // ailments from other sources still count: the follower's, or set in the Config.
    }();
    const bool noElementalAilments = flagSet("CannotInflictElementalAilments");
    [&]() TOB_NOINLINE {
    if (noElementalAilments)
        r.breakdown.add("Ailments", "The main skill cannot inflict Ignite, Frostbite or Numbed; only other sources apply them");

    // Prophet's Dirge: "+20 to Max Frostbite Rating for each damage type among Physical/Elemental/Erosion dealt
    // recently": the kinds the main skill's hits deal (its weapons' or its own type, flat added damage, conversions and
    // damage gained as another type). Config "damage types dealt" sets it. ASSUMED: only the main skill's hits count.
    if (!cfg.var("damage types dealt")) [&]() TOB_NOINLINE {
        DamageByType dealt{};
        for (DamageType t : kAllDamageTypeList) {
            EvalContext tctx = ctx;
            tctx.damageTypes = bit(t);
            double max = db.sum(ModType::Base, {"AddedDamageMax"}, tctx);
            if (s.tags & bit(SkillTag::Attack))
                for (const WeaponStats& w : build.weapons) max += w.damage[index(t)].max;
            else if (t == s.damageType)
                max += 1.0;
            dealt[index(t)] = {0.0, max};
        }
        bool physical = false, elemental = false, erosion = false;
        for (const DamagePortion& p : withGained(applyConversions(dealt, trinity > 0.0 ? std::vector<Conversion>{} : conversions))) {
            if (p.damage.max <= 0.0) continue;
            physical = physical || p.type == DamageType::Physical;
            erosion = erosion || p.type == DamageType::Erosion;
            elemental = elemental || (p.type != DamageType::Physical && p.type != DamageType::Erosion);
        }
        cfg.vars["damage types dealt"] = (physical ? 1.0 : 0.0) + (elemental ? 1.0 : 0.0) + (erosion ? 1.0 : 0.0);
    }();

    // Frostbite: the max rating is applied at once (confirmed); Frozen at 100 or more. Deepfreeze's "Frostbite Rating
    // can exceed its upper limit, up to 200" raises the 120 cap (the highest one counts).
    double frostbiteCap = kFrostbiteRatingCap;
    for (const Mod& m : db.mods())
        if (m.stat == "FrostbiteRatingCap" && db.applies(m, ctx)) frostbiteCap = std::max(frostbiteCap, m.value);
    if (flagSet("InflictFrostbite") && !noElementalAilments && !flagSet("CannotInflictFrostbite")) {
        r.frostbiteRating = std::min(frostbiteCap, kBaseFrostbiteRating + base("FrostbiteRating"));
        cfg.flags["frostbitten"] = true;
        cfg.flags["frozen"] = r.frostbiteRating >= kFrozenAt;
    }
    // Another active skill's Frostbite (Build.cpp): the same rating, from the build's Frostbite Rating lines that reach
    // this skill (ASSUMED: that skill's own Frostbite Rating lines are not counted).
    if (!cfg.flags.contains("frostbitten") && std::ranges::find(build.externalAilments, "Frostbite") != build.externalAilments.end()) {
        r.frostbiteRating = std::min(frostbiteCap, kBaseFrostbiteRating + base("FrostbiteRating"));
        cfg.flags["frostbitten"] = true;
        cfg.flags["frozen"] = r.frostbiteRating >= kFrozenAt;
        r.breakdown.add("Ailments", std::format("Frostbite from another skill: rating {:g}", r.frostbiteRating));
    }
    // Frostbite switched on in the Config: the build's Frostbite Rating still counts (it was left at 0, Girth 2026-11-01).
    if (cfg.flag("frostbitten") && r.frostbiteRating <= 0.0)
        r.frostbiteRating = std::min(frostbiteCap, kBaseFrostbiteRating + base("FrostbiteRating"));
    // "When this skill hits an enemy with at least N Frostbite Rating" (Frost Spike); Config "frostbite rating" sets it.
    if (!cfg.var("frostbite rating")) cfg.vars["frostbite rating"] = r.frostbiteRating;
    // Ice Puppet's Ice Cage (owner): the prison lasts 6 s and its 10 s cooldown is fixed (Cooldown Recovery Speed does
    // not shorten it); the debuff's 6 s is lengthened by the character's Skill Effect Duration. The prisons on the
    // player and the Pactspirit add 2 stacks a second to a Frostbitten target, and each new stack refreshes them all,
    // so they sit at the max while the prison is up and for the debuff's duration after: always up on the dummy when
    // that covers the cooldown. ASSUMED: the prison lasts as long as the card's base debuff, and the first second's
    // ramp is left out.
    if (cfg.flag("frostbitten")) [&]() TOB_NOINLINE {
        for (const Mod& m : db.mods()) {
            if (m.stat != "IceCage" || !db.applies(m, ctx)) continue;
            const double stacks = std::stod(m.group.substr(0, m.group.find('|')));
            const std::string rest = m.group.substr(m.group.find('|') + 1);
            const double prison = std::stod(rest.substr(0, rest.find('|')));
            const double cooldown = std::stod(rest.substr(rest.find('|') + 1));
            const double debuff = characterDuration(prison);
            const double uptime = cooldown > 0.0 ? std::min(1.0, (prison + debuff) / cooldown) : 1.0;
            Mod taken = builtin("DamageTaken", ModType::Additional, m.value * stacks * uptime, m.source);
            taken.damageTypes = bit(DamageType::Cold);
            db.add(taken);
            r.breakdown.add("Enemy damage taken",
                            std::format("Ice Cage: {:g} stacks of +{:g}% additional Cold Damage taken for {:.1f} s after the "
                                        "prison, every {:g} s, up {:.0f}% of the time",
                                        stacks, m.value, debuff, cooldown, uptime * 100.0));
        }
    }();
    // Trinity: "Gains Elemental Resistance Penetration equal to your minimum effective Elemental Resistance": the lowest of
    // the player's Fire, Cold and Lightning Resistance (owner, 2026-10-31).
    if (flagSet("PenFromMinElementalResistance")) {
        const double lowest = std::min({r.defences.fire.effective, r.defences.cold.effective, r.defences.lightning.effective});
        Mod m = builtin("Penetration", ModType::Base, lowest, "Trinity: lowest Elemental Resistance");
        m.damageTypes = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
        db.add(m);
    }
    // The Three Saints (tlidb hover; owner, 2026-11-05): each Fire, Cold and Lightning Skill Level, up to 9 each, multiplies that
    // element's Spell Hit Damage. A Spell's hit is forcibly converted to one element at random, the lower levels picked more
    // often and all equally when the levels are equal. ASSUMED: chance (1 - share) / 2 of the three levels' total, Law of
    // Trinity's weighting (the owner: it works like Trinity); levels from resistance count whole.
    }();
    const bool saints = flagSet("SaintsConversion") && (s.tags & bit(SkillTag::Spell));
    std::array<std::pair<DamageType, double>, 3> saintsPick{{{DamageType::Fire, 1.0 / 3.0}, {DamageType::Cold, 1.0 / 3.0}, {DamageType::Lightning, 1.0 / 3.0}}};
    [&]() TOB_NOINLINE {
    if (saints) [&]() TOB_NOINLINE {
        constexpr int kMaxSaintsLevels = 9;
        const SkillTag tags[] = {SkillTag::Fire, SkillTag::Cold, SkillTag::Lightning};
        const double effective[] = {r.defences.fire.effective, r.defences.cold.effective, r.defences.lightning.effective};
        const double step = base("SaintsLevelPerResistance");
        double levels[3] = {}, total = 0.0;
        for (int i = 0; i < 3; ++i) {
            if (step > 0.0) levels[i] = std::floor(std::max(0.0, effective[i]) / step + 1e-9);
            for (const Mod& m : db.mods()) {
                if (m.stat != "SkillLevel" || m.type != ModType::Base || !((m.requiredTags | m.anyTags) & bit(tags[i]))) continue;
                EvalContext own = ctx;
                own.skillTags = m.requiredTags | m.anyTags;
                own.skillName = m.skillScope;
                if (db.applies(m, own)) levels[i] += db.effectiveValue(m, own);
            }
            levels[i] = std::max(0.0, levels[i]);
            total += levels[i];
        }
        for (int i = 0; i < 3; ++i) {
            if (total > 0.0) saintsPick[i].second = (1.0 - levels[i] / total) / 2.0;
            Mod m = builtin("HitDamage", ModType::Additional,
                            (std::pow(1.0 + base("SaintsDamage") / 100.0, std::min(levels[i], static_cast<double>(kMaxSaintsLevels))) - 1.0) * 100.0,
                            "The Three Saints");
            m.damageTypes = bit(saintsPick[i].first);
            m.requiredTags = bit(SkillTag::Spell);
            db.add(m);
            r.breakdown.add("Additional damage", std::format("The Three Saints: {} at {:g} levels, picked {:.1f}% of the time",
                                                             toString(saintsPick[i].first), levels[i], saintsPick[i].second * 100.0));
        }
    }();
    // Enemy debuffs.
    if (enemyGets("InflictFrail")) {
        Mod m = builtin("DamageTaken", ModType::Additional, 15.0, "Frail");
        m.requiredTags = bit(SkillTag::Spell);
        m.effectStat = "FrailEffect";
        db.add(m);
    }
    // Whimsy Signal (Escapist, owner 2026-11-07): its own multiplier on Spell damage, up all the time on the dummy (a
    // Whimsy Explosion is ready as often as the Signal lasts). tlidb hover: +20% additional Spell Damage taken; Trouble
    // Maker's "enhanced to" value replaces it.
    if (flagSet("WhimsySignalSource")) {
        const Mod* enhanced = db.findOverride("WhimsySignalBase", ctx);
        Mod m = builtin("DamageTaken", ModType::Additional, enhanced ? enhanced->value : kWhimsySignalBase,
                        enhanced ? "Whimsy Signal (" + enhanced->source + ")" : std::string("Whimsy Signal"));
        m.requiredTags = bit(SkillTag::Spell);
        m.effectStat = "WhimsySignalEffect";
        db.add(m);
    }
    }();
    auto groupSum = [&](std::string_view stat, const std::string& group) {
        double total = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == stat && m.group == group && db.applies(m, ctx)) total += db.effectiveValue(m, ctx);
        return total;
    };
    // The enemy is Ignited when the main skill can Ignite, another source Ignites it, or the Config says so. ASSUMED
    // (owner, 2026-10-29: Mia's "+2% Fire Penetration against Ignited enemies"): an Igniting build keeps it Ignited, so
    // every "against Ignited enemies" line counts, as True Flame below. A Config switch set off keeps it off.
    if (!cfg.flags.contains("ignited") && !noElementalAilments && !flagSet("CannotInflictIgnite") && groupSum("AilmentChance", "ignite") > 0.0 &&
        groupSum("AilmentBaseMin", "ignite") + groupSum("AilmentBaseMax", "ignite") + groupSum("AilmentFromFlatMin", "ignite") +
                groupSum("AilmentFromFlatMax", "ignite") > 0.0)
        cfg.flags["ignited"] = true;
    for (const std::string& a : build.externalAilments)
        if ((a == "ignite" || a == "Ignite") && !cfg.flags.contains("ignited")) cfg.flags["ignited"] = true;
    // Minions' damaging ailments: on the enemy while the build has minions and the ailment has both a minion chance and
    // base damage; any chance keeps it up on the dummy (owner, 2026-11-02).
    std::vector<std::string> minionAilments;
    if (cfg.flag("has minions"))
        for (const char* ailment : {"ignite", "wilt", "trauma"})
            if (groupSum("MinionAilmentChance", ailment) > 0.0 && groupSum("MinionAilmentBase", ailment) > 0.0)
                minionAilments.push_back(ailment);
    if (std::ranges::find(minionAilments, "ignite") != minionAilments.end() && !cfg.flags.contains("ignited"))
        cfg.flags["ignited"] = true;
    // Scorch in place of Ignite (owner, 2026-11-03): it is Ignite for every purpose and also lowers the enemy's
    // resistances by 20%. ASSUMED: its Elemental and Erosion Resistance, counted as Penetration (as Elementalist's Dirge),
    // and on top of a Scorch curse.
    if (flagSet("ScorchIgnite") && cfg.flag("ignited")) {
        Mod m = builtin("Penetration", ModType::Base, kScorchResistanceCut, "Scorch (in place of Ignite)");
        m.damageTypes = kElementalMask | bit(DamageType::Erosion);
        m.group = kEnemyDebuffGroup;
        db.add(m);
        r.breakdown.add("Ailments", std::format("Scorch in place of Ignite: -{:g}% enemy resistances", kScorchResistanceCut));
    }
    // "for every +1% Ignite Chance above 100%": all of that ailment's chance past 100% (owner, 2026-11-01).
    for (const char* ailment : {"ignite", "wilt", "trauma"})
        cfg.vars[std::string(ailment) + " chance above 100"] = std::max(0.0, groupSum("AilmentChance", ailment) - 100.0);
    r.igniteChance = std::clamp(groupSum("AilmentChance", "ignite") / 100.0, 0.0, 1.0);
    // Fire Infiltration (in-game tooltip, owner 2026-10-28): +13% additional Fire Damage taken (its Skill Area
    // reduction does nothing here).
    // The types the skill deals in any amount: its own, its added damage, after conversion and gains.
    const auto skillDeals = [&](DamageType type) {
        if (saints) return std::ranges::any_of(saintsPick, [&](const auto& pick) { return pick.first == type && pick.second > 0.0; });
        DamageByType unit{};
        unit[index(s.damageType)] = {1.0, 1.0};
        for (DamageType t : kAllDamageTypeList) {
            EvalContext tc = ctx;
            tc.damageTypes = bit(t);
            if (db.sum(ModType::Base, {"AddedDamageMax"}, tc) > 0.0) unit[index(t)] = {1.0, 1.0};
        }
        const auto portions = withGained(applyConversions(unit, conversions));
        return std::ranges::any_of(portions, [&](const DamagePortion& p) { return p.type == type; });
    };
    // Grasp of Truth: each Infiltration for a type the skill deals.
    // "if you have dealt Cold Damage recently" (owner, 2026-11-06): on by itself for what the skill deals (Build.cpp has the other active
    // skills), and for Critical Strikes unless they cannot happen. A Config switch set off stays off.
    for (DamageType t : kAllDamageTypeList)
        if (const std::string key = "dealt " + normalizeText(std::string(toString(t))) + " damage recently"; !cfg.flags.contains(key) && skillDeals(t))
            cfg.flags[key] = true;
    if (!cfg.flags.contains("dealt a critical strike recently")) cfg.flags["dealt a critical strike recently"] = !flagSet("CannotCrit");
    const auto dealsInfiltrationType = [&](DamageType type) { return enemyGets("InflictDealtInfiltration") && skillDeals(type); };
    // Sage's Insight (owner, 2026-11-05): each line whose type the Spell deals cuts its three other types, so a skill
    // dealing Fire and Cold cuts Fire once, Cold once, Lightning and Erosion twice. Cuts, read as Penetration. The Spell is
    // yours: a troop skill's hits are its troops'.
    [&]() TOB_NOINLINE {
    if (!(s.tags & (bit(SkillTag::SyntheticTroop) | bit(SkillTag::SpiritMagus)))) {
        EvalContext anyType = ctx;
        anyType.damageTypes = kElementalMask | bit(DamageType::Erosion);
        std::vector<Mod> cuts;
        for (const Mod& m : db.mods())
            if (m.stat == "SpellHitResistanceCut" && db.applies(m, anyType))
                for (DamageType t : kAllDamageTypeList)
                    if (damageTypeMaskFromString(m.group) == bit(t) && skillDeals(t)) {
                        Mod cut = builtin("Penetration", ModType::Base, m.value, m.source);
                        cut.damageTypes = m.damageTypes;
                        cut.group = kEnemyDebuffGroup;
                        cuts.push_back(std::move(cut));
                    }
        for (Mod& cut : cuts) db.add(std::move(cut));
    }
    // Broken Dream reads this for its Cold Infiltration.
    cfg.flags["cursed by biting cold"] = cfg.flag("cursed") && std::ranges::find(build.curses, "Biting Cold") != build.curses.end();
    // Ralph's Dreadcrest (tlidb hover; owner, 2026-11-05): Laceration's stacks add, +8% additional Physical Damage each, and its
    // Effect counts each stack of Trauma, which follows "+N Trauma limit". ASSUMED: 30 stacks while the build inflicts Trauma,
    // Config "laceration stacks" sets them; Trauma at its limit until the ailments are worked out.
    if (flagSet("LacerationSource") && groupSum("AilmentChance", "trauma") > 0.0 && !flagSet("CannotInflictTrauma")) {
        constexpr double kLacerationDamage = 8.0, kMaxLaceration = 30.0;
        const double trauma = cfg.var("trauma stacks").value_or(1.0 + groupSum("AilmentLimit", "trauma"));
        const double effect = 1.0 + base("LacerationEffectPerTrauma") / 100.0 * trauma;
        Mod m = builtin("Damage", ModType::Additional, kLacerationDamage * cfg.var("laceration stacks").value_or(kMaxLaceration) * effect, "Laceration");
        m.damageTypes = bit(DamageType::Physical);
        db.add(m);
    }
    // Infiltrations on the enemy, by type, as the share of the time each is up (Vajra Handguards); Config sets the count.
    std::map<DamageType, double> infiltrations;
    const bool infiltrationsSet = cfg.var("infiltration effects").has_value();
    auto hasInfiltration = [&](DamageType type, double up) {
        infiltrations[type] = std::max(infiltrations[type], up);
        if (infiltrationsSet) return;
        double count = 0.0;
        for (const auto& [t, share] : infiltrations) count += share;
        cfg.vars["infiltration effects"] = count;
    };
    if (enemyGets("InflictFireInfiltration") || dealsInfiltrationType(DamageType::Fire)) {
        hasInfiltration(DamageType::Fire, 1.0);
        Mod m = builtin("DamageTaken", ModType::Additional, 13.0, "Fire Infiltration");
        m.damageTypes = bit(DamageType::Fire);
        m.effectStat = "FireInfiltrationEffect";
        db.add(m);
    }
    // Lightning Infiltration (in-game tooltip, owner 2026-10-28): +13% additional Lightning Damage taken (its Attack
    // Speed reduction is the enemy's). On-crit sources need the skill to crit.
    if (enemyGets("InflictLightningInfiltration") || dealsInfiltrationType(DamageType::Lightning) ||
        build.externalDebuffs.contains("InflictLightningInfiltrationOnCrit") ||
        (flagSet("InflictLightningInfiltrationOnCrit") && cfg.var("crit chance").value_or(1.0) > 0.0)) {
        hasInfiltration(DamageType::Lightning, 1.0);
        Mod m = builtin("DamageTaken", ModType::Additional, 13.0, "Lightning Infiltration");
        m.damageTypes = bit(DamageType::Lightning);
        m.effectStat = "LightningInfiltrationEffect";
        db.add(m);
    }
    if (enemyGets("InflictColdInfiltration") || dealsInfiltrationType(DamageType::Cold)) {
        hasInfiltration(DamageType::Cold, 1.0);
        Mod m = builtin("DamageTaken", ModType::Additional, 13.0, "Cold Infiltration");
        m.damageTypes = bit(DamageType::Cold);
        m.effectStat = "ColdInfiltrationEffect";
        db.add(m);
    }
    // Intimidated (tlidb, confirmed): +12% additional damage taken, scaled by Intimidating Effect.
    if (enemyGets("InflictIntimidated") || cfg.flag("intimidated")) {
        cfg.flags["intimidated"] = true;
        Mod m = builtin("DamageTaken", ModType::Additional, 12.0, "Intimidated");
        m.effectStat = "IntimidatingEffect";
        db.add(m);
    }
    // Feline Stimulant (Kitty Express) and Pure Heart (Azure Gunslinger), tlidb: "+5% additional Attack Damage for each
    // stack (multiplies)", Feline up to 3 stacks and Pure Heart up to 5, plus "+N Max ... stacks". At max on the dummy
    // (owner, 2026-10-31: the player keeps everything up). "when having Feline Stimulant" lines hold with it.
    struct StackBuff {
        const char* source;
        const char* maxStat;
        double baseMax;
        const char* name;
    };
    for (const StackBuff& buff : {StackBuff{"FelineStimulantSource", "MaxFelineStimulant", 3.0, "Feline Stimulant"},
                                  StackBuff{"PureHeartSource", "MaxPureHeart", 5.0, "Pure Heart"}}) {
        if (!flagSet(buff.source)) continue;
        const double stacks = buff.baseMax + base(buff.maxStat);
        const std::string name = buff.name;
        if (name == "Feline Stimulant") cfg.flags["feline stimulant"] = true;
        Mod m = builtin("Damage", ModType::Additional, (std::pow(1.05, stacks) - 1.0) * 100.0,
                        std::format("{} ({:g} stacks, multiplying)", name, stacks));
        m.requiredTags = bit(SkillTag::Attack);
        db.add(m);
    }
    // Rosa's Unsullied Blade (tlidb hovers, owner 2026-10-31). Mystic Mercury: each non-Channeled attack takes 10% of
    // Unsealed Max Mana for 10 Mercury Pts (1% for 5 when Mana runs short); at max Pts it becomes Realm of Mercury, which
    // drains 30 Pts a second (Mercury Baptism adds its Pts every 0.5 s), restores 15% Unsealed Max Mana per attack, and
    // gives +2% additional Attack Speed and +2% additional Elemental Damage per 10% Unsealed Max Mana. Realm's share of
    // the time is worked out from that cycle, or set with Config "realm of mercury uptime" (%).
    // Max Mercury Pts is 100 (owner, 2026-11-01; Config "max mercury pts" overrides it). ASSUMED: each Mystic phase
    // starts at full Mana (Realm restores 15% per attack), and buffs on part of the time count by their share of it.
    if (flagSet("MysticMercurySource")) [&]() TOB_NOINLINE {
        const double aps = cfg.var("casts per second").value_or(1.0);
        const double maxPts = cfg.var("max mercury pts").value_or(kDefaultMaxMercuryPts);
        const double attacksToFill = maxPts <= 100.0 ? maxPts / 10.0 : 10.0 + (maxPts - 100.0) / 5.0;
        const double mysticSeconds = aps > 0.0 ? attacksToFill / aps : 0.0;
        const double drain = base("RealmDrain") - 2.0 * base("BaptismPts");
        const double realmSeconds = drain > 0.0 ? maxPts / drain : 1e9;
        double realmShare = mysticSeconds + realmSeconds > 0.0 ? realmSeconds / (mysticSeconds + realmSeconds) : 0.0;
        if (const auto set = cfg.var("realm of mercury uptime")) realmShare = std::clamp(*set / 100.0, 0.0, 1.0);
        r.realmUptime = realmShare;
        // Mystic Mercury's effects: full while it is up, the retained share inside Realm.
        const double mystic = (1.0 - realmShare) + realmShare * base("MysticRetain") / 100.0;
        cfg.vars["realm of mercury uptime"] = realmShare * 100.0;
        Mod realmScale = builtin("RealmOfMercuryEffect", ModType::Increased, (realmShare - 1.0) * 100.0, "Realm of Mercury uptime");
        db.add(realmScale);
        db.add(builtin("MysticMercuryEffect", ModType::Increased, (mystic - 1.0) * 100.0, "Mystic Mercury uptime"));
        const double unsealedSteps = std::max(0.0, 100.0 - r.defences.sealedManaPercent) / 10.0;
        Mod speed = builtin("AttackSpeed", ModType::Additional, 2.0 * unsealedSteps, "Realm of Mercury");
        speed.effectStat = "RealmOfMercuryEffect";
        db.add(speed);
        Mod elemental = builtin("Damage", ModType::Additional, 2.0 * unsealedSteps, "Realm of Mercury");
        elemental.damageTypes = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
        elemental.effectStat = "RealmOfMercuryEffect";
        db.add(elemental);
        r.breakdown.add("Realm of Mercury",
                        std::format("{:.2f} s to fill {:g} Pts at {:.2f} attacks/s, {:.2f} s draining {:g} Pts/s: Realm up {:.0f}% of "
                                    "the time; Mystic Mercury at {:.0f}% effect; {:.1f}% Unsealed Max Mana",
                                    mysticSeconds, maxPts, aps, std::min(realmSeconds, 1e6), drain, realmShare * 100.0, mystic * 100.0,
                                    unsealedSteps * 10.0));
        // Mercury Baptism inflicts the Infiltration of the highest recorded type while Realm is up; Infiltration lasts 6 s
        // (owner, 2026-11-01), so it is on for Realm's share plus 6 s of each cycle. Under Law of Trinity each hit is a
        // random Elemental type, so the recorded type swaps hit to hit and all three Infiltrations stay on (owner,
        // 2026-11-01). Otherwise ASSUMED: the skill's own type, Lightning for a non-Elemental card.
        if (flagSet("BaptismInfiltration") && realmShare > 0.0) {
            const double cycle = mysticSeconds + std::min(realmSeconds, 1e6);
            const double up = cycle > 0.0 ? std::min(1.0, realmShare + 6.0 / cycle) : realmShare;
            std::vector<DamageType> types;
            if (trinity > 0.0) types = {DamageType::Fire, DamageType::Cold, DamageType::Lightning};
            else types = {s.damageType == DamageType::Cold || s.damageType == DamageType::Fire ? s.damageType : DamageType::Lightning};
            for (const DamageType t : types) {
                const char* name = t == DamageType::Cold ? "Cold" : t == DamageType::Fire ? "Fire" : "Lightning";
                hasInfiltration(t, up);
                Mod m = builtin("DamageTaken", ModType::Additional, 13.0 * up, std::format("{} Infiltration (Mercury Baptism)", name));
                m.damageTypes = bit(t);
                m.effectStat = std::format("{}InfiltrationEffect", name);
                db.add(m);
            }
        }
    }();
    // Goddess of Knowledge's Dirge: "+2% additional damage per 3 points of your lowest attribute among Strength,
    // Dexterity, and Intelligence. (Up to 80%. If the lowest attributes are tied, the bonuses from each tied attribute
    // multiply with one another)": whole steps of the lowest one, capped, once per attribute tied for lowest.
    for (const Mod& m : db.mods()) {
        if (m.stat != "LowestAttributeDamage" || !db.applies(m, ctx)) continue;
        const auto bar = m.group.find('|');
        const double per = std::stod(m.group.substr(0, bar)), cap = std::stod(m.group.substr(bar + 1));
        const double str = attribute("Strength"), dex = attribute("Dexterity"), intel = attribute("Intelligence");
        const double lowest = std::min({str, dex, intel});
        const int tied = (str == lowest) + (dex == lowest) + (intel == lowest);
        const double bonus = std::min(cap, m.value * std::floor(std::max(0.0, lowest) / per));
        db.add(builtin("Damage", ModType::Additional, (std::pow(1.0 + bonus / 100.0, tied) - 1.0) * 100.0,
                       std::format("{} (lowest attribute {:.0f}, {} tied)", m.source, lowest, tied)));
    }
    // Mystic Spread (tlidb): "+14% additional Spell Damage for 8s, stacks up to 4 time(s)", each stack timed on its own;
    // the stacks multiply (owner, 2026-10-31: the buff's tooltip says "(multiplies)"): 1.14^stacks. Ishtar's Arcane Circle (Origin Tartarus) grants 1 per cast, plus a 50% chance
    // of 1 more per Spell Burst stack the follower consumes: the follower's Max Spell Burst decides the stacks held
    // (owner, 2026-10-28: +3 keeps the 4-stack max). ASSUMED: 1 + the follower's Max Spell Burst, since its 6 s
    // cooldown is shorter than the 8 s stacks and the 50% chances top them up. Config "mystic spread stacks" sets it.
    if (flagSet("MysticSpread")) {
        const double stacks = std::clamp(
            cfg.var("mystic spread stacks").value_or(1.0 + cfg.var("follower max spell burst").value_or(0.0)), 0.0, 4.0);
        Mod m = builtin("Damage", ModType::Additional, (std::pow(1.14, stacks) - 1.0) * 100.0,
                        std::format("Mystic Spread ({:.2f} stacks, multiplying)", stacks));
        m.requiredTags = bit(SkillTag::Spell);
        db.add(m);
    }
    // Paralysis (owner, confirmed): +15% damage taken as its own multiplier, scaled by Paralysis Effect and Crowd
    // Control Effects (ModDB::effectScale adds the latter).
    if (enemyGets("InflictParalysis")) {
        // "against Paralyzed enemies" lines hold while the build Paralyzes (Config "paralyzed" can switch them off).
        if (!cfg.flags.contains("paralyzed")) cfg.flags["paralyzed"] = true;
        Mod m = builtin("DamageTaken", ModType::Additional, 15.0, "Paralysis");
        m.effectStat = "ParalysisEffect";
        db.add(m);
    }
    // Weaken (a Crowd Control Effect; it lowers the enemy's damage only): Fallen Starlight, Defense Form's minions.
    // Valerie's Night Stroll: "Weaken Nearby enemies when Blur is removed": Blur ends or is refreshed every cycle.
    if ((enemyGets("InflictWeaken") || (flagSet("WeakenOnBlurEnd") && cfg.flag("blur"))) && !cfg.flags.contains("weakened"))
        cfg.flags["weakened"] = true;
    // Slow and Blind (Crowd Control Effects with no damage effect of their own; Warlock's chances on hit).
    if (enemyGets("InflictSlow") && !cfg.flags.contains("slowed")) cfg.flags["slowed"] = true;
    if (enemyGets("InflictBlind") && !cfg.flags.contains("blinded")) cfg.flags["blinded"] = true;
    if (enemyGets("InflictTaunt") && !cfg.flags.contains("taunted")) cfg.flags["taunted"] = true;
    // Crowd Control types on the enemy (tlidb: Frostbite, Freeze, Paralysis, Knockback, Weaken, Slow, Taunt, Blinding):
    // those the build inflicts, and the rest from the Config.
    if (!cfg.var("crowd control types")) {
        double types = 0.0;
        for (const char* f : {"frostbitten", "frozen", "paralyzed", "knocked back", "weakened", "slowed", "taunted", "blinded"})
            types += cfg.flag(f) ? 1.0 : 0.0;
        cfg.vars["crowd control types"] = types;
    }

    // Dance Step: Eternal Sleep (tlidb): +66% additional damage taken. Crimson Endless Dance picks a random Dance Step,
    // so it is a Config toggle, off by default (owner).
    if (flagSet("DanceStep") && cfg.flag("eternal sleep"))
        db.add(builtin("DamageTaken", ModType::Additional, 66.0, "Eternal Sleep"));

    // Enhanced Mark (tlidb): +15% additional Projectile Damage taken for 3 s; counts as Mark and replaces it.
    // ASSUMED: a Spirit Magus' steady hits keep it up the whole time.
    if (enemyGets("InflictEnhancedMark")) {
        cfg.flags["marked"] = true;
        Mod m = builtin("DamageTaken", ModType::Additional, 15.0, "Enhanced Mark");
        m.requiredTags = bit(SkillTag::Projectile);
        db.add(m);
    }
    // Mark (owner, 2026-10-28): "-20% Evasion and +10% additional Critical Strike Damage taken", scaled by Mark Effect,
    // always up with a source (a chance on hit or on Critical Strike, Fixate, Stalker); on-crit sources need the skill
    // to crit (crit chance from the first pass). With Enhanced Mark in the build it does nothing (owner).
    else if (enemyGets("InflictMark") || build.externalDebuffs.contains("InflictMarkOnCrit") ||
             (flagSet("InflictMarkOnCrit") && cfg.var("crit chance").value_or(1.0) > 0.0)) {
        cfg.flags["marked"] = true;
        // An enemy debuff: it multiplies Critical Strikes but is not on the sheet's Critical Strike Damage (owner).
        Mod m = builtin("CritDamageTaken", ModType::Additional, kMarkCritDamageTaken, "Mark");
        m.effectStat = "MarkEffect";
        db.add(m);
    }

    for (const BuildState::BuffUptime& u : build.buffUptimes)
        r.breakdown.add("Buffs", std::format("{}: lasts {:.2f} s, cooldown {:.2f} s, up {:.0f}% of the time", u.name,
                                             u.duration, u.cooldown, u.uptime * 100.0));

    }();
    std::set<std::string> ailments(build.externalAilments.begin(), build.externalAilments.end());
    // Numbed (tlidb) comes from Lightning hits: only when the main skill's damage is Lightning.
    // Chaotic Ending's crits Numb too, while the skill can crit (crit chance from the first pass, owner).
    [&]() TOB_NOINLINE {
    if (!noElementalAilments && !flagSet("CannotInflictNumbed") && (flagSet("InflictNumbedOnLightningHit") ||
                                 (flagSet("InflictNumbedOnCrit") && cfg.var("crit chance").value_or(1.0) > 0.0))) {
        bool lightning = s.damageType == DamageType::Lightning;
        for (const Conversion& c : conversions) lightning = lightning || c.to == DamageType::Lightning;
        if (lightning) ailments.insert("Numbed");
    }
    // Numbed (tlidb): up to 10 stacks of 2 s, each +5% additional Lightning Damage taken, all adding into one
    // multiplier. The dummy sits at 10 unless the Config sets "numbed stacks" (owner). Conductive and Assassin's
    // Dirge change the per-stack value; Numbed Effect scales it (owner).
    if (ailments.contains("Numbed")) [&]() TOB_NOINLINE {
        const double stacks = std::clamp(cfg.var("numbed stacks").value_or(10.0), 0.0, 10.0);
        double perStack = 5.0;
        bool lightningOnly = true;
        if (const Mod* o = db.findOverride("NumbedBase", ctx)) {
            perStack = o->value;
            lightningOnly = o->group == "lightning";
        }
        const double effect =
            (1.0 + db.sum(ModType::Increased, {"NumbedEffect"}, ctx) / 100.0) * db.more({"NumbedEffect"}, ctx);
        Mod m = builtin("DamageTaken", ModType::Additional, perStack * effect * stacks, "Numbed");
        if (lightningOnly) m.damageTypes = bit(DamageType::Lightning);
        db.add(m);
        cfg.vars["numbed stacks"] = stacks;
        cfg.flags["numbed"] = true;
    }();
    if (cfg.flag("frostbitten")) ailments.insert("Frostbite");
    if (cfg.flag("frozen")) ailments.insert("Freeze");
    // The damaging ailments the main skill inflicts (a chance and base damage, as worked out below) are on the enemy
    // too: "for every type of Ailment the enemy has" (Dirty Tricks) counts them (tlidb Help: Trauma, Ignite, Frostbite,
    // Freeze, Wilt and Numbed are Ailments; Paralysis is Crowd Control).
    if (cfg.flag("ignited")) ailments.insert("Ignite");
    for (const auto& [name, label] : {std::pair{"wilt", "Wilt"}, {"trauma", "Trauma"}})
        if (groupSum("AilmentChance", name) > 0.0 &&
            groupSum("AilmentBaseMin", name) + groupSum("AilmentBaseMax", name) + groupSum("AilmentFromFlatMin", name) +
                    groupSum("AilmentFromFlatMax", name) > 0.0)
            ailments.insert(label);
    for (const std::string& a : minionAilments) ailments.insert(a);
    std::set<std::string> named;   // external sources write them lower case
    for (std::string a : ailments) {
        if (!a.empty()) a[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(a[0])));
        named.insert(a);
    }
    ailments = named;
    if (!ailments.empty()) {
        std::string list;
        for (const std::string& a : ailments) list += (list.empty() ? "" : ", ") + a;
        r.breakdown.add("Ailments", std::format("{} ailment types on the enemy: {}", ailments.size(), list));
    }
    cfg.vars["ailment types"] = static_cast<double>(ailments.size());
    // Ailment Termination leaves Freeze out (owner's dummy runs, 2026-11-08; see ModParser canonicalVar).
    cfg.vars["ailment types without freeze"] = static_cast<double>(ailments.size() - ailments.count("Freeze"));
    // Elemental ailments: those of Fire, Cold and Lightning Damage (Trauma is physical, Wilt erosion).
    cfg.vars["elemental ailment types"] = static_cast<double>(
        std::count_if(ailments.begin(), ailments.end(), [](const std::string& a) {
            return a == "Ignite" || a == "Frostbite" || a == "Freeze" || a == "Numbed";
        }));
    cfg.flags["affected by ailments"] = !ailments.empty();
    // Gemma's First Flake of Strange Snow (owner, 2026-11-01): "Each type of Crowd Control Effect, Ailment, and Curse
    // afflicting an enemy is deemed to have 50 additional Frostbite Rating, up to 350": every ailment, Curse and Crowd
    // Control Effect on the dummy, Frostbite (and Freeze) counted once. The bonus is capped at 350 and goes past the
    // Frostbite Rating's upper limit. ASSUMED: it adds to the Frostbite bonus only, not to Frozen (decided above).
    if (r.frostbiteRating > 0.0) [&]() TOB_NOINLINE {
        double perType = 0.0, bonusCap = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "FrostbiteRatingPerAffliction" && db.applies(m, ctx)) {
                perType += m.value;
                bonusCap = std::max(bonusCap, std::stod(m.group));
            }
        if (perType > 0.0) {
            std::set<std::string> types = ailments;
            for (const auto& [flag, name] : {std::pair{"frostbitten", "Frostbite"}, {"frozen", "Freeze"}, {"paralyzed", "Paralysis"},
                                             {"knocked back", "Knockback"}, {"weakened", "Weaken"}, {"slowed", "Slow"},
                                             {"taunted", "Taunt"}, {"blinded", "Blinding"}})
                if (cfg.flag(flag)) types.insert(name);
            const double curses = cfg.flag("cursed") ? cfg.var("curses on enemy").value_or(1.0) : 0.0;
            const double count = static_cast<double>(types.size()) + curses;
            const double bonus = std::min(bonusCap, perType * count);
            const bool ownVar = cfg.var("frostbite rating") == r.frostbiteRating;
            r.frostbiteRating += bonus;
            if (ownVar) cfg.vars["frostbite rating"] = r.frostbiteRating;
            std::string list;
            for (const std::string& t : types) list += (list.empty() ? "" : ", ") + t;
            r.breakdown.add("Ailments", std::format("First Flake of Strange Snow: {} types ({}{}) -> +{:g} Frostbite Rating, "
                                                    "rating {:g}", count, list, curses > 0.0 ? std::format(", {:g} Curses", curses) : "",
                                                    bonus, r.frostbiteRating));
        }
    }();

    // --- Synthetic Troops (owner, 2026-11-03) ------------------------------------------------------
    // A troop skill's damage is its troops' (Build.cpp loadTroops), and every troop hits the dummy. Every debuff on the
    // enemy counts for their hits, resistance cuts included; your own lines reach them only when they say so
    // (Minion-tagged mods). Command is one multiplier, +3% additional damage a point. Each troop casts its cooldown skills
    // whenever they are ready and its other skill in between. A skill's buff on casting ("Gains a buff when casting this
    // skill") is up for its share of the time, for all the troop's skills; Blitz Strike's "+100% for the next Burst
    // Hammer" reaches as many Burst Hammers as there are Blitz Strikes. A skill cast when you cast the troop skill
    // (Destructive Light Cannon) comes once per recast. Troops
    // deal Double Damage and inflict Ignite, Wilt and Trauma as you do, from their own lines (owner, 2026-11-03).
    // Recasts (owner, 2026-11-03): Summon Grim Phantom is cast on its cooldown; another troop skill is cast by its
    // Activation Medium every few seconds (Rhythm), at your Cast Speed with Config "recast troop skills at cast speed", or
    // never once its troops are up (Config "troop skill casts per second" sets the rate). Each cast resummons troops in
    // order, one at a time (+N with Rally), so each troop is replaced once every troops / N casts, and its cooldowns start
    // over: a cooldown skill is used ceil(time between resummons / cooldown) times per resummon. Pyromania's Persistent
    // Fire Damage is that much a second, as damage over time (no crit, Double Damage or armor). ASSUMED: the troop skill's
    // own cooldown (a Module's 4 s, 0.1 s with Order Calling) limits a Medium's triggers as it does your casts, a cooldown starts
    // when its skill is used, two skills without one share the time equally, all the troops share one dummy's ailment
    // stack limits (owner: for now), and Burst Hammer's use of your Tenacity Blessing is not counted yet.
    // Spirit Magi follow the same rules (owner, 2026-11-04; Build.cpp loadMagus): a Magus casts its Empower Skill on its
    // cooldown and uses its Base Skill in between, each use an Enhanced Skill by the Enhanced chance (+30% from Stage 2).
    // Its Empower buff is up for its share of the time. Stage 5: +50% additional damage. ASSUMED: no base Enhanced chance.
    }();
    if ((s.tags & (bit(SkillTag::SyntheticTroop) | bit(SkillTag::SpiritMagus))) && !s.minionSkills.empty()) return [&]() TOB_NOINLINE -> SkillDpsResult {
        const bool magus = s.magusStage > 0;
        ModDB troopDb;
        // "Spirit Magus Skill Damage" lines (Whirlwind Tango's -60%, the Alchemist's) are the Magi's own, Minion words or not.
        for (const Mod& m : db.mods())
            if ((m.requiredTags & bit(SkillTag::Minion)) || (magus && (m.requiredTags & bit(SkillTag::SpiritMagus))) ||
                m.stat == "DamageTaken" || m.stat == "HitDamageTaken" ||
                m.stat == "CritDamageTaken" || (m.stat == "Penetration" && m.group == kEnemyDebuffGroup) ||
                m.stat == "EnemyResistanceIncrease" ||
                m.stat.starts_with("MinionAilment"))
                troopDb.add(m);
            else if (m.effectStat == "AuraEffect" && m.stat != "AuraEffect") {
                // Your auras reach every Magus and Synthetic Troop (owner, 2026-11-07: Rejuvenation; Weapon Amplification's
                // "you and allies"), at your Aura Effect.
                Mod own = m;
                own.value = db.effectiveValue(m, EvalContext{0, 0, &cfg, "", nullptr});
                own.effectStat.clear();
                own.per = {};
                troopDb.add(std::move(own));
            } else if (const auto support = s.troopSupportTags.find(m.source); support != s.troopSupportTags.end()) {
                // A support on the troop skill needs no Minion words: it applies to the minions' skills with its tags.
                Mod own = m;
                own.requiredTags |= support->second;
                troopDb.add(std::move(own));
            }
        const double command = std::clamp(cfg.var("command").value_or(0.0), -100.0, 100.0);
        if (command > 0.0) {
            Mod m = builtin("Damage", ModType::Additional, 3.0 * command, std::format("Command ({:g})", command));
            m.requiredTags = bit(SkillTag::SyntheticTroop) | bit(SkillTag::Minion);
            troopDb.add(std::move(m));
        }
        // Bond (tlidb hover; owner, 2026-11-06): per stack +40% Minion Damage and +10% Minion Attack and Cast Speed, on builds with Bond.
        if (const double bond = cfg.flag("having bond") ? cfg.var("stack of bond").value_or(0.0) : 0.0; bond > 0.0)
            for (const auto& [stat, each] : {std::pair{"Damage", 40.0}, {"AttackSpeed", 10.0}, {"CastSpeed", 10.0}}) {
                Mod m = builtin(stat, ModType::Increased, each * bond, std::format("Bond ({:g})", bond));
                m.requiredTags = bit(SkillTag::Minion);
                troopDb.add(std::move(m));
            }
        const double levelFactor = skillLevelDamageMultiplier(s.level);
        if (magus && !build.magiInMap.empty()) {
            std::string out;
            for (const auto& [name, count] : build.magiInMap) out += std::format("{}{} {}", out.empty() ? "" : ", ", name, count);
            r.breakdown.add("Troops", std::format("Spirit Magi in the map (at most {}): {}", build.magiCap, out));
        }
        if (magus) r.breakdown.add("Troops", std::format("{} Spirit Magi, Base Damage {:g} (Lv. {}, x{:.3f} for the levels past 20), Stage {}",
                                                         s.troops, s.minionBaseDamage, s.level, levelFactor, s.magusStage));
        else r.breakdown.add("Troops", std::format("{} troops, Base Damage {:g} (Lv. {}, x{:.3f} for the levels past 20), Command {:g}",
                                                   s.troops, s.minionBaseDamage, s.level, levelFactor, command));
        const TagMask troopTags = bit(SkillTag::Minion) | bit(magus ? SkillTag::SpiritMagus : SkillTag::SyntheticTroop);
        if (s.magusStage >= 5) {
            Mod m = builtin("Damage", ModType::Additional, 50.0, "Spirit Magus Stage 5");
            m.requiredTags = troopTags;
            troopDb.add(std::move(m));
        }
        const EvalContext magusCtx{troopTags, 0, &cfg, s.name, &resolver};
        auto magusStat = [&](const char* stat) { return db.sum(ModType::Base, {stat}, magusCtx); };
        // Vigilant (owner, 2026-11-07): a Merged Magus. Breeze is +16% additional damage a stack, the stacks adding (tlidb hover);
        // Happiest Reunion's "+5% additional damage (multiplies)" for every Spirit Magus there is, the Magi in the map. The stacks
        // come from the Life loop (calculateMainSkillDps) or Config "breeze stacks".
        const bool merged = magus && build.vigilant;
        const bool tango = merged && magusStat("MergedUltimateNoCooldown") > 0.0;
        const bool cannotUseUltimate = merged && magusStat("MagiCannotUseUltimate") > 0.0;
        const double softStorm = merged ? magusStat("SoftStormEvery") : 0.0;
        if (merged) {
            if (const double breeze = cfg.var("breeze stacks").value_or(0.0); breeze > 0.0) {
                Mod m = builtin("Damage", ModType::Additional, kBreezeDamage * breeze, std::format("Breeze ({:.3g} stacks)", breeze));
                m.requiredTags = troopTags;
                troopDb.add(std::move(m));
            }
            if (const double each = magusStat("MergedDamagePerMagus"); each > 0.0) {
                const double more = (std::pow(1.0 + each / 100.0, s.troops) - 1.0) * 100.0;
                Mod m = builtin("Damage", ModType::Additional, more, std::format("Happiest Reunion ({} Spirit Magi)", s.troops));
                m.requiredTags = troopTags;
                troopDb.add(std::move(m));
            }
        }
        // World Within (owner, 2026-11-04): the Magus' element's uncapped Resistance, Armor for Rock.
        double worldWithin = 0.0;
        if (magus && magusStat("WorldWithinCap") > 0.0) {
            double from = r.defences.armor / std::max(1.0, magusStat("WorldWithinArmor"));
            if (s.tags & bit(SkillTag::Fire)) from = db.sum(ModType::Base, {"FireResistance"}, ctx);
            else if (s.tags & bit(SkillTag::Cold)) from = db.sum(ModType::Base, {"ColdResistance"}, ctx);
            else if (s.tags & bit(SkillTag::Lightning)) from = db.sum(ModType::Base, {"LightningResistance"}, ctx);
            else if (s.tags & bit(SkillTag::Erosion)) from = db.sum(ModType::Base, {"ErosionResistance"}, ctx);
            worldWithin = std::clamp(std::floor(from), 0.0, magusStat("WorldWithinCap"));
        }
        const double enhancedChance = !magus || magusStat("EnhancedChanceZero") > 0.0 ? 0.0 : std::clamp((s.magusStage >= 2 ? 30.0 : 0.0) + worldWithin +
            troopDb.sum(ModType::Base, {"EnhancedSkillChance"}, magusCtx), 0.0, 100.0) / 100.0;
        if (magus) r.breakdown.add("Troops", std::format("Enhanced Skill chance {:.0f}%", enhancedChance * 100.0));
        // Back-to-back Enhanced procs share a use (dummy clips, 2026-11-04): k in a row land the hits of k + 1 uses, so a proc
        // lands its hits less a use's for the chance that the one before it was Enhanced too. ASSUMED for Thunderlight Arrow.
        auto useHits = [&](const MainSkill::MinionSkill& ms) { return ms.enhanced ? ms.hits - enhancedChance * ms.sharedHits : ms.hits; };
        auto useRolls = [&](const MainSkill::MinionSkill& ms) { return ms.rolls * useHits(ms) / ms.hits; };
        auto skillCtx = [&](const MainSkill::MinionSkill& ms) { return EvalContext{ms.tags | troopTags, 0, &cfg, s.name, &resolver}; };
        double recasts = 0.0;
        const bool withSummon = std::ranges::any_of(s.minionSkills, [](const MainSkill::MinionSkill& ms) { return ms.withSummon; });
        if (const double every = base("TriggerEvery"); every > 0.0) recasts = 1.0 / every;
        else if (withSummon || cfg.flag("recast troop skills at cast speed")) {
            recasts = std::min(kMaxActionsPerSecond, s.baseCastSpeed * (1.0 + db.sum(ModType::Increased, {"CastSpeed", "Speed"}, ctx) / 100.0) *
                                                         db.more({"CastSpeed", "Speed"}, ctx));
        }
        // A Module's 4 s cooldown is 0.1 s with Moto's Order Calling (owner, 2026-11-04).
        double troopCooldown = s.cardCooldown;
        if (s.name.starts_with("Module: "))
            for (const Mod& m : db.mods())
                if (m.stat == "ModuleCooldownSet" && db.applies(m, ctx)) troopCooldown = std::min(troopCooldown, m.value);
        if (troopCooldown > 0.0 && characterRecovery > 0.0) recasts = std::min(recasts, characterRecovery / troopCooldown);
        recasts = std::max(0.0, cfg.var("troop skill casts per second").value_or(recasts));
        const double atATime = std::max(1.0, 1.0 + base("TroopsSummonedAtATime"));
        const double resummonCycle = recasts > 0.0 && !s.troopsAutoSummon && s.troops > 0
                                         ? std::ceil(s.troops / atATime) / recasts : 0.0;
        if (recasts > 0.0)
            r.breakdown.add("Troops", std::format("{} cast {:.3g} times a second{}", s.name, recasts,
                                                  resummonCycle > 0.0 ? std::format(": each troop resummoned every {:.3g} s ({:g} at a time)",
                                                                                    resummonCycle, atATime) : ""));
        // Overload Program: troops are defeated 6 s after spawning unless resummoned before (owner, 2026-11-04). A troop
        // lives `life` s (0: until the end), its slot filled `alive` of the time.
        double life = resummonCycle, alive = 1.0;
        if (const double lifetime = base("TroopLifetime"); lifetime > 0.0) {
            life = resummonCycle > 0.0 ? std::min(resummonCycle, lifetime) : lifetime;
            if (!s.troopsAutoSummon) alive = resummonCycle > 0.0 ? life / resummonCycle : 0.0;
            r.breakdown.add("Troops", std::format("Defeated {:g} s after spawning: each troop up {:.0f}% of the time", lifetime, alive * 100.0));
        }
        // "For every Spider Tank summoned by this skill", Machine Army's "For each Minion on the field": the troops up.
        cfg.vars.try_emplace("troops summoned", s.troops * alive);
        cfg.vars.try_emplace("minions on the field", s.troops * alive);
        // Moto's Overload (owner, 2026-11-04): a buff on all your minions, 4 s at base with Skill Effect Duration
        // bonuses, whose "+60% additional damage" takes Overload Effect and Empower Effect bonuses (tlidb hover). Order
        // Calling gives it when you cast any minion (Summon) skill, at most once per its 12 s cooldown: the troop skill's
        // recasts and the Summon skills cast on their cooldowns (Dark Gate, Machine Army; Config "other summon skill
        // casts per second"), to the troops summoned within 4 s after too; Overload Program at spawning. A new Overload refreshes the old. All In's
        // bonus is for a troop's first Overload only, so resummoned troops keep it. The "when Minions have Overload"
        // lines count for its uptime, as multipliers of their own. ASSUMED: Order Calling's 12 s cooldown takes no
        // Cooldown Recovery Speed, Overload Program's 6 s takes the duration bonuses, and the uptime averages the bonus. Overload lasting 4 s x Veteran's +80% is
        // the game's: a little over 7 s in the owner's run; Minion Duration does not lengthen it (owner, 2026-11-04).
        if (const double grants = base("OverloadGrantsDamage"); grants > 0.0) {
            constexpr double kOverloadSeconds = 4.0, kOverloadSettle = 240.0;
            const double durationScale = (1.0 + db.sum(ModType::Increased, {"OverloadDuration", "SkillEffectDuration"}, ctx) / 100.0) *
                                         db.more({"OverloadDuration", "SkillEffectDuration"}, ctx);
            const double cooldown = base("OverloadOnSummon"), window = base("OverloadWindow");
            // Each Summon skill cast on its own cooldown, all starting together (ASSUMED): Order Calling comes with the
            // first cast after its cooldown, on average every `period` s (Config "other summon skill casts per second"
            // stands for the other skills).
            std::vector<double> cycles = build.summonCycles;
            if (const auto rate = cfg.var("other summon skill casts per second")) cycles = *rate > 0.0 ? std::vector{1.0 / *rate} : std::vector<double>{};
            const bool ownCasts = cycles.empty();
            if (recasts > 0.0) cycles.push_back(1.0 / recasts);
            double period = 0.0;
            if (cooldown > 0.0 && !cycles.empty()) {
                constexpr int kOrderCallings = 200;
                double ready = 0.0, last = 0.0;
                for (int i = 0; i < kOrderCallings; ++i) {
                    last = std::numeric_limits<double>::max();
                    for (const double c : cycles) last = std::min(last, std::ceil(ready / c - 1e-9) * c);
                    ready = last + cooldown;
                }
                period = last / (kOrderCallings - 1);
            }
            const double spawn = base("OverloadOnSpawn") * durationScale;
            const double span = life > 0.0 ? life : kOverloadSettle;
            // With only the troop skill's recasts, each spawn falls on one of the casts between two Order Callings (the
            // time since the last one is k casts); with other Summon skills, anywhere between them.
            constexpr int kOverloadPhases = 240;
            const int casts = period <= 0.0 ? 1 : ownCasts ? std::max(1, static_cast<int>(std::lround(period * recasts))) : kOverloadPhases;
            double first = 0.0, later = 0.0;
            for (int k = 0; k < casts; ++k) {
                std::vector<std::pair<double, double>> gains;   // (time after spawning, duration)
                if (spawn > 0.0) gains.emplace_back(0.0, spawn);
                if (period > 0.0) {
                    const double since = ownCasts ? k / recasts : (k + 0.5) / casts * period;
                    if (since <= window + 1e-9) gains.emplace_back(0.0, kOverloadSeconds * durationScale);
                    for (double t = period - since; t < span; t += period)
                        gains.emplace_back(t, kOverloadSeconds * durationScale);
                }
                std::ranges::sort(gains);
                double at = 0.0, end = 0.0;
                bool any = false, isFirst = false;
                for (const auto& [t, d] : gains) {
                    if (any) (isFirst ? first : later) += std::max(0.0, std::min(end, t) - at);
                    if (any && t <= at) {
                        end = std::max(end, t + d);   // at the same moment: one gain
                        continue;
                    }
                    isFirst = !any;
                    any = true;
                    at = t;
                    end = t + d;
                }
                if (any) (isFirst ? first : later) += std::max(0.0, std::min(end, span) - at);
            }
            first /= casts * span;
            later /= casts * span;
            const double effect = grants * (1.0 + db.sum(ModType::Increased, {"OverloadEffect", "EmpowerEffect"}, ctx) / 100.0) *
                                  db.more({"OverloadEffect", "EmpowerEffect"}, ctx);
            const double firstEffect = effect * db.more({"OverloadFirstEffect"}, ctx);
            const double withOverload = db.more({"OverloadDamage"}, ctx);
            const double average = 1.0 - first - later + (first * (1.0 + firstEffect / 100.0) + later * (1.0 + effect / 100.0)) * withOverload;
            r.breakdown.add("Troops", std::format("Overload up {:.0f}% of the time ({:.0f}% the first), +{:.4g}% additional damage "
                                                  "(+{:.4g}% the first) x{:.3f} with it: x{:.4f} on average",
                                                  (first + later) * 100.0, first * 100.0, effect, firstEffect, withOverload, average));
            Mod m = builtin("Damage", ModType::Additional, (average - 1.0) * 100.0, "Overload");
            m.requiredTags = troopTags;
            troopDb.add(std::move(m));
            if (const double speed = db.sum(ModType::Increased, {"OverloadSpeed"}, ctx); speed > 0.0) {
                Mod sm = builtin("Speed", ModType::Increased, speed * (first + later), "Overload");
                sm.requiredTags = troopTags;
                troopDb.add(std::move(sm));
            }
        }
        // Uses a second: cooldown skills whenever ready, the others in the time left.
        const std::size_t n = s.minionSkills.size();
        std::vector<double> perSecond(n, 0.0), speeds(n, 0.0), magusCycle(n, 0.0);
        auto nourishInterval = [&] {
            return magusStat("NourishmentCooldown") /
                   ((1.0 + db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx) / 100.0) * db.more({"CooldownRecoverySpeed"}, ctx));
        };
        auto rotate = [&](bool report) {
        std::ranges::fill(perSecond, 0.0);
        double busy = 0.0;
        double baseUse = 0.0;   // a Magus' Base Skill: seconds a use
        for (std::size_t i = 0; i < n; ++i) {
            const MainSkill::MinionSkill& ms = s.minionSkills[i];
            const EvalContext mc = skillCtx(ms);
            const std::string_view speedStat = (ms.tags & bit(SkillTag::Attack)) ? "AttackSpeed" : "CastSpeed";
            speeds[i] = std::min(kMaxActionsPerSecond, ms.castSpeed * (1.0 + troopDb.sum(ModType::Increased, {speedStat, "Speed"}, mc) / 100.0) *
                                                           troopDb.more({speedStat, "Speed"}, mc));
            // A Magus' uses round to whole frames (dummy clips, 2026-11-04: 0.8 / 1.54 lands 0.533 s apart), as your own skills.
            // Towering Mountains takes 4 frames more a use than its card time / speed (owner's clips, 2026-11-07: 25, 32 and 21
            // frames at x2.18, x1.58 and x2.63; ASSUMED a fixed part, its leap, that speed does not shorten).
            const double extraFrames = magus && ms.name == "Towering Mountains" ? 4.0 : 0.0;
            if (magus) speeds[i] = kFramesPerSecond / (std::max(1.0, std::round(kFramesPerSecond / speeds[i])) + extraFrames);
            if (ms.cooldown <= 0.0 && !ms.withSummon && !ms.enhanced) baseUse = 1.0 / speeds[i];
        }
        for (std::size_t i = 0; i < n; ++i) {
            const MainSkill::MinionSkill& ms = s.minionSkills[i];
            const EvalContext mc = skillCtx(ms);
            if (ms.withSummon) {
                perSecond[i] = std::min(recasts, speeds[i]);
                busy += perSecond[i] / speeds[i];
                if (report) r.breakdown.add("Troops", std::format("{} with each cast of {} ({:.3g} a second): {:.3g} a second", ms.name, s.name,
                                                      recasts, perSecond[i]));
                continue;
            }
            if (ms.ultimate && (tango || cannotUseUltimate)) continue;   // set below
            if (ms.cooldown <= 0.0) continue;
            const double cooldown = ms.cooldown / ((1.0 + troopDb.sum(ModType::Increased, {"CooldownRecoverySpeed"}, mc) / 100.0) *
                                                   troopDb.more({"CooldownRecoverySpeed"}, mc));
            // A Magus fills its Empower Skill's cooldown with whole uses, then casts it (dummy clips, 2026-11-04, ASSUMED: 11.0 s
            // at 0.8 s uses, 10.53 s at 0.533 s). From the speeds without the Empower's own buff: Thundercloud Surge's clip is 11 s too.
            if (magus && magusCycle[i] <= 0.0 && ms.ultimate) {
                // The Ultimate (owner, 2026-11-04): 8 s from each use, with Cooldown Recovery, and Gentle Zephyr's +14% additional for
                // every stack it holds. ASSUMED: whole uses fill it, with no time added for its cast (his clips: 3.4-3.8 s at 10 stacks).
                const double recovery = cooldown / (1.0 + magusStat("UltimateCooldownRecovery") / 100.0);
                double cycle = recovery;
                for (int pass = 0; pass < 4; ++pass) {
                    double held = 0.0;
                    nourishedShare(1.0 / cycle, nourishInterval(), static_cast<int>(magusStat("NourishmentGain")), static_cast<int>(magusStat("NourishmentMaxStacks")),
                                   magusStat("NourishmentLoss") / 100.0, magusStat("NourishmentLossPerStack") / 100.0, &held);
                    cycle = recovery / (1.0 + magusStat("FullBloomUltimateCooldown") * held / 100.0);
                    if (baseUse > 0.0) cycle = std::ceil(cycle / baseUse - 1e-9) * baseUse;
                }
                magusCycle[i] = std::max(cycle, 1.0 / speeds[i]);
            }
            if (magus && magusCycle[i] <= 0.0)
                magusCycle[i] = baseUse > 0.0 ? std::ceil(cooldown / baseUse - 1e-9) * baseUse + 1.0 / speeds[i] : cooldown + 1.0 / speeds[i];
            perSecond[i] = 1.0 / (magus ? magusCycle[i] : std::max(cooldown, 1.0 / speeds[i]));
            if (life > 0.0 && cooldown > 0.0) perSecond[i] = std::min(speeds[i], std::ceil(life / cooldown - 1e-9) / life);
            busy += perSecond[i] / speeds[i];
            if (report && !(tango && !cannotUseUltimate))
                r.breakdown.add("Troops", std::format("{} whenever ready (cooldown {:.3g} s): {:.3g} a second", ms.name, cooldown, perSecond[i]));
        }
        auto filler = [](const MainSkill::MinionSkill& ms) { return ms.cooldown <= 0.0 && !ms.withSummon; };
        const auto fillers = std::ranges::count_if(s.minionSkills, filler);
        // A Magus' uses split by the Enhanced chance, each at its own cast speed.
        double useTime = 0.0;
        auto useShare = [&](const MainSkill::MinionSkill& ms) { return ms.enhanced ? enhancedChance : 1.0 - enhancedChance; };
        if (magus)
            for (std::size_t i = 0; i < n; ++i)
                if (filler(s.minionSkills[i])) useTime += useShare(s.minionSkills[i]) / speeds[i];
        for (std::size_t i = 0; i < n; ++i)
            if (filler(s.minionSkills[i])) {
                perSecond[i] = magus ? (useTime > 0.0 ? std::max(0.0, 1.0 - busy) / useTime * useShare(s.minionSkills[i]) : 0.0)
                                     : std::max(0.0, 1.0 - busy) / static_cast<double>(fillers) * speeds[i];
                if (report && !(tango && !cannotUseUltimate))
                    r.breakdown.add("Troops", std::format("{} in between: {:.3g} a second", s.minionSkills[i].name, perSecond[i]));
            }
        // Whirlwind Tango (owner, 2026-11-07): with no cooldown, the Merged Magus uses only its Ultimate. Soft Storm: an Ultimate,
        // with no cast time, for every 2 Enhanced Skill uses; the Magus cannot use it itself.
        // Its Empower Skill still comes on its cooldown when Config lets a Merged Magus use it (owner's clip, 2026-11-07: Gold Rush
        // on and off under Tango); the Ultimate fills the rest of the time.
        if (tango && !cannotUseUltimate) {
            double empowering = 0.0;
            for (std::size_t i = 0; i < n; ++i)
                if (s.minionSkills[i].empower) empowering += perSecond[i] / speeds[i];
            for (std::size_t i = 0; i < n; ++i)
                perSecond[i] = s.minionSkills[i].ultimate ? speeds[i] * std::max(0.0, 1.0 - empowering)
                               : s.minionSkills[i].empower ? perSecond[i] : 0.0;
        }
        if (softStorm > 0.0) {
            double enhanced = 0.0;
            for (std::size_t i = 0; i < n; ++i)
                if (s.minionSkills[i].enhanced) enhanced += perSecond[i];
            for (std::size_t i = 0; i < n; ++i)
                if (s.minionSkills[i].ultimate) perSecond[i] = enhanced / softStorm;
        }
        if (report && merged)
            for (std::size_t i = 0; i < n; ++i)
                if (s.minionSkills[i].ultimate)
                    r.breakdown.add("Troops", std::format("{}: {:.3g} a second{}", s.minionSkills[i].name, perSecond[i],
                                                          tango && !cannotUseUltimate ? " (Whirlwind Tango: only the Ultimate)"
                                                          : softStorm > 0.0 ? std::format(" (Soft Storm: every {:g} Enhanced uses)", softStorm) : ""));
        };
        // "+20% Minion Attack and Cast Speed for 4 s when your Synthetic Troops deal Double Damage" (Mechanical Throne):
        // up min(1, Double Damage hits a second of all the troops x 4 s), from their speeds without it (ASSUMED).
        std::vector<Mod> onDouble;
        for (const Mod& m : db.mods())
            if (m.stat == "SpeedOnTroopDoubleDamage" && db.applies(m, ctx)) onDouble.push_back(m);
        rotate(onDouble.empty());
        if (!onDouble.empty()) {
            double doubles = 0.0;
            for (std::size_t i = 0; i < n; ++i)
                doubles += s.troops * alive * perSecond[i] * useHits(s.minionSkills[i]) *
                           std::clamp(troopDb.sum(ModType::Base, {"DoubleDamageChance"}, skillCtx(s.minionSkills[i])) / 100.0, 0.0, 1.0);
            for (const Mod& m : onDouble) {
                const double uptime = std::min(1.0, doubles * m.castBuffSeconds);
                Mod sm = builtin("Speed", ModType::Increased, m.value * uptime, m.source);
                sm.requiredTags = troopTags;
                troopDb.add(std::move(sm));
                r.breakdown.add("Troops", std::format("+{:g}% Minion Attack and Cast Speed for {:g} s on Double Damage ({:.3g} a second): "
                                                      "up {:.0f}% of the time", m.value, m.castBuffSeconds, doubles, uptime * 100.0));
            }
            rotate(true);
        }
        // The skills' buffs on the troop, up min(1, uses a second x duration) of the time.
        for (std::size_t i = 0; i < n; ++i)
            for (Mod m : s.minionSkills[i].buffs) {
                const double uptime = std::min(1.0, perSecond[i] * m.castBuffSeconds);
                m.value *= uptime;
                // A Magus' Empower Skill buff (Gold Rush's Euphoria) takes the Magi's Empower Skill Effect (Source, owner 2026-11-07).
                double effect = 1.0;
                if (magus && s.minionSkills[i].empower && m.source.starts_with("Minion skill: ")) {
                    const EvalContext mc = skillCtx(s.minionSkills[i]);
                    effect = (1.0 + troopDb.sum(ModType::Increased, {"EmpowerEffect"}, mc) / 100.0) * troopDb.more({"EmpowerEffect"}, mc);
                    m.value *= effect;
                }
                m.castBuffSeconds = 0.0;
                m.requiredTags |= troopTags;
                m.skillScope = s.name;
                r.breakdown.add("Troops", std::format("{} buff ({}) up {:.0f}% of the time{}", s.minionSkills[i].name, m.stat, uptime * 100.0,
                                                      effect != 1.0 ? std::format(", Empower Skill Effect x{:.2f}", effect) : ""));
                troopDb.add(std::move(m));
            }
        if (magus) rotate(false);   // an Empower Skill's speed buff
        for (std::size_t i = 0; i < n; ++i) {
            if (s.minionSkills[i].enhanced) r.magusEnhancedPerSecond += perSecond[i];
            if (s.minionSkills[i].ultimate) r.magusUltimatePerSecond += perSecond[i];
            r.magusUsesPerSecond += perSecond[i];
        }
        // Nourishment (owner, 2026-11-04): while a Magus has any stack, each use, an Empower's Persistent damage too, deals the
        // +30% additional: stacks are charges, and only the share of uses with one counts. ASSUMED: Empower and Origin Effect
        // add up, and the Trait Skill is on its cooldown, shortened by your Cooldown Recovery Speed.
        // With Gentle Zephyr only Ultimates lose stacks, and only they get the bonus (owner, 2026-11-04).
        const bool onlyUltimates = magusStat("NoNourishmentBonus") > 0.0;
        double ultimateBonus = 0.0;
        if (magus && magusStat("NourishmentGain") > 0.0 && magusStat("NourishmentDamage") > 0.0) {
            double uses = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const MainSkill::MinionSkill& ms = s.minionSkills[i];
                if (!onlyUltimates || ms.ultimate) uses += perSecond[i] * (ms.enhanced ? useHits(ms) / ms.sharedHits : 1.0);
            }
            const double interval = nourishInterval();
            const double share = nourishedShare(uses, interval, static_cast<int>(magusStat("NourishmentGain")),
                                                static_cast<int>(magusStat("NourishmentMaxStacks")), magusStat("NourishmentLoss") / 100.0,
                                                magusStat("NourishmentLossPerStack") / 100.0);
            EvalContext empowerCtx = ctx;
            empowerCtx.skillTags |= bit(SkillTag::Empower);
            const double effect = 1.0 + magusStat("NourishmentEmpowerShare") / 100.0 * db.sum(ModType::Increased, {"EmpowerEffect"}, empowerCtx) / 100.0 +
                                  magusStat("NourishmentOriginShare") / 100.0 * db.sum(ModType::Increased, {"OriginEffect"}, ctx) / 100.0;
            const double bonus = magusStat("NourishmentDamage") * effect * share;
            if (onlyUltimates) {
                ultimateBonus = bonus;
            } else {
                Mod m = builtin("Damage", ModType::Additional, bonus, "Nourishment");
                m.requiredTags = troopTags;
                troopDb.add(std::move(m));
            }
            r.breakdown.add("Troops", std::format("Nourishment: {:g} stacks every {:.3g} s, on {:.0f}% of uses: +{:.1f}% additional damage on average",
                                                  magusStat("NourishmentGain"), interval, share * 100.0, bonus));
        }
        // Each skill's own lines (Frostclaw's conversion, Sin of the Fallen's Wilt) count for it alone.
        std::vector<ModDB> skillDbs(n, troopDb);
        for (std::size_t i = 0; i < n; ++i)
            for (Mod m : s.minionSkills[i].own) {
                m.requiredTags |= troopTags;
                m.skillScope = s.name;
                // "For every 1 Beam(s)": the troop's +N Beams (owner, 2026-11-03), steps adding into one bonus.
                if (m.per && m.per->var == "additional beams") {
                    const double beams = std::max(0.0, troopDb.sum(ModType::Base, {"Beams"}, skillCtx(s.minionSkills[i])));
                    m.value *= std::floor(beams / std::max(1.0, m.per->per));
                    m.per.reset();
                }
                // "For every +1% Attack Speed" (Towering Mountains; owner, 2026-11-07): ASSUMED the Magus' increased Attack Speed
                // lines (yours with Minion words, its supports'), fractions counted.
                if (m.per && m.per->var == "attack speed") {
                    const double speed = std::max(0.0, troopDb.sum(ModType::Increased, {"AttackSpeed", "Speed"}, skillCtx(s.minionSkills[i])));
                    m.value *= speed / std::max(1e-9, m.per->per);
                    m.per.reset();
                    r.breakdown.add("Troops", std::format("{}: +{:.1f}% additional damage for its +{:g}% Attack Speed",
                                                                       s.minionSkills[i].name, m.value, speed));
                }
                skillDbs[i].add(std::move(m));
            }
        // Full Bloom (owner, 2026-11-04): 50% of the Magus' speed gain over its card is additional damage, by the skill's Attack or
        // Cast Speed: x1.54 speed is +27%. The Ultimate also gets Nourishment under Gentle Zephyr.
        if (magus && magusStat("FullBloom") > 0.0)
            for (std::size_t i = 0; i < n; ++i) {
                const MainSkill::MinionSkill& ms = s.minionSkills[i];
                const EvalContext mc = skillCtx(ms);
                const std::string_view speedStat = (ms.tags & bit(SkillTag::Attack)) ? "AttackSpeed" : "CastSpeed";
                const double gain = (1.0 + troopDb.sum(ModType::Increased, {speedStat, "Speed"}, mc) / 100.0) * troopDb.more({speedStat, "Speed"}, mc) - 1.0;
                if (gain > 0.0) {
                    Mod m = builtin("Damage", ModType::Additional, 50.0 * gain, "Full Bloom");
                    m.requiredTags = troopTags;
                    skillDbs[i].add(std::move(m));
                    r.breakdown.add("Troops", std::format("Full Bloom: +{:.1f}% additional damage for {}", 50.0 * gain, ms.name));
                }
                if (ms.ultimate && ultimateBonus > 0.0) {
                    Mod m = builtin("Damage", ModType::Additional, ultimateBonus, "Nourishment");
                    m.requiredTags = troopTags;
                    skillDbs[i].add(std::move(m));
                }
            }
        // Euphoria (Frost Release; owner's clip, 2026-11-04): each hit of the Magus' other skills takes a step, x1.81 down to
        // x1.21 at Lv. 20's 81% and 15, so the bonus is the steps' sum over the hits of a cycle. They all land inside its
        // Cold Penetration, which the average buff counts at its uptime: `together` puts that right.
        for (std::size_t i = 0; i < n; ++i) {
            const MainSkill::MinionSkill& ms = s.minionSkills[i];
            if (ms.euphoriaUses <= 0 || perSecond[i] <= 0.0) continue;
            double hitsPerSecond = 0.0, pen = 0.0;
            for (std::size_t j = 0; j < n; ++j)
                if (j != i) hitsPerSecond += perSecond[j] * useHits(s.minionSkills[j]);
            const int steps = std::min(ms.euphoriaUses, static_cast<int>(hitsPerSecond * ms.euphoriaSeconds));
            double sum = 0.0;
            for (int k = 0; k < steps; ++k) sum += std::max(0.0, ms.euphoriaPct - ms.euphoriaStep * k);
            for (const Mod& m : ms.buffs)
                if (m.stat == "Penetration") pen += m.value;
            const double uptime = std::min(1.0, perSecond[i] * ms.euphoriaSeconds);
            const double left = 100.0 - build.enemyResistance;
            const double together = left > 0.0 ? (left + pen) / (left + pen * uptime) : 1.0;
            const double average = sum / (hitsPerSecond / perSecond[i]) * together;
            r.breakdown.add("Troops", std::format("Euphoria: {} hits a cycle take {:g}% of steps: +{:.1f}% additional Hit Damage on average",
                                                  std::lround(hitsPerSecond / perSecond[i]), sum, average));
            for (std::size_t j = 0; j < n; ++j)
                if (j != i) {
                    Mod m = builtin("HitDamage", ModType::Additional, average, ms.name);
                    m.requiredTags = troopTags;
                    skillDbs[j].add(std::move(m));
                }
        }
        // Your main stats reach the skill's damage (owner, 2026-11-04): one sum, +0.5% additional a point, as your own
        // skills. ASSUMED: the Main Stat of the minion's skill, the one that deals the damage.
        auto mainStatFactor = [&](const MainSkill::MinionSkill& ms) {
            double total = 0.0;
            for (const std::string& st : ms.mainStats) total += attribute(st);
            return 1.0 + mainStatPerPoint * total / 100.0;
        };
        // Quantum Convergence (owner, 2026-11-06): the Life its own line consumes is the Life lost. ASSUMED: from full Life, each use
        // taking its share of what is left in the second. Config "troop life lost" (%) sets it.
        if (const double consume = base("TroopLifeConsume"); consume > 0.0 && !cfg.var("troop life lost")) {
            double uses = 0.0;
            for (const double each : perSecond) uses += each;
            cfg.vars["troop life lost"] = 100.0 * (1.0 - std::pow(std::max(0.0, 1.0 - consume / 100.0), uses));
            r.breakdown.add("Troops", std::format("{:.3g} uses a second consume {:.1f}% of a troop's Life", uses, *cfg.var("troop life lost")));
        }
        // Warden's Breastpin (owner, 2026-11-06): X% of your totals on top of the minions' own. ASSUMED: your rating is your main-hand
        // weapon's, or the Spell base without one, with your lines that name no skill.
        const double critShare = base("MinionCritShare") / 100.0;
        const EvalContext you{0, 0, &cfg, "", &resolver};
        const double yourRating = ((build.weapons.empty() ? kBaseSpellCritRating : build.weapons.front().critRating) + db.sum(ModType::Base, {"CritRating"}, you)) *
                                  (1.0 + db.sum(ModType::Increased, {"CritRating"}, you) / 100.0) * db.more({"CritRating"}, you);
        const double yourCritDamage = 100.0 + constants::kBaseCritDamagePct + db.sum(ModType::Base, {"CritDamage"}, you);
        // What applyConversions leaves, with the minions' "Adds X% of Physical Damage as Erosion Damage" and "can only deal" lines.
        auto troopPortions = [&](const DamageByType& raw, const std::vector<Conversion>& conv, const ModDB& own, const EvalContext& mc) {
            std::vector<DamagePortion> portions = applyConversions(raw, conv);
            const std::size_t original = portions.size();
            for (const Mod& m : own.mods()) {
                if (m.stat != "GainAs" || !own.applies(m, mc)) continue;
                const auto sep = m.group.find('>');
                const auto from = damageTypeMaskFromString(m.group.substr(0, sep));
                const auto to = damageTypeMaskFromString(m.group.substr(sep + 1));
                if (!from || !to) continue;
                const double share = own.effectiveValue(m, mc) / 100.0;
                for (DamageType t : kAllDamageTypeList) {
                    if (bit(t) != *to) continue;
                    for (std::size_t k = 0; k < original; ++k)
                        if (bit(portions[k].type) & *from)
                            portions.push_back({t, static_cast<DamageTypeMask>(portions[k].history | *to),
                                                {portions[k].damage.min * share, portions[k].damage.max * share}});
                }
            }
            for (const Mod& m : own.mods())
                if (m.stat == "MinionOnlyDealDamage" && own.applies(m, mc))
                    if (const auto only = damageTypeMaskFromString(m.group))
                        std::erase_if(portions, [&](const DamagePortion& p) { return !(bit(p.type) & *only); });
            return portions;
        };
        double perTroop = 0.0;
        std::vector<double> sheetHit(n, 0.0), sheetCritChance(n, 0.0), sheetCritMultiplier(n, 1.0);   // for the sheet below
        for (std::size_t i = 0; i < n; ++i) {
            const MainSkill::MinionSkill& ms = s.minionSkills[i];
            const ModDB& own = skillDbs[i];
            const EvalContext mc = skillCtx(ms);
            std::vector<Conversion> conv;
            for (const Mod& m : own.mods()) {
                if (m.stat != "ConvertDamage" || !troopDb.applies(m, mc)) continue;
                const auto sep = m.group.find('>');
                const auto from = damageTypeMaskFromString(m.group.substr(0, sep));
                const auto to = damageTypeMaskFromString(m.group.substr(sep + 1));
                if (!from || !to) continue;
                Conversion c{DamageType::Physical, DamageType::Physical, troopDb.effectiveValue(m, mc)};
                for (DamageType d : kAllDamageTypeList) {
                    if (*from == bit(d)) c.from = d;
                    if (*to == bit(d)) c.to = d;
                }
                conv.push_back(c);
            }
            EvalContext tc = mc;
            tc.damageTypes = bit(ms.damageType);
            const double baseDamage = s.minionBaseDamage * ms.baseDamagePct / 100.0;
            DamageByType raw{};
            raw[index(ms.damageType)] = {baseDamage + troopDb.sum(ModType::Base, {"AddedDamageMin"}, tc) * ms.addedDamageEffectiveness,
                                         baseDamage + troopDb.sum(ModType::Base, {"AddedDamageMax"}, tc) * ms.addedDamageEffectiveness};
            double hit = 0.0;
            if (ms.persistent) {
                // Damage over time while the troop keeps casting it: no crit, Double Damage or armor.
                double dot = 0.0;
                for (const DamagePortion& p : troopPortions(raw, conv, own, mc)) {
                    const DamageType t = mitigatedAs(p.type);
                    EvalContext hc = mc, fc = mc;
                    hc.damageTypes = p.history;
                    fc.damageTypes = bit(t);
                    double v = p.damage.avg() * (1.0 + own.sum(ModType::Increased, {"Damage", "DotDamage"}, hc) / 100.0) *
                               own.more({"Damage", "DotDamage"}, hc) * own.more({"DamageTaken"}, fc);
                    if (t != DamageType::Physical) v *= 1.0 - (enemyRes(own, fc)) / 100.0;
                    dot += v;
                }
                dot *= levelFactor * mainStatFactor(ms);
                if (ms.persistentSeconds > 0.0) dot *= std::min(1.0, perSecond[i] * ms.persistentSeconds);
                if (perSecond[i] > 0.0) perTroop += dot;
                sheetHit[i] = dot;
                r.breakdown.add("Troops", std::format("{}: {:g}% of Base Damage a second while it is cast, {:.4g} a second", ms.name,
                                                      ms.baseDamagePct, dot));
                continue;
            }
            for (const DamagePortion& p : troopPortions(raw, conv, own, mc)) {
                const DamageType t = mitigatedAs(p.type);
                EvalContext hc = mc, fc = mc;
                hc.damageTypes = p.history;
                fc.damageTypes = bit(t);
                double v = p.damage.avg() * (1.0 + own.sum(ModType::Increased, {"Damage", "HitDamage"}, hc) / 100.0) *
                           own.more({"Damage", "HitDamage"}, hc) * own.more({"DamageTaken", "HitDamageTaken"}, fc);
                if (cfg.flag("frostbitten") && t == DamageType::Cold) v *= 1.0 + r.frostbiteRating / 100.0 * frostbiteEffect(fc);
                if (t != DamageType::Physical)
                    v *= 1.0 - (enemyRes(troopDb, fc)) / 100.0;
                v *= 1.0 - enemyArmor(troopDb, t, fc) / 100.0;
                hit += v;
            }
            const double rating = (s.minionCritRating + troopDb.sum(ModType::Base, {"CritRating"}, mc)) *
                                  (1.0 + troopDb.sum(ModType::Increased, {"CritRating"}, mc) / 100.0) * troopDb.more({"CritRating"}, mc) +
                                  critShare * yourRating;
            const double chance = std::clamp(rating * kCritChancePerRating, 0.0, kMaxCritChance);
            const double critMultiplier = (s.minionCritDamage + troopDb.sum(ModType::Base, {"CritDamage"}, mc) + critShare * yourCritDamage) / 100.0 *
                                          troopDb.more({"CritHitDamage", "CritDamageTaken"}, mc);
            // Fiend Crown (owner, 2026-11-06): a Critical Strike's damage roll is Lucky, min + 2/3 of the range.
            double luckyRoll = 1.0;
            if (const auto& roll = raw[index(ms.damageType)]; own.flag("MinionLuckyOnCrit", mc) && roll.avg() > 0.0)
                luckyRoll = (roll.min + (roll.max - roll.min) * 2.0 / 3.0) / roll.avg();
            const double doubleChance = std::clamp(own.sum(ModType::Base, {"DoubleDamageChance"}, mc) / 100.0, 0.0, 1.0);
            hit *= levelFactor * mainStatFactor(ms) * ((1.0 - chance) + chance * critMultiplier * luckyRoll) * (1.0 + doubleChance);
            sheetHit[i] = hit;
            sheetCritChance[i] = chance;
            sheetCritMultiplier[i] = critMultiplier;
            // Blitz Strike's bonus on the next Burst Hammer: the share of Burst Hammers that follow one.
            double next = 1.0;
            for (std::size_t j = 0; j < n; ++j)
                if (s.minionSkills[j].nextBonusPct > 0.0 && perSecond[i] > 0.0 &&
                    normalizeText(s.minionSkills[j].nextSkill) == normalizeText(ms.name))
                    next *= 1.0 + s.minionSkills[j].nextBonusPct / 100.0 * std::min(1.0, perSecond[j] / perSecond[i]);
            // Minions' Multistrike works as yours (owner, 2026-11-05): a chain's extra attacks deal (1 + increment)^count at
            // +20% Attack Speed, on Attack skills, with no chance unless a line gives it. A cooldown skill's chain costs no time.
            double chainFactor = 1.0;
            if (const double msChance = std::max(0.0, own.sum(ModType::Base, {"MultistrikeChance"}, mc) / 100.0);
                msChance > 0.0 && (ms.tags & bit(SkillTag::Attack))) {
                const double increment = own.sum(ModType::Base, {"MultistrikeIncrement"}, mc) / 100.0 * own.more({"MultistrikeIncrement"}, mc);
                const double initial = std::floor(std::max(0.0, own.sum(ModType::Base, {"MultistrikeInitialCount"}, mc)));
                const double full = std::floor(msChance), extra = msChance - full;
                // Iron and Bloom (owner, 2026-11-07): a proc gives a strike the damage of the chain's last strike.
                const double proc = std::clamp(own.sum(ModType::Base, {"MaxMultistrikeProc"}, mc) / 100.0, 0.0, 1.0);
                auto chain = [&](double length) {
                    double total = 0.0;
                    const double last = std::pow(1.0 + increment, length - 1.0);
                    for (double k = 0; k < length; ++k) {
                        const double strike = std::pow(1.0 + increment, std::min(k + initial, length - 1.0));
                        total += strike + proc * (last - strike);
                    }
                    return total;
                };
                const double damage = (1.0 - extra) * chain(full + 1.0) + extra * chain(full + 2.0);
                const double speedInc = own.sum(ModType::Increased, {"AttackSpeed", "Speed"}, mc);
                const double time = 1.0 + msChance * (1.0 + speedInc / 100.0) / (1.0 + (speedInc + kMultistrikeAttackSpeed) / 100.0);
                chainFactor = ms.cooldown > 0.0 ? damage : damage / time;
                r.breakdown.add("Troops", std::format("{}: Multistrike {:.0f}%, +{:.1f}% increment: x{:.3f}", ms.name, msChance * 100.0,
                                                      increment * 100.0, chainFactor));
            }
            perTroop += perSecond[i] * hit * useHits(ms) * next * chainFactor;
            if (i == 0) {
                r.averageHit = hit;
                r.critChance = chance;
                r.critMultiplier = critMultiplier;
            }
            r.breakdown.add("Troops", std::format("{}: {:g}% of Base Damage, {:.4g} a hit with crit ({:.1f}% crit, x{:.2f}), "
                                                  "{:.3g} hits a use{}", ms.name, ms.baseDamagePct, hit, chance * 100.0,
                                                  critMultiplier, useHits(ms), next > 1.0 ? std::format(", x{:.3f} after Blitz Strike", next) : ""));
            if (doubleChance > 0.0) r.breakdown.add("Troops", std::format("{}: {:.0f}% Double Damage", ms.name, doubleChance * 100.0));
        }
        r.hitDps = r.dps = perTroop * s.troops * alive;
        // The troops' Ignite, Wilt and Trauma, as yours (addAilments): base ailment damage from their lines, a chance per
        // hit landing, stacks over the ailment's duration up to the dummy's limit, scaled by the level and the troops'
        // damage, DoT and ailment lines (not Spell or Hit ones), the enemy's damage taken and resistance.
        struct TroopAilment {
            const char* name;
            const char* damageStat;
            DamageType type;
            double duration, maxStacks;
        };
        static constexpr TroopAilment kTroopAilments[] = {
            {"ignite", "IgniteDamage", DamageType::Fire, 4.0, 1.0},
            {"wilt", "WiltDamage", DamageType::Erosion, 1.5, 30.0},
            {"trauma", "TraumaDamage", DamageType::Physical, 4.0, 1.0},
        };
        for (const TroopAilment& a : kTroopAilments) {
            std::vector<double> applied(n, 0.0), perStack(n, 0.0);
            double total = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const ModDB& own = skillDbs[i];
                const EvalContext mc = skillCtx(s.minionSkills[i]);
                if (std::string_view(a.name) == "wilt" && own.flag("CannotInflictWilt", mc)) continue;
                auto group = [&](std::string_view stat) {
                    double v = 0.0;
                    for (const Mod& m : own.mods())
                        if (m.stat == stat && m.group == a.name && own.applies(m, mc)) v += own.effectiveValue(m, mc);
                    return v;
                };
                const double base = (group("AilmentBaseMin") + group("AilmentBaseMax")) / 2.0 + group("MinionAilmentBase");
                const double chance = std::clamp((group("AilmentChance") + group("MinionAilmentChance")) / 100.0, 0.0, 1.0);
                if (base <= 0.0 || chance <= 0.0) continue;
                double durationInc = 1.0, durationMore = 1.0;
                for (const Mod& m : own.mods()) {
                    if (m.stat != "AilmentDuration" || (!m.group.empty() && m.group != a.name) || !own.applies(m, mc)) continue;
                    if (m.type == ModType::Additional) durationMore *= 1.0 + own.effectiveValue(m, mc) / 100.0;
                    else durationInc += own.effectiveValue(m, mc) / 100.0;
                }
                applied[i] = s.troops * alive * perSecond[i] * useRolls(s.minionSkills[i]) * chance * a.duration * durationInc * durationMore;
                total += applied[i];
                EvalContext dot = mc;
                dot.damageTypes = bit(a.type);
                dot.skillTags &= ~bit(SkillTag::Spell);
                double v = base * levelFactor * mainStatFactor(s.minionSkills[i]) * (1.0 + own.sum(ModType::Increased, {"Damage", "DotDamage", "AilmentDamage", a.damageStat}, dot) / 100.0) *
                           own.more({"Damage", "DotDamage", "AilmentDamage", a.damageStat}, dot) * own.more({"DamageTaken"}, dot);
                if (a.type != DamageType::Physical)
                    v *= 1.0 - (enemyRes(own, dot)) / 100.0;
                perStack[i] = v;
            }
            if (total <= 0.0) continue;
            const double share = std::min(1.0, a.maxStacks / total);
            double v = 0.0;
            for (std::size_t i = 0; i < n; ++i) v += applied[i] * share * perStack[i];
            r.ailments.push_back({a.name, v, total * share, 0.0});
            r.dps += v;
            r.breakdown.add("Troops", std::format("{}: {:.2f} stacks on the dummy -> {:.4g} DPS", a.name, total * share, v));
        }
        // The sheet (owner, 2026-11-07): like your own, a group for each troop or Magus skill, every row from the sums its damage
        // above uses (its own lines, the minions' and the enemy's), with their sources.
        {
            SheetRows w{r.sheet};
            auto num = [](double v, int decimals) { return std::format("{:.{}f}", v, decimals); };
            w.add("Overall", std::string(magus ? "Spirit Magus" : "Synthetic Troop") + " DPS", std::format("{:.4g}", r.dps));
            w.add("Overall", "Main skill", std::format("{} (level {})", s.name, s.level));
            {
                SheetStat& row = w.add("Overall", magus ? "Spirit Magi" : "Synthetic Troops", std::format("{}", s.troops));
                if (alive < 1.0) row.sources.push_back({"Each one up", SheetRows::pct(alive * 100.0) + " of the time"});
            }
            {
                SheetStat& row = w.add("Overall", "Base Damage", std::format("{:g}", s.minionBaseDamage));
                if (levelFactor != 1.0)
                    row.sources.push_back({std::format("Levels past 20 (Lv. {})", s.level), std::format("x{:.3f} additional", levelFactor)});
            }
            if (magus) {
                w.add("Overall", "Stage", std::format("{}", s.magusStage));
                SheetStat& row = w.add("Overall", "Enhanced Skill Chance", SheetRows::pct(enhancedChance * 100.0));
                if (magusStat("EnhancedChanceZero") > 0.0) {
                    row.sources.push_back({"A line sets it to 0%", ""});
                } else {
                    if (s.magusStage >= 2) row.sources.push_back({"Stage 2 or higher", "+30%"});
                    if (worldWithin > 0.0) row.sources.push_back({"World Within", std::format("{:+g}%", worldWithin)});
                    w.sources(row, troopDb, ModType::Base, {"EnhancedSkillChance"}, magusCtx, true);
                }
            } else if (command > 0.0) {
                SheetStat& row = w.add("Overall", "Command", std::format("{:.1f}", command));
                row.sources.push_back({"+3% additional damage a point", SheetRows::pct(3.0 * command) + " additional"});
            }
            if (recasts > 0.0) w.add("Overall", s.name + " casts per second", num(recasts, 2) + " /s");
            const std::size_t firstOptional = r.sheet.size();

            const SheetRows::Filter generic = [](const Mod& m) { return m.damageTypes == 0; };
            auto ofType = [](DamageType t) -> SheetRows::Filter { return [t](const Mod& m) { return (m.damageTypes & bit(t)) != 0; }; };
            for (std::size_t i = 0; i < n; ++i) {
                const MainSkill::MinionSkill& ms = s.minionSkills[i];
                if (perSecond[i] <= 0.0) continue;   // not used in this setup (a Merged Magus' Base Skill under Whirlwind Tango)
                const ModDB& own = skillDbs[i];
                const EvalContext mc = skillCtx(ms);
                auto typed = [&](DamageType t) {
                    EvalContext c = mc;
                    c.damageTypes = bit(t);
                    return c;
                };
                const std::string& group = ms.name;
                const bool attack = (ms.tags & bit(SkillTag::Attack)) != 0;
                const std::string kind = attack ? "Attack" : "Spell";
                const char* speedStat = attack ? "AttackSpeed" : "CastSpeed";
                {
                    SheetStat& row = w.add(group, "Uses per second", num(perSecond[i], 2) + " /s");
                    if (ms.cooldown > 0.0) row.sources.push_back({"Card cooldown", std::format("{:g} s", ms.cooldown)});
                    row.sources.push_back({kind + " Speed with its bonuses", num(speeds[i], 2) + " /s"});
                    if (ms.withSummon) row.sources.push_back({"Used with each cast of " + s.name, ""});
                    if (ms.enhanced) row.sources.push_back({"An Enhanced use, by the Enhanced Skill Chance", ""});
                    if (useHits(ms) != 1.0) row.sources.push_back({"Hits a use", std::format("{:.3g}", useHits(ms))});
                }
                // A skill that deals no damage itself (Gold Rush's buff): its speed and cooldown only.
                if (ms.baseDamagePct <= 0.0) {
                    w.bonus(group, kind + " Speed Bonus", troopDb, ModType::Increased, {speedStat, "Speed"}, mc);
                    w.additional(group, kind + " Speed Additional Bonus", troopDb, {speedStat, "Speed"}, mc);
                    if (ms.cooldown > 0.0) {
                        w.bonus(group, "Cooldown Recovery Speed", troopDb, ModType::Increased, {"CooldownRecoverySpeed"}, mc);
                        w.additional(group, "Cooldown Recovery Speed Additional Bonus", troopDb, {"CooldownRecoverySpeed"}, mc);
                    }
                    continue;
                }
                if (ms.persistent) {
                    SheetStat& row = w.add(group, "Damage a second", SheetRows::compact(sheetHit[i]));
                    row.sources.push_back({std::format("{:g}% of Base Damage a second, after every bonus and the enemy", ms.baseDamagePct), ""});
                } else {
                    SheetStat& row = w.add(group, "Average hit", SheetRows::compact(sheetHit[i]));
                    row.sources.push_back({std::format("{:g}% of Base Damage, with crit and Double Damage, after the enemy", ms.baseDamagePct), ""});
                }
                const std::initializer_list<std::string_view> damageStats = {"Damage", ms.persistent ? "DotDamage" : "HitDamage"};
                w.bonus(group, "Damage Bonus", own, ModType::Increased, damageStats, typed(ms.damageType), generic);
                for (DamageType t : kAllDamageTypeList)
                    w.bonus(group, std::format("{} Damage Bonus", toString(t)), own, ModType::Increased, damageStats, typed(t), ofType(t));
                w.additional(group, "Additional Damage Bonus", own, damageStats, typed(ms.damageType), generic);
                for (DamageType t : kAllDamageTypeList)
                    w.additional(group, std::format("Additional {} Damage", toString(t)), own, damageStats, typed(t), ofType(t));
                w.bonus(group, kind + " Speed Bonus", troopDb, ModType::Increased, {speedStat, "Speed"}, mc);
                w.additional(group, kind + " Speed Additional Bonus", troopDb, {speedStat, "Speed"}, mc);
                if (ms.cooldown > 0.0) {
                    w.bonus(group, "Cooldown Recovery Speed", troopDb, ModType::Increased, {"CooldownRecoverySpeed"}, mc);
                    w.additional(group, "Cooldown Recovery Speed Additional Bonus", troopDb, {"CooldownRecoverySpeed"}, mc);
                }
                if (!ms.persistent) {
                    {
                        SheetStat& row = w.add(group, kind + " Critical Strike Chance", num(sheetCritChance[i] * 100.0, 2) + "%");
                        row.sources.push_back({"Minion base rating", num(s.minionCritRating, 0)});
                        w.sources(row, troopDb, ModType::Base, {"CritRating"}, mc, false);
                        if (critShare > 0.0)
                            row.sources.push_back({std::format("{:g}% of your rating", critShare * 100.0), num(critShare * yourRating, 0)});
                    }
                    {
                        SheetStat& row = w.add(group, kind + " Critical Strike Rating Bonus", "");
                        row.value = SheetRows::pct(w.sources(row, troopDb, ModType::Increased, {"CritRating"}, mc, true));
                        w.sources(row, troopDb, ModType::Additional, {"CritRating"}, mc, true);
                    }
                    {
                        SheetStat& row = w.add(group, kind + " Critical Strike Damage", num(sheetCritMultiplier[i] * 100.0, 0) + "%");
                        row.sources.push_back({"Minion base", num(s.minionCritDamage, 0) + "%"});
                        w.sources(row, troopDb, ModType::Base, {"CritDamage"}, mc, true);
                        if (critShare > 0.0)
                            row.sources.push_back({std::format("{:g}% of yours", critShare * 100.0), std::format("{:+.4g}%", critShare * yourCritDamage)});
                        w.sources(row, troopDb, ModType::Additional, {"CritHitDamage"}, mc, true);
                    }
                }
                for (DamageType t : kAllDamageTypeList)
                    if (t != DamageType::Physical)
                        w.bonus(group, std::format("{} Penetration", toString(t)), troopDb, ModType::Base, {"Penetration"}, typed(t));
                w.bonus(group, "Armor DMG Mitigation Penetration", troopDb, ModType::Base, {"ArmorPenetration"}, typed(ms.damageType));
                if (!ms.persistent) {
                    w.bonus(group, "Double Damage Chance", own, ModType::Base, {"DoubleDamageChance"}, mc);
                    if (attack) w.bonus(group, "Multistrike Chance", own, ModType::Base, {"MultistrikeChance"}, mc);
                }
            }

            // Used by the engine, not on the in-game sheet.
            const std::string engineOnly = "Not on the in-game sheet";
            if (!s.minionSkills.empty()) {
                EvalContext c = skillCtx(s.minionSkills.front());
                c.damageTypes = bit(s.minionSkills.front().damageType);
                w.additional(engineOnly, "Enemy damage taken", troopDb, {"DamageTaken", "HitDamageTaken"}, c);
            }
            const auto made = build.skillLevelMakeup.find(s.name);
            if (const auto level = build.skillLevels.find(s.name); made != build.skillLevelMakeup.end() && level != build.skillLevels.end()) {
                SheetStat& row = w.add(engineOnly, "Skill Level: " + s.name, num(level->second, 0));
                row.sources.push_back({"Gem level", num(made->second.gem, 0)});
                if (made->second.fixed) row.sources.push_back({"Level set by the gear line that gives it; Skill Level lines do not raise it", ""});
                else w.sources(row, db, ModType::Base, {"SkillLevel"}, EvalContext{made->second.tags, 0, &build.config, "", nullptr}, false);
            }
            w.keepUsed(firstOptional, [](const SheetStat& row) {
                return row.name.ends_with("per second") || row.name == "Average hit" || row.name == "Damage a second" ||
                       row.name.ends_with("Critical Strike Chance") || row.name.ends_with("Critical Strike Damage");
            });
        }
        r.castsPerSecond = 0.0;
        r.breakdown.add("DPS", std::format("{:.3g} troops x {:.4g} = {:.4g} DPS", s.troops * alive, perTroop, r.dps));
        return r;
    }();

    // --- Speed and projectiles ---------------------------------------------------------------------
    const double castInc = db.sum(ModType::Increased, {"CastSpeed", "Speed"}, ctx);
    const double castMore = db.more({"CastSpeed", "Speed"}, ctx);
    r.castsPerSecond = std::min(kMaxActionsPerSecond, s.baseCastSpeed * (1.0 + castInc / 100.0) * castMore) * loopShare;
    // Scorching Beam's Fire Explosion comes once per trip to max (owner): "for every explosion ... recently" counts
    // those of the last 4 s.
    if (spendsChannel && s.spellParts.size() >= 2 && !cfg.var("explosions recently"))
        cfg.vars["explosions recently"] = kRecentlySeconds * r.castsPerSecond / channelRounds;
    // Immolating World: the main skill cast once per interval, the interval shortened by Cast Speed, while the three
    // max Blessing stacks (permanent ones included) add up to the threshold. Only the trigger counts (owner).
    // Mia's dummy runs (2026-10-29): additional Cast Speed counts, and the interval rounds to the NEAREST frame at 30 a
    // second, with no minimum (breakpoints at x2.308, x3.333 and x6.0 total speed confirmed: +25% at 4.66 -> 4.44
    // frames, x1.5 at 2.67 -> 2.46). Her older "+8% additional changed nothing" test does not fit and is unexplained.
    // ASSUMED (owner, 2026-10-29): the trigger is the gear's, not the skill's, so Cast Speed for the supported skill only
    // (Quick Decision, a skill's own lines) does not shorten it.
    const auto characterOnly = [](const Mod& m) { return m.skillScope.empty(); };
    double triggerInc = 0.0;
    for (const auto& c : db.contributions(ModType::Increased, {"CastSpeed", "Speed"}, ctx))
        if (characterOnly(*c.mod)) triggerInc += c.value;
    const double triggerMore = db.more({"CastSpeed", "Speed"}, ctx, characterOnly);
    struct BlessingTriggerTiming {
        double timer = 0.0, speed = 0.0, interval = 0.0, frames = 0.0;
    };
    std::optional<BlessingTriggerTiming> triggerTiming;   // for the Sheet: the interval and its breakpoints
    [&]() TOB_NOINLINE {
    for (const Mod& m : db.mods()) {
        if (m.stat != "BlessingTrigger" || m.value <= 0.0 || !db.applies(m, ctx)) continue;
        const double maxStacks = maxFocus + maxAgility + maxTenacity + base("AdditionalFocusBlessing") +
                                 base("AdditionalAgilityBlessing") + base("AdditionalTenacityBlessing");
        if (maxStacks < std::stod(m.group)) continue;
        const double interval = m.value / ((1.0 + triggerInc / 100.0) * triggerMore);
        const double frames = std::max(1.0, std::round(interval * kFramesPerSecond));
        r.castsPerSecond = std::min(kMaxActionsPerSecond, kFramesPerSecond / frames);
        triggerTiming = BlessingTriggerTiming{m.value, (1.0 + triggerInc / 100.0) * triggerMore, interval, frames};
        r.breakdown.add("Speed", std::format("Triggered once every {:g} s at {:g} max Blessing stacks, shortened by Cast Speed "
                                             "to {:.3f} s, rounded to {:g} frames",
                                             m.value, maxStacks, interval, frames));
    }

    // Terra (tlidb manual, owner 2026-10-28). One Terra at a time; a recast replaces it, so the player recasts as each
    // Terra ends and it is always up. A cast consumes all Terra Charge stacks; each adds the card's bonus ("+26% additional
    // damage for every Terra Charge consumed", the bonuses adding up) for that Terra's whole duration. Stacks restored
    // during one Terra: a restore takes base / (1 + Terra Charge Recovery Speed bonuses) (Kingly Armor sets the speed
    // instead). ASSUMED: the player recasts when the Terra ends, not when charges are full; skills with no stated
    // duration (eruption skills) are recast at full charges. Config "terra charges consumed" sets the count.
    //
    // Selena (owner, 2026-10-28): Activation Medium: Terra recasts the Terra as soon as the charges are full, and builds
    // with The Cycle I Resist cast that way too; a recast before the Terra ends reaps part of its remaining duration.
    // Config "terra recast interval" sets the seconds between casts. Layered Hem adds Max Spell Burst to the max charges
    // (up to its cap); The Cycle I Resist adds a share of Crit Rating bonuses to Terra Skill Duration; Artificial Moon
    // makes each consumed charge worth its value instead of the card's. ASSUMED: a recast is never sooner than the
    // card's Cooldown. Lonely Ensemble's Crimson Shades: one per N Max Spell Burst, up to the cap, each a copy of the
    // Terra with the charge bonus and less damage (owner); ASSUMED all are up and on the dummy (needs a dummy test).
    }();
    double terraCastRate = 0.0;
    // A skill's own buff stacks (Wilt Spike) sit at max while it keeps hitting (owner).
    // Arrow Einherjar's Advancement raises its Sentries' limit ("+5 buff stack upper limit").
    [&]() TOB_NOINLINE {
    if (const Mod* most = db.findOverride("SkillBuffMaxStacks", ctx); most && !cfg.var("skill buff stacks"))
        cfg.vars["skill buff stacks"] = most->value + base("SkillBuffMaxStacksBonus");
    // Languish changes the buff's effect: the card's per-stack damage bonus no longer applies (owner).
    if (flagSet("SkillBuffReplaced"))
        std::erase_if(db.mutableMods(), [](const Mod& m) {
            return m.stat == "Damage" && m.per && m.per->var == "skill buff stacks";
        });
    if ((s.tags & bit(SkillTag::Terra)) && s.terraChargeMax > 0.0) [&]() TOB_NOINLINE {
        double maxCharges = s.terraChargeMax + base("TerraChargeMax");
        if (const Mod* cap = db.findOverride("TerraChargeFromSpellBurst", ctx))
            maxCharges += std::min(base("MaxSpellBurst"), cap->value);
        maxCharges = std::max(0.0, maxCharges);
        double speed = 1.0 + db.sum(ModType::Increased, {"TerraChargeSpeed"}, ctx) / 100.0;
        if (const Mod* set = db.findOverride("TerraChargeSpeed", ctx)) speed = db.effectiveValue(*set, ctx) / 100.0;
        const double restore = speed > 0.0 ? s.terraChargeRestore / speed : 0.0;
        const double critShare = base("TerraDurationFromCritRating") / 100.0 * db.sum(ModType::Increased, {"CritRating"}, ctx);
        const double duration = s.terraDuration *
                                std::max(0.0, 1.0 + (db.sum(ModType::Increased, {"SkillEffectDuration"}, ctx) + critShare) / 100.0) *
                                db.more({"SkillEffectDuration"}, ctx);
        const double reapPct = base("TerraRecastReap");
        const double recovery = (1.0 + db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx) / 100.0) *
                                db.more({"CooldownRecoverySpeed"}, ctx);
        double cooldown = recovery > 0.0 ? s.cardCooldown / recovery : s.cardCooldown;
        if (s.cooldownFloor > 0.0) cooldown = std::max(cooldown, s.cooldownFloor);   // the card's limits
        if (s.cooldownCeiling > 0.0) cooldown = std::min(cooldown, s.cooldownCeiling);
        // Config "cast terra at full charges" (owner, 2026-11-05) casts every Terra skill that way.
        const bool castAtFull = cfg.flag("cast terra at full charges") || flagSet("TerraMedium") || reapPct > 0.0 || duration <= 0.0;
        double recast = castAtFull ? std::max(cooldown, maxCharges * restore) : duration;
        recast = std::max(1e-3, cfg.var("terra recast interval").value_or(recast));
        terraCastRate = 1.0 / recast;
        double consumed = maxCharges;
        if (restore > 0.0) consumed = std::min(maxCharges, std::floor(recast / restore + 1e-9));
        // Crimson Gash (tlidb hover; owner, 2026-11-05): consuming charges gives Gash for 3 s, each stack -40% Terra Charge Recovery
        // Speed and +12% additional Terra Skill Damage (multiplies), so the charges restored and the stacks settle over the casts.
        // Stacks add and each keeps its own timer; at 8 a new stack replaces the oldest (owner, 2026-11-05).
        // Below 0 the speed makes a charge take longer. ASSUMED: base x (1 + what is below 0), so -320% is 4.2 times as long; the
        // cast that consumes the charges has the stacks, and the Terra deals their bonus for the 3 s.
        const Mod* gashLine = nullptr;
        for (const Mod& m : db.mods())
            if (m.stat == "GashPerTerraCharge" && db.applies(m, ctx)) gashLine = &m;
        if (gashLine && restore > 0.0 && !db.findOverride("TerraChargeSpeed", ctx)) {
            constexpr double kGashSeconds = 3.0, kGashStacks = 8.0, kGashSpeed = 40.0, kGashDamage = 12.0;
            constexpr int kSettle = 32, kAverage = 32;
            const double perCharges = std::stod(gashLine->group), bonuses = db.sum(ModType::Increased, {"TerraChargeSpeed"}, ctx);
            auto stacksFrom = [&](double charges) { return std::floor(charges / perCharges + 1e-9) * gashLine->value; };
            auto chargeTime = [&](std::size_t stacks) {
                if (stacks == 0) return restore;
                const double bonus = bonuses - kGashSpeed * static_cast<double>(stacks);
                return bonus >= 0.0 ? s.terraChargeRestore / (1.0 + bonus / 100.0) : s.terraChargeRestore * (1.0 - bonus / 100.0);
            };
            const bool fixedGap = !castAtFull || cfg.var("terra recast interval").has_value();
            std::vector<double> timers;   // each stack's seconds left, the oldest first
            double gained = stacksFrom(cfg.var("terra charges consumed").value_or(maxCharges));
            double totalCharges = 0.0, totalRecast = 0.0, totalWeighted = 0.0, totalStacks = 0.0;
            for (int i = 0; i < kSettle + kAverage; ++i) {
                for (double k = 0; k < gained; ++k) timers.push_back(kGashSeconds);
                if (timers.size() > static_cast<std::size_t>(kGashStacks))
                    timers.erase(timers.begin(), timers.end() - static_cast<std::ptrdiff_t>(kGashStacks));
                const std::size_t held = timers.size();
                // To the next cast, in steps between stacks running out.
                double now = 0.0, restored = 0.0, weighted = 0.0;
                for (;;) {
                    const auto next = std::ranges::find_if(timers, [&](double left) { return left > now + 1e-9; });
                    const std::size_t stacks = static_cast<std::size_t>(timers.end() - next);
                    const double each = chargeTime(stacks);
                    const double target = fixedGap ? recast : std::max(cooldown, now + std::max(0.0, maxCharges - restored) * each);
                    const double end = stacks > 0 ? std::min(*next, target) : target;
                    restored = std::min(maxCharges, restored + (end - now) / each);
                    weighted += (end - now) * std::pow(1.0 + kGashDamage / 100.0, static_cast<double>(stacks));
                    now = end;
                    if (now >= target - 1e-9) break;
                }
                const double gap = std::max(now, 1e-3);
                const double charges = std::floor(restored + 1e-9);
                std::erase_if(timers, [&](double& left) { left -= gap; return left <= 1e-9; });
                if (i >= kSettle) {
                    totalCharges += charges;
                    totalRecast += gap;
                    totalWeighted += now > 0.0 ? weighted / now : 1.0;
                    totalStacks += static_cast<double>(held);
                }
                gained = stacksFrom(cfg.var("terra charges consumed").value_or(charges));
            }
            consumed = totalCharges / kAverage;
            recast = totalRecast / kAverage;
            terraCastRate = 1.0 / recast;
            Mod gash = builtin("Damage", ModType::Additional, (totalWeighted / kAverage - 1.0) * 100.0, "Gash");
            gash.requiredTags = bit(SkillTag::Terra);
            db.add(gash);
            r.breakdown.add("Terra", std::format("Gash: {:.1f} stacks after each cast, for {:g} s", totalStacks / kAverage, kGashSeconds));
        }
        if (!cfg.var("terra charges consumed")) cfg.vars["terra charges consumed"] = consumed;
        r.breakdown.add("Terra", std::format("{:g} max Terra Charge, one restored every {:.3g} s{}, cast every {:.3g} s: {:g} "
                                             "consumed per cast",
                                             maxCharges, restore,
                                             duration > 0.0 ? std::format(", Terra lasts {:.3g} s", duration) : std::string(),
                                             recast, cfg.var("terra charges consumed").value_or(0.0)));
        if (const Mod* moon = db.findOverride("TerraChargeBonus", ctx)) {
            const double perCharge = moon->value;
            for (Mod& m : db.mutableMods())
                if (m.per && m.per->var == "terra charges consumed" && m.source == "Skill: " + s.name) m.value = perCharge;
            r.breakdown.add("Terra", std::format("Artificial Moon: {:g}% additional damage per Terra Charge consumed", perCharge));
        }
        if (reapPct > 0.0 && duration > recast) {
            const double seconds = reapPct / 100.0 * (duration - recast);
            Mod reap = builtin("ReapSource", ModType::Base, seconds, "The Cycle I Resist");
            reap.group = "terracast|";
            db.add(reap);
        }
        const Mod* per = db.findOverride("CrimsonShadePer", ctx);
        const Mod* most = db.findOverride("CrimsonShadeMax", ctx);
        if (per && most && per->value > 0.0) {
            const double shades = std::min(most->value, std::floor(base("MaxSpellBurst") / per->value));
            const Mod* less = db.findOverride("CrimsonShadeDamage", ctx);
            const double each = 1.0 + (less ? less->value : 0.0) / 100.0;
            if (shades > 0.0) {
                db.add(builtin("Damage", ModType::Additional, shades * each * 100.0, "Crimson Shades"));
                r.breakdown.add("Terra", std::format("{:g} Crimson Shades, each a copy of the Terra at x{:.2f}", shades, each));
            }
        }
    }();
    // Eruptions: the Terra hits every interval, shortened by Cast Speed (plain only, like Immolating World, unless the
    // card says additional Cast Speed applies too); the recasts themselves deal no hit (the Terra does the damage).
    // Barrage skills (Fallen Star) also take Barrage Wave Interval (owner); Nether Grasp's interval is fixed (owner).
    if (s.eruptionInterval > 0.0) {
        const double speedFactor =
            s.eruptionFixed ? 1.0 : (1.0 + castInc / 100.0) * (s.eruptionMoreCastSpeed ? castMore : 1.0);
        double interval = s.eruptionInterval;
        if (s.tags & bit(SkillTag::Barrage))
            interval *= std::max(0.0, 1.0 + db.sum(ModType::Increased, {"BarrageWaveInterval"}, ctx) / 100.0);
        r.castsPerSecond = interval > 0.0 ? std::min(kMaxActionsPerSecond, speedFactor / interval) : kMaxActionsPerSecond;
        r.breakdown.add("Speed", std::format("Erupts every {:.3g} s{}: {:.3g} per second", interval,
                                             s.eruptionFixed ? "" : ", shortened by Cast Speed", r.castsPerSecond));
    }
    // An eruption (a wave) that finds Spell Burst full spends it for "+100% additional Hit Damage for these Fire Bombs
    // for each stack consumed" (owner, 2026-11-03): every hit of the part the card names in that wave (all its Comets,
    // the Fire Bombs, the Torrents, the Thunderstrike; "Area Damage": all of it). Spell Burst never casts the Terra
    // skill (owner), so only the waves spend it. It fills in 2 s at base Charge Speed, plus "chance to gain Spell Burst
    // Charge when using a skill" on every skill use (owner, 2026-11-03): the Terra skill's recasts and the casts of the
    // other skills ticked for Full DPS (such as a fast Path of Flames). Fills a second / waves a second take Max
    // Spell Burst x the bonus. Averaged over the waves, a multiplier on that part (waveBurstPart, "" = all).
    }();
    double waveBurst = 1.0;
    std::string waveBurstPart;
    for (const Mod& m : db.mods()) {
        if (m.stat != "WaveSpellBurst" || m.value <= 0.0 || r.castsPerSecond <= 0.0 || !db.applies(m, ctx)) continue;
        const double stacks = std::floor(base("MaxSpellBurst"));
        const double recharge = kSpellBurstRechargeSeconds / ((1.0 + db.sum(ModType::Increased, {"SpellBurstChargeSpeed"}, ctx) / 100.0) *
                                                              db.more({"SpellBurstChargeSpeed"}, ctx));
        const double uses = terraCastRate + otherUses();
        const double fills = stacks >= 1.0 ? (stacks / recharge + base("SpellBurstChargeOnCast") * uses) / stacks : 0.0;
        const double share = std::min(1.0, fills / r.castsPerSecond);
        waveBurst = 1.0 + share * m.value * stacks / 100.0;
        waveBurstPart = m.group;
        r.breakdown.add("Spell Burst", std::format("Eruptions spend full Spell Burst: {:.0f}% of {:.3g} a second, +{:g}% "
                                                   "additional Hit Damage for {} ({:g} stacks)", share * 100.0, r.castsPerSecond,
                                                   m.value * stacks, m.group.empty() ? "all its hits" : m.group, stacks));
    }
    auto waveBurstFor = [&](std::string part) {
        std::ranges::transform(part, part.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return waveBurstPart.empty() || part == waveBurstPart ? waveBurst : 1.0;
    };

    // Spell Sentries: each casts every sentryInterval s, sped up by Cast Frequency.
    if (sentry && !s.sentryWeaponSpeed) {
        const double frequency = sentryFrequency(ctx, castInc, castMore);
        r.castsPerSecond = sentries * std::min(kMaxActionsPerSecond, frequency / s.sentryInterval);
        r.breakdown.add("Speed", std::format("{:g} Sentries, each casting every {:g} s at x{:.3f} Cast Frequency: {:.3g} casts per "
                                             "second", sentries, s.sentryInterval, frequency, r.castsPerSecond));
    }

    // Youga's Spacetime Illusion (owner, 2026-10-30): each Illusion casts the main Spell skill (not a Channeled one)
    // once every 1.5 s at its Cast Frequency (Me and Myself: +13% per 5% Cooldown Recovery Speed or 2.5% additional),
    // or as fast as you cast it with Eeeendless Mana. Its casts are yours (Tangles, Spell Burst), each taking
    // "additional Spacetime Illusion Damage" (I'm an Illusion; Make it Quick: 70% of the Cast Speed bonuses, up to 300%;
    // Eeeendless Mana: 1.6% per 4% Cast Frequency). I'm an Illusion adds one and stops your own casts. The share of the
    // damage that is the Illusion's weights the casts. ASSUMED: steps of Cooldown Recovery Speed and Cast Frequency
    // round down.
    double illusionWeight = 1.0;
    [&]() TOB_NOINLINE {
    if (isMain && flagSet("SpacetimeIllusion") && (s.tags & bit(SkillTag::Spell)) && !(s.tags & bit(SkillTag::Channeled)) && !sentry) [&]() TOB_NOINLINE {
        const double illusions = 1.0 + std::max(0.0, base("SpacetimeIllusionLimit"));
        const double recoveryInc = db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx);
        const double recoveryMore = (db.more({"CooldownRecoverySpeed"}, ctx) - 1.0) * 100.0;
        const double frequencyInc = db.sum(ModType::Increased, {"IllusionCastFrequency"}, ctx) +
                                    base("IllusionFrequencyPerRecovery") *
                                        (std::floor(recoveryInc / 5.0) + std::floor(std::max(0.0, recoveryMore) / 2.5));
        const double frequency = (1.0 + frequencyInc / 100.0) * db.more({"IllusionCastFrequency"}, ctx);
        const double each = flagSet("IllusionUnlimited") ? r.castsPerSecond : std::min(kMaxActionsPerSecond, frequency / kIllusionInterval);
        for (const Mod& m : db.mods()) {
            if (!db.applies(m, ctx)) continue;
            if (m.stat == "IllusionDamageFromCastSpeed")
                db.add(builtin("SpacetimeIllusionDamage", ModType::Additional,
                               std::min(std::stod(m.group), m.value / 100.0 * castInc), "Make it Quick"));
            else if (m.stat == "IllusionDamagePerFrequency")
                db.add(builtin("SpacetimeIllusionDamage", ModType::Additional,
                               m.value * std::floor(std::max(0.0, frequencyInc) / std::stod(m.group)), "Eeeendless Mana"));
        }
        const double illusionMore = db.more({"SpacetimeIllusionDamage"}, ctx);
        const double own = flagSet("CannotCastMainSkill") ? 0.0 : r.castsPerSecond;
        const double illusionCasts = illusions * each;
        r.castsPerSecond = std::min(kMaxActionsPerSecond, own + illusionCasts);
        illusionWeight = own + illusionCasts > 0.0 ? (own + illusionCasts * illusionMore) / (own + illusionCasts) : 1.0;
        r.breakdown.add("Speed", std::format("{:g} Spacetime Illusion(s) casting {:.3g} a second each (x{:.3f} Cast Frequency{}), "
                                             "{:.3g} of your own: their casts x{:.3f} damage",
                                             illusions, each, frequency, flagSet("IllusionUnlimited") ? ", unlimited" : "", own,
                                             illusionMore));
    }();

    // "Triggers the Main Active Skill every 1.5 s" (owner, 2026-11-01): one more cast every interval, beside your own,
    // whatever the Cast Speed. ASSUMED: each is a full cast of the main skill, and "for Triggered Skills" lines do not
    // reach it (see docs/mechanics/needs-dummy-testing.md).
    if (!sentry && isMain) {
        double triggered = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "MainSkillTriggerInterval" && m.value > 0.0 && db.applies(m, ctx)) triggered += 1.0 / m.value;
        if (triggered > 0.0) {
            const double own = r.castsPerSecond;
            r.castsPerSecond = std::min(kMaxActionsPerSecond, own + triggered);
            r.breakdown.add("Speed", std::format("{:.3g} triggered casts a second on top of {:.3g} of your own", triggered, own));
        }
    }
    // A skill only a trigger casts (Gemma's Cold Pulse, Build.cpp): the trigger's rate, whatever the Cast Speed.
    if (const auto rate = build.config.var("triggered casts per second")) {
        r.castsPerSecond = std::min(kMaxActionsPerSecond, *rate);
        r.breakdown.add("Speed", std::format("Cast only by its trigger: {:.3g} a second", r.castsPerSecond));
    }

    // Life consumed recently (owner, 2026-11-01): the Life costs of the last 4 s, as % of Max Life: "on skill use" lines
    // per cast of the main skill (casts per second from the first pass), "per second" lines. ASSUMED: current Life stays at Max Life (regeneration keeps it
    // up), and only the main skill's casts count. Config "life consumed recently" (%) sets it.
    // The skill's cost (owner, 2026-11-06): its Mana Cost is fixed at every level, raised by its supports' multipliers and cost lines.
    // ASSUMED: (the card's Mana Cost x supports + flat Skill Cost) x Skill Cost bonuses. It is Mana, or Life with "Converts 100% of Mana
    // Cost to Life Cost". Config "mana consumed recently" sets the Mana of the last 4 s.
    const double skillCost = std::max(0.0, (s.manaCost + base("SkillCost")) * (1.0 + db.sum(ModType::Increased, {"SkillCost"}, ctx) / 100.0) *
                                               db.more({"SkillCost"}, ctx));
    const bool costsLife = flagSet("ManaCostToLife");
    if (!cfg.var("mana consumed recently"))
        cfg.vars["mana consumed recently"] = costsLife ? 0.0 : skillCost * cfg.var("casts per second").value_or(r.castsPerSecond) * kRecentlySeconds;
    if (!cfg.var("life consumed recently")) {
        double perCast = 0.0, perSecond = 0.0;
        if (const double maxLife = cfg.var("max life").value_or(0.0); costsLife && maxLife > 0.0) perCast += skillCost / maxLife * 100.0;
        for (const Mod& m : db.mods()) {
            if (!db.applies(m, ctx)) continue;
            if (m.stat == "LifeConsumedPerCast") perCast += m.value;
            else if (m.stat == "LifeConsumedPerSecond") perSecond += m.value;
        }
        // Casts from the first pass (an attack's rate is worked out later in this one).
        const double casts = cfg.var("casts per second").value_or(r.castsPerSecond);
        cfg.vars["life consumed recently"] = kRecentlySeconds * (perCast * casts + perSecond);
    }
    if (!cfg.var("life points consumed recently"))
        cfg.vars["life points consumed recently"] = *cfg.var("life consumed recently") / 100.0 * cfg.var("max life").value_or(0.0);

    // Projectiles fired (owner, 2026-10-27): the card's base, +1 per +1 Projectile Quantity unless the card rules it
    // out; Homing Frost Bolt adds a bolt per 2 Quantity (its card). Of those, the dummy takes them all only with a
    // Shotgun Effect (the card's falloff, or a support's), later ones at (100 - falloff)% (confirmed); otherwise one.
    // Config var "projectiles hitting the dummy" caps it (spread, angles).
    }();
    double fired = s.baseProjectiles;
    // Eruption skills: the hits of one eruption ("Each wave rains down 3 Comet(s)"). Fallen Star's Comets fall anywhere in
    // the Terra, so 1-3 land on the dummy (owner's clip); Config "projectiles hitting the dummy" lowers it.
    if (s.eruptionHits > 0.0)
        fired = s.eruptionHits;
    else if (s.extraProjectilePer > 0)
        fired += std::min<double>(s.extraProjectileCap, std::floor(base("ProjectileQuantity") / s.extraProjectilePer));
    else if (s.projectileQuantityApplies)
        fired += std::max(0.0, std::floor(base("ProjectileQuantity")));
    // "+1 Base Projectile Quantity" (Arrow Einherjar's Arrowstorm) adds to the card's base, even where Projectile
    // Quantity bonuses do not count.
    if (s.eruptionHits <= 0.0) fired += base("BaseProjectileQuantity");
    // Beams that can hit the same enemy (owner, 2026-11-03: High Energy Beam's all hit, with its Shotgun Effect).
    if (s.beamsHitSame) fired += std::max(0.0, std::floor(base("Beams")));
    // "Projectile Quantity is fixed at 1": that many, whatever the Quantity bonuses (owner, 2026-11-03).
    if (const double fixedCount = base("BaseProjectilesFixed"); fixedCount > 0.0) fired = fixedCount;
    const double supportFalloff = base("ShotgunFalloff");
    const bool shotgun = s.hasShotgun || supportFalloff > 0.0;
    const double falloffPct = supportFalloff > 0.0 ? supportFalloff : s.shotgunFalloffPct;
    double projectiles = shotgun ? fired : std::min(fired, 1.0);   // landing on the dummy
    // A bomb fires its projectiles in all directions; Radiation Effect fires them all at the target (owner, 2026-11-07).
    // How many reach the dummy depends on the skill and how the bombs land, so the user sets it (owner): Config "bomb
    // projectiles hitting the dummy", 1 by default (all with Radiation Effect), up to what the Shotgun Effect allows.
    if (throwsBombs) {
        const double aimed = flagSet("BombsAimed") ? projectiles : std::min(projectiles, 1.0);
        projectiles = std::clamp(cfg.var("bomb projectiles hitting the dummy").value_or(aimed), 1.0, projectiles);
    } else if (const auto cap = cfg.var("projectiles hitting the dummy")) {
        projectiles = std::clamp(*cap, 1.0, projectiles);
    }
    // Frost Spike (owner, 2026-10-28): its projectiles are the Icy Blades fired on each thrust hit, 2 plus the card's
    // own +1 at 60 Frostbite Rating (bonuses add none). They do not hit the thrust's target, but all are counted as
    // hitting (owner: packs); Config "icy blades hitting the dummy" lowers it. Later blades fall off only with a
    // Shotgun Effect (Glaciate). The thrust stays one hit.
    double partProjectileHits = 1.0;
    if (!s.projectileComponent.empty()) {
        const double own = std::max(0.0, base("OwnProjectileQuantity"));
        cfg.vars["own projectile quantity"] = own;
        fired = s.baseProjectiles + own;
        const double landing = std::clamp(cfg.var("icy blades hitting the dummy").value_or(fired), 0.0, fired);
        const double later = shotgun ? (1.0 - falloffPct / 100.0) * db.more({"ShotgunSubsequent"}, ctx) : 1.0;
        partProjectileHits = landing < 1.0 ? landing : 1.0 + (landing - 1.0) * later;
        projectiles = 1.0;
        r.breakdown.add("Speed", std::format("{:g} {}s per thrust hit, {:g} hit the dummy, {:.3g} hits' worth", fired,
                                             s.projectileComponent, landing, partProjectileHits));
    }
    r.projectiles = projectiles;
    if (fired > 1.0)
        r.breakdown.add("Speed", std::format("{:g} projectiles fired, {:g} hit the dummy{}", fired, projectiles,
                                             shotgun ? std::format(" (Shotgun Effect, later ones at {:g}%)", 100.0 - falloffPct)
                                                     : " (no Shotgun Effect)"));
    r.doubleDamageChance = std::min(1.0, base("DoubleDamageChance") / 100.0);
    r.tripleDamageChance = std::clamp(base("TripleDamageChance") / 100.0, 0.0, 1.0);
    r.quadrupleShare = flagSet("QuadrupleFromOverflow") ? std::clamp(base("DoubleDamageChance") / 100.0 - 1.0, 0.0, 1.0) : 0.0;
    // Triple Damage is rolled first; a hit that is not Triple can be Double, and with the overflow line a Double is
    // Quadruple at the Double chance past 100% (owner, 2026-11-03).
    const double multipleDamage = r.tripleDamageChance * 3.0 + (1.0 - r.tripleDamageChance) *
                                  (1.0 + r.doubleDamageChance * (1.0 + 2.0 * r.quadrupleShare));

    // Unfired bolts: the bolts of every cast still condensing when a bolt launches, its own cast included (see
    // docs/mechanics/homing_frost_bolt.md). ASSUMED (owner, 2026-10-27, to test further): a dummy test with 2
    // projectiles met Frost Barb's "at least 6 unfired Frost Bolts" (2T without Frost Barb, 2.8T with T1, 3.2T with
    // T0), which counting later casts only (4 bolts) does not. Each Tangle's copies of the bolts count too (owner,
    // 2026-10-30: a 1-projectile, 4-Tangle build's sheet loses additional damage when Frost Barb's 6-bolt line is taken
    // off).
    if (s.condensationTime > 0 && !cfg.var("unfired bolts")) {
        const double condense = s.condensationTime / (1.0 + s.condensationCastSpeedEfficiency * castInc / 100.0);
        const double castsCondensing = std::floor(r.castsPerSecond * condense) + 1.0;
        cfg.vars["unfired bolts"] = std::min<double>(kUnfiredBoltHoldCap, fired * r.tangles * castsCondensing);
    }
    r.unfiredBolts = cfg.var("unfired bolts").value_or(0.0);
    // Later hits' coefficient: (100 - falloff)%, times "base damage coefficient for subsequent effects of Shotgun
    // Effect" bonuses (owner's reading: multiplicative).
    const double laterHit = (1.0 - falloffPct / 100.0) * db.more({"ShotgunSubsequent"}, ctx);
    [&]() TOB_NOINLINE {
    r.hitsPerCast = 1.0 + (projectiles - 1.0) * laterHit;
    // Thunder Core (owner, 2026-10-30): with the player by its Sentry each Jump hits the dummy again, at the card's
    // Shotgun falloff; Lightning Lasso fires its bolts instead (2, +1 at the dummy while it is Numbed, up to its cap),
    // all on the dummy.
    if (const double lasso = base("LassoBolts"); lasso > 0.0) {
        double cap = lasso;
        for (const Mod& m : db.mods())
            if (m.stat == "LassoBolts" && db.applies(m, ctx)) cap = std::stod(m.group);
        const double bolts = std::min(cap, lasso + (cfg.flag("numbed") ? 1.0 : 0.0));
        r.hitsPerCast = 1.0 + (bolts - 1.0) * laterHit;
        r.breakdown.add("Speed", std::format("Lightning Lasso: {:g} bolts a cast, later ones x{:.2f}", bolts, laterHit));
    } else if (s.jumpsRepeat && jumps > 0.0) {
        r.hitsPerCast += jumps * laterHit;
        r.breakdown.add("Speed", std::format("{:g} Jumps back at the dummy, x{:.2f} each", jumps, laterHit));
    }
    // Returning Projectiles that "hit the enemies on their path again" (owner, 2026-11-03): the projectiles that landed
    // come back as new projectiles, one at full damage and the rest at the Shotgun falloff, so the cast's hits come twice;
    // "Returning Projectile Damage" scales only the returning ones.
    // A return chance (owner: any return means they hit again): that share of the projectiles comes back.
    const double returning = flagSet("ReturningProjectiles") ? 1.0 : std::clamp(base("ReturnChance") / 100.0, 0.0, 1.0);
    if ((s.tags & bit(SkillTag::Projectile)) && !s.cannotReturn && returning > 0.0) {
        const double back = returning * db.more({"ReturningProjectileDamage"}, ctx);
        r.hitsPerCast *= 1.0 + back;
        r.breakdown.add("Speed", std::format("Returning Projectiles hit again ({:.0f}% return): x{:.2f} hits' worth per cast",
                                             returning * 100.0, 1.0 + back));
    }
    // Shadows (tlidb Shadow Strike manual, owner 2026-10-28): Shadow Quantity Shadows (none by default) attack with
    // each cast, using the same skill and hits (both thrusts, Icy Blades), the same crits, ailments and on-hit effects.
    // On one enemy the first Shadow deals full damage and each further one -70% additional. "Shadow Damage" bonuses
    // reach only the Shadows' hits. ASSUMED: their ailments carry the same share as their hits (as the Shotgun
    // Effect's later hits do).
    }();
    double shadowShare = 0.0;   // the Shadows' part of a cast's damage (for Mirage)
    double shadowCount = 0.0;
    [&]() TOB_NOINLINE {
    if (s.tags & bit(SkillTag::ShadowStrike)) [&]() TOB_NOINLINE {
        const double shadows = std::max(0.0, base("ShadowQuantity"));
        if (shadows > 0.0) {
            const double inc = db.sum(ModType::Increased, {"Damage", "HitDamage"}, ctx);
            const double shadowScale = (1.0 + (inc + db.sum(ModType::Increased, {"ShadowDamage"}, ctx)) / 100.0) /
                                       (1.0 + inc / 100.0) * db.more({"ShadowDamage"}, ctx);
            // A fractional count (a chance for more Shadows, averaged) fills the first, full-damage Shadow first.
            const double weight = (std::min(shadows, 1.0) + kShadowLaterHit * std::max(0.0, shadows - 1.0)) * shadowScale;
            // Recourse (owner): every hit adds a stack, and each Nth hit is a Shadow's with the bonus: per cast,
            // (1 + Shadows) hits per part, so the bonus lands on (1 + Shadows) / N of an average Shadow hit per part.
            double recourse = 0.0;
            if (const Mod* every = db.findOverride("RecourseHits", ctx); every && every->value > 0.0) {
                recourse = base("RecourseBonus") / 100.0 * (1.0 + shadows) / every->value * weight / shadows;
                r.breakdown.add("Shadows", std::format("Recourse: every {:g} hits a Shadow's hit deals +{:g}%: +{:.3f} hits' "
                                                       "worth per cast", every->value, base("RecourseBonus"), recourse));
            }
            r.hitsPerCast *= 1.0 + weight + recourse;
            shadowShare = (weight + recourse) / (1.0 + weight + recourse);
            shadowCount = shadows;
            projectiles *= 1.0 + shadows;   // hits landing per cast, for ailments and on-hit effects
            r.breakdown.add("Shadows", std::format("{:g} Shadows attack with each cast: the first at full damage, the rest at "
                                                   "{:g}%, Shadow Damage x{:.3f}: x{:.3f} damage per cast",
                                                   shadows, kShadowLaterHit * 100.0, shadowScale, 1.0 + weight + recourse));
        }
    }();

    // --- Ailments: damage over time from Ignite, Wilt and Trauma ------------------------------------
    // tlidb: base damage comes from "Adds X - Y Base <Ailment> Damage" and from a share of the added
    // flat damage; it ignores the skill damage multiplier. Owner (confirmed): ailments cannot crit or
    // deal Double Damage; resistance applies, armor does not; damage-taken debuffs of the matching
    // type apply; chance above 100% does nothing; Ignite/Trauma refresh a single stack (by default)
    // while Wilt stacks independently up to 30, limited by hit rate; Affliction sits at max.
    // "+1 Ignite limit" lets Ignite hold more stacks, and "Inflicts 2 additional stack(s) of Ignite" applies more at
    // once (owner); with a limit above 1 the stacks run independently, like Wilt's.
    }();
    struct AilmentDef {
        const char* name;
        const char* damageStat;
        DamageType type;
        double duration;
        double maxStacks;
    };
    static constexpr AilmentDef kAilments[] = {
        {"ignite", "IgniteDamage", DamageType::Fire, 4.0, 1.0},
        {"wilt", "WiltDamage", DamageType::Erosion, 1.5, 30.0},
        {"trauma", "TraumaDamage", DamageType::Physical, 4.0, 1.0},
    };
    // Optional fight length (config "fight duration", seconds). Unset = steady state. When set, effects
    // that ramp up are averaged over the fight: something that grows linearly from 0 to full over `rampTime`
    // averages to this fraction of its full value.
    const double fight = cfg.var("fight duration").value_or(0.0);
    auto rampAverage = [fight](double rampTime) {
        if (fight <= 0.0 || rampTime <= 0.0) return 1.0;
        return fight >= rampTime ? 1.0 - rampTime / (2.0 * fight) : fight / (2.0 * rampTime);
    };

    // Burning Shot's explosion (tlidb): on hitting an Ignited enemy, True Damage equal to a share of the Ignite DPS
    // on it, once per cooldown per enemy. ASSUMED (needs a dummy test): nothing scales it but the explosion's own
    // "additional damage for the explosion" lines, like Reaping, and Cooldown Recovery Speed does not shorten it.
    auto findExplosion = [&]() -> std::optional<Mod> {
        if (flagSet("NoExplosion")) return std::nullopt;
        for (const Mod& m : db.mods())
            if (m.stat == "IgniteExplosion" && db.applies(m, ctx)) return m;
        return std::nullopt;
    };
    const std::optional<Mod> explosion = findExplosion();
    // Burning Shot: Ignition's debuff after each explosion: up for its duration out of every cooldown.
    [&]() TOB_NOINLINE {
    if (explosion) {
        const double cooldown = std::stod(explosion->group);
        std::vector<Mod> debuffs;
        for (const Mod& m : db.mods())
            if (m.stat == "ExplosionIgniteDamageTaken" && db.applies(m, ctx)) {
                const double uptime = cooldown > 0.0 ? std::min(1.0, std::stod(m.group) / cooldown) : 1.0;
                debuffs.push_back(builtin("IgniteDamage", ModType::Additional, db.effectiveValue(m, ctx) * uptime,
                                          std::format("{} (up {:.0f}%)", m.source, uptime * 100.0)));
            }
        for (Mod& d : debuffs) db.add(std::move(d));
    }

    // Magmaskull (owner, 2026-10-28): "Affliction gains an additional effect: +29% additional Hit Fire Damage taken, up
    // to +160%": a flat debuff while the enemy has Affliction, scaled by Affliction Effect, capped at +160%.
    if (base("AfflictionPerSecond") > 0 || cfg.var("affliction").value_or(0.0) > 0.0) [&]() TOB_NOINLINE {
        const double effect = (1.0 + db.sum(ModType::Increased, {"AfflictionEffect"}, ctx) / 100.0) *
                              db.more({"AfflictionEffect"}, ctx);
        std::vector<Mod> extra;
        for (const Mod& m : db.mods()) {
            EvalContext own = ctx;   // its damage type is checked where the debuff applies, not here
            if (m.damageTypes) own.damageTypes = m.damageTypes;
            if (m.stat == "AfflictionExtraTaken" && db.applies(m, own)) {
                Mod taken = builtin(m.group.starts_with("hit") ? "HitDamageTaken" : "DamageTaken", ModType::Additional,
                                    std::min(std::stod(m.group.substr(m.group.find('|') + 1)), m.value * effect), m.source);
                taken.damageTypes = m.damageTypes;
                extra.push_back(taken);
            }
        }
        for (Mod& m : extra) db.add(std::move(m));
    }();
    // Magmaskull (owner, 2026-11-05): "+12% additional Hit Fire Damage to enemies with Max Affliction". The dummy is at max
    // unless Affliction per second is 0 or less; Config "affliction" sets its stacks. ASSUMED: over a timed fight it counts
    // once Affliction has built up, for that share of the fight.
    [&]() TOB_NOINLINE {
        const double rate = base("AfflictionPerSecond");
        double atMax = cfg.var("affliction").value_or(rate > 0.0 ? 100.0 : 0.0) >= 100.0 ? 1.0 : 0.0;
        if (atMax > 0.0 && fight > 0.0 && !cfg.var("affliction") && base("AfflictionInitial") < 100.0)
            atMax = std::max(0.0, 1.0 - 100.0 / rate / fight);
        std::vector<Mod> extra;
        for (const Mod& m : db.mods()) {
            EvalContext own = ctx;   // its damage type is checked where the bonus applies, not here
            if (m.damageTypes) own.damageTypes = m.damageTypes;
            if (m.stat == "MaxAfflictionHitDamage" && atMax > 0.0 && db.applies(m, own)) {
                Mod hit = builtin("HitDamage", ModType::Additional, m.value * atMax, m.source);
                hit.damageTypes = m.damageTypes;
                extra.push_back(hit);
            }
        }
        for (Mod& m : extra) db.add(std::move(m));
    }();
    // True Flame (core talent, 2026-10-28): "When an enemy is Ignited, 65% of the additional bonus to Damage Over Time
    // taken from Affliction is also applied to your Fire Hit Damage". Affliction's bonus is +1% per point (100 held)
    // times Affliction Effect; 65% of it is a separate additional Fire Hit Damage multiplier (owner). The enemy is Ignited
    // as set above.
    if (const double share = base("AfflictionToFireHit"); share > 0.0) [&]() TOB_NOINLINE {
        double affliction = 0.0;
        if (base("AfflictionPerSecond") > 0 || cfg.var("affliction"))
            affliction = std::clamp(cfg.var("affliction").value_or(100.0), 0.0, 100.0);
        if (fight > 0.0 && !cfg.var("affliction") && base("AfflictionPerSecond") > 0 && base("AfflictionInitial") < affliction)
            affliction *= rampAverage(affliction / base("AfflictionPerSecond"));
        const double bonus = affliction * (1.0 + db.sum(ModType::Increased, {"AfflictionEffect"}, ctx) / 100.0) *
                             db.more({"AfflictionEffect"}, ctx);
        if (cfg.flag("ignited") && bonus > 0.0) {
            Mod m = builtin("HitDamage", ModType::Additional, share / 100.0 * bonus, "True Flame");
            m.damageTypes = bit(DamageType::Fire);
            db.add(m);
            r.breakdown.add("Additional damage", std::format("True Flame: {:g}% of Affliction's +{:.1f}% Damage Over Time "
                                                             "taken: +{:.1f}% additional Fire Hit Damage",
                                                             share, bonus, share / 100.0 * bonus));
        }
    }();

    // shotgunShare: the average damage of a landing hit after the Shotgun falloff (in-game tooltip: it applies to ailment
    // damage too). Only Wilt's independent stacks keep each hit's own value; Ignite and Trauma keep their strongest
    // instance, the first full-damage one (owner).
    }();
    auto addAilments = [&](double hitsPerSecond, double flatAddedAvg, double shotgunShare = 1.0) TOB_NOINLINE {
        // Affliction: +1% additional damage over time taken per point, max 100, scaled by Affliction Effect.
        double affliction = 0.0;
        if (base("AfflictionPerSecond") > 0 || cfg.var("affliction"))
            affliction = std::clamp(cfg.var("affliction").value_or(100.0), 0.0, 100.0);
        // Over a timed fight Affliction builds from 0 at its per-second rate, unless a value is set.
        // "Changes the initially inflicted Affliction to 100" (Magmaskull) starts it there.
        if (fight > 0.0 && !cfg.var("affliction") && base("AfflictionPerSecond") > 0 && base("AfflictionInitial") < affliction)
            affliction *= rampAverage(affliction / base("AfflictionPerSecond"));
        // Torturer's Touch (owner, 2026-11-06): each Reap takes Affliction away and "full Affliction" Reaps wait for it to build up
        // again, so a low Affliction per second loses both. ASSUMED: Reaps as often as the shortest Recovery Time allows, the
        // Affliction rising evenly back to 100; Affliction's other lines keep their value. A set "affliction" stays as set.
        const double reapRemoves = std::min(100.0, base("ReapRemovesAffliction"));
        const double afflictionRate = base("AfflictionPerSecond");
        double reapRefill = 0.0;
        if (reapRemoves > 0.0 && afflictionRate > 0.0 && !cfg.var("affliction") && !flagSet("CannotReap")) {
            const double speed = base("ReapingRecoveryFixed") > 0.0 ? base("ReapingRecoveryFixed") / 100.0
                                                                    : (1.0 + db.sum(ModType::Increased, {"ReapingRecoverySpeed"}, ctx) / 100.0) *
                                                                          db.more({"ReapingRecoverySpeed"}, ctx);
            double recovery = std::numeric_limits<double>::infinity();
            for (const Mod& m : db.mods()) {
                if (m.stat != "ReapSource" || !db.applies(m, ctx)) continue;
                std::string rec = m.group.substr(m.group.find('|') + 1);
                rec.resize(std::min(rec.size(), rec.find('|')));
                if (!rec.empty()) recovery = std::min(recovery, std::stod(rec) / speed);
            }
            if (std::isfinite(recovery)) {
                reapRefill = reapRemoves / afflictionRate;
                const double cycle = std::max(recovery, reapRefill);
                const double mean = 100.0 - reapRemoves / 2.0 * reapRefill / cycle;
                affliction *= mean / 100.0;
                r.breakdown.add("Damage over time", std::format("Reaping removes {:g}% Affliction: {:.2f} s to build up again, {:.1f} on average",
                                                                reapRemoves, reapRefill, mean));
            }
        }
        const double afflictionFactor =
            1.0 + affliction / 100.0 * (1.0 + db.sum(ModType::Increased, {"AfflictionEffect"}, ctx) / 100.0) *
                      db.more({"AfflictionEffect"}, ctx);
        // Skill level and main stats scale ailment damage like hits (confirmed). The flat-damage share
        // is not scaled by added damage effectiveness (owner's best guess, untested).
        double mainStat = 0.0;
        for (const std::string& st : s.mainStats) mainStat += attribute(st);
        const double skillFactor =
            skillLevelDamage(s) * (1.0 + mainStatPerPoint * mainStat / 100.0);

        std::map<std::string, double> inflictRate;   // ailment -> applications a second, for "Reaps ... when inflicting X"
        for (const AilmentDef& a : kAilments) {
            if ((noElementalAilments || flagSet("CannotInflictIgnite")) && std::string_view(a.name) == "ignite") continue;
            if (flagSet("CannotInflictWilt") && std::string_view(a.name) == "wilt") continue;
            if (flagSet("CannotInflictTrauma") && std::string_view(a.name) == "trauma") continue;
            const double baseAvg = (groupSum("AilmentBaseMin", a.name) + groupSum("AilmentBaseMax", a.name)) / 2.0 * db.more({"AilmentBaseMore"}, ctx) +
                                   flatAddedAvg * (groupSum("AilmentFromFlatMin", a.name) +
                                                   groupSum("AilmentFromFlatMax", a.name)) / 200.0;   // average of the A%-B% range (confirmed)
            const double chance = std::clamp(groupSum("AilmentChance", a.name) / 100.0, 0.0, 1.0);
            if (baseAvg <= 0.0 || chance <= 0.0) continue;

            // Ailment Duration, plus that ailment's own ("+50% Ignite Duration", owner); additional ones multiply.
            double durationInc = 1.0, durationMore = 1.0;
            for (const Mod& m : db.mods()) {
                if (m.stat != "AilmentDuration" || (!m.group.empty() && m.group != a.name) || !db.applies(m, ctx)) continue;
                if (m.type == ModType::Additional) durationMore *= 1.0 + db.effectiveValue(m, ctx) / 100.0;
                else durationInc += db.effectiveValue(m, ctx) / 100.0;
            }
            durationInc *= durationMore;
            const double maxStacks = a.maxStacks + groupSum("AilmentLimit", a.name);
            const double perApplication = 1.0 + groupSum("AilmentExtraStacks", a.name);
            const double applied = hitsPerSecond * chance * perApplication * a.duration * durationInc;
            inflictRate[a.name] = hitsPerSecond * chance;
            double stacks = std::min(maxStacks, applied);
            // "+150% additional Wilt Duration if enemies' Wilt stacks are less than 30" (owner, 2026-11-03: a longer Wilt
            // holds more stacks): the longer duration builds the stacks up to that count and no further.
            if (std::string_view(a.name) == "wilt") {
                double below = 1.0, threshold = 0.0;
                for (const Mod& m : db.mods())
                    if (m.stat == "WiltDurationBelow" && db.applies(m, ctx)) {
                        below *= 1.0 + db.effectiveValue(m, ctx) / 100.0;
                        threshold = std::max(threshold, std::stod(m.group));
                    }
                if (below > 1.0 && applied < threshold) stacks = std::min({maxStacks, threshold, applied * below});
            }
            // Independent stacks build up linearly until steady: one duration, or sooner at the cap.
            if (maxStacks > 1.0 && applied > 0.0)
                stacks *= rampAverage(a.duration * durationInc * std::min(1.0, maxStacks / applied));
            // For "for each stack of Ignite an enemy has" and "for each stack of Ignite additionally inflicted".
            cfg.vars[std::string(a.name) + " stacks"] = stacks;
            cfg.vars["additional " + std::string(a.name) + " stacks"] = perApplication - 1.0;

            EvalContext dotCtx = ctx;
            dotCtx.damageTypes = bit(a.type);
            // Spell damage mods (increased and additional) do not apply to ailments (confirmed by testing).
            dotCtx.skillTags &= ~bit(SkillTag::Spell);
            // Hit-only mods ("HitDamage") are left out; generic, type, DoT, ailment and per-ailment mods apply.
            const double inc = db.sum(ModType::Increased, {"Damage", "DotDamage", "AilmentDamage", a.damageStat}, dotCtx);
            const double more = db.more({"Damage", "DotDamage", "AilmentDamage", a.damageStat}, dotCtx);
            double v = baseAvg * stacks * skillFactor * (1.0 + inc / 100.0) * more * db.more({"DamageTaken"}, dotCtx) *
                       afflictionFactor * (std::string_view(a.name) == "wilt" ? shotgunShare : 1.0);
            if (a.type != DamageType::Physical)
                v *= 1.0 - (enemyRes(db, dotCtx)) / 100.0;
            r.ailments.push_back({a.name, v, stacks, baseAvg});
            r.breakdown.add("Ailments", std::format("{}: base {:.4g}/s, {:.2f} stacks, +{:.0f}% inc, x{:.3f} additional, "
                                                    "affliction x{:.2f} -> {:.4g} DPS",
                                                    a.name, baseAvg, stacks, inc, more, afflictionFactor, v));
            r.dps += v;
        }

        // --- The skill's own damage over time ---------------------------------------------------------
        // "Deals 981 Spell Erosion Damage every second" (owner, 2026-10-27): one instance, refreshed while the skill
        // keeps it up, so constant on the dummy (Wilting Beam, Path of Flames, Mind Control's one link). Scaled like a
        // hit by skill level, main stats and generic, type, Spell and tag bonuses, plus Damage Over Time ones; not by
        // Hit-only or Ailment-only ones. No crit, Double Damage or armor (tlidb); Affliction and resistance apply.
        if (s.dotPerSecond > 0.0) {
            EvalContext dotCtx = ctx;
            dotCtx.damageTypes = bit(s.damageType);
            const double inc = db.sum(ModType::Increased, {"Damage", "DotDamage"}, dotCtx);
            const double more = db.more({"Damage", "DotDamage"}, dotCtx);
            double v = s.dotPerSecond * skillFactor * (1.0 + inc / 100.0) * more * db.more({"DamageTaken"}, dotCtx) *
                       afflictionFactor;
            // Voltaic Ripple rolls 50%-150%: 100% on average, 116.7% Lucky (the better of two rolls, owner).
            if (s.dotRandomRoll) v *= 0.5 + rollShare(ctx);
            // Damage over time that lasts a while after each cast (Melting Strike's 1 s): up that share of the time.
            if (s.dotDuration > 0.0) v *= std::min(1.0, r.castsPerSecond * s.dotDuration);
            if (s.damageType != DamageType::Physical)
                v *= 1.0 - (enemyRes(db, dotCtx)) / 100.0;
            r.ailments.push_back({s.name, v, 1.0, s.dotPerSecond});
            r.breakdown.add("Damage over time", std::format("{}: {:.4g}/s, +{:.0f}% inc, x{:.3f} additional, affliction "
                                                            "x{:.2f} -> {:.4g} DPS",
                                                            s.name, s.dotPerSecond, inc, more, afflictionFactor, v));
            r.dps += v;
        }

        // --- Burning Shot's explosion ----------------------------------------------------------------
        if (explosion && hitsPerSecond > 0.0) {
            double igniteDps = 0.0;
            for (const AilmentDps& a : r.ailments)
                if (a.name == "ignite") igniteDps = a.dps;
            const double cooldown = std::stod(explosion->group);
            const double rate = cooldown > 0.0 ? std::min(hitsPerSecond, 1.0 / cooldown) : hitsPerSecond;
            const double more = db.more({"ExplosionDamage"}, ctx);
            const double v = explosion->value / 100.0 * igniteDps * more * rate;
            if (v > 0.0) {
                r.explosionDps += v;
                r.dps += v;
                r.breakdown.add("Explosion", std::format("{:.0f}% of {:.4g} Ignite DPS, x{:.3f} additional, {:.3f} explosions/s "
                                                         "-> {:.4g} DPS", explosion->value, igniteDps, more, rate, v));
            }
        }

        // --- Reaping: True Damage equal to N seconds of the DoT currently on the target -------------
        // Confirmed: uses the DoT's final DPS (after resistance, Affliction and every multiplier); only
        // Reaping Duration (seconds reaped) and Reaping Recovery Speed (cooldown) scale it; each source
        // has its own cooldown per target.
        double dotDps = 0.0;
        for (const AilmentDps& a : r.ailments) dotDps += a.dps;
        if (dotDps <= 0.0 || flagSet("CannotReap")) return;
        // Reaping Duration: the generic lines lengthen every reap, "+16% Trauma Reaping Duration" only the Trauma part
        // of it (owner); "+10% additional Reaping Duration for each type of Damaging Ailment the enemy has" counts the
        // ailments with damage on the target.
        int ailmentTypes = 0;
        for (const AilmentDps& a : r.ailments)
            if (a.dps > 0.0 && (a.name == "ignite" || a.name == "wilt" || a.name == "trauma")) ++ailmentTypes;
        const double perTypeMore = 1.0 + base("ReapingDurationPerAilmentType") / 100.0 * ailmentTypes;
        auto durationScale = [&](const std::string& dot) {
            double inc = 1.0, more = perTypeMore;
            for (const Mod& m : db.mods()) {
                if (m.stat != "ReapingDuration" || (!m.group.empty() && m.group != dot) || !db.applies(m, ctx)) continue;
                if (m.type == ModType::Additional) more *= 1.0 + db.effectiveValue(m, ctx) / 100.0;
                else inc += db.effectiveValue(m, ctx) / 100.0;
            }
            return inc * more;
        };
        // "Reaping Recovery Speed is fixed at 375% of the default value" replaces every Recovery Speed bonus.
        const double recoveryScale = base("ReapingRecoveryFixed") > 0.0
                                         ? base("ReapingRecoveryFixed") / 100.0
                                         : (1.0 + db.sum(ModType::Increased, {"ReapingRecoverySpeed"}, ctx) / 100.0) *
                                               db.more({"ReapingRecoverySpeed"}, ctx);
        for (const Mod& m : db.mods()) {
            if (m.stat != "ReapSource" || !db.applies(m, ctx)) continue;
            const std::string trigger = m.group.substr(0, m.group.find('|'));
            std::string rec = m.group.substr(m.group.find('|') + 1);
            // "Only Reaps Trauma Damage" (Cutthroat): a third field names the one ailment reaped.
            std::string only;
            if (const auto bar = rec.find('|'); bar != std::string::npos) {
                only = rec.substr(bar + 1);
                rec.resize(bar);
            }
            // The DoT reaped, each part lengthened by its own Reaping Duration (the skill's own DoT by the generic one).
            double reaped = 0.0;
            for (const AilmentDps& a : r.ailments)
                if (only.empty() || a.name == only) reaped += a.dps * durationScale(a.name);
            // How often the trigger happens on its own (per target).
            double triggerRate = 0.0;
            if (trigger == "hit") triggerRate = hitsPerSecond;
            // "when inflicting Ignite": each hit that inflicts it; "an Ailment": any damaging one (ASSUMED: Frostbite,
            // Numbed and the like are left out, and the most frequent one stands for all).
            else if (trigger.starts_with("inflict:")) {
                const std::string what = trigger.substr(8);
                for (const auto& [name, rate] : inflictRate)
                    if (what == "any" || what == name) triggerRate = std::max(triggerRate, rate);
            }
            else if (trigger == "dot") triggerRate = std::numeric_limits<double>::infinity();   // DoT ticks continuously
            else if (trigger == "affliction")
                triggerRate = reapRefill > 0.0 ? 1.0 / reapRefill : affliction >= 100.0 ? std::numeric_limits<double>::infinity() : 0.0;
            else if (trigger == "terracast") triggerRate = terraCastRate;
            // Beam reaps happen once per channel cycle: at max channeled stacks the stacks reset (confirmed), so
            // the rate is how fast cast speed rebuilds them, capped by any stated cooldown (owner: Wilting Beam).
            // Once per cycle of max - Min rounds at cast speed; Config var "beam reaps per second" overrides it.
            else if (trigger == "channel")
                triggerRate = cfg.var("beam reaps per second")
                                  .value_or(spendsChannel ? r.castsPerSecond / channelRounds : 0.0);
            // A source without a stated recovery time reaps every time it triggers (owner).
            const double cooldownRate = rec.empty() ? std::numeric_limits<double>::infinity()
                                                    : recoveryScale / std::stod(rec);
            const double rate = std::min(triggerRate, cooldownRate);
            if (!std::isfinite(rate) || rate <= 0.0) continue;
            const double v = m.value * reaped * rate;
            r.reapingDps += v;
            r.dps += v;
            r.breakdown.add("Reaping", std::format("{}: {:.2f} s of {:.4g} DoT/s (after Reaping Duration), {:.3f} reaps/s "
                                                   "-> {:.4g} DPS",
                                                   m.source.empty() ? trigger : m.source, m.value, reaped, rate, v));
        }
    };

    // --- Deterioration: True Damage equal to 60% of each hit's erosion damage, 1 s later -----------
    // Confirmed: base chance 0%; uses the hit's erosion damage after mitigation and all multipliers;
    // only Deterioration-specific mods scale it; each stack (up to 99) is independent.
    auto addDeterioration = [&](double erosionHitDps, double hitsPerSecond) TOB_NOINLINE {
        const double chance = std::clamp(base("DeteriorationChance") / 100.0, 0.0, 1.0);
        if (erosionHitDps <= 0.0 || chance <= 0.0) return;
        // Ruinous Star: "Skills not enhanced by Obliterate cannot inflict Deterioration". This pass is blended by the share of
        // casts enhanced, so the stacks on the enemy come from that share of the hits.
        if (flagSet("DeteriorationNeedsObliterate") && !cfg.flag("enhanced by obliterate")) return;
        const double enhanced = cfg.var("obliterate share").value_or(1.0);
        // "For every stack of Wilt inflicted recently" (Evanescence): the Wilt stacks of the last 4 s, from the hits'
        // Wilt chance and extra stacks (owner).
        if (!cfg.var("wilt stacks recently"))
            cfg.vars["wilt stacks recently"] = hitsPerSecond * std::clamp(groupSum("AilmentChance", "wilt") / 100.0, 0.0, 1.0) *
                                               (1.0 + groupSum("AilmentExtraStacks", "wilt")) * kRecentlySeconds;
        const double stacksPerHit = chance * (1.0 + base("DeteriorationExtraStacks"));
        r.deteriorationStacksPerSecond = hitsPerSecond * stacksPerHit;
        const double duration = 1.0 * (1.0 + db.sum(ModType::Increased, {"DeteriorationDuration"}, ctx) / 100.0) *
                                db.more({"DeteriorationDuration"}, ctx);
        const double active = hitsPerSecond * stacksPerHit * duration * enhanced;
        // Ruinous Star (owner, 2026-11-05): instead of paying out at the end, a stack deals its 60% once per tick while it lasts,
        // each tick's increment adding: 1, 1.3, 1.6, 1.9 and 2.2 times at +30%. 1 s is 3 ticks; Duration lines reach the rest.
        double ticks = 1.0;
        for (const Mod& m : db.mods())
            if (m.stat == "DeteriorationTicks" && db.applies(m, ctx)) {
                const auto bar = m.group.find('|');
                const int count = std::min(static_cast<int>(std::floor(duration / std::stod(m.group.substr(0, bar)) + 1e-9)),
                                           std::stoi(m.group.substr(bar + 1)));
                ticks = 0.0;
                for (int k = 0; k < count; ++k) ticks += 1.0 + m.value / 100.0 * k;
            }
        const double capFactor = active > 99.0 ? 99.0 / active : 1.0;   // stacks beyond 99 are not applied
        // "+10% additional Deterioration Damage taken per stack of Deterioration the enemy has": the stacks on it.
        if (!cfg.var("deterioration stacks")) cfg.vars["deterioration stacks"] = std::min(active, 99.0);
        const double scale = (1.0 + db.sum(ModType::Increased, {"DeteriorationDamage"}, ctx) / 100.0) *
                             db.more({"DeteriorationDamage"}, ctx);
        // Each stack pays out when it expires, so a timed fight loses its first `duration` seconds.
        const double delayFactor = fight > 0.0 ? std::max(0.0, fight - duration) / fight : 1.0;
        r.deteriorationDps = erosionHitDps * stacksPerHit * capFactor * 0.6 * scale * delayFactor * ticks;
        r.dps += r.deteriorationDps;
        r.breakdown.add("Deterioration", std::format("{:.4g} erosion hit DPS x {:.3f} stacks/hit x 60% x {:.3f} = {:.4g} DPS ({:.1f} active stacks)",
                                                     erosionHitDps, stacksPerHit * capFactor, scale, r.deteriorationDps,
                                                     std::min(active, 99.0)));
    };
    // Ill Omen (the game's Help, owner 2026-10-30): a stack each time the Damage Over Time the Elite takes adds up to 5%
    // of its Max Life; at 10 stacks all are consumed for True Damage equal to 20% of its Max Life, so its Max Life
    // cancels: True Damage = DoT x (1 + Cumulative Efficiency) x 20% / (5% x stacks per trigger). "At least N stacks"
    // and Black Hole's free stack shorten each round (omenRound). Reap Purification instead deals X% of Max Life per
    // stack gained.
    // ASSUMED: Cumulative Efficiency scales the damage counted, True Damage takes no bonuses, and the converted effect
    // still consumes the stacks at max so they keep coming.
    // Youga's Spacetime Elapse (owner, 2026-10-30): Twisted Spacetime, cast by dealing Damage Over Time, records 50% of
    // the Damage Over Time and Reaping dealt (and settled damage, not modelled); moving it shares the records out as
    // Spacetime Turbulence, True Damage taking no bonuses. Moved once its Speed-up stacks are full, so everything
    // recorded comes out with every "+X% to all recorded damage" bonus. Counted in Ill Omen (tlidb's hover).
    auto addTurbulence = [&] {
        const double record = base("TurbulenceRecord");
        if (!flagSet("TwistedSpacetime") || record <= 0.0) return;
        double dot = r.reapingDps;
        for (const AilmentDps& a : r.ailments) dot += a.dps;
        const double bonus = base("TurbulenceRecordBonus");
        r.turbulenceDps = dot * record / 100.0 * (1.0 + bonus / 100.0);
        r.dps += r.turbulenceDps;
        r.breakdown.add("Spacetime Turbulence", std::format("{:g}% of {:.4g} DoT and Reaping DPS, +{:g}% recorded: {:.4g} True DPS",
                                                            record, dot, bonus, r.turbulenceDps));
    };
    auto addIllOmen = [&]() TOB_NOINLINE {
        if (!illOmen) return;
        // tlidb's hover (every language) also counts Reaping, Spacetime Turbulence and "additionally settled" damage
        // (额外结算: Approaching Nightfall's "Additionally settles 35% of the remaining total Damage Over Time"); of
        // those only Reaping is modelled.
        double dot = r.reapingDps + r.turbulenceDps;
        for (const AilmentDps& a : r.ailments) dot += a.dps;
        if (dot <= 0.0) return;
        // The game's Help: Cumulative Efficiency makes stacks come more often, up to 100%.
        const double counted =
            dot * (1.0 + std::min(kIllOmenMaxEfficiency, db.sum(ModType::Increased, {"IllOmenEfficiency"}, ctx)) / 100.0);
        const double stacksPerSecond = counted / (kIllOmenEliteThreshold / 100.0);   // in units of the enemy's Max Life
        const double perStack = base("IllOmenPerStack");
        // Reap Purification: every stack gained deals its share, the free ones too (ASSUMED).
        const double round = omenRound.dotStacks;
        const double rounds = round > 0.0 ? stacksPerSecond / round : 0.0;
        const double v = perStack > 0.0 ? rounds * (round + omenRound.extra) * perStack / 100.0
                                        : rounds * kIllOmenTrueDamage / 100.0;
        r.illOmenDps = v;
        if (illOmenCounted) r.dps += v;
        else r.breakdown.add("Ill Omen", "predicted only: the dummy's infinite life never gains a stack (Config \"ill omen\" counts it)");
        r.breakdown.add("Ill Omen", perStack > 0.0
            ? std::format("{:.4g} DoT DPS counted x{:.3f}: {:.0f}% of Max Life per stack -> {:.4g} True DPS", dot,
                          counted / dot, perStack, v)
            : std::format("{:.4g} DoT DPS counted x{:.3f}: {:g} stacks a round, {:.0f}% of Max Life -> {:.4g} True DPS", dot,
                          counted / dot, round, kIllOmenTrueDamage, v));
    };

    // --- Character sheet: the totals the in-game sheet shows, each with every source behind it -------------
    // Filled from the same sums the DPS uses (with the engine's buffs and debuffs), for the main skill. Called at
    // both exits, once crit and speed are known.
    auto fillSheet = [&]() TOB_NOINLINE {
        // Groups and order as the in-game sheet's tabs (owner's screenshots, 2026-10-26): Overall, Damage, Defense,
        // Other; then what the engine uses that the sheet does not show.
        const bool spell = (s.tags & bit(SkillTag::Spell)) != 0;
        const std::string kind = spell ? "Spell" : "Attack";
        const char* speedStat = spell ? "CastSpeed" : "AttackSpeed";
        const std::string speedName = spell ? "Cast Speed" : "Attack Speed";
        auto typedCtx = [&](DamageType t) {
            EvalContext c = ctx;
            c.damageTypes = bit(t);
            return c;
        };
        const EvalContext typed = typedCtx(s.damageType);
        // The damage types the skill deals: its own, converted to and gained as.
        std::vector<DamageType> types{s.damageType};
        auto addType = [&types](DamageType t) {
            if (std::find(types.begin(), types.end(), t) == types.end()) types.push_back(t);
        };
        for (const Conversion& c : conversions) addType(c.to);
        for (const Mod& m : db.mods())
            if (m.stat == "GainAs" && db.applies(m, ctx))
                if (const auto to = damageTypeMaskFromString(m.group.substr(m.group.find('>') + 1)))
                    for (DamageType t : kAllDamageTypeList)
                        if (*to == bit(t)) addType(t);

        using Filter = std::function<bool(const Mod&)>;
        const Filter generic = [](const Mod& m) { return m.damageTypes == 0; };
        auto ofType = [](DamageType t) -> Filter { return [t](const Mod& m) { return (m.damageTypes & bit(t)) != 0; }; };
        auto num = [](double v, int decimals) { return std::format("{:.{}f}", v, decimals); };
        // Like the sheet: "534%", "119883%", "17.5%".
        auto pct = [](double v) { return std::abs(v) >= 1000.0 ? std::format("{:.0f}%", v) : std::format("{:.4g}%", v); };
        // Like the sheet's damage ranges: "20.3M".
        auto compact = [](double v) {
            static const std::pair<double, const char*> kUnits[] = {{1e12, "T"}, {1e9, "B"}, {1e6, "M"}, {1e3, "K"}};
            for (const auto& [unit, suffix] : kUnits)
                if (std::abs(v) >= unit) return std::format("{:.1f}{}", v / unit, suffix);
            return std::format("{:.0f}", v);
        };
        auto add = [&](const std::string& group, const std::string& name, const std::string& value) -> SheetStat& {
            r.sheet.push_back({group, name, value, {}});
            return r.sheet.back();
        };
        // Lists the sources and returns the total of their values (Base and Increased add).
        auto sources = [&](SheetStat& row, ModType type, std::initializer_list<std::string_view> stats, const EvalContext& c,
                           bool percent, const Filter& only = {}) {
            double total = 0.0;
            for (const auto& x : db.contributions(type, stats, c)) {
                if (only && !only(*x.mod)) continue;
                total += x.value;
                std::string v = type == ModType::Increased ? std::format("{:+.4g}%", x.value)
                                : type == ModType::Base     ? (percent ? std::format("{:+.4g}%", x.value) : std::format("{:+.4g}", x.value))
                                                            : std::format("{:+.4g}% additional", x.value);
                // Sources that add up before multiplying (a special bucket like Tangle Damage Enhancement, or one line's
                // parts) name their bucket, so a subtotal adds them instead of multiplying (ModDB::more).
                if ((type == ModType::Additional || type == ModType::Bucket) && !x.mod->group.empty() &&
                    !(x.mod->per && x.mod->per->multiplies))
                    v += " (" + x.mod->group + ")";
                row.sources.push_back({x.mod->source, std::move(v)});
            }
            return total;
        };
        // A percentage the sheet shows as one bonus: the sum of its Increased (or Base) sources.
        auto bonusRow = [&](const std::string& group, const std::string& name, ModType type,
                            std::initializer_list<std::string_view> stats, const EvalContext& c, const Filter& only = {}) {
            SheetStat& row = add(group, name, "");
            row.value = pct(sources(row, type, stats, c, true, only));
        };
        // An additional bonus: the product of its Additional and Bucket sources, shown as a percentage like the sheet.
        auto additionalRow = [&](const std::string& group, const std::string& name, std::initializer_list<std::string_view> stats,
                                 const EvalContext& c, const Filter& only = {}) {
            SheetStat& row = add(group, name, pct((db.more(stats, c, only) - 1.0) * 100.0));
            sources(row, ModType::Additional, stats, c, true, only);
            sources(row, ModType::Bucket, stats, c, true, only);
        };

        // Overall.
        add("Overall", kind + " DPS", std::format("{:.4g}", r.dps));
        add("Overall", "Main skill", std::format("{} (level {})", s.name, s.level));
        for (const std::string& a : s.mainStats) {   // only the skill's own main stats add damage
            SheetStat& row = add("Overall", a, num(attribute(a), 0));
            sources(row, ModType::Base, {a}, ctx, false);
            sources(row, ModType::Increased, {a}, ctx, false);
        }
        const std::size_t firstOptional = r.sheet.size();

        // Damage.
        bonusRow("Damage", "Damage Bonus", ModType::Increased, {"Damage", "HitDamage"}, typed, generic);
        // Every damage type, not only the skill's own (Law of Trinity hits with each element); rows at 0 are left out below.
        for (DamageType t : kAllDamageTypeList)
            bonusRow("Damage", std::format("{} Damage Bonus", toString(t)), ModType::Increased, {"Damage", "HitDamage"},
                     typedCtx(t), ofType(t));
        additionalRow("Damage", "Additional Damage Bonus", {"Damage", "HitDamage"}, typed, generic);
        for (DamageType t : kAllDamageTypeList) {
            additionalRow("Damage", std::format("Additional {} Damage", toString(t)), {"Damage", "HitDamage"}, typedCtx(t), ofType(t));
            // Law of Trinity's 5x is on the sheet's Elemental rows (owner's sheet, 2026-10-31: Trinity's +20% and Mystic
            // Mercury's +25% read +650%).
            if (trinity > 0.0 && t != DamageType::Physical && t != DamageType::Erosion) {
                SheetStat& row = r.sheet.back();
                row.value = pct((db.more({"Damage", "HitDamage"}, typedCtx(t), ofType(t)) * trinity - 1.0) * 100.0);
                row.sources.push_back({"Law of Trinity", std::format("x{:g}", trinity)});
            }
        }
        if (s.tags & bit(SkillTag::Attack))
            for (DamageType t : kAllDamageTypeList) {
                const DamageRange& d = r.sheetRanges[index(t)];
                if (d.max <= 0.0) continue;
                SheetStat& row = add("Damage", std::format("{} Damage", toString(t)),
                                     std::format("{} - {}", compact(d.min), compact(d.max)));
                row.sources.push_back({"Main hand, at 100% weapon damage, with bonuses and additional bonuses", "before crit and the enemy"});
            }
        {
            SheetStat& row = add("Damage", "Projectile Quantity Bonus", "");
            row.value = num(sources(row, ModType::Base, {"ProjectileQuantity"}, ctx, false), 0);
        }
        {
            // The character's speed, as the game's sheet shows it: without the time spent on Mobility casts.
            // A triggered skill's sheet shows its hand-cast speed, not the trigger's rate (Mia's sheet, 2026-10-29).
            const double shown = triggerTiming ? std::min(kMaxActionsPerSecond, s.baseCastSpeed * (1.0 + castInc / 100.0) * castMore)
                                 : loopShare > 0.0 ? r.castsPerSecond / loopShare
                                                   : r.castsPerSecond;
            SheetStat& row = add("Damage", spell ? "Spells cast per second" : "Attacks per second", num(shown, 2) + " /s");
            if (spell) row.sources.push_back({"Skill base", num(s.baseCastSpeed, 3) + " /s"});
            if (triggerTiming) row.sources.push_back({"Cast by Immolating World's trigger instead", num(r.castsPerSecond, 2) + " /s"});
            if (loopShare < 1.0)
                row.sources.push_back({"Time left after Mobility casts", num(loopShare * 100.0, 1) + "%"});
        }
        bonusRow("Damage", speedName + " Bonus", ModType::Increased, {speedStat, "Speed"}, ctx);
        additionalRow("Damage", speedName + " Additional Bonus", {speedStat, "Speed"}, ctx);
        {
            SheetStat& row = add("Damage", kind + " Critical Strike Chance", num(r.critChance * 100.0, 2) + "%");
            if (spell) row.sources.push_back({"Skill base rating", num(kBaseSpellCritRating, 0)});
            sources(row, ModType::Base, {"CritRating"}, ctx, false);
        }
        {
            SheetStat& row = add("Damage", kind + " Critical Strike Rating Bonus", "");
            row.value = pct(sources(row, ModType::Increased, {"CritRating"}, ctx, true));
            sources(row, ModType::Additional, {"CritRating"}, ctx, true);
        }
        {
            SheetStat& row = add("Damage", kind + " Critical Strike Damage", num(r.critMultiplier * 100.0, 0) + "%");
            row.sources.push_back({"Base", num(100.0 + kBaseCritDamagePct, 0) + "%"});
            sources(row, ModType::Base, {"CritDamage"}, ctx, true);
            sources(row, ModType::Additional, {"CritHitDamage"}, ctx, true);
        }
        for (DamageType t : kAllDamageTypeList)
            if (t != DamageType::Physical)
                bonusRow("Damage", std::format("{} Penetration", toString(t)), ModType::Base, {"Penetration"}, typedCtx(t));
        bonusRow("Damage", "Armor DMG Mitigation Penetration", ModType::Base, {"ArmorPenetration"}, typed);
        bonusRow("Damage", "Double Damage Chance", ModType::Base, {"DoubleDamageChance"}, ctx);
        if (s.tags & bit(SkillTag::SlashStrike))
            bonusRow("Damage", "Steep Strike Chance", ModType::Base, {"SteepStrikeChance"}, ctx);
        {
            // Effects of the build's auras and curses, whichever skill they are on.
            EvalContext any = ctx;
            any.skillTags = ~TagMask{0};
            bonusRow("Damage", "Aura Effect", ModType::Increased, {"AuraEffect"}, any);
            bonusRow("Damage", "Curse Effect", ModType::Increased, {"CurseEffect"}, any);
        }
        if (s.tags & bit(SkillTag::Projectile))
            bonusRow("Damage", "Projectile Speed", ModType::Increased, {"ProjectileSpeed"}, ctx);
        if (flagSet("InflictFrostbite") || cfg.flag("frostbitten")) {
            // The sheet shows the uncapped total (owner); 120 still applies in combat.
            SheetStat& row = add("Damage", "Max Frostbite Rating", num(kBaseFrostbiteRating + base("FrostbiteRating"), 0));
            row.sources.push_back({"Base", num(kBaseFrostbiteRating, 0)});
            sources(row, ModType::Base, {"FrostbiteRating"}, ctx, false);
        }
        if (tangled) {
            SheetStat& row = add("Damage", "Max Tangle Quantity", num(r.tangles, 0));
            row.sources.push_back({"Base", num(kBaseMaxTangles, 0)});
            sources(row, ModType::Base, {"MaxTangle"}, ctx, false);
        }

        // Defense and Other: only what a damage line reads.
        bool readsBlock = false, readsSealedMana = false;
        for (const Mod& m : db.mods())
            if (m.per && db.applies(m, ctx)) {
                readsBlock = readsBlock || m.per->var.find("block chance") != std::string::npos;
                readsSealedMana = readsSealedMana || m.per->var.find("sealed mana") != std::string::npos;
            }
        if (readsBlock) {
            bonusRow("Defense", "Attack Block Chance", ModType::Base, {"AttackBlock"}, ctx);
            bonusRow("Defense", "Spell Block Chance", ModType::Base, {"SpellBlock"}, ctx);
        }
        if (!build.buffUptimes.empty()) {   // they set the uptime of timed buffs
            bonusRow("Other", "Skill Effect Duration", ModType::Increased, {"SkillEffectDuration"}, ctx);
            bonusRow("Other", "Cooldown Recovery Speed", ModType::Increased, {"CooldownRecoverySpeed"}, ctx);
        }
        if (readsSealedMana)
            bonusRow("Other", "Sealed Mana Compensation", ModType::Increased, {"SealedManaCompensation"}, ctx);

        // Immolating World's trigger (Mia's dummy runs, 2026-10-29): its interval in frames, and how far the character's
        // own total Cast Speed is from the breakpoints either side. Frames for hand casts and attacks are untested.
        if (triggerTiming) {
            const BlessingTriggerTiming& t = *triggerTiming;
            const double perFrame = t.timer * kFramesPerSecond;   // frames = perFrame / speed, to the nearest frame
            SheetStat& row = add("Immolating World trigger", "Trigger interval",
                                 std::format("{:.3f} s ({:g} frames), {:.2f} /s", t.frames / kFramesPerSecond, t.frames,
                                             r.castsPerSecond));
            row.sources.push_back({"Timer", std::format("{:g} s", t.timer)});
            row.sources.push_back({"Your total Cast Speed (supports' Cast Speed does not count)", std::format("x{:.3f}", t.speed)});
            row.sources.push_back({"Raw interval", std::format("{:.3f} s = {:.2f} frames", t.interval, t.interval * kFramesPerSecond)});
            row.sources.push_back({"Rounded to the nearest frame", std::format("{:g} frames of 1/{} s", t.frames, kFramesPerSecond)});
            SheetStat& next = add("Immolating World trigger", "Next breakpoint", "");
            if (t.frames <= 1.0) {
                next.value = "none (1 frame, the fastest)";
            } else {
                const double needed = perFrame / (t.frames - 0.5);
                const double incNeeded = (needed / triggerMore - 1.0) * 100.0 - triggerInc;
                next.value = std::format("x{:.3f} total Cast Speed (+{:.1f}%): {:g} frames, {:.2f} /s", needed,
                                         (needed / t.speed - 1.0) * 100.0, t.frames - 1.0,
                                         std::min(kMaxActionsPerSecond, kFramesPerSecond / (t.frames - 1.0)));
                next.sources.push_back({"As Cast Speed Bonus, with your additional unchanged", std::format("{:+.1f}%", incNeeded)});
            }
            const double below = perFrame / (t.frames + 0.5);
            next.sources.push_back({std::format("Below x{:.3f} it drops to {:g} frames", below, t.frames + 1.0),
                                    std::format("{:.2f} /s, {:.1f}% Cast Speed to spare", kFramesPerSecond / (t.frames + 1.0),
                                                (t.speed / below - 1.0) * 100.0)});
        }

        // Used by the engine, not on the in-game sheet.
        const std::string engineOnly = "Not on the in-game sheet";
        additionalRow(engineOnly, "Enemy damage taken", {"DamageTaken", "HitDamageTaken"}, typed);
        if (!db.contributions(ModType::Additional, {"CritDamageTaken"}, ctx).empty())
            additionalRow(engineOnly, "Enemy Critical Strike Damage taken", {"CritDamageTaken"}, typed);
        if (flagSet("InflictFrostbite") || cfg.flag("frostbitten"))
            bonusRow(engineOnly, "Frostbite Effect", ModType::Increased, {"FrostbiteEffect"}, typed);
        if (tenacity > 0) {
            SheetStat& row = add(engineOnly, "Max Tenacity Blessing", num(fixedMax ? fixedMax->value : maxTenacity + base("AdditionalTenacityBlessing"), 0));
            row.sources.push_back({"Base", num(kBaseMaxBlessings, 0)});
            sources(row, ModType::Base, {"MaxTenacityBlessing", "AdditionalTenacityBlessing"}, ctx, false);
        }
        if (focus > 0) {
            SheetStat& row = add(engineOnly, "Max Focus Blessing", num(fixedMax ? fixedMax->value : maxFocus + base("AdditionalFocusBlessing"), 0));
            row.sources.push_back({"Base", num(kBaseMaxBlessings, 0)});
            sources(row, ModType::Base, {"MaxFocusBlessing", "AdditionalFocusBlessing"}, ctx, false);
            if (flagSet("TenacityMaxBonusToFocus") && tenacityBonus != 0)
                row.sources.push_back({"Tenacity Blessing's max stack bonuses", num(tenacityBonus, 0)});
            if (flagSet("BiggestMaxBonusToFocus") && std::max(agilityBonus, tenacityBonus) != 0)
                row.sources.push_back({"The bigger of Agility's and Tenacity's max stack bonuses",
                                       num(std::max(agilityBonus, tenacityBonus), 0)});
        }
        if (agility > 0) {
            SheetStat& row = add(engineOnly, "Max Agility Blessing", num(fixedMax ? fixedMax->value : maxAgility + base("AdditionalAgilityBlessing"), 0));
            row.sources.push_back({"Base", num(kBaseMaxBlessings, 0)});
            sources(row, ModType::Base, {"MaxAgilityBlessing", "AdditionalAgilityBlessing"}, ctx, false);
        }
        if (spell) {
            SheetStat& row = add(engineOnly, "Max Spell Burst", "");
            row.value = num(sources(row, ModType::Base, {"MaxSpellBurst"}, ctx, false), 0);
            bonusRow(engineOnly, "Spell Burst Charge Speed", ModType::Increased, {"SpellBurstChargeSpeed"}, ctx);
        }
        // Vendetta's Skill Area (owner, 2026-11-08: shown, no DPS effect): its own bonuses plus its share of your Skill Area
        // bonuses, up to the line's cap. ASSUMED: the share takes the Skill Area bonus the sheet sums (increased).
        // A Vendetta section (owner, 2026-11-08): its timing, crit (Feline Fury reads it), Incisive, area and radius.
        if (build.vendettaCooldown > 0.0) {
            const EvalContext vendetta{bit(SkillTag::Attack) | bit(SkillTag::Melee) | bit(SkillTag::Area), 0, ctx.config, "Vendetta", nullptr};
            const std::string group = "Vendetta";
            {
                const bool endless = build.endlessRepeats > 0;
                const double card = endless ? build.endlessCooldown : build.vendettaCooldown;
                const bool none = flagSet("VendettaNoCooldown");
                SheetStat& cd = add(group, "Cooldown", none ? std::string("none") : std::format("{:.2f} s", card / std::max(0.01, characterRecovery)));
                if (none) cd.sources.push_back({"Leisurely Stroll, with Hasten", ""});
                else {
                    cd.sources.push_back({endless ? "Endless Vendetta's card" : "Vendetta's card", std::format("{:g} s", card)});
                    cd.sources.push_back({"Cooldown Recovery Speed", std::format("x{:.3f}", characterRecovery)});
                }
                if (endless)
                    add(group, "Endless Vendetta burst", std::format("{} casts in {:.2f} s", r.endlessCasts, r.endlessBurst))
                        .sources.push_back({"Endless Vendetta's card", std::format("{:+g}% additional Attack Speed, {:+g}% a repeat",
                                                                                   build.endlessStart, build.endlessStep)});
                if (r.vendettaPhantoms > 0.0)
                    add(group, "Phantom Vendettas per Vendetta", std::format("{:.3f}", r.vendettaPhantoms))
                        .sources.push_back({"Their triggered casts' damage", std::format("x{:.2f}", r.vendettaPhantomFactor)});
                SheetStat& cast = add(group, "Cast time", std::format("{:.3f} s", r.vendettaCastTime));
                cast.sources.push_back({"1 a second (its card's Cast Speed 1) x your Attack Speed bonuses", ""});
                add(group, "Cast every", std::format("{:.2f} s", r.vendettaInterval))
                    .sources.push_back({"The longer of the cooldown and the cast time", ""});
                SheetStat& crit = add(group, "Critical Strike Chance",
                                      r.vendettaCrit > constants::kMaxCritChance
                                          ? std::format("{} ({})", pct(constants::kMaxCritChance * 100.0), pct(r.vendettaCrit * 100.0))
                                          : pct(r.vendettaCrit * 100.0));
                crit.sources.push_back({"The main hand's rating with your Critical Strike Rating bonuses (an attack's)", ""});
                SheetStat& trig = add(group, "Main skill casts per Vendetta", std::format("{:.3f}", r.vendettaTriggers));
                trig.sources.push_back({"Base", "1"});
                if (r.vendettaTriggers > 1.0)
                    trig.sources.push_back({"Feline Fury, from its Effective Critical Strike Chance", std::format("{:+.3f}", r.vendettaTriggers - 1.0)});
                if (r.vendettaExcessFactor > 1.0) {
                    SheetStat& ex = add(group, "Excess crit damage (average)", std::format("x{:.3f}", r.vendettaExcessFactor));
                    ex.sources.push_back({"Feline Fury, from its Excess Critical Strike Chance", ""});
                }
                add(group, "Triggered casts per second", std::format("{:.3f}", r.vendettaTriggers / std::max(0.01, r.vendettaInterval)));
                if (const auto up = cfg.var("incisive uptime"); up && flagSet("IncisiveSource"))
                    add(group, "Incisive uptime", pct(*up * 100.0)).sources.push_back({"Its duration / the time between Vendettas, at most 100%", ""});
            }
            SheetStat& row = add(group, "Vendetta Skill Area", "");
            double total = sources(row, ModType::Increased, {"VendettaArea"}, vendetta, true);
            const double area = db.sum(ModType::Increased, {"SkillArea"}, vendetta);
            for (const Mod& m : db.mods())
                if (m.stat == "VendettaAreaShare" && db.applies(m, vendetta)) {
                    const double cap = m.group.empty() ? 1e9 : std::stod(m.group);
                    const double shared = std::min(cap, m.value / 100.0 * area);
                    total += shared;
                    row.sources.push_back({m.source, std::format("{:+.4g}% ({:g}% of {:+.4g}% Skill Area, up to {:g}%)", shared, m.value, area, cap)});
                }
            row.value = pct(total);
            // Its radius: the card's 9 m (owner) for Skill Area x (1 + bonuses) x additional (tlidb's Area manual).
            // Skill Area scales the radius directly (owner, 2026-11-08).
            if (build.vendettaRadius > 0.0) {
                const double scale = (1.0 + total / 100.0) * db.more({"VendettaArea"}, vendetta);
                SheetStat& radius = add(group, "Vendetta Radius", std::format("{:.2f} m", build.vendettaRadius * std::max(0.0, scale)));
                radius.sources.push_back({"Base (Vendetta's card)", std::format("{:g} m", build.vendettaRadius)});
                radius.sources.push_back({"Skill Area", std::format("x{:.3f}", scale)});
            }
        }
        // Skill levels: the skill's and each of its supports', the gem level and every "+X Skill Level" line that
        // reaches it, asked with the tags Build.cpp used (BuildState::skillLevelMakeup).
        auto levelRow = [&](const std::string& key, const std::string& label) {
            const auto made = build.skillLevelMakeup.find(key);
            const auto level = build.skillLevels.find(key);
            if (made == build.skillLevelMakeup.end() || level == build.skillLevels.end()) return;
            SheetStat& row = add(engineOnly, label, num(level->second, 0));
            row.sources.push_back({"Gem level", num(made->second.gem, 0)});
            if (made->second.fixed) {
                row.sources.push_back({"Level set by the gear line that gives it; Skill Level lines do not raise it", ""});
                return;
            }
            const EvalContext levelCtx{made->second.tags, 0, &build.config, "", nullptr};
            sources(row, ModType::Base, {"SkillLevel"}, levelCtx, false);
        };
        levelRow(s.name, "Skill Level: " + s.name);
        for (const auto& [key, level] : build.skillLevels)
            if (key.starts_with(s.name + "|")) levelRow(key, "Support Level: " + key.substr(s.name.size() + 1));

        // Only stats the build has: a row with nothing behind it (or only its base) is left out. Crit chance, crit
        // damage and casts per second always stay.
        std::vector<SheetStat> kept(r.sheet.begin(), r.sheet.begin() + static_cast<std::ptrdiff_t>(firstOptional));
        for (std::size_t i = firstOptional; i < r.sheet.size(); ++i) {
            const SheetStat& row = r.sheet[i];
            const bool always = row.name.ends_with("Critical Strike Chance") || row.name.ends_with("Critical Strike Damage") ||
                                row.name.ends_with("per second");
            // A percentage that sums to 0 is left out too (owner, 2026-10-31: no clutter for types a build does not use).
            const bool zero = row.value == "0%" || row.value == "-0%";
            if (always || (!zero && std::any_of(row.sources.begin(), row.sources.end(), [](const SheetSource& x) { return x.source != "Base"; })))
                kept.push_back(row);
        }
        r.sheet = std::move(kept);
    };

    // --- Attacks: weapon damage, per-weapon crit and speed, weapons alternate ------------------------
    if ((s.tags & bit(SkillTag::Attack)) && !build.weapons.empty()) return [&]() TOB_NOINLINE -> SkillDpsResult {
        std::vector<WeaponStats> weapons = build.weapons;
        // Main-hand and off-hand lines count only on that hand's swings (owner: the sheet shows each hand's crit).
        // The first weapon is the main hand; one weapon, or Conspire / Joined Forces, attacks with the main hand only.
        Config mainCfg = cfg, offCfg = cfg;
        mainCfg.flags["main hand"] = true;
        offCfg.flags["off hand"] = true;
        EvalContext mainCtx = ctx, offCtx = ctx;
        mainCtx.config = &mainCfg;
        offCtx.config = &offCfg;
        // "Adds X - Y Physical Damage to the Main-Hand Weapon" joins the weapon's base flat damage, scaled by its
        // "% Gear <type> Damage" (owner); "+40% additional Base Damage for Off-Hand Weapons" multiplies that weapon's
        // damage, like other additional mods (owner).
        for (std::size_t h = 0; h < weapons.size() && h < 2; ++h) {
            const EvalContext& handCtx = h == 0 ? mainCtx : offCtx;
            const double scale = db.more({"WeaponBaseDamage"}, handCtx);
            // "+15% Main-Hand Weapon Attack Speed": that weapon's own speed, before the hands are averaged (owner's
            // sheet). From another item it adds to the weapon's "% gear Attack Speed" (owner's sheet: a 1.5 weapon with +9%
            // shows 1.64, with Death's Touch +16% 1.88 = 1.5 x 1.25).
            if (const double handSpeed = db.sum(ModType::Increased, {"HandAttackSpeed"}, handCtx); handSpeed != 0.0)
                weapons[h].attackSpeed =
                    weapons[h].baseAttackSpeed * (1.0 + (weapons[h].gearAttackSpeedInc + handSpeed) / 100.0);
            for (DamageType t : kAllDamageTypeList) {
                EvalContext tctx = handCtx;
                tctx.damageTypes = bit(t);
                DamageRange& d = weapons[h].damage[index(t)];
                const double gear = weapons[h].gearDamageScale[index(t)];
                d.min = (d.min + db.sum(ModType::Base, {"HandAddedMin"}, tctx) * gear) * scale;
                d.max = (d.max + db.sum(ModType::Base, {"HandAddedMax"}, tctx) * gear) * scale;
            }
        }
        // Conspire (100%) / Joined Forces (60%): the off-hand does not attack; that share of its
        // damage is added to the main-hand base damage instead (confirmed).
        // Joined Force (core talent / blend) writes its share out: "Adds 60% of the damage of the Off-Hand Weapon ...".
        const double merge = std::max({flagSet("Conspire") ? 1.0 : 0.0, flagSet("JoinedForces") ? 0.6 : 0.0,
                                       base("OffHandMerge") / 100.0});
        if (merge > 0 && weapons.size() > 1) {
            for (std::size_t i = 0; i < kDamageTypeCount; ++i) {
                weapons[0].damage[i].min += merge * weapons[1].damage[i].min;
                weapons[0].damage[i].max += merge * weapons[1].damage[i].max;
            }
            weapons.resize(1);
        }
        // Hits are computed at 100% weapon damage and scaled per component; damage is linear in it.
        const double pct = 100.0;

        // One attack, averaged over the weapons (they alternate, one hit per weapon in turn, confirmed), under
        // the current config: a combo stage sets its own flags first, so stage-only mods take part.
        struct Strike {
            double damage = 0.0, erosion = 0.0, time = 0.0;   // per attack
            double elemental = 0.0;   // the Fire, Cold and Lightning part (Mercury Baptism records it)
            double speedInc = 0.0;
            double critChance = 0.0;  // the main hand's
        };
        auto strike = [&](bool log) {
            Strike st;
            st.speedInc = db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, ctx);
            // A Sentry's Multistrike follow-ups speed up its Cast Frequency instead (ASSUMED).
            if (sentry) st.speedInc = (sentryFrequency(ctx, st.speedInc, 1.0) - 1.0) * 100.0;
            double mainStat = 0.0;
            for (const std::string& name : s.mainStats) mainStat += attribute(name);
            const double common = skillLevelDamage(s) * (1.0 + mainStatPerPoint * mainStat / 100.0) *
                                  multipleDamage;
            const bool noCritDamage = flagSet("NoCritDamage");   // crits at x1 (owner, 2026-11-03)
            const double critMultiplier = noCritDamage ? 1.0 : 1.0 + (constants::kBaseCritDamagePct + base("CritDamage")) / 100.0;
            const double onCrit = noCritDamage ? 1.0 : db.more({"CritHitDamage", "CritDamageTaken"}, ctx);

            // Both hands attack at the average of the weapons' speeds (owner's sheet: 1.35 and 1.46 swords give
            // 1.405 x bonuses on each hand, whichever hand holds which).
            double weaponSpeed = 0.0;
            for (const WeaponStats& w : weapons) weaponSpeed += w.attackSpeed / static_cast<double>(weapons.size());
            for (const WeaponStats& w : weapons) {
                // The current config (a combo stage's flags) plus this hand's flag.
                Config handCfg = *ctx.config;
                handCfg.flags[&w == &weapons.front() ? "main hand" : "off hand"] = true;
                EvalContext hctx = ctx;
                hctx.config = &handCfg;
                const double critInc = 1.0 + db.sum(ModType::Increased, {"CritRating"}, hctx) / 100.0;
                const double critMore = db.more({"CritRating"}, hctx);
                const double handSpeedInc = db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, hctx);
                const double speedMore = db.more({"AttackSpeed", "Speed"}, hctx);
                DamageByType raw{};
                for (DamageType t : kAllDamageTypeList) {
                    EvalContext tctx = hctx;
                    tctx.damageTypes = bit(t);
                    const double addMin = db.sum(ModType::Base, {"AddedDamageMin"}, tctx);
                    const double addMax = db.sum(ModType::Base, {"AddedDamageMax"}, tctx);
                    // Weapon attacks: added damage effectiveness equals the hit component % (confirmed).
                    raw[index(t)] = {w.damage[index(t)].min * pct / 100.0 + addMin * pct / 100.0,
                                     w.damage[index(t)].max * pct / 100.0 + addMax * pct / 100.0};
                    // The Sheet's damage ranges: the main hand's flat damage of each type with its bonuses and
                    // additional bonuses, at 100% weapon damage (no conversion, crit or enemy).
                    if (log && &w == &weapons.front()) {
                        const double scale = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, tctx) / 100.0) *
                                             db.more({"Damage", "HitDamage"}, tctx);
                        r.sheetRanges[index(t)] = {(w.damage[index(t)].min + addMin) * scale, (w.damage[index(t)].max + addMax) * scale};
                    }
                }
                // Crit damage of the types each portion has been ("+21% Fire Critical Strike Damage").
                double hit = 0.0, erosion = 0.0, critHit = 0.0, critErosion = 0.0;
                // Law of Trinity: no conversion, and each type's hit and crit hit kept apart to weigh them below.
                std::array<double, kDamageTypeCount> typeHit{}, typeCrit{};
                for (const DamagePortion& p : withGained(applyConversions(raw, trinity > 0.0 ? std::vector<Conversion>{} : conversions))) {
                    const DamageType taken = mitigatedAs(p.type);
                    EvalContext finalCtx = hctx, historyCtx = hctx;
                    finalCtx.damageTypes = bit(taken);
                    historyCtx.damageTypes = p.history;
                    double v = rollAverage(p.damage.min, p.damage.max, historyCtx) * (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, historyCtx) / 100.0) *
                               db.more({"Damage", "HitDamage"}, historyCtx) * db.more({"DamageTaken", "HitDamageTaken"}, finalCtx);
                    if (cfg.flag("frostbitten") && taken == DamageType::Cold)
                        v *= 1.0 + r.frostbiteRating / 100.0 * frostbiteEffect(finalCtx);
                    if (taken != DamageType::Physical)
                        v *= 1.0 - (enemyRes(db, finalCtx)) / 100.0;
                    v *= 1.0 - enemyArmor(db, taken, finalCtx) / 100.0;
                    const double onCritV = noCritDamage ? v
                                                        : v * (1.0 + (constants::kBaseCritDamagePct + db.sum(ModType::Base, {"CritDamage"}, historyCtx)) / 100.0) *
                                                              db.more({"CritHitDamage", "CritDamageTaken"}, historyCtx);
                    hit += v;
                    critHit += onCritV;
                    typeHit[index(p.type)] += v;
                    typeCrit[index(p.type)] += onCritV;
                    if (p.type == DamageType::Erosion) {
                        erosion += v;
                        critErosion += onCritV;
                    }
                }
                if (trinity > 0.0) {
                    const auto [hitT, critT] = trinityHit(raw, typeHit, typeCrit, trinity);
                    hit = hitT;
                    critHit = critT;
                    erosion = critErosion = 0.0;
                }
                // Attacks start from the weapon's crit rating; global crit rating applies on top (confirmed).
                double chance = std::clamp((w.critRating + db.sum(ModType::Base, {"CritRating"}, hctx)) * critInc * critMore * constants::kCritChancePerRating,
                                           0.0, constants::kMaxCritChance);
                chance = luckyCrit(chance);
                if (flagSet("GuaranteedCrit")) chance = 1.0;
                if (flagSet("CannotCrit")) chance = 0.0;
                if (&w == &weapons.front()) st.critChance = chance;
                const double elemental =
                    trinity > 0.0 ? hit
                                  : typeHit[index(DamageType::Fire)] + typeHit[index(DamageType::Cold)] + typeHit[index(DamageType::Lightning)];
                const double elementalCrit =
                    trinity > 0.0 ? critHit
                                  : typeCrit[index(DamageType::Fire)] + typeCrit[index(DamageType::Cold)] + typeCrit[index(DamageType::Lightning)];
                hit = common * ((1.0 - chance) * hit + chance * critHit);
                erosion = common * ((1.0 - chance) * erosion + chance * critErosion);
                st.elemental += common * ((1.0 - chance) * elemental + chance * elementalCrit) / static_cast<double>(weapons.size());

                // Attack Sentries (Einherjars): the weapons' attack speed is their base, sped up by Cast Frequency.
                const double aps =
                    sentry ? sentries * std::min(kMaxActionsPerSecond, weaponSpeed * sentryFrequency(hctx, handSpeedInc, speedMore))
                           : std::min(kMaxActionsPerSecond, weaponSpeed * (1.0 + handSpeedInc / 100.0) * speedMore) * loopShare;
                if (log) {
                    r.breakdown.add("Attack", std::format("{}: {:.4g} per hit, {:.2f} attacks/s, {:.1f}% crit", w.slot, hit, aps, chance * 100.0));
                    if (&w == &weapons.front()) r.critChance = chance;
                    r.critMultiplier = critMultiplier;
                    r.critHitRatio = critMultiplier * onCrit;
                }
                st.damage += hit / static_cast<double>(weapons.size());
                st.erosion += erosion / static_cast<double>(weapons.size());
                st.time += aps > 0 ? 1.0 / aps / static_cast<double>(weapons.size()) : 0.0;
            }
            return st;
        };
        // Frantic Shadow (owner, 2026-10-28): "X% chance to gain +Y% Attack Speed for Z s when Shadows hit enemies".
        // Each line is its own buff and a new proc refreshes it, so it is up 1 - e^(-chance x Shadow hits/s x Z) of the
        // time; the Attack Speed raises the Shadows' hit rate, so the two are worked out together.
        {
            struct Proc { std::size_t index; double speed, chance, seconds; };
            std::vector<Proc> procs;
            if (shadowCount > 0.0) {
                for (const Mod& m : db.mods()) {
                    if (m.stat != "ShadowHitAttackSpeed" || !db.applies(m, ctx)) continue;
                    const auto bar = m.group.find('|');
                    procs.push_back({0, m.value, std::stod(m.group.substr(0, bar)) / 100.0, std::stod(m.group.substr(bar + 1))});
                }
            }
            double hitsPerAttack = 0.0;   // each Shadow's hits per attack: every part, all landing blades
            for (const auto& c : s.attackComponents)
                hitsPerAttack += c.hits * (c.name == s.projectileComponent ? partProjectileHits : 1.0);
            if (hitsPerAttack <= 0.0) hitsPerAttack = 1.0;
            for (Proc& p : procs) {
                p.index = db.mods().size();
                db.add(builtin("AttackSpeed", ModType::Increased, 0.0, "Frantic Shadow"));
            }
            for (int pass = 0; pass < 20 && !procs.empty(); ++pass) {
                const Strike t = strike(false);
                const double shadowHits = t.time > 0.0 ? shadowCount * hitsPerAttack / t.time : 0.0;
                for (const Proc& p : procs)
                    db.mutableMods()[p.index].value = p.speed * (1.0 - std::exp(-p.chance * shadowHits * p.seconds));
            }
            for (const Proc& p : procs)
                r.breakdown.add("Shadows", std::format("Frantic Shadow: +{:g}% Attack Speed for {:g} s at {:g}% per Shadow hit, "
                                                       "up {:.1f}% of the time", p.speed, p.seconds, p.chance * 100.0,
                                                       db.mods()[p.index].value / p.speed * 100.0));
        }
        // Spare Bombs (Bing's Big Bang Pack) roll on the bomb's crit chance, which a first pass gives.
        if (throwsBombs && std::ranges::any_of(db.mods(), [](const Mod& m) { return m.stat == "SpareBombs"; }))
            bombCritChance = strike(false).critChance;
        const Strike plain = strike(true);
        r.castsPerSecond = plain.time > 0 ? 1.0 / plain.time : 0.0;

        // Multistrike (owner, confirmed): each full 100% chance is a guaranteed extra attack, the rest is the
        // chance of one more; the count does not grow between uses. The k-th extra attack deals
        // (1 + increment)^k as its own multiplier, where additional increment multiplies the increment, and
        // gets +20% increased attack speed (flat, not growing per strike). Moving interrupts it; the dummy is
        // fought standing still: with Config "standing still while attacking" off there is no Multistrike (owner, engine
        // rule). The increment does not apply to ailments (owner's best guess, untested).
        // Increment mods from several sources add (owner's sheet: talent +16 and slate +32 = 48%).
        double msDamage = 1.0, msTime = 1.0;
        // A hit with the "during Multistrike" gains, over the same hit without them.
        auto multistrikeGain = [&](double without) {
            if (without <= 0.0 || std::ranges::none_of(db.mods(), [&](const Mod& m) { return m.stat == "MultistrikeGainAs" && db.applies(m, ctx); }))
                return 1.0;
            duringMultistrike = true;
            const double with = strike(false).damage;
            duringMultistrike = false;
            return with / without;
        };
        // The damage multipliers of a chain's attacks at its max Multistrike Count, summed (on average): Ghost Blade
        // explodes on each (owner, 2026-10-30; one, the last, without an initial count).
        double msAtMax = 1.0;
        // Sentries cannot Multistrike unless a line lets them (Ghost Blade Einherjar's card, "Sentries can perform
        // Multistrike"); they never move.
        const TagMask noMultistrike = bit(SkillTag::Mobility) | bit(SkillTag::Channeled) |
                                      (flagSet("SentryMultistrike") ? TagMask{0} : bit(SkillTag::Sentry));
        const double msChance = (s.tags & noMultistrike) || (!sentry && !cfg.flag("standing still while attacking"))
                                    ? 0.0
                                    : std::max(0.0, base("MultistrikeChance") / 100.0);
        const double increment = base("MultistrikeIncrement") / 100.0 * db.more({"MultistrikeIncrement"}, ctx);
        const double msFull = std::floor(msChance);
        const double msExtraChance = msChance - msFull;
        // Time of an extra attack relative to an attack outside Multistrike.
        auto extraTime = [&](double speedInc) {
            // "additional Attack Speed when performing Multistrikes" multiplies the extra attacks' speed.
            return (1.0 + speedInc / 100.0) / (1.0 + (speedInc + kMultistrikeAttackSpeed + base("MultistrikeAttackSpeed")) / 100.0) /
                   db.more({"MultistrikeAttackSpeed"}, ctx);
        };
        if (msChance > 0.0) {
            for (double k = 1; k <= msFull + 1; ++k) msTime += (k <= msFull ? 1.0 : msExtraChance) * extraTime(plain.speedInc);
            // A chain is its guaranteed attacks, or one more at the leftover chance. Each attack's Multistrike Count is
            // its place in the chain (the first 0) plus Cat's Punches' initial count, up to the chain's last (owner,
            // 2026-10-30: at 200% with +1, "Multistrike 1, 2, 2"); it deals (1 + increment)^count, and attacks with a
            // count of 1 or more take "during Multistrike" damage (Stalker, "when they Multistrike"). Cat Dive gives
            // those a chance to deal the chain's last count's damage (ASSUMED: not the first attack at count 0).
            const double initial = std::max(0.0, std::floor(base("MultistrikeInitialCount")));
            const double dive = std::clamp(base("MultistrikeMaxCountChance") * movementSpeed / 100.0, 0.0, 1.0);
            // Devouring Tide (owner, 2026-11-05): "Adds 30% of Physical Damage as Fire Damage during Multistrike" counts on
            // the same attacks: only the extra ones, or every one when an initial count moves the chain up.
            const double during = db.more({"MultistrikeExtraDamage"}, ctx) * multistrikeGain(plain.damage);
            auto attack = [&](double count, double last) {
                const double at = std::pow(1.0 + increment, count) * (count >= 1 ? during : 1.0);
                if (count < 1 || count >= last) return at;
                return (1.0 - dive) * at + dive * std::pow(1.0 + increment, last) * during;
            };
            auto chain = [&](double length) {
                double total = 0.0, atMax = 0.0;
                for (double k = 0; k < length; ++k) {
                    const double count = std::min(k + initial, length - 1.0);
                    total += attack(count, length - 1.0);
                    if (count == length - 1.0) atMax += attack(count, length - 1.0);
                }
                return std::pair{total, atMax};
            };
            const auto [shortTotal, shortAtMax] = chain(msFull + 1.0);
            const auto [longTotal, longAtMax] = chain(msFull + 2.0);
            msDamage = (1.0 - msExtraChance) * shortTotal + msExtraChance * longTotal;
            msAtMax = (1.0 - msExtraChance) * shortAtMax + msExtraChance * longAtMax;
            if (initial > 0.0 || dive > 0.0)
                r.breakdown.add("Multistrike", std::format("counts start at {:g}, {:.0f}% chance of a max-count attack",
                                                           initial, dive * 100.0));
            r.multistrikeAttacks = 1.0 + msChance;
            r.breakdown.add("Multistrike", std::format("{:.2f} attacks per chain, +{:.1f}% increment: x{:.3f} damage over x{:.3f} time",
                                                       r.multistrikeAttacks, increment * 100.0, msDamage, msTime));
            // Ghost Blade Einherjar: "can only attack again 1 s after launching a Multistrike", the interval shortened by
            // Cast Frequency (its card): each Sentry's chain takes at least that long (ASSUMED: counted from the chain's
            // start).
            if (const double lockout = flagSet("SentryUnbroken") ? 0.0 : base("SentryMultistrikeLockout");
                sentry && lockout > 0.0 && r.castsPerSecond > 0.0) {
                const double perSentry = r.castsPerSecond / sentries;   // attacks a second outside Multistrike
                const double wait = lockout / sentryFrequency(ctx, db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, ctx),
                                                              db.more({"AttackSpeed", "Speed"}, ctx));
                if (wait > msTime / perSentry) {
                    msTime = wait * perSentry;
                    r.breakdown.add("Multistrike", std::format("each Sentry waits {:.3f} s from one chain to the next", wait));
                }
            }
        }

        // Added flat damage for attacks' ailments is the weapon's damage plus flat added damage (tlidb); the
        // main-hand weapon is used.
        EvalContext allTypes = ctx;
        allTypes.damageTypes = kAllDamageTypesMask;
        allTypes.config = &mainCfg;
        double flat = (db.sum(ModType::Base, {"AddedDamageMin"}, allTypes) + db.sum(ModType::Base, {"AddedDamageMax"}, allTypes)) / 2.0;
        for (const DamageRange& d : weapons.front().damage) flat += d.avg();

        // --- Combo skills (owner): Starter 1 -> Starter 2 -> Finisher, over and over; starters are never
        // repeated, and the dummy is hit without pauses, so Combo Points never fall off. Each Starter gains
        // Combo Points; the Finisher consumes them all and deals one more hit per point, up to the card's cap.
        // Combo Finisher Amplification multiplies the Finisher only, its sources adding together. Combo Damage
        // Enhancement is a bucket of its own, applied through the mods (they require the Combo tag).
        // A Multistrike's extra attacks advance the combo: each one is the next stage.
        if ((s.tags & bit(SkillTag::Combo)) && !s.attackComponents.empty()) {
            const std::vector<MainSkill::AttackComponent>& stages = s.attackComponents;
            const std::size_t n = stages.size();
            int starters = 0;
            for (const auto& st : stages) starters += st.name.starts_with("combo starter") ? 1 : 0;
            // Each Starter gains 1 Combo Point before "+N Combo Points gained from Combo Starters" (owner: a plain
            // Crescent Slash Finisher shows exactly 3 damage numbers, 1 + 2 points).
            const double points = starters * (1.0 + base("ComboPointsPerStarter"));
            // Heart of Animitta (owner, 2026-11-05): a Finisher's Critical Strike puts Combo Points into the next Finisher, so
            // that share of the Finishers has them, averaged in below. Any of its hits can crit, once a cast (owner, 2026-11-06).
            const double finisherPoints = base("ComboPointOnFinisherCrit");
            double finisherChance = 0.0;
            if (finisherPoints > 0.0)
                for (const auto& st : stages)
                    if (!st.name.starts_with("combo starter")) {
                        const double more = st.hitsPerPointCap > 0 ? st.baseExtraHits + std::min(points, static_cast<double>(st.hitsPerPointCap)) : 0.0;
                        finisherChance = 1.0 - std::pow(1.0 - r.critChance, st.hits + more);
                    }
            cfg.vars["combo points consumed"] = points + finisherChance * finisherPoints;

            // Mark (Spectral Slash, owner's tooltip): +30% additional damage taken from this skill for 5 s, put on by
            // a stage's hit and removed when the combo ends, so it covers the later stages of every combo.
            // ASSUMED: the hit that inflicts it does not benefit from it.
            std::size_t markedFrom = n;
            for (std::size_t i = 0; i < n; ++i)
                if (stages[i].inflictsMark) {
                    markedFrom = i + 1;
                    break;
                }
            if (markedFrom < n) {
                Mod m = builtin("DamageTaken", ModType::Additional, kMarkDamageTaken, "Spectral Slash's Mark");
                m.conditions.push_back({"spectral slash mark"});
                db.add(m);
            }
            const bool markedAnyway = cfg.flag("marked");   // plain or Enhanced Mark from another source

            std::vector<double> damage(n), time(n), hits(n), extra(n), gained(n, 1.0);
            for (std::size_t i = 0; i < n; ++i) {
                const auto& st = stages[i];
                const bool starter = st.name.starts_with("combo starter");
                const std::string stageFlag = starter ? "combo starter" : "combo finisher";
                cfg.flags[stageFlag] = true;
                cfg.flags[st.name] = true;
                cfg.flags["spectral slash mark"] = i >= markedFrom;
                cfg.flags["marked"] = markedAnyway || i >= markedFrom;
                const Strike one = strike(false);
                gained[i] = multistrikeGain(one.damage);
                hits[i] = st.hits;
                // The stage's weapon damage times its hits with these points, and the hits gained from them.
                auto withPoints = [&](double consumed) {
                double perHit = st.hits, gainedHits = 0.0;
                if (st.hitsPerPointCap > 0) {
                    // Spectral Slash (owner's dummy numbers 268, ~268, 80, 81 with 2 points): the base Clone hits as hard
                    // as the Finisher; the Clones gained from points hit for (100 - falloff)% (30% at 70%). The card's
                    // cap counts only the Clones from points (recording with 4 points: 455, 455 and four 136/137s).
                    const double always = st.baseExtraHits;
                    const double more = std::min(consumed, static_cast<double>(st.hitsPerPointCap));
                    gainedHits = always + more;
                    perHit += always + more * (1.0 - st.extraHitFalloffPct / 100.0);
                }
                double scale = st.weaponDamagePct / 100.0 * perHit;
                // Combo Finisher Amplification counts once per Combo Point consumed (owner's dummy: Spectral Slash's
                // Finisher hit for 268 = 167.3 x (1 + 30% x 2 points)).
                if (!starter) scale *= 1.0 + base("ComboFinisherAmplification") / 100.0 * consumed;
                return std::pair{scale, gainedHits};
                };
                auto [scale, gainedHits] = withPoints(points);
                if (!starter && finisherChance > 0.0) {
                    const auto [moreScale, moreHits] = withPoints(points + finisherPoints);
                    scale += finisherChance * (moreScale - scale);
                    gainedHits += finisherChance * (moreHits - gainedHits);
                }
                hits[i] += gainedHits;
                damage[i] = one.damage * scale * r.hitsPerCast * r.tangles;
                time[i] = one.time;
                extra[i] = extraTime(one.speedInc);
                cfg.flags.erase(stageFlag);
                cfg.flags.erase(st.name);
                cfg.flags.erase("spectral slash mark");
                cfg.flags["marked"] = markedAnyway;
                r.breakdown.add("Combo", std::format("{}: {:.0f}% x {:.4g} hit(s){} = {:.4g} per attack, {:.3f} s",
                                                     st.name, st.weaponDamagePct, hits[i],
                                                     starter ? "" : std::format(", {:.0f} points consumed", points),
                                                     damage[i], time[i]));
            }

            // The sequence: each stage once, and "+N Combo Finisher charge(s)" casts the Finisher N more times, each
            // consuming the same points (tlidb Combo manual).
            const int finisherCharges = std::max(0, static_cast<int>(base("ComboFinisherCharges")));
            std::vector<std::size_t> order;
            for (std::size_t i = 0; i < n; ++i) {
                order.push_back(i);
                if (!stages[i].name.starts_with("combo starter"))
                    for (int c = 0; c < finisherCharges; ++c) order.push_back(i);
            }
            const std::size_t len = order.size();

            // Chains of 1 + Multistrike attacks walk through the sequence. Which step a chain starts on is averaged
            // over a long fight that opens on Starter 1 (a Cesaro average, so chains that always line up count).
            std::vector<std::pair<int, double>> lengths{{1 + static_cast<int>(msFull), 1.0 - msExtraChance}};
            if (msExtraChance > 0.0) lengths.push_back({2 + static_cast<int>(msFull), msExtraChance});
            std::vector<double> at(len, 0.0), share(len, 0.0);
            at[0] = 1.0;
            constexpr int kChains = 600;
            for (int c = 0; c < kChains; ++c) {
                std::vector<double> next(len, 0.0);
                for (std::size_t i = 0; i < len; ++i) {
                    share[i] += at[i] / kChains;
                    for (auto [chain, p] : lengths) next[(i + static_cast<std::size_t>(chain)) % len] += at[i] * p;
                }
                at = std::move(next);
            }
            double chainTime = 0.0, chainAttacks = 0.0, chainHits = 0.0, chainDamage = 0.0;
            const int initialCount = static_cast<int>(std::max(0.0, std::floor(base("MultistrikeInitialCount"))));
            std::vector<double> stageDamage(n, 0.0);
            for (std::size_t i = 0; i < len; ++i) {
                for (auto [chain, p] : lengths) {
                    for (int k = 0; k < chain; ++k) {
                        const std::size_t j = order[(i + static_cast<std::size_t>(k)) % len];
                        const double w = share[i] * p;
                        const bool counted = std::min(k + initialCount, chain - 1) >= 1;
                        stageDamage[j] += w * damage[j] * std::pow(1.0 + increment, k) * (counted ? gained[j] : 1.0);
                        chainTime += w * time[j] * (k == 0 ? 1.0 : extra[j]);
                        chainHits += w * hits[j];
                        chainAttacks += w;
                    }
                }
            }
            for (std::size_t i = 0; i < n; ++i) {
                const double dps = chainTime > 0 ? stageDamage[i] / chainTime : 0.0;
                r.components.push_back({stages[i].name, dps, true});
                r.breakdown.add("DPS", std::format("{}: {:.4g} DPS", stages[i].name, dps));
                r.dps += dps;
                chainDamage += stageDamage[i];
            }
            r.castsPerSecond = chainTime > 0 ? chainAttacks / chainTime : 0.0;
            r.averageHit = chainAttacks > 0 ? chainDamage / chainAttacks / (r.hitsPerCast * r.tangles) : 0.0;
            r.hitDps = r.dps;
            // Every hit of every stage rolls for ailments.
            const double chainHitsPerSecond = chainTime > 0 ? chainHits / chainTime : 0.0;
            addDeterioration(plain.damage > 0 ? r.hitDps * plain.erosion / plain.damage : 0.0, chainHitsPerSecond * projectiles * r.tangles);
            addAilments(chainHitsPerSecond * projectiles * r.tangles, flat, r.hitsPerCast / projectiles);
            r.breakdown.add("DPS", std::format("combo of {} casts, {:.2f} attacks/s, {:.2f} hits/s, total {:.4g}",
                                               len, r.castsPerSecond, chainHitsPerSecond, r.dps));
            return r;
        }

        double attacksPerSecond = r.castsPerSecond;   // outside Multistrike
        // Escapist's bombs: each bomb is a use of the skill, at the throwing rate in place of the attack rate (owner,
        // 2026-11-07). Multistrike repeats the throw, and the repeats' bombs take the chain's damage increment like
        // any Multistrike (owner's dummy test, 2026-11-07).
        if (throwsBombs) {
            const double throws = bombThrowsPerSecond(ctx), perThrow = bombsPerThrow(ctx);
            const auto [spare, spareDamage] = spareBombs(ctx);
            // A Spare Bomb is a use at its damage factor: counted as that share of a use (its ailments too, ASSUMED).
            attacksPerSecond = throws * perThrow * (1.0 + spare * spareDamage);
            r.breakdown.add("Speed", std::format("Bombs: {:.3f} throws a second x {:.2f} bombs = {:.3f} bombs a second, each a use of the skill",
                                                 throws, perThrow, throws * perThrow));
            if (spare > 0.0)
                r.breakdown.add("Speed", std::format("Spare Bombs: {:.3f} per bomb ({:.1f}% crit), at x{:.2f} damage: {:.3f} uses' worth a second",
                                                     spare, bombCritChance * 100.0, spareDamage, attacksPerSecond));
        }
        r.castsPerSecond = attacksPerSecond * r.multistrikeAttacks / msTime;
        // An attack only a trigger casts (a Focus strike, Build.cpp): the trigger's rate, whatever the Attack Speed.
        if (const auto rate = build.config.var("triggered casts per second")) {
            r.castsPerSecond = std::min(kMaxActionsPerSecond, *rate);
            r.breakdown.add("Speed", std::format("Cast only by its trigger: {:.3g} a second", r.castsPerSecond));
        }
        // Mirage (owner): the Shadows alone attack once per interval, shortened by the skill's Attack Speed bonuses.
        // ASSUMED: Multistrike does not repeat these attacks.
        double mirage = 1.0, mirageHits = 1.0;
        if (const Mod* mi = db.findOverride("MirageInterval", ctx); mi && mi->value > 0.0 && shadowShare > 0.0 &&
                                                                      attacksPerSecond > 0.0) {
            const double rate = (1.0 + db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, ctx) / 100.0) *
                                db.more({"AttackSpeed", "Speed"}, ctx) / mi->value;
            const double perAttack = rate / (attacksPerSecond * r.multistrikeAttacks / msTime);
            mirage = 1.0 + perAttack * shadowShare;
            mirageHits = 1.0 + perAttack * shadowCount / (1.0 + shadowCount);
            r.breakdown.add("Shadows", std::format("Mirage: the Shadows attack alone {:.3f} times/s: x{:.3f} damage", rate, mirage));
        }
        // Nether King's Shadow Strike effect: each Attack Mobility cast triggers the main Shadow Strike skill (full
        // casts, owner). ASSUMED: Multistrike does not repeat them.
        if (const double triggers = base("MobilityShadowTriggers");
            triggers > 0.0 && mobilityInterval > 0.0 && cfg.flag("used attack mobility skill recently") && attacksPerSecond > 0.0) {
            const double extra = triggers / mobilityInterval / (attacksPerSecond * r.multistrikeAttacks / msTime);
            mirage += extra;
            mirageHits += extra;
            r.breakdown.add("Speed", std::format("Each Attack Mobility cast triggers {:g} casts: +{:.3f} casts/s", triggers,
                                                 triggers / mobilityInterval));
        }
        const double dpsAt100 =
            plain.damage * r.hitsPerCast * attacksPerSecond * msDamage / msTime * r.tangles * mirage;

        // Multi-part attacks (e.g. Ice Shot's lances and explosion) each get their own DPS; whether a
        // part hits the main target depends on the situation, so each can be excluded from the total.
        std::vector<MainSkill::AttackComponent> parts = s.attackComponents;
        if (parts.empty()) parts.push_back({"hit", 100.0});
        // Slash-Strike (tlidb manual): each cast is a Sweep Slash, or a Steep Strike at the Steep Strike chance (Icy
        // Blade's Explosion is part of the Steep Strike). Whirlwind (owner) sweeps every round, and the round at max,
        // where it spends its stacks, also has the chance of a Steep Strike.
        const bool slashStrike = s.tags & bit(SkillTag::SlashStrike);
        // "For every +6% Steep Strike chance" (Blazing Sun) counts the skill's chance, above 100% too; Config can set it.
        if (!cfg.var("steep strike chance")) cfg.vars["steep strike chance"] = std::max(0.0, base("SteepStrikeChance"));
        // A Steep Strike attempt makes the next cast a Steep Strike whatever the chance: Icy Blade gains one when a hit
        // lands on a Frozen enemy (ASSUMED: every cast hits, so the attempt's chance is the share of casts it turns).
        const double attempt = cfg.flag("frozen") ? std::clamp(base("SteepStrikeAttemptOnFrozen") / 100.0, 0.0, 1.0) : 0.0;
        const double fromChance =
            base("NoSteepStrikeChance") > 0 ? 0.0 : std::clamp(base("SteepStrikeChance") / 100.0, 0.0, 1.0);
        const double steepChance = base("NoSteepStrike") > 0 ? 0.0 : attempt + (1.0 - attempt) * fromChance;
        const double steepShare = spendsChannel ? steepChance / channelRounds : steepChance;
        const double sweepShare = spendsChannel ? 1.0 : 1.0 - steepChance;
        if (slashStrike)
            r.breakdown.add("DPS", std::format("Slash-Strike: {:.0f}% Steep Strike chance, {:.3g} Steep Strikes per cast",
                                               steepChance * 100.0, steepShare));
        // Channelled attacks released at max (owner): Inexhaustible Barrage, Savage Charge and Charged Pummel channel
        // their rounds, release, and start again. ASSUMED: the release takes one attack, so a cycle is (max - Min)
        // rounds + 1. Savage Charge's Charge hits every round and its Savage Strike on release; Barrage drops 1 wave
        // plus one per stack on release, each wave 1 projectile plus Projectile Quantity (ASSUMED all hit the dummy);
        // Charged Pummel deals nothing while channelling, its Pummel on release.
        static const std::set<std::string> kReleased = {"Inexhaustible Barrage", "Savage Charge", "Charged Pummel"};
        const bool released = channelled && kReleased.contains(s.name);
        const double cycleAttacks = released ? channelRounds + 1.0 : 1.0;
        const double releaseStacks = cfg.var("channeled stacks").value_or(maxChannel);
        // Demolisher Charge: consumed at the start of a cast or channel when there is one; a channel that started
        // without one consumes it on release if it has come back by then (owner). "When consuming Demolisher Charge"
        // bonuses apply to the share of casts (or releases) that consume one.
        double demoShare = 0.0, demoScale = 1.0;
        if (const double interval = base("DemolisherInterval"); interval > 0.0 && attacksPerSecond > 0.0) {
            const double restore = interval / demolisherSpeed();
            demoShare = demolisherShare(restore, cycleAttacks / attacksPerSecond, released);
            Config demoCfg = cfg;
            demoCfg.flags["consuming demolisher charge"] = true;
            EvalContext demoCtx = ctx;
            demoCtx.config = &demoCfg;
            demoScale = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, demoCtx) / 100.0) /
                        (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, ctx) / 100.0) *
                        db.more({"Damage", "HitDamage"}, demoCtx) / db.more({"Damage", "HitDamage"}, ctx);
            r.breakdown.add("DPS", std::format("Demolisher Charge every {:.2f} s: consumed by {:.0f}% of {}, hits x{:.3f} then",
                                               restore, demoShare * 100.0, released ? "releases" : "casts", demoScale));
        }
        const double charged = (1.0 - demoShare + demoShare * demoScale) * sentryDemolisher(attacksPerSecond);   // a consuming hit's average factor
        auto partShare = [&](const std::string& name) {
            if (released) {
                if (name == "charge") return channelRounds / cycleAttacks;
                if (name == "savage strike") return charged / cycleAttacks;
                if (name == "inexhaustible barrage")
                    return barrageWaves * (1.0 + std::max(0.0, base("ProjectileQuantity"))) / cycleAttacks;
                if (name == "pummel")
                    return (1.0 - demoShare + demoShare * demoScale *
                                                  (1.0 + base("PummelDemolisherDamage") / 100.0 * releaseStacks)) /
                           cycleAttacks;
                // The Electric Field only comes with a charge (owner): one tick every 0.3 s for 2 s + 0.2 s per stack.
                if (name == "electric field")
                    return demoShare * (kElectricFieldSeconds + kElectricFieldPerStack * releaseStacks) /
                           kElectricFieldTick / cycleAttacks;
                return 1.0 / cycleAttacks;
            }
            // Ghost Blade's Explosion: on each attack at the chain's max Multistrike Count (msTime attacks' time).
            // Unbroken: none.
            if (name == s.chainEndComponent) return flagSet("SentryUnbroken") ? 0.0 : charged * msAtMax / msDamage;
            if (!slashStrike) return charged;
            if (name == "sweep slash") return sweepShare * charged;
            if (name == "steep strike" || name == "explosion") return steepShare * charged;
            return charged;
        };
        if (released)
            r.breakdown.add("Channelling", std::format("released every {:g} attacks at {:g} stacks", cycleAttacks, releaseStacks));
        // Each form's own additional damage (owner): "+X% additional Steep Strike Damage" on the Steep Strike and its
        // explosions, "Sweep Slash Damage" on the Sweep Slash; Hidden Edge adds per 1% of Steep Strike chance, uncapped.
        // Rampage: N% of the Skill Area bonuses as additional Steep Strike Damage. ASSUMED: N% of the summed increased
        // Skill Area is one additional bonus and N% of each additional Skill Area line is another (they multiply).
        double rampage = 1.0;
        if (const double share = base("SkillAreaToSteepStrike") / 100.0; share > 0.0) {
            rampage = 1.0 + share * db.sum(ModType::Increased, {"SkillArea"}, ctx) / 100.0;
            for (const auto& c : db.contributions(ModType::Additional, {"SkillArea"}, ctx)) rampage *= 1.0 + share * c.value / 100.0;
            r.breakdown.add("Rampage", std::format("{:g}% of Skill Area: x{:.3f} Steep Strike damage", share * 100.0, rampage));
        }
        const double steepScale = db.more({"SteepStrikeDamage"}, ctx) * rampage *
                                  (1.0 + base("SteepStrikeDamagePerChance") / 100.0 * std::max(0.0, base("SteepStrikeChance")));
        const double sweepScale = db.more({"SweepSlashDamage"}, ctx);
        // Prestige: additional damage on the Explosion per 1% of the Sentry's Multistrike chance, up to its cap.
        double detonation = 1.0;
        for (const Mod& m : db.mods())
            if (m.stat == "DetonationDamagePerChance" && db.applies(m, ctx))
                detonation += m.value / 100.0 * std::min(msChance * 100.0, std::stod(m.group));
        auto partScale = [&](const std::string& name) {
            if (name == s.chainEndComponent) return detonation;
            if (!slashStrike) return 1.0;
            if (name == "steep strike" || name == "explosion") return steepScale;
            if (name == "sweep slash") return sweepScale;
            return 1.0;
        };
        double includedPct = 0.0;
        double includedHits = 0.0;
        for (const auto& part : parts) {
            const bool included = !cfg.flag("exclude " + part.name);
            const double share = partShare(part.name) * part.hits * (part.name == s.projectileComponent ? partProjectileHits : 1.0);
            const double scale = partScale(part.name);
            const double dps = dpsAt100 * part.weaponDamagePct / 100.0 * share * scale;
            r.components.push_back({part.name, dps, included});
            r.breakdown.add("DPS", std::format("{}: {:.0f}% weapon damage{}{}, {:.4g} DPS{}", part.name, part.weaponDamagePct,
                                               share != 1.0 ? std::format(" x{:.3g}", share) : "",
                                               scale != 1.0 ? std::format(", x{:.3f} additional for this form", scale) : "", dps,
                                               included ? "" : " (excluded)"));
            if (included) {
                r.dps += dps;
                includedPct += part.weaponDamagePct * share * scale;
                includedHits += share;
            }
        }
        r.averageHit = plain.damage * includedPct / 100.0;
        r.hitDps = r.dps;
        // Mercury Baptism (tlidb hover): inside Realm of Mercury it records X% of the non-Channeled Attack Elemental Hit
        // Damage dealt and deals it as True Damage every 0.5 s, so X% of that damage while Realm is up.
        if (const double record = base("BaptismRecord"); record > 0.0 && r.realmUptime > 0.0 && plain.damage > 0.0 &&
                                                         !(s.tags & bit(SkillTag::Channeled))) {
            const double elementalDps = r.hitDps * plain.elemental / plain.damage;
            r.baptismDps = elementalDps * record / 100.0 * r.realmUptime;
            r.dps += r.baptismDps;
            r.breakdown.add("Mercury Baptism", std::format("{:g}% of {:.4g} Elemental hit DPS, Realm up {:.0f}%: {:.4g} True DPS",
                                                           record, elementalDps, r.realmUptime * 100.0, r.baptismDps));
        }
        addDeterioration(plain.damage > 0 ? r.hitDps * plain.erosion / plain.damage : 0.0,
                         r.castsPerSecond * projectiles * r.tangles);

        // Every included part's hit rolls for ailments (a Slash-Strike form only when it is cast).
        addAilments(r.castsPerSecond * projectiles * r.tangles * includedHits * mirageHits, flat, r.hitsPerCast / projectiles);

        addTurbulence();
        addIllOmen();
        r.breakdown.add("DPS", std::format("{:.2f} attacks/s, hits {:.4g}, total {:.4g}", r.castsPerSecond, r.hitDps, r.dps));
        fillSheet();
        return r;
    }();

    // --- Spell Burst timing ----------------------------------------------------------------------------
    // tlidb: when fully charged, the next cast consumes every stack and casts the spell that many times.
    // Owner (confirmed): a full recharge is 2 s at base speed whatever Max Spell Burst is; burst casts are
    // instant; charging starts again after the burst, so a cast rate faster than the recharge waits for
    // the next cast after it. The activating cast is one of the burst casts: 3 Spell Burst stacks cast the skill
    // exactly 3 times (owner's Chain Lightning test). Tangled, channelled, summon and sentry skills cannot burst.
    // tlidb's Chinese manual: skills with a cooldown, triggered skills (cast by an Activation Medium here) and Combo
    // skills cannot activate it either, unless a line lets them ("The supported skill can activate Spell Burst").
    // Canvas supports can lift it too: Serpent Beam: Torrent (Noble)'s "The Combo Finisher of the supported skill can
    // burst" (owner, 2026-10-30). Only the Finisher bursts there, which is not modelled; that line stays unsupported.
    // Worked out before the hit, for lines that count charges consumed.
    const TagMask noBurst = bit(SkillTag::Channeled) | bit(SkillTag::Summon) |
                            (flagSet("SentrySpellBurst") ? TagMask{0} : bit(SkillTag::Sentry));   // "Sentries can activate Spell Burst"
    // Activation Medium: Burst Activation is the exception for triggered skills (owner, 2026-10-30; Activation Medium:
    // Spell Burst only triggers a skill when Spell Burst activates). Burst Activation's own rate (a trigger each time Spell Burst is full) is not modelled: the
    // skill keeps its cast rate.
    // Spell Burst never casts a Terra skill (owner, 2026-11-03); their eruptions can spend it instead (Terra canvas
    // supports, above).
    const bool burstBlocked = ((s.cardCooldown > 0.0 || (s.autoCast && !s.triggerCanBurst) ||
                                (s.tags & bit(SkillTag::Combo))) &&
                               !flagSet("CanActivateSpellBurst")) ||
                              (s.tags & bit(SkillTag::Terra));
    const bool bursts = (s.tags & bit(SkillTag::Spell)) && !(s.tags & noBurst) && !tangled && !burstBlocked &&
                        base("MaxSpellBurst") >= 1.0 && r.castsPerSecond > 0.0;
    double burstRecharge = 0.0, castsPerBurst = 0.0;
    // The recharge and the casts a second, with `extraMore` on Spell Burst Charge Speed (Hyper-Resonance while it is
    // being worked out).
    auto burstTiming = [&](double extraMore) TOB_NOINLINE {
        // Play Safe: a share of the Cast Speed bonuses (increased) and additional bonuses also count for the charge
        // speed, as their own entries in those buckets. Only the character's Cast Speed: Quick Decision (Cast Speed for
        // the supported skill) did not speed up the charge with Play Safe (owner's in-game test, 2026-10-30).
        const double castShare = base("CastSpeedToBurstCharge") / 100.0;
        double characterCastInc = 0.0;
        for (const auto& c : db.contributions(ModType::Increased, {"CastSpeed", "Speed"}, ctx))
            if (characterOnly(*c.mod)) characterCastInc += c.value;
        double recharge =
            kSpellBurstRechargeSeconds /
            ((1.0 + (db.sum(ModType::Increased, {"SpellBurstChargeSpeed"}, ctx) + castShare * characterCastInc) / 100.0) *
             db.more({"SpellBurstChargeSpeed"}, ctx) * extraMore *
             (1.0 + castShare * (db.more({"CastSpeed", "Speed"}, ctx, characterOnly) - 1.0)));
        double casts = r.castsPerSecond;
        // "+50% chance to immediately gain 1 stack(s) of Spell Burst Charge when using a skill" adds charge on top of
        // the recharge (owner, 2026-10-30). ASSUMED: every cast rolls it, and charge comes in evenly: the stacks fill
        // at max / recharge + chance x stacks x casts a second.
        const double perCast = base("SpellBurstChargeOnCast");
        if (s.triggerCanBurst) {
            // Activation Medium: Burst Activation (owner, 2026-10-30): the skill is only cast when Spell Burst is full,
            // and that cast bursts, so it casts Max Spell Burst times per recharge and Cast Speed does not count.
            // ASSUMED: the triggered cast is one of the burst casts (as by hand), the attempt always bursts on a dummy,
            // and charge on cast rolls once per trigger: N charges a trigger = N / recharge + chance x stacks x triggers.
            // When that alone would refill it, the rate is unknown and the plain recharge stands.
            const double n = r.spellBurstCasts;
            const double triggers = perCast < n ? (n / recharge) / (n - perCast) : 1.0 / recharge;
            recharge = 1.0 / triggers;
            casts = triggers;
        } else if (perCast > 0.0) {
            // The other Full DPS skills' casts roll it too (owner, 2026-11-03).
            const double uses = r.castsPerSecond + otherUses();
            recharge = r.spellBurstCasts / (r.spellBurstCasts / recharge + perCast * uses);
        }
        return std::pair{recharge, casts};
    };
    // The burst fires on the first cast after the recharge completes; a cast landing exactly as it completes bursts
    // (owner, 2026-10-30).
    auto burstsFor = [](double recharge, double casts) {
        return casts > 0.0 ? casts / std::max(1.0, std::ceil(recharge * casts - 1e-9)) : 0.0;
    };

    // --- Escapist: Whimsy and Ingenuity (owner, 2026-11-07; docs/review/escapist-questions.md) ----------------------
    // Whimsy Explosions a second: Whimsy Essence (20 a second x Whimsy Essence Recovery Speed, plus Inspiration
    // Overflow's restores on activating Spell Burst, at most once per its interval) / 100, plus Flash of Brilliance's free
    // ones. Each restores 25 Ingenuity Essence (x Ingenuity Essence restoration); each Ingenuity Overload takes 100 (Law
    // of Ingenuity: a chance to keep it) and casts the Main Skill with 3x Max Spell Burst, on top of the normal bursts.
    // Hyper-Resonance is up 10 s after each Overload, so it and the bursts are worked out together.
    // ASSUMED: an Overload counts as activating Spell Burst for Inspiration Overflow, with its 3x charges; Flash of
    // Brilliance rolls on casts by hand (not those by Spell Burst or the machines): after its interval, the next success
    // comes in 1 / (chance x casts) seconds; Law of Ingenuity lowers the average cost (100 x (1 - chance)).
    auto groupOf = [&](std::string_view stat) -> std::pair<double, std::string> {
        double total = 0.0;
        std::string group;
        for (const Mod& m : db.mods())
            if (m.stat == stat && db.applies(m, ctx)) {
                total += db.effectiveValue(m, ctx);
                group = m.group;
            }
        return {total, group};
    };
    double overloadsPerSecond = 0.0;
    [&]() TOB_NOINLINE {
    struct EscapistRates { double whimsyEssence = 0.0, flash = 0.0, explosions = 0.0, ingenuity = 0.0, overloads = 0.0; };
    auto escapistRates = [&](double burstsPerSecond, double casts, double overloads) TOB_NOINLINE {
        EscapistRates e;
        const double n = std::floor(base("MaxSpellBurst"));
        e.whimsyEssence = base("WhimsyEssenceRegen") * (1.0 + db.sum(ModType::Increased, {"WhimsyEssenceRecovery"}, ctx) / 100.0);
        const auto [onBurst, onGroup] = groupOf("WhimsyOnBurst");
        const auto [perCharges, perGroup] = groupOf("WhimsyPerBurstCharges");
        const double activations = burstsPerSecond + overloads;
        if ((onBurst > 0.0 || perCharges > 0.0) && activations > 0.0) {
            const double interval = std::atof(onGroup.c_str());
            const double step = std::max(1.0, std::atof(perGroup.c_str()));
            auto restore = [&](double charges) { return onBurst + perCharges * std::floor(charges / step); };
            const double perActivation = (burstsPerSecond * restore(n) + overloads * restore(kOverloadBurstMultiple * n)) / activations;
            e.whimsyEssence += perActivation * (interval > 0.0 ? std::min(activations, 1.0 / interval) : activations);
        }
        const auto [flashChance, flashGroup] = groupOf("FlashWhimsyChance");
        if (flashChance > 0.0 && casts > 0.0)
            e.flash = 1.0 / (std::atof(flashGroup.c_str()) + 1.0 / (std::min(1.0, flashChance / 100.0) * casts));
        e.explosions = e.whimsyEssence / kWhimsyExplosionCost + e.flash;
        e.ingenuity = e.explosions * kIngenuityPerExplosion * (1.0 + db.sum(ModType::Increased, {"IngenuityRestoration"}, ctx) / 100.0);
        const double keep = std::clamp(base("IngenuityKeepChance") / 100.0, 0.0, 0.99);
        e.overloads = e.ingenuity / (kIngenuityOverloadCost * (1.0 - keep));
        return e;
    };
    if (bursts) [&]() TOB_NOINLINE {
        r.spellBurstCasts = std::floor(base("MaxSpellBurst"));
        if (flagSet("IngenuityOverload")) {
            const auto [hyper, hyperGroup] = groupOf("HyperResonance");
            const double hyperSeconds = std::atof(hyperGroup.c_str());
            double uptime = 0.0;
            EscapistRates e;
            for (int i = 0; i < 20; ++i) {
                const auto [recharge, casts] = burstTiming(1.0 + hyper / 100.0 * uptime);
                e = escapistRates(burstsFor(recharge, casts), casts, e.overloads);
                uptime = std::min(1.0, hyperSeconds * e.overloads);
            }
            overloadsPerSecond = e.overloads;
            r.breakdown.add("Escapist", std::format("Whimsy Essence {:.1f} a second, Whimsy Explosions {:.3f} a second ({:.3f} from Flash "
                                                    "of Brilliance), Ingenuity Essence {:.1f} a second: an Ingenuity Overload every {:.2f} s",
                                                    e.whimsyEssence, e.explosions, e.flash, e.ingenuity,
                                                    e.overloads > 0.0 ? 1.0 / e.overloads : 0.0));
            if (hyper > 0.0 && uptime > 0.0) {
                // Its average over the fight: the extra speed x the share of the time it is up.
                db.add(builtin("SpellBurstChargeSpeed", ModType::Additional, hyper * uptime, "Hyper-Resonance Hypothesis"));
                r.breakdown.add("Escapist", std::format("Hyper-Resonance Hypothesis: +{:g}% additional Spell Burst Charge Speed, up "
                                                        "{:.0f}% of the time", hyper, uptime * 100.0));
            }
        }
        const auto [recharge, casts] = burstTiming(1.0);
        burstRecharge = recharge;
        r.castsPerSecond = casts;
        castsPerBurst = std::max(1.0, std::ceil(burstRecharge * r.castsPerSecond - 1e-9));
        r.spellBurstsPerSecond = r.castsPerSecond / castsPerBurst;
    }();
    // Contingency Inspiration Delivery: its machines cast the Main Skill after each Overload for 5 s; their casts deal the
    // Main Skill's damage and cannot activate Spell Burst (owner, 2026-11-07, with a clip). Each casts once per its
    // Skill Interval, which the trait's level sets (0.9 s at level 1 to 0.4 s at 6; owner: it changes per level). The
    // clip: all three together about every 0.96 s.
    }();
    double machineCasts = 0.0;
    [&]() TOB_NOINLINE {
    if (overloadsPerSecond > 0.0) {
        const auto [machines, machineGroup] = groupOf("ContingencyMachines");
        const double interval = std::atof(machineGroup.c_str());
        if (machines > 0.0 && interval > 0.0) {
            const double uptime = std::min(1.0, kContingencyMachineSeconds * overloadsPerSecond);
            machineCasts = machines / interval * uptime;
            r.breakdown.add("Escapist", std::format("Contingency Inspiration Machines: {:g} up {:.0f}% of the time, {:.3f} casts a second",
                                                    machines, uptime * 100.0, machineCasts));
        }
    }
    // "When activating Spell Burst, +40% Spell Critical Strike Rating for every 1 Spell Burst Charge stack consumed.
    // Lasts 10s. Stacks up to 10 times": one stack per charge consumed (owner, 2026-10-30). ASSUMED: each stack lasts
    // its own 10 s, so the stacks held are the charges consumed in that time, up to the cap.
    for (const Mod& m : db.mods())
        if (m.per && m.per->var.starts_with("spell burst charges consumed in "))
            cfg.vars[m.per->var] = r.spellBurstsPerSecond * r.spellBurstCasts *
                                   std::atof(m.per->var.substr(std::string("spell burst charges consumed in ").size()).c_str());

    // Forking Thunder (owner, 2026-10-30): the spear hits the dummy with all its forks left ("for each remaining fork"),
    // then forks into 2 (+ Projectile Quantity, up to +6) projectiles that miss the dummy, each forking again at max
    // distance, up to the card's forks in all. "For each Projectile generated by this skill recently" counts the forked
    // ones, not the spear, over the last 4 s (Spell Burst casts included).
    if (s.forks > 0 && s.forkProjectiles > 0.0) {
        const double perFork = s.forkProjectiles + std::clamp(std::floor(base("ProjectileQuantity")), 0.0, s.forkQuantityCap);
        double generated = 0.0, forkGeneration = 1.0;
        for (int i = 0; i < s.forks; ++i) generated += (forkGeneration *= perFork);
        const double casts = r.castsPerSecond + r.spellBurstsPerSecond * (r.spellBurstCasts - 1.0);
        if (!cfg.var("remaining forks")) cfg.vars["remaining forks"] = s.forks;
        if (!cfg.var("projectiles generated recently"))
            cfg.vars["projectiles generated recently"] = generated * casts * kRecentlySeconds;
        r.breakdown.add("Forks", std::format("{:g} forks of {:g} projectiles: {:g} forked projectiles per cast, {:.1f} in the last "
                                             "{:g} s; the spear hits with {:d} forks left",
                                             static_cast<double>(s.forks), perFork, generated, generated * casts * kRecentlySeconds,
                                             kRecentlySeconds, s.forks));
    }

    // --- One hit -------------------------------------------------------------------------------------
    }();
    [&]() TOB_NOINLINE {
    EvalContext hitCtx = ctx;
    hitCtx.damageTypes = bit(s.damageType);
    auto factor = [&](std::string name, double v) { r.factors.push_back({std::move(name), v}); };

    // Flat added damage scales with the skill's added damage effectiveness (confirmed).
    const double addedMin = db.sum(ModType::Base, {"AddedDamageMin"}, hitCtx) * s.addedDamageEffectiveness;
    const double addedMax = db.sum(ModType::Base, {"AddedDamageMax"}, hitCtx) * s.addedDamageEffectiveness;
    // True Flame Immolation: its base damage per stack consumed. ASSUMED: flat added damage counts once per hit.
    const double perHitBase = s.damagePerBlessingConsumed ? blessingsConsumed : 1.0;
    auto baseAverage = [&](const EvalContext& c) {
        double avg = rollAverage(s.baseMin * perHitBase + addedMin, s.baseMax * perHitBase + addedMax, c) *
                     waveBurstFor(s.spellParts.empty() ? std::string("hit") : s.spellParts.front().name);
        for (const MainSkill::ExtraHit& e : s.extraHits)
            if (e.minTargets <= 0.0 || cfg.var("currents targets").value_or(0.0) >= e.minTargets)
                avg += e.count * rollAverage(e.min + addedMin, e.max + addedMax, c) * waveBurstFor(e.name);
        return avg;
    };
    double baseAvg = baseAverage(hitCtx);
    for (const MainSkill::ExtraHit& e : s.extraHits)
        if (e.minTargets <= 0.0 || cfg.var("currents targets").value_or(0.0) >= e.minTargets)
            r.breakdown.add("Hit", std::format("{} x{:g} lands with each hit", e.name, e.count));
    factor(std::format("Skill level {}", s.level), skillLevelDamageMultiplier(s.level));
    double mainStat = 0.0;
    for (const std::string& st : s.mainStats) mainStat += attribute(st);
    factor(std::format("Main stats ({:.0f})", mainStat), 1.0 + mainStatPerPoint * mainStat / 100.0);
    const double inc = db.sum(ModType::Increased, {"Damage", "HitDamage"}, hitCtx);
    factor(std::format("Increased damage (+{:.1f}%)", inc), 1.0 + inc / 100.0);
    factor("Additional damage", db.more({"Damage", "HitDamage"}, hitCtx));
    // The enemy's side (damage taken, Frostbite, resistance, armor) by the type the damage is taken as.
    const DamageType takenType = mitigatedAs(s.damageType);
    EvalContext takenCtx = hitCtx;
    if (takenType != s.damageType) takenCtx.damageTypes = bit(takenType);
    factor("Enemy damage taken", db.more({"DamageTaken", "HitDamageTaken"}, takenCtx));
    // Every source behind those three, to compare with the character sheet (which leaves out conditional ones).
    for (const auto& [type, section] : {std::pair{ModType::Increased, "Increased damage"},
                                        std::pair{ModType::Additional, "Additional damage"},
                                        std::pair{ModType::Bucket, "Additional damage"}})
        for (const auto& c : db.contributions(type, {"Damage", "HitDamage"}, hitCtx))
            r.breakdown.add(section, std::format("{:+.4g}% {}", c.value, c.mod->source));
    for (const auto& c : db.contributions(ModType::Additional, {"DamageTaken", "HitDamageTaken"}, takenCtx))
        r.breakdown.add("Enemy damage taken", std::format("{:+.4g}% {}", c.value, c.mod->source));
    for (const auto& c : db.contributions(ModType::Additional, {"CritDamageTaken"}, hitCtx))
        r.breakdown.add("Enemy damage taken", std::format("{:+.4g}% {} (Critical Strikes only)", c.value, c.mod->source));

    if (cfg.flag("frostbitten") && takenType == DamageType::Cold) {
        const double effect = frostbiteEffect(takenCtx);
        factor(std::format("Frostbite ({:.0f} rating, x{:.3g} effect)", r.frostbiteRating, effect),
               1.0 + r.frostbiteRating / 100.0 * effect);
    }
    if (takenType != DamageType::Physical) {
        const double res = enemyRes(db, takenCtx);
        factor(std::format("Enemy resistance {:.1f}%", res), 1.0 - res / 100.0);
    }
    const double armor = enemyArmor(db, takenType, takenCtx);
    factor(std::format("Enemy armor mitigation {:.1f}%", armor), 1.0 - armor / 100.0);

    // Converted and gained damage: each portion goes through its own type's scaling and mitigation, shown as one
    // factor relative to the skill's own type. Each portion's share of the hit (and the types it has been) is kept for
    // typed crit lines ("+21% Fire Critical Strike Damage", "+14% additional Cold Damage on Critical Strike").
    std::vector<std::pair<double, DamageTypeMask>> hitShares;
    [&]() TOB_NOINLINE {
        auto typeFactor = [&](DamageType own, DamageTypeMask history) {
            const DamageType t = mitigatedAs(own);
            EvalContext fc = ctx, hc = ctx;
            fc.damageTypes = bit(t);
            hc.damageTypes = history;
            // Damage mods of every type the portion has been; mitigation of its final type.
            double v = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, hc) / 100.0) *
                       db.more({"Damage", "HitDamage"}, hc) * db.more({"DamageTaken", "HitDamageTaken"}, fc);
            if (cfg.flag("frostbitten") && t == DamageType::Cold)
                v *= 1.0 + r.frostbiteRating / 100.0 * frostbiteEffect(fc);
            if (t != DamageType::Physical)
                v *= 1.0 - (enemyRes(db, fc)) / 100.0;
            v *= 1.0 - enemyArmor(db, t, fc) / 100.0;
            return v;
        };
        DamageByType unit{};
        unit[index(s.damageType)] = {1.0, 1.0};
        const auto portions = withGained(applyConversions(unit, saints ? std::vector<Conversion>{} : conversions));
        double total = 0.0;
        if (saints) {
            // Forced conversion (tlidb "Compulsory Damage Type Conversion"): all of it becomes the element picked, conventional
            // conversions are ignored, and only that element's bonuses apply. ASSUMED: "Adds X% as" gains count before it.
            double amount = 0.0;
            for (const DamagePortion& p : portions) amount += p.damage.min;
            for (const auto& [element, chance] : saintsPick) {
                const double part = chance * amount * typeFactor(element, bit(element));
                total += part;
                hitShares.emplace_back(part, bit(element));
            }
        } else if (trinity > 0.0) {
            // Law of Trinity on a spell: its damage is one type, so its own type is never picked (chance 0) and the other two
            // have nothing to deal (trinityHit; owner: one type alone deals next to nothing).
            hitShares.emplace_back(0.0, bit(s.damageType));
        } else
        for (const DamagePortion& p : portions) {
            const double part = p.damage.min * typeFactor(p.type, p.history);
            total += part;
            hitShares.emplace_back(part, p.history);
        }
        const double own = typeFactor(s.damageType, bit(s.damageType));
        if (saints) factor("The Three Saints: forced conversion", own > 0.0 ? total / own : 0.0);
        else if (portions.size() > 1 || portions.empty() || portions[0].type != s.damageType)
            factor(conversions.empty() ? "Damage gained as other types" : "Conversion and damage gained as other types",
                   own > 0.0 ? total / own : 0.0);
    }();

    const double flatCrit = ((s.tags & bit(SkillTag::Spell)) ? kBaseSpellCritRating : 0.0) + base("CritRating");
    const double critRating = flatCrit * (1.0 + db.sum(ModType::Increased, {"CritRating"}, ctx) / 100.0) *
                              db.more({"CritRating"}, ctx);
    r.critChance = std::clamp(critRating * constants::kCritChancePerRating, 0.0, constants::kMaxCritChance);
    // Lucky (tlidb): the check is rolled twice and the better result is kept; Unlucky the worse (owner).
    r.critChance = luckyCrit(r.critChance);
    if (flagSet("GuaranteedCrit")) r.critChance = 1.0;   // "This skill is guaranteed to land Critical Strikes"
    if (flagSet("CannotCrit")) r.critChance = 0.0;
    // Crit damage of the types each portion has been, weighted by its share of the hit.
    double shareTotal = 0.0, critDamageSum = 0.0, onCritSum = 0.0;
    for (const auto& [share, history] : hitShares) {
        EvalContext tc = ctx;
        tc.damageTypes = history;
        shareTotal += share;
        critDamageSum += share * db.sum(ModType::Base, {"CritDamage"}, tc);
        onCritSum += share * db.more({"CritHitDamage", "CritDamageTaken"}, tc) * (1.0 + (constants::kBaseCritDamagePct + db.sum(ModType::Base, {"CritDamage"}, tc)) / 100.0);
    }
    if (shareTotal <= 0.0) {
        r.critMultiplier = 1.0 + (constants::kBaseCritDamagePct + base("CritDamage")) / 100.0;
        r.critHitRatio = r.critMultiplier * db.more({"CritHitDamage", "CritDamageTaken"}, ctx);
    } else {
        r.critMultiplier = 1.0 + (constants::kBaseCritDamagePct + critDamageSum / shareTotal) / 100.0;
        r.critHitRatio = onCritSum / shareTotal;
    }
    // "Critical Strikes cannot deal additional damage" (Silent Aria): a crit hits for x1 (owner, 2026-11-03).
    if (flagSet("NoCritDamage")) r.critMultiplier = r.critHitRatio = 1.0;
    const double onCrit = r.critHitRatio / r.critMultiplier;
    factor(std::format("Crit ({:.1f}% chance, x{:.2f}, x{:.2f} on crit)", r.critChance * 100.0, r.critMultiplier, onCrit),
           (1.0 - r.critChance) + r.critChance * r.critMultiplier * onCrit);
    factor(r.tripleDamageChance > 0.0 || r.quadrupleShare > 0.0 ? "Double, Triple and Quadruple Damage" : "Double Damage", multipleDamage);
    // A chance to hit again (Deep Chill's nova of secondary Icy Blades, owner): one more hit of the same damage, at most
    // once per cast, shared by the cast's hits.
    // It fires only while the target is Frost-Sealed (owner's recording, 2026-10-25): 1 s in every 3 s by default,
    // or the config var "frost-seal uptime".
    if (const double extra = base("ExtraHitChance"); extra > 0.0) {
        const double sealed = std::clamp(cfg.var("frost-seal uptime").value_or(kFrostSealDuration / kFrostSealInterval), 0.0, 1.0);
        factor(std::format("Extra hit chance (once per cast, Frost-Sealed {:.0f}% of the time)", sealed * 100.0),
               1.0 + std::min(1.0, extra / 100.0) * sealed / r.hitsPerCast);
    }

    r.averageHit = baseAvg;
    for (const DpsFactor& f : r.factors) r.averageHit *= f.value;
    // --- Spell Burst ---------------------------------------------------------------------------------
    double castsLanding = r.castsPerSecond;   // casts per second including those cast by Spell Burst
    double castDamage = r.castsPerSecond;     // the same, weighted by burst-only hit damage
    if (bursts) [&]() TOB_NOINLINE {
        Config burstCfg = cfg;
        burstCfg.flags["cast by spell burst"] = true;
        EvalContext burstCtx = hitCtx;
        burstCtx.config = &burstCfg;
        // A burst cast's own damage lines, and its own roll ("Damage becomes Lucky" when enough charges are consumed).
        const double burstScale = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, burstCtx) / 100.0) /
                                  (1.0 + inc / 100.0) * db.more({"Damage", "HitDamage"}, burstCtx) /
                                  db.more({"Damage", "HitDamage"}, hitCtx) *
                                  (baseAverage(hitCtx) > 0.0 ? baseAverage(burstCtx) / baseAverage(hitCtx) : 1.0);
        const double normalCasts = r.castsPerSecond - r.spellBurstsPerSecond;
        castsLanding = normalCasts + r.spellBurstsPerSecond * r.spellBurstCasts;
        castDamage = normalCasts + r.spellBurstsPerSecond * r.spellBurstCasts * burstScale;
        r.breakdown.add("Spell Burst", std::format("{:.3f} s recharge, every {:.0f} casts: {:.3f} bursts/s x {:.0f} casts, "
                                                   "burst hits x{:.3f}",
                                                   burstRecharge, castsPerBurst, r.spellBurstsPerSecond, r.spellBurstCasts,
                                                   burstScale));
        // Ingenuity Overload (Escapist, owner 2026-11-07): one extra Spell Burst at 3x Max Spell Burst each.
        if (overloadsPerSecond > 0.0) {
            const double overloadCasts = overloadsPerSecond * kOverloadBurstMultiple * r.spellBurstCasts;
            castsLanding += overloadCasts;
            castDamage += overloadCasts * burstScale;
            r.breakdown.add("Escapist", std::format("Ingenuity Overload: {:.3f} a second x {:g} casts by Spell Burst", overloadsPerSecond,
                                                    kOverloadBurstMultiple * r.spellBurstCasts));
        }
    }();
    // The Contingency Inspiration Machines' casts: plain casts of the Main Skill.
    castsLanding += machineCasts;
    castDamage += machineCasts;

    // --- Channelled spells (owner, 2026-10-27) ----------------------------------------------------------
    // Rounds come at cast speed and still count as casts; some skills hit at their own rate instead:
    // - Thundercloud: one cloud, one hit per second per stack, at most 9 (owner; dummy tests: 5 hits/s at 5 stacks, 8 at
    //   8, still 8 at 4.67 casts/s instead of 3: cast speed does not change it).
    // - Ring of Blades: one blade per round, up to 5; each blade passed the dummy about once a second (owner's dummy
    //   test). Skill Area widens the orbit and likely changes this (owner), so Config var "ring of blades hits per
    //   blade" overrides it, at most once per 0.25 s.
    // - Howling Gale: one Gale while channelling, Base Attack Frequency 1.5 scaled by Cast Speed bonuses (card).
    // Beams spend their stacks at max: the first part (Fire Beam, Cold Beam) hits every round and an at-max part
    // (Fire Explosion, Icy Blade) once per trip. Icebound Beam's projectiles are its Icy Blades, not its beam.
    double firstHits = r.hitsPerCast;   // hits of the first part per landing cast
    double extraDamage = 0.0;           // other parts, in first-part hits per second
    double extraHits = 0.0;             // their hits per second
    double extraAilmentHits = 0.0;      // the same weighted by the Shotgun falloff, for ailments
    if (channelled && (s.tags & bit(SkillTag::Spell))) [&]() TOB_NOINLINE {
        const double stacks = cfg.var("channeled stacks").value_or(maxChannel);
        double rate = -1.0;
        if (s.name == "Thundercloud") {
            rate = std::min(stacks, kThundercloudMaxFrequencyStacks);
            r.breakdown.add("Channelling", std::format("Thundercloud: {:.2f} hits/s at {:.2f} stacks (1 per stack, "
                                                       "max at 9)", rate, stacks));
        } else if (s.name == "Ring of Blades") {
            const double blades = std::min(stacks, kRingOfBladesMaxBlades);
            const double perBlade = std::clamp(cfg.var("ring of blades hits per blade").value_or(1.0), 0.0, 4.0);
            rate = blades * perBlade;
            r.breakdown.add("Channelling", std::format("Ring of Blades: {:.2f} blades x {:.2f} hits/s", blades, perBlade));
        } else if (s.name == "Howling Gale") {
            rate = kHowlingGaleFrequency * (s.baseCastSpeed > 0.0 ? r.castsPerSecond / s.baseCastSpeed : 1.0);
            r.breakdown.add("Channelling", std::format("Howling Gale: {:.2f} attacks/s (1.5 x Cast Speed bonuses)", rate));
        }
        if (rate >= 0.0) {
            castsLanding = castDamage = rate;
            firstHits = 1.0;
        }
        if (spendsChannel && s.spellParts.size() >= 2) {
            const bool projectileParts = s.tags & bit(SkillTag::Projectile);
            const double trips = castsLanding / channelRounds;
            // Icebound Beam: 1 Icy Blade plus Projectile Quantity ("+1" on the card); blades after the first hit the
            // same target at the card's shotgun falloff.
            const double blades = projectileParts ? 1.0 + std::max(0.0, base("ProjectileQuantity")) : 1.0;
            const double bladeHits = 1.0 + (blades - 1.0) * laterHit;
            for (std::size_t i = 1; i < s.spellParts.size(); ++i) {
                const auto& p = s.spellParts[i];
                const double ratio = baseAvg > 0.0 ? rollAverage(p.min + addedMin, p.max + addedMax, hitCtx) / baseAvg : 0.0;
                const double hits = projectileParts ? bladeHits : 1.0;
                extraDamage += trips * ratio * hits;
                extraHits += trips * blades;
                extraAilmentHits += trips * hits;
                r.breakdown.add("Channelling", std::format("{}: {:.3f} per s at max, {:.3g}x the {} hit, {:.2f} hits each",
                                                           p.name, trips, ratio, s.spellParts[0].name, hits));
            }
            if (projectileParts) firstHits = 1.0;
        }
    }();

    r.dps = r.averageHit * (firstHits * castDamage + extraDamage) * r.tangles * sentryDemolisher(r.castsPerSecond) * illusionWeight;
    r.hitDps = r.dps;
    r.actionsPerSecond = castsLanding;
    // Hits landing per second, each rolling for ailments.
    const double landingHits = castsLanding * (firstHits < r.hitsPerCast ? 1.0 : projectiles) + extraHits;
    addDeterioration(s.damageType == DamageType::Erosion || cfg.flag("enhanced by obliterate") ? r.hitDps : 0.0, landingHits * r.tangles);
    // Spell Ripple (owner, 2026-10-27): each hit of the main Spell skill has a chance to spawn a Pulse of True Damage
    // equal to a share of that hit's final damage, nothing else scaling it; one 0.03 s timer limits all Pulses.
    // In a Tangle build every spell is cast by the Tangles. Each Tangle copy of a hit rolls the chance, but the copies
    // land in one frame and the interval lets one Pulse through: a hit spawns a Pulse with 1 - (1 - chance)^Tangles
    // (owner's dummy runs, 2026-11-08, asdasd: +35% at 4 Tangles with 3 and 2 bolts, +54% at 2 Tangles; this rule
    // gives +35.2% and +56.3%, one roll per hit +18.75% and +37.5%). The 2026-10-27 runs on the old build (+22% /
    // +37-41%, docs/mechanics/ripple-test-2026-10-27.md) fit one roll per hit instead; unexplained. A cast's separate
    // bolts roll apart, and each Pulse is 150% of its own bolt's hit, Shotgun falloff included (owner's clip).
    if ((s.tags & bit(SkillTag::Spell)) && base("RippleChance") > 0.0) {
        const double allHits = landingHits * r.tangles;
        const double castHits = landingHits;   // one Pulse at most for all its Tangle copies
        const double chance = std::min(1.0, base("RippleChance") / 100.0);
        const double hitChance = 1.0 - std::pow(1.0 - chance, std::max(1.0, r.tangles));
        const double pulses = std::min(castHits * hitChance, 1.0 / kRippleInterval);
        const double perHit = allHits > 0.0 ? r.hitDps / allHits : 0.0;
        const double v = pulses * base("RipplePercent") / 100.0 * perHit;
        r.rippleDps = v;
        r.dps += v;
        r.breakdown.add("Spell Ripple", std::format("{:.1f} hits/s, {:.0f}% each to Pulse ({:.0f} Tangle copies rolling, one Pulse per hit), "
                                                    "{:.1f} Pulses/s (at most {:.1f}), {:.0f}% of a {:.4g} hit -> {:.4g} DPS",
                                                    castHits, hitChance * 100.0, r.tangles, pulses, 1.0 / kRippleInterval,
                                                    base("RipplePercent"), perHit, v));
    }
    {
        // Spells: added flat damage is the flat added damage only (tlidb). Every projectile hit rolls.
        EvalContext allTypes = ctx;
        allTypes.damageTypes = kAllDamageTypesMask;
        const double flat =
            (db.sum(ModType::Base, {"AddedDamageMin"}, allTypes) + db.sum(ModType::Base, {"AddedDamageMax"}, allTypes)) / 2.0;
        addAilments(landingHits * r.tangles, flat, landingHits > 0.0 ? (castsLanding * firstHits + extraAilmentHits) / landingHits : 1.0);
    }

    for (const DpsFactor& f : r.factors) r.breakdown.add("Hit", std::format("{}: x{:.3f}", f.name, f.value));
    r.breakdown.add("DPS", std::format("{:.0f} base x factors = {:.4g} per hit", baseAvg, r.averageHit));
    r.breakdown.add("DPS", std::format("{:.2f} hits/cast ({:.0f} projectiles), {:.2f} casts/s, {:.0f} Tangles, {:.0f} unfired bolts",
                                       r.hitsPerCast, projectiles, r.castsPerSecond, r.tangles, r.unfiredBolts));
    addTurbulence();
    addIllOmen();
    r.breakdown.add("DPS", std::format("DPS {:.4g}", r.dps));
    fillSheet();
    }();
    return r;
}

} // namespace

namespace {

// Average DPS left after capping every 6-frame window at 3T, from 10 minutes of fighting frame by frame.
// ASSUMED (to test, see docs/mechanics/needs-dummy-testing.md):
// - Casts or attacks land evenly spaced; a Spell Burst's casts are spread like the others.
// - Each one's hits (projectiles x Tangle copies) land in the same frame, or spread evenly over Config
//   "cast spread frames" frames; Spell Ripple's Pulses ride on the hits that spawn them.
// - Every hit rolls crit and Double Damage on its own. Ailments and other damage over time are spread evenly.
// A fixed random seed keeps the result the same on every run.
double windowCappedDps(const SkillDpsResult& r, const Config& cfg, double& cappedShare) {
    using namespace constants;
    constexpr int seconds = 600;
    constexpr int frames = seconds * kFramesPerSecond;
    const double rate = r.actionsPerSecond > 0.0 ? r.actionsPerSecond : r.castsPerSecond;
    const int hits = std::max(1, static_cast<int>(std::lround(r.projectiles * r.tangles)));
    const int spread = std::max(1, static_cast<int>(std::lround(cfg.var("cast spread frames").value_or(1.0))));
    const double c = std::clamp(r.critChance, 0.0, 1.0), d = std::clamp(r.doubleDamageChance, 0.0, 1.0);
    const double t = r.tripleDamageChance, q = r.quadrupleShare;
    const double perAction = rate > 0.0 ? (r.hitDps + r.rippleDps) / rate : 0.0;
    const double multiple = t * 3.0 + (1.0 - t) * (1.0 + d * (1.0 + 2.0 * q));
    const double unit = perAction / hits / (((1.0 - c) + c * r.critHitRatio) * multiple);   // a non-crit single hit

    std::vector<double> frame(frames, 0.0);
    std::mt19937_64 rng(20261027);
    auto rolls = [&rng](double p) { return p >= 1.0 || (p > 0.0 && static_cast<double>(rng() >> 11) * 0x1.0p-53 < p); };
    for (long i = 0; rate > 0.0 && unit > 0.0; ++i) {
        const int first = static_cast<int>((static_cast<double>(i) + 0.5) / rate * kFramesPerSecond);
        if (first >= frames) break;
        for (int j = 0; j < hits; ++j) {
            double v = unit;
            if (rolls(c)) v *= r.critHitRatio;
            if (rolls(t)) v *= 3.0;
            else if (rolls(d)) v *= rolls(q) ? 4.0 : 2.0;
            if (const int f = first + j * spread / hits; f < frames) frame[f] += v;
        }
    }
    const double smooth = std::max(0.0, r.dps - r.hitDps - r.rippleDps) * kDamageCapFrames / kFramesPerSecond;
    // The share kept scales the exact average, so the random rolls add no noise when nothing is capped.
    double kept = 0.0, total = 0.0;
    int over = 0;
    for (int w = 0; w + kDamageCapFrames <= frames; w += kDamageCapFrames) {
        double sum = smooth;
        for (int f = w; f < w + kDamageCapFrames; ++f) sum += frame[f];
        over += sum > kDamageCapPerWindow ? 1 : 0;
        kept += std::min(sum, kDamageCapPerWindow);
        total += sum;
    }
    cappedShare = static_cast<double>(over) / (frames / kDamageCapFrames);
    return total > 0.0 ? r.dps * kept / total : r.dps;
}

} // namespace

// The game caps damage at 3T per player in every 6 frames, 15T a second (owner). Off by default, so builds past it
// still compare. Config "damage cap" applies it to the average; with "damage cap per window" as well, window by window.
// Ill Omen's True Damage, like elimination and other life removal, is not capped (owner, 2026-10-30): it is set aside
// and added back after.
SkillDpsResult withDamageCap(SkillDpsResult r, const Config& cfg) {
    r.uncappedDps = r.dps;
    if (!cfg.flag("damage cap")) return r;
    const double uncapped = cfg.flag("ill omen") ? std::min(r.illOmenDps, r.dps) : 0.0;
    r.dps -= uncapped;
    if (cfg.flag("damage cap per window")) {
        r.dps = std::min(r.dps, windowCappedDps(r, cfg, r.cappedWindows));
        r.breakdown.add("DPS", std::format("damage cap per 0.2 s window: {:.0f}% of windows over 3T, {:.4g} DPS lowered to {:.4g}",
                                           r.cappedWindows * 100.0, r.uncappedDps, r.dps));
    } else if (r.dps > constants::kDamageCapPerSecond) {
        r.dps = constants::kDamageCapPerSecond;
        r.breakdown.add("DPS", std::format("damage cap: {:.4g} DPS lowered to {:.4g} (3T per 6 frames)", r.uncappedDps, r.dps));
    }
    r.dps += uncapped;
    return r;
}

namespace {

SkillDpsResult calculateUncapped(const BuildState& build);

// The build with some curses gone from the enemy. A curse takes its own lines and its supports' with it (Deepened
// Curse: "if affected by curses inflicted by the supported skill").
BuildState withoutCurses(const BuildState& build, const std::vector<std::string>& dropped) {
    auto droppedHere = [&](const Mod& m) {
        if (m.effectStat == "CurseEffect" && std::ranges::find(dropped, m.effectScope) != dropped.end()) return true;
        return m.source.starts_with("Support: ") && std::ranges::any_of(dropped, [&](const std::string& c) {
                   return m.source.ends_with(" (" + c + ")");
               });
    };
    BuildState trial = build;
    ModDB mods;
    for (const Mod& m : build.mods.mods())
        if (!droppedHere(m)) mods.add(m);
    trial.mods = std::move(mods);
    auto isDropped = [&](const std::string& c) { return std::ranges::find(dropped, c) != dropped.end(); };
    std::erase_if(trial.curses, isDropped);
    std::erase_if(trial.installedCurses, isDropped);
    return trial;
}

// r becomes (1 - share) x r + share x other, for every DPS figure the two passes can differ in.
void blendResults(SkillDpsResult& r, const SkillDpsResult& other, double share) {
    auto mix = [&](double& v, double b) { v = (1.0 - share) * v + share * b; };
    mix(r.dps, other.dps);
    mix(r.uncappedDps, other.uncappedDps);
    mix(r.hitDps, other.hitDps);
    mix(r.reapingDps, other.reapingDps);
    mix(r.explosionDps, other.explosionDps);
    mix(r.rippleDps, other.rippleDps);
    mix(r.deteriorationDps, other.deteriorationDps);
    mix(r.averageHit, other.averageHit);
    mix(r.critChance, other.critChance);
    if (r.ailments.size() == other.ailments.size())
        for (std::size_t i = 0; i < r.ailments.size(); ++i) mix(r.ailments[i].dps, other.ailments[i].dps);
    if (r.components.size() == other.components.size())
        for (std::size_t i = 0; i < r.components.size(); ++i) mix(r.components[i].dps, other.components[i].dps);
}

} // namespace

static SkillDpsResult calculateMainOnly(const BuildState& build) {
    // Curse limit (owner, 2026-10-28): an enemy carries 1 Curse, plus 1 for each "You can cast N additional Curses";
    // curses past the limit overwrite each other. For now the best ones stay (owner): every choice of curses within
    // the limit is calculated and the highest DPS kept.
    const EvalContext character{0, 0, &build.config, "", nullptr};
    std::size_t limit = 1 + static_cast<std::size_t>(std::max(0.0, build.mods.sum(ModType::Base, {"MaxCurses"}, character)));
    // "You can only cast 1 Curses" (Hekate's Vision, owner, 2026-11-06).
    if (const double cap = build.mods.sum(ModType::Base, {"CurseCap"}, character); cap > 0.0) limit = std::min(limit, static_cast<std::size_t>(cap));
    if (build.curses.size() > limit && build.curses.size() < 16) {
        std::optional<SkillDpsResult> best;
        std::vector<std::string> bestKept;
        const std::size_t n = build.curses.size();
        for (unsigned mask = 0; mask < (1u << n); ++mask) {
            if (static_cast<std::size_t>(std::popcount(mask)) != limit) continue;
            std::vector<std::string> kept, dropped;
            for (std::size_t i = 0; i < n; ++i) (mask & (1u << i) ? kept : dropped).push_back(build.curses[i]);
            const BuildState trial = withoutCurses(build, dropped);
            SkillDpsResult r = calculateMainOnly(trial);
            if (!best || r.dps > best->dps) {
                best = std::move(r);
                bestKept = kept;
            }
        }
        std::string keptText, droppedText;
        for (const std::string& c : build.curses)
            (std::ranges::find(bestKept, c) != bestKept.end() ? keptText : droppedText) += (c + ", ");
        best->breakdown.add("Buffs", std::format("Curse limit {}: {} on the enemy; {} overwritten", limit,
                                                 keptText.substr(0, keptText.size() - 2),
                                                 droppedText.substr(0, droppedText.size() - 2)));
        return *best;
    }
    // Curse uptime: a slotted Curse cast by Activation Medium: Preparation is renewed every max(its "Prepares ...
    // every N s", its cooldown after Cooldown Recovery Speed) and lasts its card duration after Skill Effect Duration;
    // a shorter duration leaves the enemy uncursed in between (owner's runs, 2026-10-30: Biting Cold dropped off with
    // less Duration). ASSUMED: Preparation waits for the cooldown. The passes with and without the curse are blended
    // by its uptime. Curses with no Preparation (cast by hand or triggered otherwise) stay up.
    for (const BuildState::CurseTiming& t : build.curseTimings) {
        const std::string done = "curse uptime: " + t.name;
        if (build.config.flags.contains(done) || std::ranges::find(build.curses, t.name) == build.curses.end()) continue;
        const EvalContext curseCtx{t.tags, 0, &build.config, t.name, nullptr};
        const double prepare = build.mods.sum(ModType::Base, {"PrepareInterval"}, curseCtx);
        if (prepare <= 0.0 || t.duration <= 0.0) continue;
        const double cooldown = t.cooldown / ((1.0 + build.mods.sum(ModType::Increased, {"CooldownRecoverySpeed"}, curseCtx) / 100.0) *
                                              build.mods.more({"CooldownRecoverySpeed"}, curseCtx));
        const double renewed = std::max(prepare, cooldown);
        const double lasts = t.duration *
                             (1.0 + build.mods.sum(ModType::Increased, {"SkillEffectDuration", "CurseDuration"}, curseCtx) / 100.0) *
                             build.mods.more({"SkillEffectDuration", "CurseDuration"}, curseCtx);
        const double uptime = std::min(1.0, lasts / renewed);
        BuildState on = build;
        on.config.flags[done] = true;
        SkillDpsResult r = calculateMainOnly(on);
        if (uptime < 1.0) {
            BuildState off = withoutCurses(on, {t.name});
            if (off.curses.empty()) off.config.flags["cursed"] = false;
            blendResults(r, calculateMainOnly(off), 1.0 - uptime);
        }
        r.breakdown.add("Buffs", std::format("{}: lasts {:.2f} s, renewed every {:.2f} s (Preparation {:g} s, cooldown {:.2f} s), "
                                             "up {:.0f}% of the time", t.name, lasts, renewed, prepare, cooldown, uptime * 100.0));
        return r;
    }
    // Cohesion: "for the next Main Skill used every 1 s" boosts one use per interval (owner, 2026-10-28). Crit feeds
    // many things, so a plain and a boosted pass are blended by the share of uses that get it. The Config's "cohesion
    // boost" switch, when set, forces it fully on or off.
    double interval = 0.0;
    for (const Mod& m : build.mods.mods())
        if (std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "cohesion boost"; }))
            interval = std::max(interval, m.group.empty() ? 1.0 : std::stod(m.group));
    if (interval <= 0.0 || build.config.flags.contains("cohesion boost"))
        return withDamageCap(calculateUncapped(build), build.config);
    BuildState plainBuild = build, boostedBuild = build;
    plainBuild.config.flags["cohesion boost"] = false;
    boostedBuild.config.flags["cohesion boost"] = true;
    SkillDpsResult r = calculateUncapped(plainBuild);
    const SkillDpsResult boosted = calculateUncapped(boostedBuild);
    const double uses = r.castsPerSecond * interval;
    const double share = uses > 1.0 ? 1.0 / uses : 1.0;
    blendResults(r, boosted, share);
    r.breakdown.add("DPS", std::format("Cohesion: 1 use every {:g} s boosted, {:.0f}% of {:.2f} uses/s", interval,
                                       share * 100.0, r.castsPerSecond));
    return withDamageCap(std::move(r), build.config);
}

namespace {

SkillDpsResult calculateFiring(const BuildState& build) {
    SkillDpsResult r = calculateOnce(build);
    // Buffs gained on Critical Strike, and Numbing on crit, need the skill's crit chance and hit rate. Neither
    // depends on them, so a first pass finds both and a second uses them. ASSUMED: Keep It Up's -25% Critical Strike
    // Rating a stack does; the first pass has its max stacks, so its crit chance is the lowest the stacks allow.
    std::set<double> critBuffs;
    bool numbOnCrit = false;
    for (const Mod& m : build.mods.mods()) {
        if (m.critBuffSeconds > 0.0) critBuffs.insert(m.critBuffSeconds);
        numbOnCrit = numbOnCrit || m.castBuffSeconds > 0.0;   // a buff gained when casting needs casts per second
        // Blessing consumption compares stacks gained per second (hits, crits, casts) with stacks spent.
        numbOnCrit = numbOnCrit || m.stat == "InflictNumbedOnCrit" || m.stat.ends_with("BlessingSourceNonCrit") ||
                     m.stat == "BlessingCastBonus" || m.stat == "BlessingPeriodicConsume" || m.stat == "GodsBoon" ||
                     m.stat == "BlessingConsumePerCast" ||
                     m.stat == "BanquetLoss" || m.stat == "MysticMercurySource" ||   // Rosa's Mercury cycle counts attacks
                     (m.per && m.per->var == "hits recently") || m.stat == "LifeConsumedPerCast" || m.stat == "ManaCostToLife" ||
                     (m.per && m.per->var == "mana consumed recently") ||
                     m.stat == "StabInTheBack" ||   // its share of casts with Blur needs casts per second
                     (m.per && m.per->var == "double damage hits recently") ||
                     std::ranges::any_of(m.conditions, [](const Condition& c) { return c.var.starts_with("deterioration stacks in "); });
    }
    // Husk gives Elixirs Charging Progress on Critical Strike.
    const bool husk = std::any_of(build.elixirs.begin(), build.elixirs.end(), [](const auto& e) { return e.huskProgress > 0.0; });
    // Debuffs per stack of Trauma or Wilt on the enemy scale the hits, but the stacks are worked out with the ailments
    // after them: the second pass takes the first one's (owner, 2026-11-02: the engine's own counts; Config sets them).
    const bool ailmentStacks = std::ranges::any_of(build.mods.mods(), [&](const Mod& m) {
        return m.per && (m.per->var == "wilt stacks" || m.per->var == "trauma stacks") && !build.config.var(m.per->var);
    });
    if (critBuffs.empty() && !numbOnCrit && !husk && !ailmentStacks) return r;
    BuildState again = build;
    for (const AilmentDps& a : r.ailments)
        if (!build.config.var(a.name + " stacks")) again.config.vars[a.name + " stacks"] = a.stacks;
    const double hits = r.castsPerSecond * r.hitsPerCast;
    again.config.vars["crit chance"] = r.critChance;
    again.config.vars["hits per second"] = hits;
    again.config.vars["casts per second"] = r.castsPerSecond;
    // Double Damage hits of the last 4 s, and Deterioration stacks inflicted over "Lasts for N s" (owner, 2026-11-03).
    again.config.vars.try_emplace("double damage hits recently", hits * r.doubleDamageChance * constants::kRecentlySeconds);
    for (const Mod& m : build.mods.mods())
        for (const Condition& c : m.conditions)
            if (c.var.starts_with("deterioration stacks in ") && !build.config.var(c.var))
                again.config.vars[c.var] = r.deteriorationStacksPerSecond * std::stod(c.var.substr(24));
    SkillDpsResult second = calculateOnce(again);
    for (double secs : critBuffs)
        second.breakdown.add("Buffs", std::format("On Critical Strike for {:g} s: a crit lands within it {:.0f}% of the time "
                                                  "({:.1f}% crit, {:.2f} hits/s)", secs,
                                                  (1.0 - std::pow(1.0 - r.critChance, hits * secs)) * 100.0,
                                                  r.critChance * 100.0, hits));
    return second;
}

// Every DPS figure and rate times share (the time spent firing).
void scaleDps(SkillDpsResult& r, double share) {
    for (double* v : {&r.dps, &r.uncappedDps, &r.hitDps, &r.reapingDps, &r.explosionDps, &r.rippleDps, &r.deteriorationDps,
                      &r.baptismDps, &r.turbulenceDps, &r.illOmenDps, &r.castsPerSecond, &r.actionsPerSecond,
                      &r.spellBurstsPerSecond, &r.deteriorationStacksPerSecond})
        *v *= share;
    for (AilmentDps& a : r.ailments) a.dps *= share;
    for (ComponentDps& c : r.components) c.dps *= share;
}

// A weighted mix of passes: rates by `share`, DPS figures by share x factor (a damage multiplier the pass leaves out).
struct MixPart {
    double share;
    double factor;
    const SkillDpsResult* result;
};
SkillDpsResult mixResults(const std::vector<MixPart>& parts) {
    SkillDpsResult out = *parts.front().result;
    double* dpsFields[] = {&out.dps, &out.uncappedDps, &out.hitDps, &out.reapingDps, &out.explosionDps, &out.rippleDps,
                           &out.deteriorationDps, &out.baptismDps, &out.turbulenceDps, &out.illOmenDps, &out.averageHit};
    double* rateFields[] = {&out.castsPerSecond, &out.actionsPerSecond, &out.spellBurstsPerSecond, &out.deteriorationStacksPerSecond,
                            &out.critChance};
    for (double* v : dpsFields) *v = 0.0;
    for (double* v : rateFields) *v = 0.0;
    for (AilmentDps& a : out.ailments) a.dps = 0.0;
    for (ComponentDps& c : out.components) c.dps = 0.0;
    for (const MixPart& part : parts) {
        const SkillDpsResult& r = *part.result;
        const double d = part.share * part.factor;
        const double dpsFrom[] = {r.dps, r.uncappedDps, r.hitDps, r.reapingDps, r.explosionDps, r.rippleDps,
                                  r.deteriorationDps, r.baptismDps, r.turbulenceDps, r.illOmenDps, r.averageHit};
        const double rateFrom[] = {r.castsPerSecond, r.actionsPerSecond, r.spellBurstsPerSecond, r.deteriorationStacksPerSecond, r.critChance};
        for (std::size_t i = 0; i < std::size(dpsFields); ++i) *dpsFields[i] += d * dpsFrom[i];
        for (std::size_t i = 0; i < std::size(rateFields); ++i) *rateFields[i] += part.share * rateFrom[i];
        for (AilmentDps& a : out.ailments)
            for (const AilmentDps& b : r.ailments)
                if (b.name == a.name) a.dps += d * b.dps;
        if (r.components.size() == out.components.size())
            for (std::size_t i = 0; i < out.components.size(); ++i) out.components[i].dps += d * r.components[i].dps;
    }
    return out;
}

// Divineshot's magazine (owner, 2026-11-08; docs/review/divineshot-questions.md 1-5). With "Projectile Skills consume
// ammo", every Projectile Skill use takes one ammo, the main skill's and those triggered (Spell Burst casts too). No
// reload is clicked early: the magazine (C, its "initial magazine capacity" lines, plus Zealot of War's 3 for each
// Projectile Quantity from outside the skill and its supports) is emptied at U uses a second, then reloaded in T, so
// the skill fires C / (C + U x T) of the time, and every DPS figure takes that share.
//   T: the base reloading time / (1 + Reload Speed). Ranger of Glory: 150% of the larger of the increased Attack Speed
//   and Cast Speed (the owner's clips, 2026-11-08: additional Attack Speed does not count). Lethal Flash reloads its
//   Reload Quantity a step (Shadow Magazine: +1 for each whole 70% Projectile Speed, ASSUMED whole) and an interrupted
//   step keeps no progress (owner), so T = steps to refill C x the step time.
//   Auto-reloading (Ranger of Glory, Lethal Flash; owner, 2026-11-08: "like the clip"): the reload (a step for Lethal
//   Flash) runs between shots and a shot interrupts it, so when the gap between uses covers it the magazine never runs
//   dry and the skill fires all the time. The owner's clips (Ranger of Glory, 0.309 s reload): shots 0.341 s apart never
//   ran dry, 0.316 s apart did. ASSUMED: the reload rounds up to whole frames at 30 a second (10 frames here), which
//   fits both; the gap is 30 / U frames.
// ASSUMED: a Multistrike's attacks each take an ammo (they each count as a cast); a main skill that is not a Projectile
// Skill fires no ammo here. Projectile skills other than the main one and what it triggers are not counted.
//
// Special Ammo (owner, 2026-11-08; questions 6-10). Each ammo rolls on reload to be special, at p: the "chance to reload
// special ammo" lines plus Crushing Gale's share of the larger increased Attack or Cast Speed (as the base trait's). A
// special ammo carries one slot's support, each slot at equal chance, or with Crushing Gale's "in order" the next slot
// in turn. A shot that consumes special ammo gets the supports they carry, once each, and the "if a Special Ammo is
// consumed" lines; Landslide's "+x% additional damage for every Special Ammo consumed" counts them.
//   Normal shots take 1 ammo: special at p.
//   Magic Shot (Ammo Expert: a chance on consuming special ammo, its interval from the proc): each shot takes 3 ammo (the
//   whole magazine with Landslide), each special at p, and reloading is instant, so the magazine never stops it. It lasts
//   its duration x (1 + Skill Duration + Magic Shot Duration) (owner's clips: Skill Duration counts; owner: Magic Shot
//   Duration adds to it), plus Never Stopping's seconds for each special ammo consumed in it. Up D / (max(D, interval) +
//   the wait for the next proc after the interval: 1 / (chance x special ammo a second in normal shots)). ASSUMED: a proc
//   while it is up does not refresh it.
//
// Heat Up (Zealot of War; owner, 2026-11-08; questions 11-15). Each ammo consumed gives a stack, so the max is the
// magazine C. Its lines are per stack, scaled by Heat Up Effect (Artificial Moon's +50%, Burning Red's +100%, added).
//   Incinerated Glory: C shots with ammo build the stacks, then you Blank Fire at C stacks (no ammo bonuses, no stacks
//   gained) until Overheated forces a reload after 10 s; the reload drops the stacks. Averaged over the cycle.
//   Ceasefire: max stacks and Blank Firing all the time, never reloading.
//   Extreme Heat: at max stacks Burning Red (10 s, tlidb hover) in place of Overheated, Blank Firing with +100% Heat Up
//   Effect, then the reload: up 10 / (10 + the build-up + the reload).
// ASSUMED: a shot gets the stacks from before its own ammo (0 to C - 1 in the build-up), and each build-up shot is a
// blend of the 0 and C stack passes by its stacks (damage and time a shot are near linear in the stacks).
SkillDpsResult calculateMagazine(const BuildState& build) {
    SkillDpsResult r = calculateFiring(build);
    if (!(build.main.tags & bit(SkillTag::Projectile))) return r;
    const ModDB& db = build.mods;
    const EvalContext ctx{build.main.tags, 0, &build.config, build.main.name, nullptr};
    if (!db.flag("ConsumesAmmo", ctx)) return r;
    double outside = 0.0;   // Projectile Quantity from outside the skill and its linked supports
    for (const auto& c : db.contributions(ModType::Base, {"ProjectileQuantity"}, ctx))
        if (c.mod->skillScope.empty()) outside += c.value;
    const double perQuantity = db.sum(ModType::Base, {"MagazinePerQuantity"}, ctx);
    const double capacity = db.sum(ModType::Base, {"MagazineCapacity"}, ctx) + perQuantity * std::max(0.0, outside);
    const double baseTime = db.sum(ModType::Base, {"ReloadTime"}, ctx);
    if (capacity <= 0.0 || baseTime <= 0.0) return r;
    const EvalContext attackCtx{build.main.tags | bit(SkillTag::Attack), 0, &build.config, build.main.name, nullptr};
    const EvalContext spellCtx{build.main.tags | bit(SkillTag::Spell), 0, &build.config, build.main.name, nullptr};
    const double speedBonus = std::max(db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, attackCtx),
                                       db.sum(ModType::Increased, {"CastSpeed", "Speed"}, spellCtx));
    const double projectileSpeed = db.sum(ModType::Increased, {"ProjectileSpeed"}, ctx);
    const double reloadSpeed = db.sum(ModType::Base, {"ReloadSpeedFromSpeed"}, ctx) / 100.0 * std::max(0.0, speedBonus) +
                               db.sum(ModType::Base, {"ReloadSpeedPerProjectileSpeed"}, ctx) * std::max(0.0, projectileSpeed);
    const double stepTime = baseTime / std::max(0.01, 1.0 + reloadSpeed / 100.0);
    double quantity = db.sum(ModType::Base, {"ReloadQuantity"}, ctx);
    if (quantity > 0.0)
        for (const Mod& m : db.mods())
            if (m.stat == "ReloadQuantityPerProjectileSpeed" && db.applies(m, ctx) && !m.group.empty())
                quantity += db.effectiveValue(m, ctx) * std::floor(std::max(0.0, projectileSpeed) / std::stod(m.group));
    const double reload = quantity > 0.0 ? std::ceil(capacity / quantity) * stepTime : stepTime;
    auto usesOf = [](const SkillDpsResult& x) { return x.actionsPerSecond > 0.0 ? x.actionsPerSecond : x.castsPerSecond; };
    if (db.flag("HeatUpGain", ctx)) {
        constexpr double kBurningRedSeconds = 10.0;
        std::set<std::string> stackVars;
        for (const Mod& m : db.mods())
            if (m.effectStat == "HeatUpEffect" && m.per) stackVars.insert(m.per->var);
        auto pass = [&](double stacks, bool blank, bool red) {
            BuildState state = build;
            for (const std::string& v : stackVars) state.config.vars[v] = stacks;
            state.config.flags["blank firing"] = blank;
            state.config.flags["burning red"] = red;
            return calculateFiring(state);
        };
        const double most = std::max(1.0, std::floor(capacity + 1e-9));
        const bool blank = db.flag("BlankFiring", ctx);
        if (blank && (db.flag("HeatUpStartsMax", ctx) || db.flag("OverheatedNoReload", ctx))) {
            SkillDpsResult out = pass(most, true, false);
            out.breakdown.add("Speed", std::format("Heat Up (Ceasefire): {:g} stacks, Blank Firing all the time (no ammo bonuses)", most));
            return out;
        }
        const SkillDpsResult zero = pass(0.0, false, false), full = pass(most, false, false);
        const double u0 = usesOf(zero), uC = usesOf(full);
        if (u0 <= 0.0 || uC <= 0.0) return r;
        // C build-up shots at stacks 0 .. C - 1: weights (C + 1) / 2 on the 0 pass and (C - 1) / 2 on the C pass.
        const double at0 = (most + 1.0) / 2.0 / u0, atC = (most - 1.0) / 2.0 / uC;
        const bool red = db.flag("BurningRed", ctx);
        const double hot = red ? kBurningRedSeconds : blank ? db.sum(ModType::Base, {"OverheatedReload"}, ctx) : 0.0;
        const SkillDpsResult hotPass = hot > 0.0 ? pass(most, true, red) : full;
        const double cycle = at0 + atC + hot + reload;
        SkillDpsResult out = mixResults({{at0 / cycle, 1.0, &zero}, {atC / cycle, 1.0, &full}, {hot / cycle, 1.0, &hotPass}});
        out.breakdown.add("Speed", std::format("Heat Up: {:g} shots build {:g} stacks in {:.2f} s, then {}{:.2f} s reload "
                                               "(drops the stacks); {}",
                                               most, most, at0 + atC,
                                               hot <= 0.0 ? std::string()
                                               : red      ? std::format("Burning Red (Blank Firing, +100% Heat Up Effect) {:g} s, ", hot)
                                                          : std::format("Blank Firing at max stacks until Overheated forces a reload, {:g} s, ", hot),
                                               reload,
                                               red ? std::format("Burning Red up {:.1f}% of the time", hot / cycle * 100.0)
                                                   : std::format("Blank Firing {:.1f}% of the time", hot / cycle * 100.0)));
        return out;
    }
    // Special Ammo: the passes with each set of supports a shot can carry.
    const BuildState::SpecialAmmo* ammo = build.specialAmmo.get();
    const int slots = ammo ? static_cast<int>(ammo->slotSupport.size()) : 0;
    const double chance = slots > 0 ? std::clamp((db.sum(ModType::Base, {"SpecialAmmoChance"}, ctx) +
                                                  db.sum(ModType::Base, {"SpecialAmmoChanceFromSpeed"}, ctx) / 100.0 * std::max(0.0, speedBonus)) / 100.0,
                                                 0.0, 1.0)
                                    : 0.0;
    const bool inOrder = db.flag("SpecialAmmoInOrder", ctx);
    std::vector<SkillDpsResult> carried;   // by mask over ammo->supports
    if (chance > 0.0)
        for (const auto& state : ammo->states) carried.push_back(calculateFiring(*state));
    auto supportMask = [&](unsigned slotSet) {
        unsigned mask = 0;
        for (int k = 0; k < slots; ++k)
            if ((slotSet & (1u << k)) && ammo->slotSupport[k] >= 0) mask |= 1u << ammo->slotSupport[k];
        return mask;
    };
    // The slots j special ammo come from, as sets with their chances.
    auto slotSets = [&](int j) {
        std::map<unsigned, double> out;
        if (inOrder) {
            const int width = std::min(j, slots);
            for (int start = 0; start < slots; ++start) {
                unsigned set = 0;
                for (int w = 0; w < width; ++w) set |= 1u << ((start + w) % slots);
                out[set] += 1.0 / slots;
            }
            return out;
        }
        for (unsigned set = 1; set < (1u << slots); ++set) {
            double p = 0.0;   // exactly these slots (inclusion-exclusion)
            for (unsigned sub = set;; sub = (sub - 1) & set) {
                const int size = std::popcount(sub), missing = std::popcount(set) - size;
                p += (missing % 2 ? -1.0 : 1.0) * std::pow(static_cast<double>(size) / slots, j);
                if (sub == 0) break;
            }
            if (p > 1e-12) out[set] += p;
        }
        return out;
    };
    // Landslide: its passes count 1 special ammo; j of them scale it to (1 + L j) / (1 + L).
    double landslide = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "Damage" && m.type == ModType::Additional && m.per && m.per->var == "special ammo consumed")
            landslide += m.value / 100.0;
    auto landslideFactor = [&](int j) { return (1.0 + landslide * j) / (1.0 + landslide); };

    SkillDpsResult normal = r;
    if (chance > 0.0) {
        std::vector<MixPart> parts{{1.0 - chance, 1.0, &r}};
        for (int k = 0; k < slots; ++k) parts.push_back({chance / slots, 1.0, &carried[supportMask(1u << k)]});
        normal = mixResults(parts);
    }
    const double uses = usesOf(normal);
    if (uses <= 0.0) return r;
    const double reloadFrames = std::ceil(stepTime * constants::kFramesPerSecond - 1e-9);
    double share = 1.0;
    std::string magazine;
    if (db.flag("AutoReload", ctx) && constants::kFramesPerSecond / uses >= reloadFrames) {
        magazine = std::format("Magazine: {:.3f} uses a second, {:.1f} frames apart, cover the {:.3f} s reload ({:g} frames): "
                               "it reloads between shots and never runs dry", uses, constants::kFramesPerSecond / uses, stepTime, reloadFrames);
    } else {
        share = capacity / (capacity + uses * reload);
        magazine = std::format("Magazine: {:g} ammo emptied at {:.3f} uses a second, then reloaded in {:.3f} s{} "
                               "(Reload Speed +{:.1f}%): firing {:.1f}% of the time",
                               capacity, uses, reload, quantity > 0.0 ? std::format(" ({:g} a step of {:.3f} s)", quantity, stepTime) : "",
                               reloadSpeed, share * 100.0);
    }
    scaleDps(normal, share);
    SkillDpsResult out = normal;
    // Magic Shot.
    double gainChance = 0.0, duration = 0.0, interval = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "MagicShotChance" && db.applies(m, ctx) && m.group.find('|') != std::string::npos) {
            gainChance = std::max(gainChance, db.effectiveValue(m, ctx) / 100.0);
            duration = std::stod(m.group.substr(0, m.group.find('|')));
            interval = std::stod(m.group.substr(m.group.find('|') + 1));
        }
    if (chance > 0.0 && gainChance > 0.0 && duration > 0.0) {
        const int perShot = db.flag("MagicShotWholeMagazine", ctx) ? std::max(1, static_cast<int>(std::lround(capacity))) : 3;
        std::vector<MixPart> parts;
        for (int j = 0; j <= perShot; ++j) {
            const double pj = std::exp(std::lgamma(perShot + 1.0) - std::lgamma(j + 1.0) - std::lgamma(perShot - j + 1.0)) *
                              std::pow(chance, j) * std::pow(1.0 - chance, perShot - j);
            if (pj < 1e-12) continue;
            if (j == 0) {
                parts.push_back({pj, 1.0, &r});
                continue;
            }
            for (const auto& [set, ps] : slotSets(j)) parts.push_back({pj * ps, landslideFactor(j), &carried[supportMask(set)]});
        }
        const SkillDpsResult magic = mixResults(parts);
        const double baseDuration = duration *
                                    (1.0 + db.sum(ModType::Increased, {"SkillEffectDuration", "MagicShotDuration"}, ctx) / 100.0) *
                                    db.more({"SkillEffectDuration", "MagicShotDuration"}, ctx);
        const double extension = db.sum(ModType::Base, {"MagicShotExtension"}, ctx);
        const double specialsInside = usesOf(magic) * perShot * chance;   // a second, while it is up
        const double specialsOutside = usesOf(normal) * chance;
        double uptime = 0.0, lasts = 0.0;
        if (extension * specialsInside >= 1.0) {
            uptime = 1.0;
        } else {
            lasts = baseDuration / (1.0 - extension * specialsInside);
            const double wait = specialsOutside > 0.0 ? 1.0 / (gainChance * specialsOutside) : 0.0;
            uptime = specialsOutside > 0.0 ? std::min(1.0, lasts / (std::max(lasts, interval) + wait)) : 0.0;
        }
        out = mixResults({{1.0 - uptime, 1.0, &normal}, {uptime, 1.0, &magic}});
        out.breakdown.add("Speed", std::format("Magic Shot: {} ammo a shot, reloading instantly; lasts {}, up {:.1f}% of the time "
                                               "({:.0f}% chance on special ammo, {:g} s interval)",
                                               perShot, uptime >= 1.0 && lasts == 0.0 ? std::string("for ever (Never Stopping)") : std::format("{:.2f} s", lasts),
                                               uptime * 100.0, gainChance * 100.0, interval));
    }
    out.breakdown.add("Speed", magazine);
    if (chance > 0.0)
        out.breakdown.add("Speed", std::format("Special Ammo: {:.1f}% of ammo, from {} slot(s){}", chance * 100.0, slots,
                                               inOrder ? ", in order" : ", at equal chance"));
    return out;
}

// Vendetta's Sting (owner, 2026-11-08; vendetta-questions.md 1-2): Vendetta, cast every I s and taking t s, triggers the
// main skill once each time; those casts are triggered skills ("skill triggered", "triggered by vendetta": its +30% and
// the trait's bonuses). Your own casts fill the rest of the time, 1 - t / I. Only a non-Channeled, non-Mobility Main
// Melee Attack skill can be triggered (tlidb).
SkillDpsResult calculateUncapped(const BuildState& build) {
    constexpr TagMask kNotVendetta = bit(SkillTag::Channeled) | bit(SkillTag::Mobility);
    const TagMask tags = build.main.tags;
    if (build.vendettaCooldown <= 0.0 || !(tags & bit(SkillTag::Attack)) || !(tags & bit(SkillTag::Melee)) || (tags & kNotVendetta))
        return calculateMagazine(build);
    BuildState own = build, triggered = build;
    own.config.flags["triggered by vendetta"] = false;
    triggered.config.flags["triggered by vendetta"] = true;
    triggered.config.flags["skill triggered"] = true;
    const SkillDpsResult mine = calculateMagazine(own), theirs = calculateMagazine(triggered);
    const double interval = mine.vendettaInterval, cast = mine.vendettaCastTime;
    if (interval <= 0.0 || theirs.castsPerSecond <= 0.0) return mine;
    const double ownShare = std::max(0.0, 1.0 - cast / interval);
    // Feline Fury (owner, 2026-11-08): extra triggered casts get Vendetta's bonuses too; excess crit's damage on average.
    const double vendettas = mine.vendettaTriggers / interval;
    // Vengeful Night Wraith (owner, 2026-11-08): the Phantom's Vendettas trigger your main skill too, x its Phantom Damage.
    // ASSUMED: Feline Fury's extra trigger and excess crit reach them as they do yours.
    const double phantoms = vendettas * mine.vendettaPhantoms;
    std::vector<MixPart> parts{{ownShare, 1.0, &mine}, {vendettas / theirs.castsPerSecond, mine.vendettaExcessFactor, &theirs}};
    if (phantoms > 0.0) parts.push_back({phantoms / theirs.castsPerSecond, mine.vendettaExcessFactor * mine.vendettaPhantomFactor, &theirs});
    SkillDpsResult out = mixResults(parts);
    out.breakdown.add("Speed", std::format("Vendetta: cast every {:.2f} s, taking {:.3f} s, triggers the main skill {:.3g} times a second "
                                           "({:.2f} a Vendetta, x{:.3f} damage from excess crit); your own casts {:.3g} a second ({:.1f}% of the time)",
                                           interval, cast, vendettas, mine.vendettaTriggers, mine.vendettaExcessFactor,
                                           mine.castsPerSecond * ownShare, ownShare * 100.0));
    return out;
}

} // namespace

// Lines worked out from the main skill's casts a second, so a first pass finds those (owner, 2026-11-05). A Multistrike's
// attacks each count as a cast.
//   Momentum (Shamed): one cast in each interval gets its additional Attack Damage.
//   Storm (Heart of the Storm): up for the windfield's share of its cooldown, with Cooldown Recovery Speed and Skill Effect
//     Duration; its Effect stacks count the skill's uses of the last 4 s. Its +125% at 10 m grows evenly with distance (owner's
//     assumption); Config "metres from the dummy" sets it, 4 m unless set, the Proximity the player is assumed to stand in.
//   Obliterate (Ruinous Star): one cast in each interval is converted to Erosion, the rest deal their usual damage.
//   Ash (Hot Night's Embrace): every Nth Fire Skill cast, no crits and +30% additional Fire Damage, as a share of the time. Casts
//     during Ash count, but it cannot refresh, so the next one starts on the first cast after it drops. ASSUMED: the main skill's
//     casts are the Fire Skill casts counted.
static SkillDpsResult calculateWithCastShares(const BuildState& build) {
    constexpr double kStormDamage = 125.0, kStormDistance = 10.0, kStormProjectileSpeed = 30.0, kProximity = 4.0;
    constexpr TagMask kStormTags = bit(SkillTag::Attack) | bit(SkillTag::Horizontal) | bit(SkillTag::Projectile);
    constexpr TagMask kNotObliterated = bit(SkillTag::Channeled) | bit(SkillTag::Sentry) | bit(SkillTag::Terra) | bit(SkillTag::Tangle);
    const TagMask tags = build.main.tags;
    const EvalContext ctx{tags, 0, &build.config, build.main.name, nullptr};
    auto first = [&](std::string_view stat) -> const Mod* {
        for (const Mod& m : build.mods.mods())
            if (m.stat == stat && build.mods.applies(m, ctx)) return &m;
        return nullptr;
    };
    const bool isMain = (tags & bit(SkillTag::Main)) != 0;
    const Mod* momentum = isMain && (tags & bit(SkillTag::Attack)) ? first("MomentumDamage") : nullptr;
    const Mod* windfield = (tags & kStormTags) == kStormTags && build.mods.flag("StormSource", ctx) ? first("WindfieldDuration") : nullptr;
    const Mod* obliterate = isMain && !(tags & kNotObliterated) ? first("ObliterateInterval") : nullptr;
    const Mod* ash = (tags & bit(SkillTag::Fire)) ? first("AshEvery") : nullptr;
    if (!momentum && !windfield && !obliterate && !ash) return calculateMainOnly(build);

    const double casts = calculateMainOnly(build).castsPerSecond;
    auto oneCastEvery = [casts](double interval) { return casts * interval > 1.0 ? 1.0 / (casts * interval) : 1.0; };
    BuildState state = build;
    std::string notes;
    if (momentum) {
        const double share = oneCastEvery(std::stod(momentum->group));
        Mod m;
        m.stat = "HitDamage";
        m.type = ModType::Additional;
        m.value = momentum->value * share;
        m.requiredTags = bit(SkillTag::Attack);
        m.source = momentum->source + " (Momentum)";
        state.mods.add(std::move(m));
        notes += std::format("Momentum on {:.0f}% of {:.2f} casts a second. ", share * 100.0, casts);
    }
    if (windfield) {
        const double lasts = windfield->value * (1.0 + build.mods.sum(ModType::Increased, {"SkillEffectDuration"}, ctx) / 100.0) *
                             build.mods.more({"SkillEffectDuration"}, ctx);
        const double cooldown = std::stod(windfield->group) /
                                ((1.0 + build.mods.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx) / 100.0) *
                                 build.mods.more({"CooldownRecoverySpeed"}, ctx));
        const double up = cooldown > 0.0 ? std::min(1.0, lasts / cooldown) : 1.0;
        double effect = 1.0;
        for (const Mod& e : build.mods.mods())
            if (e.stat == "StormEffectPerUse" && build.mods.applies(e, ctx))
                effect += e.value / 100.0 * std::min(std::stod(e.group), casts * constants::kRecentlySeconds);
        const double metres = std::clamp(build.config.var("metres from the dummy").value_or(kProximity), 0.0, kStormDistance);
        Mod damage;
        damage.stat = "Damage";
        damage.type = ModType::Additional;
        damage.value = kStormDamage * metres / kStormDistance * effect * up;
        damage.requiredTags = kStormTags;
        damage.source = windfield->source + " (Storm)";
        state.mods.add(std::move(damage));
        Mod speed;
        speed.stat = "ProjectileSpeed";
        speed.type = ModType::Increased;
        speed.value = kStormProjectileSpeed * effect * up;
        speed.requiredTags = kStormTags;
        speed.source = windfield->source + " (Storm)";
        state.mods.add(std::move(speed));
        notes += std::format("Storm up {:.0f}% of the time, x{:.2f} effect, {:g} m from the dummy. ", up * 100.0, effect, metres);
    }
    SkillDpsResult r = calculateMainOnly(state);
    if (obliterate) {
        const double share = oneCastEvery(obliterate->value);
        BuildState enhanced = state;
        enhanced.config.flags["enhanced by obliterate"] = true;
        enhanced.config.vars["obliterate share"] = share;
        for (const char* from : {"physical", "fire", "cold", "lightning"}) {
            Mod m;
            m.stat = "ConvertDamage";
            m.type = ModType::Base;
            m.value = 100.0;
            m.group = std::string(from) + ">erosion";
            m.source = "Obliterate";
            enhanced.mods.add(std::move(m));
        }
        blendResults(r, calculateMainOnly(enhanced), share);
        notes += std::format("Obliterate on {:.0f}% of {:.2f} casts a second. ", share * 100.0, casts);
    }
    if (ash && casts > 0.0) {
        constexpr double kAshDamage = 30.0;
        const double lasts = std::stod(ash->group);
        const double share = lasts / std::max(ash->value / casts, lasts + 1.0 / casts);
        BuildState burning = state;
        Mod noCrit;
        noCrit.stat = "CannotCrit";
        noCrit.type = ModType::Flag;
        noCrit.value = 1.0;
        noCrit.source = "Ash";
        burning.mods.add(std::move(noCrit));
        Mod fire;
        fire.stat = "Damage";
        fire.type = ModType::Additional;
        fire.value = kAshDamage;
        fire.damageTypes = bit(DamageType::Fire);
        fire.source = "Ash";
        burning.mods.add(std::move(fire));
        blendResults(r, calculateMainOnly(burning), share);
        notes += std::format("Ash up {:.0f}% of the time. ", share * 100.0);
    }
    r.breakdown.add("DPS", notes);
    return r;
}

namespace {
SkillDpsResult withEmpowerGrowth(const BuildState& build) {
    SkillDpsResult r = calculateWithCastShares(build);
    // A Spirit Magus with an Empower Skill's Growth: the time up and the time down, each at its own Stage (owner, 2026-11-04).
    if (build.magusEmpowerDown) {
        const SkillDpsResult down = calculateMainOnly(*build.magusEmpowerDown);
        const double up = build.magusEmpowerUptime;
        auto blend = [&](double a, double b) { return up * a + (1.0 - up) * b; };
        r.breakdown.add("Troops", std::format("Empower Growth up {:.0f}% of the time: Growth {:g} (Stage {}) {:.4g} DPS; down: Growth {:g} (Stage {}) {:.4g} DPS",
                                              up * 100.0, build.config.var("spirit magus growth").value_or(0.0), build.main.magusStage, r.dps,
                                              build.magusEmpowerDown->config.var("spirit magus growth").value_or(0.0),
                                              build.magusEmpowerDown->main.magusStage, down.dps));
        r.hitDps = blend(r.hitDps, down.hitDps);
        r.dps = blend(r.dps, down.dps);
        r.uncappedDps = blend(r.uncappedDps, down.uncappedDps);
        for (AilmentDps& a : r.ailments) {
            const auto low = std::ranges::find(down.ailments, a.name, &AilmentDps::name);
            a.dps = blend(a.dps, low != down.ailments.end() ? low->dps : 0.0);
        }
    }
    return r;
}

// Each result's DPS weighed by its share; the first result keeps its other numbers.
void blendShares(SkillDpsResult& r, const std::vector<std::pair<double, SkillDpsResult>>& parts) {
    auto sum = [&](auto field) {
        double v = 0.0;
        for (const auto& [w, p] : parts) v += w * p.*field;
        return v;
    };
    r.hitDps = sum(&SkillDpsResult::hitDps);
    r.dps = sum(&SkillDpsResult::dps);
    r.uncappedDps = sum(&SkillDpsResult::uncappedDps);
    for (AilmentDps& a : r.ailments) {
        double v = 0.0;
        for (const auto& [w, p] : parts) {
            const auto it = std::ranges::find(p.ailments, a.name, &AilmentDps::name);
            if (it != p.ailments.end()) v += w * it->dps;
        }
        a.dps = v;
    }
}

// The Vigilant Life loop (owner, 2026-11-07, and his clip): a Merged Magus loses its Vigilant drain (20%, Happiest Reunion's
// +6%) of Max Life a second and each Whirlwind Tango Ultimate's cost; at 0 it Reconjures, using no skills, until healed to
// full, then goes on (you stay Merged with it). Breeze: 5 on merging, +1 every second while not Reconjuring, -2 every second
// while Reconjuring, Whirlwind Tango's stacks per Ultimate, up to the Max: 10, Breeze's Whisper's +1 per Enhanced Skill (its
// interval) and Blowing Breeze's per Ultimate, both until Reconjuring, and Warmest Vigilance's +1 for every 3.5% of Max Life
// consumed recently (the last 4 s), fractions counted. Breeze's Whisper also restores Life per Enhanced Skill. Stepped
// through time; the result is each stack count's share of the time and the share spent Reconjuring.
// A Magus regenerates 4% of Max Life a second (owner), so the clip's 20% drain empties it in 6.2 s, not 5. ASSUMED: Reconjuring adds
// 30% a second (the clip) plus "While Reconjuring, Spirit Magi regenerate" lines, Config "reconjuring life restoration" sets the 30%;
// Config "merged magus life regeneration" (% a second) adds other regeneration (Nurturing Breeze); stacks above a lowered Max are
// lost; uses come at their average rate.
struct VigilantLoop {
    std::map<int, std::pair<double, double>> byStage;   // stage index -> (share of the time, average stacks)
    double reconjuring = 0.0;
    double cycle = 0.0;   // seconds between Reconjurings (0: never)
    double ultimateCost = 0.0;   // % of Max Life a second the Ultimates' costs take while not Reconjuring
};
VigilantLoop vigilantLoop(const std::function<int(double)>& stageOf, const std::function<std::pair<double, double>(double)>& rates,
                          const std::function<double(const char*)>& stat, double heal, double regen) {
    constexpr double kStep = 1.0 / 120.0, kWarmup = 60.0, kSpan = 600.0;
    const double drain = stat("VigilantDrain"), gain = stat("BreezeGain"), loss = stat("BreezeLoss"), baseCap = stat("BreezeGainCap");
    const double whisperLife = stat("WhisperLife"), whisperEvery = stat("WhisperInterval"), whisperCap = stat("WhisperCap");
    const double warmestPer = stat("WarmestPer"), warmestCap = stat("WarmestPerCap");
    const double blowingPer = stat("BlowingPer"), blowingCap = stat("BlowingPerCap");
    const double ultimateCost = stat("UltimateLifeCost"), ultimateBreeze = stat("UltimateBreeze");
    double life = 100.0, stacks = stat("VigilantBreeze"), tick = 0.0, enhancedDue = 0.0, ultimateDue = 0.0, lastWhisper = -1e9;
    double whisper = 0.0, blowing = 0.0, ultimatesSince = 0.0, ultimateSpent = 0.0;
    bool reconjuring = false;
    std::deque<std::pair<double, double>> consumed;   // (time, % of Max Life)
    double consumedSum = 0.0, reconjuringTime = 0.0, counted = 0.0, lastStart = -1.0, cycles = 0.0, cycleTime = 0.0;
    VigilantLoop out;
    auto consume = [&](double now, double pct) {
        consumed.emplace_back(now, pct);
        consumedSum += pct;
    };
    for (double now = 0.0; now < kWarmup + kSpan; now += kStep) {
        while (!consumed.empty() && consumed.front().first <= now - constants::kRecentlySeconds) {
            consumedSum -= consumed.front().second;
            consumed.pop_front();
        }
        tick += kStep;
        const bool second = tick >= 1.0 - 1e-9;
        if (second) tick -= 1.0;
        if (reconjuring) {
            life += (heal + regen) * kStep;
            if (second) stacks = std::max(0.0, stacks - loss);
            if (life >= 100.0) {
                life = 100.0;
                reconjuring = false;
            }
        } else {
            const double spent = drain * kStep;
            life += regen * kStep - spent;
            consume(now, spent);
            if (second) stacks += gain;
            const auto [enhancedRate, ultimateRate] = rates(stacks);
            enhancedDue += enhancedRate * kStep;
            ultimateDue += ultimateRate * kStep;
            for (; enhancedDue >= 1.0; enhancedDue -= 1.0)
                if (whisperEvery <= 0.0 || now - lastWhisper >= whisperEvery - 1e-9) {
                    lastWhisper = now;
                    life += whisperLife;
                    whisper = std::min(whisperCap, whisper + 1.0);
                }
            for (; ultimateDue >= 1.0; ultimateDue -= 1.0) {
                life -= ultimateCost;
                if (now >= kWarmup) ultimateSpent += ultimateCost;
                consume(now, ultimateCost);
                stacks += ultimateBreeze;
                if (blowingPer > 0.0 && ++ultimatesSince >= blowingPer) {
                    ultimatesSince -= blowingPer;
                    blowing = std::min(blowingCap, blowing + 1.0);
                }
            }
            life = std::min(100.0, life);
            if (life <= 0.0) {
                life = 0.0;
                reconjuring = true;
                whisper = blowing = ultimatesSince = 0.0;
                if (now >= kWarmup) {
                    if (lastStart >= 0.0) {
                        cycleTime += now - lastStart;
                        cycles += 1.0;
                    }
                    lastStart = now;
                }
            }
        }
        stacks = std::min(stacks, baseCap + whisper + blowing + (warmestPer > 0.0 ? std::min(warmestCap, consumedSum / warmestPer) : 0.0));
        if (now < kWarmup) continue;
        counted += kStep;
        if (reconjuring) reconjuringTime += kStep;
        else {
            auto& [share, average] = out.byStage[stageOf(stacks)];
            share += kStep;
            average += stacks * kStep;
        }
    }
    for (auto& [k, v] : out.byStage) {
        v.second /= std::max(kStep, v.first);
        v.first /= counted;
    }
    out.reconjuring = reconjuringTime / counted;
    out.cycle = cycles > 0.0 ? cycleTime / cycles : 0.0;
    out.ultimateCost = counted > reconjuringTime ? ultimateSpent / (counted - reconjuringTime) : 0.0;
    return out;
}

// A Merged Magus' Life regeneration, % of Max Life a second (owner, 2026-11-07): the Magi's own 4%, your auras' regeneration
// (Rejuvenation's flat amount against the Magus' Max Life, Precise: Rejuvenation's %) and Minion lines, all times its Life
// Regeneration Speed, which takes Minion lines and Nurturing Breeze's share of yours. Your own regeneration reaches it only through
// Nurturing Breeze's share. ASSUMED: an "additional" bonus counts at the share too.
double magusRegeneration(const BuildState& build) {
    const EvalContext magus{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | build.main.tags, 0, &build.config, build.main.name, nullptr};
    const EvalContext you{0, 0, &build.config, "", nullptr};
    const double share = build.mods.sum(ModType::Base, {"NurturingRegenShare"}, magus) / 100.0;
    double pct = kMagusLifeRegen, flat = 0.0, inc = 0.0, more = 1.0;
    for (const Mod& m : build.mods.mods()) {
        if (m.stat != "LifeRegenPct" && m.stat != "LifeRegenFlat" && m.stat != "LifeRegenSpeed") continue;
        const bool minion = (m.requiredTags & bit(SkillTag::Minion)) != 0;
        const EvalContext& ctx = minion ? magus : you;
        if (!build.mods.applies(m, ctx)) continue;
        const double weight = minion || m.effectStat == "AuraEffect" ? 1.0 : share;
        const double v = build.mods.effectiveValue(m, ctx) * weight;
        if (m.stat == "LifeRegenPct") pct += v;
        else if (m.stat == "LifeRegenFlat") flat += v;
        else if (m.type == ModType::Increased) inc += v;
        else if (m.type == ModType::Additional) more *= 1.0 + v / 100.0;
    }
    if (build.magusMaxLife > 0.0) pct += flat / build.magusMaxLife * 100.0;
    return std::max(0.0, pct * (1.0 + inc / 100.0) * more);
}
} // namespace

// A Spirit Magus whose Growth comes and goes (owner, 2026-11-07): Vigilant Breeze's stacks (+6 Growth each with Artificial Moon,
// +16% additional damage each) and Savage Growth's buff. Each Magus counts its own uses: after the buff ends, 8 more give it again,
// for 5 s, its Growth falling in a straight line from +150 to +60 (ASSUMED: straight, counted on 6 steps, uses at their average
// rate). The Merged Magi's Breeze and Reconjuring come from the Life loop; Reconjuring deals nothing. Each combination of Breeze
// and buff is worked out in the state of its Stage at its own Growth, and the DPS averaged by the time.
SkillDpsResult magusGrowthAveraged(const BuildState& build) {
    if (build.magusGrowthStages.empty()) return withEmpowerGrowth(build);
    const double perBreeze = build.magusGrowthPerBreeze;
    const auto& stages = build.magusGrowthStages;
    auto at = [&](const BuildState& state, double stacks, double extra) {
        auto set = [&](BuildState& v) {
            v.config.vars["breeze stacks"] = stacks;
            v.config.vars["spirit magus growth"] = std::clamp(v.magusGrowthBase + extra, 100.0, 1000.0);
        };
        BuildState v = state;
        set(v);
        if (v.magusEmpowerDown) {
            BuildState down = *v.magusEmpowerDown;
            set(down);
            v.magusEmpowerDown = std::make_shared<const BuildState>(std::move(down));
        }
        return withEmpowerGrowth(v);
    };
    auto stageOf = [&](double extra) {
        int k = 0;
        for (std::size_t i = 0; i < stages.size(); ++i)
            if (extra + 1e-9 >= stages[i].first) k = static_cast<int>(i);
        return k;
    };
    std::vector<SkillDpsResult> first;
    for (const auto& [e, state] : stages) first.push_back(at(*state, 0.0, e));
    const EvalContext magusCtx{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus), 0, &build.config, build.main.name, nullptr};
    auto stat = [&](const char* name) { return build.mods.sum(ModType::Base, {name}, magusCtx); };
    std::vector<std::string> notes;

    // Breeze: (share of the time, stacks); what is left of the time is Reconjuring.
    std::vector<std::pair<double, double>> breeze{{1.0, build.config.var("breeze stacks").value_or(0.0)}};
    if (build.vigilant && !build.config.var("breeze stacks")) {
        const double heal = build.config.var("reconjuring life restoration").value_or(kReconjuringHeal) + stat("ReconjuringRegen");
        const double regen = magusRegeneration(build) + build.config.var("merged magus life regeneration").value_or(0.0);
        const VigilantLoop loop = vigilantLoop(
            [&](double stacks) { return stageOf(perBreeze * stacks); },
            [&](double stacks) {
                const SkillDpsResult& f = first[static_cast<std::size_t>(stageOf(perBreeze * stacks))];
                return std::pair{f.magusEnhancedPerSecond, f.magusUltimatePerSecond};
            },
            stat, heal, regen);
        breeze.clear();
        std::string shares;
        for (const auto& [k, v] : loop.byStage) {
            breeze.emplace_back(v.first, v.second);
            shares += std::format("{}{:.0f}% at {:.1f} stacks", shares.empty() ? "" : ", ", v.first * 100.0, v.second);
        }
        notes.push_back(std::format("Vigilant: Reconjuring {:.0f}% of the time{} (heals {:.3g}% of Max Life a second, drains {:.3g}%{}); Breeze: {}",
                                    loop.reconjuring * 100.0, loop.cycle > 0.0 ? std::format(", every {:.3g} s", loop.cycle) : "",
                                    heal + regen, stat("VigilantDrain") - regen,
                                    loop.ultimateCost > 0.0 ? std::format(" and {:.3g}% for its Ultimates", loop.ultimateCost) : "",
                                    shares.empty() ? "none" : shares));
    }
    // Savage Growth's buff: (share of the time, extra Growth).
    std::vector<std::pair<double, double>> savage{{1.0, 0.0}};
    if (const double uses = stat("SavageGrowthUses"); uses > 0.0) {
        const double perSecond = first[static_cast<std::size_t>(stageOf(0.0))].magusUsesPerSecond;
        const double lasts = stat("SavageGrowthSeconds"), from = stat("SavageGrowthFrom"), to = stat("SavageGrowthTo");
        if (perSecond > 0.0 && lasts > 0.0) {
            const double up = lasts / (lasts + uses / perSecond);
            constexpr int kSteps = 6;
            savage = {{1.0 - up, 0.0}};
            for (int k = 0; k < kSteps; ++k) savage.emplace_back(up / kSteps, from + (to - from) * (k + 0.5) / kSteps);
            notes.push_back(std::format("Savage Growth: its buff up {:.0f}% of the time ({:g} uses at {:.3g} a second, then {:g} s), "
                                        "+{:g} Growth falling to +{:g}", up * 100.0, uses, perSecond, lasts, from, to));
        }
    }
    std::vector<std::pair<double, SkillDpsResult>> blend;
    for (const auto& [wb, stacks] : breeze)
        for (const auto& [ws, growth] : savage) {
            if (wb * ws <= 0.0) continue;
            const double extra = perBreeze * stacks + growth;
            blend.emplace_back(wb * ws, at(*stages[static_cast<std::size_t>(stageOf(extra))].second, stacks, extra));
        }
    SkillDpsResult r = blend.empty() ? first.front() : blend.front().second;
    double weighed = 0.0;
    for (const auto& [w, p] : blend) weighed += w;
    blendShares(r, blend);
    for (const std::string& n : notes) r.breakdown.add("Troops", n);
    r.breakdown.add("Troops", std::format("Growth that comes and goes: {} states, {:.4g} DPS on average over the time{}", blend.size(), r.dps,
                                          weighed < 0.999 ? std::format(" ({:.0f}% of it Reconjuring)", (1.0 - weighed) * 100.0) : ""));
    return r;
}

static SkillDpsResult mainSkillDpsOnce(const BuildState& build);

// Rehan's Anger (owner, 2026-11-09; docs/review/anger-questions.md 8-13). Rage (Max Rage 100, tlidb) climbs 10 for each use
// of a Melee Attack skill (5 for each channelled stack) while not Berserk, with "Rage gained" bonuses; the dummy does not
// hit you, so taking damage gives none. At Max Rage you are Berserk: every per-Rage line reads twice Max Rage the whole
// time, and attacks trigger Burst on hit (no more often than its cooldown). Berserk drains 15 Rage a second until it runs
// out (Righteous Fury: gains 40 a second instead, and each Burst costs 4; Frenzy Furious: 3 Rage for each Burst crit, once
// per 0.03 s at most), so it lasts Max Rage / the net drain, for ever when there is none. The time blends the build-up
// (per-Rage lines at Max Rage / 2) and Berserk, by their shares; Config "always berserk" counts Berserk alone. ASSUMED: a
// channelled skill's stacks come at its casts a second; the other skills ticked for Full DPS read their Rage from Config.
SkillDpsResult calculateMainSkillDps(const BuildState& build) {
    if (!build.burst) return mainSkillDpsOnce(build);
    constexpr double kMaxRage = 100.0;
    const ModDB& db = build.mods;
    const EvalContext character{0, 0, &build.config, "", nullptr};
    const double maxRage = kMaxRage + db.sum(ModType::Base, {"MaxRage"}, character);
    auto withRage = [&](const BuildState& from, double rage, bool berserk) {
        BuildState s = from;
        s.config.vars["rage"] = rage;
        s.config.flags["berserk"] = berserk;
        return s;
    };
    const SkillDpsResult inBerserk = mainSkillDpsOnce(withRage(build, 2.0 * maxRage, true));
    // "Attacks trigger Burst on hit": the Attack you use with the most hits a second, the main skill or one ticked for Full
    // DPS (owner, 2026-11-09), while Berserk.
    double hits = 0.0;
    std::string trigger;
    if (build.main.tags & bit(SkillTag::Attack)) {
        hits = inBerserk.castsPerSecond * std::max(1.0, inBerserk.hitsPerCast);
        trigger = build.main.name;
    }
    for (const auto& other : build.burstTriggers) {
        const SkillDpsResult o = mainSkillDpsOnce(withRage(*other, 2.0 * maxRage, true));
        const double h = o.castsPerSecond * std::max(1.0, o.hitsPerCast);
        if (h > hits) {
            hits = h;
            trigger = other->main.name;
        }
    }
    const double bursts = inBerserk.burstCooldown > 0.0 ? std::min(hits, 1.0 / inBerserk.burstCooldown) : hits;
    BuildState burstState = withRage(*build.burst, 2.0 * maxRage, true);
    burstState.config.vars["triggered casts per second"] = bursts;
    const SkillDpsResult burst = calculateMainOnly(burstState);

    // Berserk's net drain a second.
    Config berserkCfg = build.config;
    berserkCfg.flags["berserk"] = true;
    berserkCfg.vars["rage"] = 2.0 * maxRage;
    const EvalContext berserkCtx{build.main.tags, 0, &berserkCfg, build.main.name, nullptr};
    double drain = db.sum(ModType::Base, {"BerserkDrain"}, berserkCtx);
    if (const double gain = db.sum(ModType::Base, {"BerserkRageGain"}, berserkCtx); gain > 0.0)
        drain = db.sum(ModType::Base, {"BurstRageCost"}, berserkCtx) * bursts - gain;
    for (const Mod& m : db.mods())
        if (m.stat == "BurstCritRage" && db.applies(m, berserkCtx)) {
            const double interval = m.group.empty() ? 0.0 : std::stod(m.group);
            const double crits = bursts * std::min(1.0, burst.critChance);
            drain -= m.value * (interval > 0.0 ? std::min(crits, 1.0 / interval) : crits);
        }
    const bool always = build.config.flag("always berserk");
    const double duration = drain > 0.0 ? maxRage / drain : 0.0;   // 0: never ends

    // The build-up.
    const SkillDpsResult building = mainSkillDpsOnce(withRage(build, maxRage / 2.0, false));
    // Rage comes from the Melee Attack that gains the most a second, the main skill or one ticked for Full DPS (owner,
    // 2026-11-09: you use one skill at a time, so uses are never summed).
    auto rageFrom = [&](const BuildState& s, const SkillDpsResult& res) {
        const TagMask tags = s.main.tags;
        if (!(tags & bit(SkillTag::Melee)) || !(tags & bit(SkillTag::Attack))) return 0.0;
        return db.sum(ModType::Base, {(tags & bit(SkillTag::Channeled)) ? "RagePerChannelStack" : "RagePerMeleeUse"}, character) *
               res.castsPerSecond;
    };
    double perSecond = rageFrom(build, building);
    std::string rageSkill = perSecond > 0.0 ? build.main.name : std::string();
    for (const auto& other : build.burstTriggers) {
        const BuildState s = withRage(*other, maxRage / 2.0, false);
        if (const double v = rageFrom(s, mainSkillDpsOnce(s)); v > perSecond) {
            perSecond = v;
            rageSkill = other->main.name;
        }
    }
    const double gained = perSecond * (1.0 + db.sum(ModType::Increased, {"RageGained"}, character) / 100.0) * db.more({"RageGained"}, character);
    const double buildUp = gained > 0.0 ? maxRage / gained : 0.0;
    double uptime = 0.0;
    if (always || (gained > 0.0 && duration <= 0.0)) uptime = 1.0;
    else if (gained > 0.0) uptime = duration / (duration + buildUp);

    SkillDpsResult r = uptime >= 1.0 ? inBerserk
                       : uptime <= 0.0 ? building
                                       : mixResults({{uptime, 1.0, &inBerserk}, {1.0 - uptime, 1.0, &building}});
    r.burstCooldown = inBerserk.burstCooldown;
    r.burstsPerSecond = uptime > 0.0 ? bursts : 0.0;
    r.burstDps = uptime * burst.dps;
    {
        auto shown = std::make_shared<SkillDpsResult>(burst);
        scaleDps(*shown, uptime);
        shown->breakdown.add("DPS", std::format("Burst: {:.3g} a second while Berserk, Berserk up {:.1f}% of the time: {:.4g} DPS over the time",
                                                bursts, uptime * 100.0, shown->dps));
        r.burst = std::move(shown);
    }
    r.dps += r.burstDps;
    r.uncappedDps += uptime * burst.uncappedDps;
    r.maxRage = maxRage;
    r.rageBuildUp = buildUp;
    r.berserkDuration = always ? 0.0 : duration;
    r.berserkUptime = uptime;
    if (!trigger.empty()) r.breakdown.add("DPS", std::format("Burst is triggered by {} ({:.3g} hits a second while Berserk)", trigger, hits));
    r.breakdown.add("DPS", std::format("Berserk: up {:.1f}% of the time ({}; build-up {:.2f} s at {:.3g} Rage a second); Burst {:.3g} a "
                                       "second while Berserk ({:.3f} s cooldown), {:.4g} per hit ({:.1f}% crit), {:.4g} DPS over the time",
                                       uptime * 100.0, always ? std::string("Config \"always berserk\"")
                                                       : duration <= 0.0 ? std::string("it never ends") : std::format("lasts {:.2f} s", duration),
                                       buildUp, gained, r.burstsPerSecond, r.burstCooldown, burst.averageHit, burst.critChance * 100.0, r.burstDps));
    // The Sheet's Berserk group (owner, ruling 13).
    auto row = [&](const std::string& name, const std::string& value, std::vector<SheetSource> sources = {}) {
        r.sheet.push_back({"Berserk", name, value, std::move(sources)});
    };
    row("Max Rage", std::format("{:g}", maxRage));
    row("Rage while Berserk", std::format("{:g}", 2.0 * maxRage), {{"Twice Max Rage (Berserk)", ""}});
    row("Rage build-up", gained > 0.0 ? std::format("{:.2f} s", buildUp) : std::string("none"),
        {{"Rage a second", std::format("{:.3g}", gained)},
         {rageSkill.empty() ? std::string("No Melee Attack in use") : "From " + rageSkill + "'s uses", ""}});
    row("Berserk duration", always || duration <= 0.0 ? std::string("Always Up") : std::format("{:.2f} s", duration),
        {{"Net Rage drain a second", std::format("{:.3g}", std::max(0.0, drain))}});
    row("Berserk uptime", SheetRows::pct(uptime * 100.0));
    row("Burst cooldown", std::format("{:.3f} s", r.burstCooldown), {{"Base", std::format("{:g} s", db.sum(ModType::Base, {"BurstCooldown"}, character))}});
    row("Bursts per second", std::format("{:.3f}", bursts),
        {{"The cooldown, or the hits a second of the Attack that triggers it if fewer", ""},
         {trigger.empty() ? std::string("No Attack in use") : trigger + "'s hits a second", std::format("{:.3f}", hits)}});
    // Its radius: 3 m (tlidb hover) x Burst Area (additional; Skill Area scales the radius directly, owner 2026-11-08).
    {
        constexpr double kBurstRadius = 3.0;
        Config burstCfg = build.config;
        burstCfg.flags["burst skill"] = true;
        const EvalContext bctx{bit(SkillTag::Attack) | bit(SkillTag::Melee) | bit(SkillTag::Area), 0, &burstCfg, "Burst", nullptr};
        const double scale = (1.0 + db.sum(ModType::Increased, {"SkillArea", "BurstArea"}, bctx) / 100.0) * db.more({"SkillArea", "BurstArea"}, bctx);
        row("Burst radius", std::format("{:.2f} m", kBurstRadius * std::max(0.0, scale)),
            {{"Base", std::format("{:g} m", kBurstRadius)}, {"Skill Area and Burst Area", std::format("x{:.3f}", scale)}});
    }
    return r;
}

static SkillDpsResult mainSkillDpsOnce(const BuildState& build) {
    SkillDpsResult r = magusGrowthAveraged(build);
    if (build.vigilantPlain && build.main.troops > 1) {
        const SkillDpsResult merged = r;
        const SkillDpsResult plain = magusGrowthAveraged(*build.vigilantPlain);
        const double t = build.main.troops;
        blendShares(r, {{1.0 / t, merged}, {(t - 1.0) / t, plain}});
        r.breakdown.add("Troops", std::format("Only 1 of {:g} Spirit Magi is Merged: the others {:.4g} DPS as plain Magi", t, plain.dps));
    }
    // Gemma's Cold Pulse (Build.cpp): its own hits, added on top. ASSUMED: left out of the damage cap (a few hundred
    // million at most against the cap's 15T).
    if (build.coldPulse) {
        const SkillDpsResult pulse = calculateMainOnly(*build.coldPulse);
        r.coldPulseDps = pulse.dps;
        r.dps += pulse.dps;
        r.uncappedDps += pulse.dps;
        r.breakdown.add("DPS", std::format("Cold Pulse: {:.3g} a second, {:.4g} per hit ({:.1f}% crit), {:.4g} DPS",
                                           pulse.castsPerSecond, pulse.averageHit, pulse.critChance * 100.0, pulse.dps));
    }
    // Focus skills (Build.cpp; owner, 2026-11-03): Focus Pts gained a second x (1 + Focus Speed) x its additional bonuses
    // (tlidb manual), spent on strikes, which come no faster than what sets them off. Their DPS is added to the main
    // skill's, as Cold Pulse's. The main skill's hits are the hits counted. Thunder Focus: Config "metres moved per
    // second" (0 when unset: the dummy fight stands still).
    const double hitsPerSecond = r.castsPerSecond * r.hitsPerCast;
    const TagMask mainTags = build.main.tags;
    for (const BuildState::FocusStrike& f : build.focusStrikes) {
        const BuildState& own = *f.state;
        const EvalContext ctx{own.main.tags, 0, &own.config, own.main.name, nullptr};
        double speed = (1.0 + own.mods.sum(ModType::Increased, {"FocusSpeed"}, ctx) / 100.0) * own.mods.more({"FocusSpeed"}, ctx);
        // Ice Focus: "For every 1% Focus Speed, +1% Focus Pts gained, up to +200%". ASSUMED: the cap holds the whole bonus.
        if (f.gainCap > 0.0) speed = std::min(speed, 1.0 + f.gainCap);
        double gains = 0.0;   // gains a second
        if (f.gain == "melee hit") gains = (mainTags & bit(SkillTag::Melee)) ? std::min(hitsPerSecond, 1.0 / f.per) : 0.0;
        else if (f.gain == "frostbitten hit") {
            // ASSUMED: the main skill's damage keeps the gain going while the dummy is Frostbitten (by it or anything else).
            const bool frostbitten = r.frostbiteRating > 0.0 || build.config.flag("frostbitten") ||
                                     std::ranges::find(build.externalAilments, "Frostbite") != build.externalAilments.end();
            gains = frostbitten && r.dps > 0.0 ? (hitsPerSecond > 0.0 ? std::min(hitsPerSecond, 1.0 / f.per) : 1.0 / f.per) : 0.0;
        } else if (f.gain == "time") gains = 1.0 / f.per;
        else if (f.gain == "moving") gains = build.config.var("metres moved per second").value_or(0.0) / f.per;
        // Flame Focus: 15 Pts per Ignite inflicted (the main skill's hits x its Ignite chance).
        else if (f.gain == "ignite") gains = hitsPerSecond * r.igniteChance;
        // "+30 Focus Pts required to trigger the supported skill" (owner, 2026-11-03): what a strike that spends them
        // all spends (Acuteness, Thunder, Flint's Flame Focus); Ice's and Corrosion's spends are their own.
        double cost = f.cost;
        if (f.trigger == "melee hit" || f.trigger == "attack" || f.trigger == "hit")
            cost = std::max(1.0, cost + own.mods.sum(ModType::Base, {"FocusPtsRequired"}, ctx));
        auto rate = [&](double gainSpeed) {
            double strikes = f.pts * gains * gainSpeed / cost;
            if (f.trigger == "melee hit" || f.trigger == "hit") strikes = std::min(strikes, hitsPerSecond);
            else if (f.trigger == "cast") strikes = std::min(strikes, r.castsPerSecond);
            else if (f.trigger == "attack")
                strikes = (mainTags & bit(SkillTag::Attack)) && !(mainTags & bit(SkillTag::Mobility)) ? std::min(strikes, r.castsPerSecond) : 0.0;
            else if (f.trigger == "defeat") strikes = 0.0;
            if (f.minInterval > 0.0) strikes = std::min(strikes, 1.0 / f.minInterval);
            return strikes;
        };
        const double ptsPerSecond = f.pts * gains * speed;
        const double strikes = rate(speed);
        if (strikes <= 0.0) {
            r.breakdown.add("DPS", std::format("{}: no strikes ({:.3g} Focus Pts a second)", f.name, ptsPerSecond));
            continue;
        }
        // The strike's own vars: Pts gained in the last 4 s, Pts one strike spends.
        auto strikeDps = [&](double count, double gained, bool transcendent) {
            BuildState triggered = own;
            triggered.config.vars["triggered casts per second"] = count;
            // Exemption Thunderhell (owner, 2026-11-06): "per recent hit with Thunder Focus", the strikes of the last 4 s, with no cap.
            if (f.name.find("Thunder Focus") != std::string::npos)
                triggered.config.vars.try_emplace("recent hit with thunder focus", count * constants::kRecentlySeconds);
            triggered.config.vars.try_emplace("focus pts gained recently", gained * constants::kRecentlySeconds);
            triggered.config.vars.try_emplace("focus pts consumed", cost);
            triggered.config.flags["transcendence"] = transcendent;
            return calculateMainOnly(triggered);
        };
        SkillDpsResult strike = strikeDps(strikes, ptsPerSecond, false);
        double dps = strike.dps, shown = strikes;
        // Mortal's Reverie (owner, 2026-11-03: its roll sets the Pts): Transcendence lasts D s per N Pts this skill
        // spends, so it is up u = D x spent a second / N of the time, and while up Focus Speed (and the strikes) rise:
        // u = D/N x cost x ((1 - u) S0 + u S1), solved for u. In it each strike has a chance to come again for free:
        // the line's chance plus its share of the Focus Speed bonus. The DPS is the two states' blend.
        double per = 0.0, duration = 0.0, retrigger = 0.0, retriggerShare = 0.0;
        for (const Mod& m : own.mods.mods()) {
            if (!own.mods.applies(m, ctx)) continue;
            if (m.stat == "TranscendencePer" && m.value > 0.0) {
                per = m.value;
                duration = std::stod(m.group);
            } else if (m.stat == "TranscendenceRetrigger") {
                retrigger += m.value / 100.0;
                retriggerShare = std::stod(m.group) / 100.0;
            }
        }
        if (per > 0.0 && duration > 0.0) {
            BuildState inside = own;
            inside.config.flags["transcendence"] = true;
            const EvalContext insideCtx{inside.main.tags, 0, &inside.config, inside.main.name, nullptr};
            const double inc = inside.mods.sum(ModType::Increased, {"FocusSpeed"}, insideCtx);
            double insideSpeed = (1.0 + inc / 100.0) * inside.mods.more({"FocusSpeed"}, insideCtx);
            if (f.gainCap > 0.0) insideSpeed = std::min(insideSpeed, 1.0 + f.gainCap);
            const double s1 = rate(insideSpeed);
            const double k = duration / per * cost;
            const double denominator = 1.0 - k * (s1 - strikes);
            const double uptime = denominator > 0.0 ? std::clamp(k * strikes / denominator, 0.0, 1.0) : 1.0;
            const double again = std::clamp(retrigger + retriggerShare * inc / 100.0, 0.0, 1.0);
            const SkillDpsResult boosted = strikeDps(s1 * (1.0 + again), f.pts * gains * insideSpeed, true);
            dps = (1.0 - uptime) * strike.dps + uptime * boosted.dps;
            shown = (1.0 - uptime) * strikes + uptime * s1 * (1.0 + again);
            r.breakdown.add("DPS", std::format("{}: Transcendence up {:.0f}% ({:g} s per {:g} Pts spent), {:.3g} strikes a "
                                               "second in it ({:.0f}% come again)", f.name, uptime * 100.0, duration, per,
                                               s1 * (1.0 + again), again * 100.0));
        }
        r.focusDps += dps;
        r.dps += dps;
        r.uncappedDps += dps;
        r.breakdown.add("DPS", std::format("{}: {:.3g} Focus Pts a second, {:.3g} strikes a second, {:.4g} per hit, {:.4g} DPS",
                                           f.name, ptsPerSecond, shown, strike.averageHit, dps));
    }
    return r;
}

FullDpsResult calculateFullDps(const GameData& data, const nlohmann::json& build, const SkillDpsResult* mainResult) {
    FullDpsResult out;
    const nlohmann::json skills = build.value("skills", nlohmann::json::object());
    const std::string main = skills.value("main", "");
    if (!main.empty()) {
        SkillDpsResult result = mainResult ? *mainResult : calculateMainSkillDps(loadBuild(data, build));
        out.dps += result.dps;
        out.parts.push_back({main, result.dps, true, std::move(result)});
    }
    // A Spirit Magus sits in a Passive slot and is ticked there (owner, 2026-11-04).
    nlohmann::json ticked = skills.value("active", nlohmann::json::array());
    for (nlohmann::json skill : skills.value("passive", nlohmann::json::array()))
        if (skill.is_object()) {
            skill["passive"] = true;
            ticked.push_back(std::move(skill));
        }
    for (const auto& skill : ticked) {
        if (!skill.is_object() || !skill.value("full_dps", false)) continue;
        const std::string name = skill.value("name", "");
        if (name.empty() || name == main) continue;
        nlohmann::json other = build;
        other["skills"]["main"] = name;
        if (skill.value("passive", false)) other["skills"]["active"].push_back(skill);   // it stays a Passive skill
        // The build's main skill stays the main skill: "Main Skill" lines are not this skill's (owner, 2026-11-01).
        other["skills"]["real_main"] = main;
        SkillDpsResult result = calculateMainSkillDps(loadBuild(data, other));
        out.dps += result.dps;
        out.parts.push_back({name, result.dps, false, std::move(result)});
    }
    return out;
}

} // namespace tob
