#include "tob/SkillDps.h"
#include "tob/GameData.h"
#include "CalcContext.h"
#include "CommandTimeline.h"
#include "NoInline.h"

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

using calc::kMagusLifeRegen;
using calc::kReconjuringHeal;
using calc::SheetRows;
using calc::blendShares;
using calc::calculateMainOnly;
using calc::calculateUncapped;
using calc::magusGrowthAveraged;
using calc::MixPart;
using calc::mixResults;
using calc::LifeLoad;
using calc::LifeSwing;
using calc::lifeCycle;
using calc::lifeSwing;
using calc::scaleDps;

bool isModelledStat(std::string_view stat) {
    if (stat.starts_with("SealedManaCompensationFor:")) return true;   // Defence.cpp, per named skill
    if (stat.starts_with("AuraEffectFor:")) return true;               // ModDB::effectScale, per named aura
    if (stat.starts_with("GearDefenseFor:")) return true;              // LoadContext::gearSlotDefence, per gear slot
    // Blessing sources (Blessings.cpp sourceWorks), and Prophecy of Revelation's spends (blessingStacks).
    if (stat.ends_with("BlessingSourceIgnited") || stat.ends_with("BlessingSourceNumbed") ||
        stat.ends_with("BlessingSourceElementalAilment") || stat.ends_with("BlessingSourceWarcry") || stat.ends_with("BlessingSourceMultistrike"))
        return true;
    if (stat == "BlessingSpendBonus" || stat == "BlessingVeryLucky" || stat == "MultistrikeMaxSpeed" || stat == "FrostSealDuration" ||
        stat == "AttackBlockToSpell")
        return true;
    static const std::set<std::string, std::less<>> kUsed = {
        "MaxMultistrikeProc", "BeamLength", "BeamLengthToArea", "TroopLifeConsume", "ManaCostToLife", "SkillCost", "MinionLuckyOnCrit", "AilmentBaseMore",
        "DemolisherRestoreFixed", "CurseCap", "DefensiveCastEffect", "ReapRemovesAffliction", "ElixirsToMinions", "MinionCritShare",
        "MinionOnlyDealDamage",
        // Youga's Stasis Vault (Projectiles.cpp) and Chains of Enslavement (Chains.cpp).
        "SpacetimeDictator", "RecalledProjectileDamage", "MaxRecallCount", "CentralizationPerRecall", "MaxCentralization",
        "ProjectilePenetrations", "SpacetimeConqueror", "ChainsMaxLinks", "ChainsTransferRatio", "ChainsTransferBonusCap",
        "GovernancePerHit", "MaxGovernance",
        "Damage", "HitDamage", "DamageTaken", "CritRating", "CritDamage", "CritHitDamage", "CritDamageTaken", "CastSpeed", "Speed",
        "Penetration", "ArmorPenetration", "DoubleDamageChance", "ExtraHitChance", "Intelligence", "Strength", "Dexterity", "SkillLevel",
        "ProjectileQuantity", "ProjectileSpeed", "SkillEffectDuration", "ConvertDamage", "CooldownRecoverySpeed", "SealedManaCompensation",
        "AuraEffect", "CurseEffect", "FrostbiteEffect", "FrostbiteRating", "ColdInfiltrationEffect",
        "SpellAggressionEffect", "NightFeatherEffect", "SelvesEffect", "ParalysisEffect", "CrowdControlEffect", "AttackBlock", "SpellBlock", "MaxTangle", "TangleAttach", "FixedFervorRating", "WarcryMinEnemies", "WarcryEffect", "SpellBurstChargeOnCast", "HalveMaxSpellBurst", "CanActivateSpellBurst",
        "IllOmen", "IllOmenEfficiency", "IllOmenMinStacks", "IllOmenPerStack", "IllOmenExtraStackAt",
        "MaxSentryQuantity", "SentryLimit", "StalkerSource", "MaxStalkerStacks", "SpacetimeIllusion", "IllusionUnlimited", "CannotCastMainSkill", "IllusionCastFrequency", "IllusionFrequencyPerRecovery", "IllusionDamageFromCastSpeed", "IllusionDamagePerFrequency", "SpacetimeIllusionLimit", "SpacetimeIllusionDamage", "TwistedSpacetime", "TormentSource", "TurbulenceRecord", "TurbulenceRecordBonus", "Jumps", "LassoBolts", "SentryDemolisherInterval", "SentryUnbroken", "DetonationDamagePerChance", "MultistrikeInitialCount", "MultistrikeMaxCountChance", "MovementSpeedAttackDamageShare", "MovementSpeedMobilitySpeedShare", "MovementSpeedAttackSpeedShare", "MaxDamageToDot", "TriggeredSkillInterval", "MainSkillTriggerInterval", "ColdPulseInterval", "ColdPulseFrostbiteInterval", "ColdPulseFrostbite", "FrostbiteRatingCap", "FrostbiteRatingPerAffliction", "CondensedFrost", "BardSong", "TideEffect", "TideSource", "UnderseaBallad", "BardMinTwice", "ElectrifySource", "MaxElectrify", "FelineFigure", "FelineFigureNumbs", "FelineNumbedDuration", "FelineCharging", "FelineCanCrit", "NumbedOwnStacks", "ShadowNumbChance", "NumbedPerInterval", "HolyDomainSource", "ChargeCalling", "SelfDestructDamage", "FuelWarEvery", "IgnoreModuleCooldown", "MechanicalPartChance", "DesecrationOnBlessing", "SacrificialPawn", "MountainOfSins", "DepravityTrueDamage", "IncarnationLowLife", "EssentialSpeed", "DesperationStacks", "NoGuardSource", "NoGuardEffect", "NoGuardEffectSelf", "MurderousIntentRegen", "MurderousIntentRestoration", "NumbedFromAgility", "NumbedPerFocus", "ConsumesNumbed", "FelineCritNumbed", "CondensedFrostEffect", "InflictWeaken", "InflictSlow", "InflictBlind", "InflictTaunt", "DormantEntanglement", "TangleOnMinions", "LosesFervor", "MinionAilmentBase", "MinionAilmentChance", "EnemyArmor", "DeemEnemyLowLife", "NonFullLifeIsLow", "SpellTangle", "MainStatDamageRatio", "BarrageWaveDamage", "BarrageExtraWaves", "BarrageBaseWaves", "BarrageTotalWaves", "NoBarrageWaveBonus", "DropSpeedFromCastSpeed", "BarrageWavesTogether", "BarrageAllLastWave", "EruptionInterval", "EruptedFireBombs", "EruptionNoCastSpeed", "BlitzInterval", "BlitzDuration", "ShotgunWhileBlitz", "ProjectilesPerMultistrikeCount", "ProjectilesPerMultistrikeCountMax", "MultistrikeBuffDamage", "MultistrikeBuffAttackSpeed", "NoCastingAction", "DebuffsTakeEmpowerEffect", "SkillCooldownSet", "SkillCooldownAdd", "AttackSpeedFixed", "MaxAfflictionDotDamage", "ProjectileQuantityCap", "MagusDoubleCastChance", "MagusTripleCastChance", "MagusCastingCritDamage", "CritRetrigger", "CritDoublesProjectiles", "DoubleDamageDoublesProjectiles", "HaresAgilityStacks", "FinisherMaxMultistrike", "SweepingFuryRing", "MiraculousGain", "WarcryDurationPerEnemy", "LifeConsumedPerCast", "LifeConsumedPerSecond", "ManaConsumedPerCast", "TormentOnReap", "TormentEffect", "BlurRatingPerSecond", "FixedBlurRating", "DoubleMaxWarcryStacks", "ErosionToDeterioration", "FocusSpeedMovementSpeedShare", "MovementSpeed", "SkillBuffMaxStacksBonus", "BaseProjectileQuantity", "SentriesPerCast", "SentryCastFrequency", "CastSpeedToSentryFrequency",
        "AttackSpeedToSentryFrequency", "SentrySpellBurst", "SentryMultistrike", "SentryMultistrikeLockout", "MultistrikeExtraDamage",
        "MaxFocusBlessing", "AddedDamageMin", "AddedDamageMax", "GrantSkill", "InflictFrostbite",
        "InflictColdInfiltration", "InflictDealtInfiltration", "OnlyDealDamage", "SpellHitResistanceCut", "EnemyResistanceIncrease", "IgnoreEnemyResistance", "IgnoreEnemyArmor", "OneMinionPerTroopSkill", "NonMainTroopEmptySlotDamage", "InflictFireInfiltration", "FireInfiltrationEffect", "InflictLightningInfiltration",
        "InflictLightningInfiltrationOnCrit", "LightningInfiltrationEffect", "CannotInflictIgnite",
        "CannotInflictFrostbite", "UnluckyDamage", "InflictFrail", "InflictParalysis", "GainSpellAggression", "GainAttackAggression", "AttackAggressionEffect", "Hasten",
        "NightFeatherSource", "FocusBlessingSource", "LuckyCrit", "UnluckyCrit", "GuaranteedCrit", "NoMainStatDamage", "PhysicalTakenAsLightning", "PhysicalTakenAsFire", "PurgatorySource", "PurgatoryDuration", "PurgatoryCooldown", "PurgatoryCharges", "FrostfireCasts", "FrostfireDuration", "FrostfireCooldown", "FrostfireCooldownRecovery", "FrostfireDurationPct", "FrostfireRadianceSeconds", "EnemyResistanceFixed", "HastenEffect", "LowestAttributeDamage", "Conspire", "JoinedForces", "AttackSpeed",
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
        "AshEvery", "CannotCrit", "Constellation", "GashPerTerraCharge", "ComboPointOnFinisherCrit", "ArenaSource", "RenownSource", "LacerationSource", "LacerationEffectPerTrauma", "MomentumDamage", "ObliterateInterval", "DeteriorationNeedsObliterate", "DeteriorationTicks", "WindfieldDuration", "StormSource", "StormEffectPerUse", "SaintsConversion", "SaintsDamage", "SaintsLevelPerResistance", "ElementalLevelsNoBonus", "Extremity", "MultistrikeGainAs", "MaxAfflictionHitDamage", "ExtraAura", "FervorSource", "FervorEffect", "AgilityBlessingSource", "MaxAgilityBlessing", "BlurSource", "BlurEffect", "KnockbackDistance", "BaseMaxChanneledStacks", "MaxChanneledStacks", "MinChanneledStacks", "DemolisherInterval", "DemolisherRestorationSpeed", "PummelDemolisherDamage", "SteepStrikeChance", "NoSteepStrikeChance", "NoSteepStrike", "SteepStrikeDamage", "SweepSlashDamage", "SteepStrikeDamagePerChance", "MultistrikeIncrementPerSteepChance", "SteepEveryMultistrikes", "SkillArea", "SkillAreaToSteepStrike", "SteepStrikeAttemptOnFrozen", "SolarRing", "ShotgunFalloff", "ShotgunGranted", "ShotgunSubsequent", "WeaponBaseDamage", "HandAddedMin", "HandAddedMax", "HandAttackSpeed", "TerraChargeMax", "TerraChargeSpeed", "TerraChargeBonus", "TerraChargeFromSpellBurst", "TerraDurationFromCritRating", "TerraRecastReap", "CrimsonShadePer", "CrimsonShadeMax", "CrimsonShadeDamage", "DanceStep", "TerraMedium", "CrimsonTide", "TerraCurse", "BarrageWaveInterval", "InflictMark", "InflictMarkOnCrit", "MarkEffect", "ProjectileSpeedToDamage", "ShadowQuantity", "ShadowDamage", "SkillBuffMaxStacks", "OwnProjectileQuantity", "RecourseBonus", "RecourseHits",
        "MirageInterval", "Ferocity", "MobilityShadowTriggers", "ProjectileSpeedDamageShare", "FervorExtraEffect", "SkillBuffReplaced", "ShadowHitAttackSpeed", "BlurRegainAfterLoss", "BlurRefreshInterval", "BlurEndDamage",
        "InflictIntimidated", "IntimidatingEffect", "LuckyDamage", "VeryLuckyDamage", "OffHandMerge", "ReplaceMainSkill", "SupportMainSkill", "HitDamageTaken", "DotDamageTaken", "AilmentDoubleChance", "AilmentDamageOnCrit", "ElementalPenToErosion", "MainHandToSpells", "MainHandCritToSpells", "AilmentDamagePerChance", "BlessingEffect", "WarcryInstant", "AfflictionExtraTaken", "AfflictionInitial", "AfflictionToFireHit", "TriggeredSkill", "MaxCurses", "MysticSpread", "CastSpeedToBurstCharge", "ElixirEffect", "ElixirDuration", "ElixirChargingProgress", "ElixirEffectFromLife", "ScentBottleSlot", "PreparesSkill", "PreparedEffectShare", "PrepareInterval", "MaxDamage", "MinDamage", "GainAs",
        "ComboFinisherAmplification", "ComboPointsPerStarter", "ComboFinisherCharges", "MaxEnergy",
        "EmpowerEffect", "OriginEffect", "MaxCharges", "InflictEnhancedMark", "InflictNumbedOnLightningHit",
        "FocusBlessingSourceTangle", "FocusBlessingSourceSpellBurst",
        // Defences (Defence.cpp), read by "for every 100 Max Mana" style lines.
        "MaxLife", "MaxMana", "MaxEnergyShield", "GearEnergyShield", "LifeToEnergyShield", "SealsLife", "NonMainTerraNoDamage", "MaxMercuryPtsPerMana", "MercuryPtsFromMana", "BaptismAttackSpeed", "CostFreeBelowTenthMana", "SpecialScentBottleSlot", "SquidnovaSource", "SquidnovaEffect", "ElixirChargeRefund", "AttackSpeedToBurstCharge", "GearSealsMana", "GearSealsLife",
        "SealedManaToEnergyShield", "SealedLifeToEnergyShield", "FixedSupportManaMultiplier", "Armor", "Evasion",
        "ArmorNonPhysicalRate", "FireResistance", "ColdResistance", "LightningResistance", "ErosionResistance",
        "MaxFireResistance", "MaxColdResistance", "MaxLightningResistance", "MaxErosionResistance", "BlockRatio",
        "MaxBlockRatio", "IncomingDamage", "IncomingHitDamage", "IncomingDotDamage", "ManaBeforeLife", "TakenConversion",
        "EnergyShieldBypass", "CritDamageMitigation", "AvoidDamage", "NoSpellEvasionPenalty", "SpellEvasion",
        // No DPS effect on their own (owner): the effects they lengthen or widen are counted as always up.
        "CurseDuration", "FervorDuration", "NumbedDuration", "TangleDuration", "AuraArea", "HolyDomainRadius",
        "WarcryCooldownRecoverySpeed", "NumbedEffect", "FrailEffect", "FelineStimulantSource", "MaxFelineStimulant", "PenFromMinElementalResistance", "SpellDamageAlsoAttack", "TrinityMultiplier", "MysticMercurySource", "RealmDrain", "MysticRetain", "RealmManaRestored", "BaptismRecord", "BaptismPts", "BaptismInfiltration", "MysticMercuryEffect", "MysticMercuryActive", "RealmOfMercuryEffect", "PureHeartSource", "MaxPureHeart", "NumbedBase", "InflictNumbedOnCrit",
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
        "EnhancedSkillChance", "MaxSummonableMinions", "MagusEmpoweredDamage", "MagusGrowth", "ReturningProjectiles", "ReturningProjectileDamage", "ReturnChance", "StabInTheBack", "Beams", "MaxSyntheticTroops", "SyntheticTroopsFixed", "HalveSyntheticTroops", "CommandPerSecond", "MaxCommand", "CommandBurst", "TriggerEvery", "TriggerCooldown", "CastSpeedAsTriggerRecovery", "InstructionsOnCrit", "InstructionsPerChannelStack", "InstructionDamage", "RhythmMoveDamage", "MobilityAttackSpeedFalloff", "WrathfulVaultJump", "RumblingThunderCharge", "NoAttackSpeedFalloff", "NoAttackSpeedDamage", "WindWakeSource", "ComboFinisherRepeat", "ComboPointsOnStarterCrit", "ComboPointsAfterStarter1", "TroopsSummonedAtATime", "ModuleCooldownSet", "OverloadOnSummon", "OverloadWindow",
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
        "BombsPerThrow", "MaxBombs", "BombThrowRate", "AttackSpeedToBombSpeed", "BombThrowSpeed", "BombQuantityChance", "BombsAimed", "IcyBladesHitThrustTarget", "SpareBombs",
        // Divineshot's magazine (owner, 2026-11-08; calculateUncapped).
        "ConsumesAmmo", "AutoReload", "MagazineCapacity", "ReloadTime", "ReloadQuantity", "ReloadSpeedFromSpeed", "ReloadSpeedPerProjectileSpeed",
        "ReloadQuantityPerProjectileSpeed", "MagazinePerQuantity", "SpecialAmmoChance", "SpecialAmmoChanceFromSpeed",
        "SpecialAmmoInOrder", "MagicShotChance", "MagicShotDuration", "MagicShotWholeMagazine", "MagicShotExtension",
        "HeatUpGain", "BlankFiring", "VendettaNoCooldown", "VendettaPhantom", "PhantomDamage", "NoDualWieldSpeed", "NoDualWieldBlock", "EnergyShieldFixedZero", "RegainToRestoration", "LifeRegain", "ShieldRegain", "RegainInterval", "LifeRegainInterval", "ShieldRegainInterval", "VendettaExtraTrigger", "VendettaExcessDamage", "IncisiveSource", "IncisiveEffect", "IncisiveDuration", "VendettaArea", "VendettaAreaShare", "OverheatedReload", "HeatUpEffect", "HeatUpStartsMax", "OverheatedNoReload", "BurningRed", "RagePerMeleeUse", "RagePerChannelStack", "BerserkSource", "BerserkDrain", "BurstCooldown", "BerserkRageGain", "BurstRageCost", "BurstCritRage", "BurstCdrFromAttackSpeed", "BurstArea", "RageGained", "BerserkTwiceMaxRage", "BerserkRagePerUse", "SeethingSpirit", "SeethingSpiritAlways", "DisarmedInBerserk", "SeethingSpiritDuration", "BerserkNoDrain", "SpiritCastRage", "DisarmedFor", "SelfDamageCurrentLife", "RagePerDamageTaken", "PassiveLifeRegain", "RagePerLifeConsumed", "NumbedLifeRestore", "AuraBuffPerStack", "AuraBuffMaxStacks", "AuraBuffDuration", "AuraBuffGain",   // Focus skills' Focus Pts (their strikes, calculateMainSkillDps)
    };
    return kUsed.contains(stat);
}

double skillLevelDamageMultiplier(int level) {
    const int to30 = std::clamp(level, 20, 30) - 20;
    const int above30 = std::max(0, level - 30);
    return std::pow(constants::kLevelDamageTo30, to30) * std::pow(constants::kLevelDamageAbove30, above30);
}

// One calculation (CalcContext.h): its steps in order, each in its family's file under mechanics/. A step sees
// every Config write and built-in mod of the steps before it (docs/engine/calc-pipeline.md).
SkillDpsResult calc::CalcContext::run() {
    SkillDpsResult out = runSteps();
    recentRamps(out);   // Context.cpp
    return out;
}

SkillDpsResult calc::CalcContext::runSteps() {
    applyElixirs();   // Elixirs.cpp
    miraculousSkills();   // Blessings.cpp
    unsulliedBlade();   // Rosa.cpp
    situationDefaults();   // Context.cpp
    escapistBombs();   // Escapist.cpp
    // Dance of the Deep: "Non-Main Terra Skill cannot deal damage" (a Terra skill ticked for Full DPS that is not the main one).
    if ((s.tags & bit(SkillTag::Terra)) && !isMain && flagSet("NonMainTerraNoDamage")) {
        r.breakdown.add("DPS", "Dance of the Deep: a Terra skill other than the Main Terra Skill deals no damage");
        return std::move(r);
    }
    varResolver();   // Context.cpp
    regainedRecently();   // Context.cpp
    enemySide();   // Hit.cpp
    sentryCounts();   // Sentries.cpp
    movementAndStacks();   // Context.cpp
    warcry();   // Buffs.cpp
    illOmenRounds();   // IllOmen.cpp
    halveSpellBurst();   // SpellBurst.cpp
    attributes();   // Context.cpp
    damageRolls();   // Hit.cpp
    collectConversions();   // Hit.cpp
    weaponSituation();   // Context.cpp
    tangleCount();   // Tangles.cpp
    blessingSources();   // Blessings.cpp
    characterTiming();   // Context.cpp
    blessingCounts();   // Blessings.cpp
    blessingEffects();   // Blessings.cpp
    fervor();   // Buffs.cpp
    channelling();   // Channelling.cpp
    tides();   // Tides.cpp
    holyDomain();   // HolyDomain.cpp
    blur();   // Buffs.cpp
    playerBuffs();   // Buffs.cpp
    bonusShares();   // BonusShares.cpp
    rhythmMovement();   // BonusShares.cpp
    hasten();   // Buffs.cpp
    angerBurst();   // Anger.cpp
    if (build.vendetta.cooldown > 0.0) vendettaSting();   // Vendetta.cpp
    projectileSpeedShares();   // BonusShares.cpp
    mobilitySkills();   // Speed.cpp
    ferocity();   // Buffs.cpp
    elementalAilments();   // Ailments.cpp
    damageTypesDealt();   // Dirges.cpp
    frostbite();   // Ailments.cpp
    if (cfg.flag("frostbitten")) iceCage();   // Ailments.cpp
    trinityPenetration();   // Hit.cpp
    erosionPenFromElemental();   // Hit.cpp
    saintsPicks();   // Legendaries.cpp
    if (saints) threeSaints();   // Legendaries.cpp
    frail();   // EnemyDebuffs.cpp
    whimsySignal();   // Escapist.cpp
    ignite();   // Ailments.cpp
    infiltrationTypes();   // EnemyDebuffs.cpp
    sagesInsight();   // Legendaries.cpp
    infiltrationEffects();   // EnemyDebuffs.cpp
    stackBuffs();   // Buffs.cpp
    auraBuffStacks();   // Buffs.cpp
    if (flagSet("MysticMercurySource")) mysticMercury();   // Rosa.cpp
    lowestAttributeDirge();   // Dirges.cpp
    mysticSpread();   // Buffs.cpp
    crowdControl();   // EnemyDebuffs.cpp
    chainsOfEnslavement();   // Chains.cpp
    ailmentsOnEnemy();   // Ailments.cpp
    if (ailments.contains("Numbed")) numbed();   // Ailments.cpp
    ailmentTypeCounts();   // Ailments.cpp
    if (r.frostbiteRating > 0.0) condensedFrost();   // EnemyDebuffs.cpp, before First Flake's deemed rating
    if (r.frostbiteRating > 0.0) firstFlake();   // EnemyDebuffs.cpp
    if ((s.tags & (bit(SkillTag::SyntheticTroop) | bit(SkillTag::SpiritMagus))) && !s.minions.skills.empty()) return troopsAndMagi();   // Troops.cpp
    castRate();   // Speed.cpp
    fixedCooldownCasts();   // Speed.cpp
    blessingTriggers();   // Blessings.cpp
    skillBuffStacks();   // Buffs.cpp
    critBuffStates();   // Buffs.cpp
    if ((s.tags & bit(SkillTag::Terra)) && s.terra.chargeMax > 0.0) terra();   // Terra.cpp
    eruptions();   // Terra.cpp
    waveBursts();   // SpellBurst.cpp
    spellSentries();   // Sentries.cpp
    if (isMain && flagSet("SpacetimeIllusion") && (s.tags & bit(SkillTag::Spell)) && !(s.tags & bit(SkillTag::Channeled)) && !sentry) spacetimeIllusion();   // SpacetimeIllusion.cpp
    triggeredCasts();   // Speed.cpp
    skillCosts();   // Context.cpp
    projectileCount();   // Projectiles.cpp
    projectileHits();   // Projectiles.cpp
    castWaves();   // Channelling.cpp
    governance();   // Chains.cpp
    if (s.tags & bit(SkillTag::ShadowStrike)) shadowAttacks();   // ShadowStrike.cpp
    ailmentDefs();   // Ailments.cpp
    burningShot();   // Ailments.cpp
    if (base("AfflictionPerSecond") > 0 || cfg.varOr("affliction", 0.0) > 0.0) afflictionEffect();   // Ailments.cpp
    maxAffliction();   // Ailments.cpp
    trueFlame();   // Ailments.cpp
    if ((s.tags & bit(SkillTag::Attack)) && !build.weapons.empty()) return attackDps();   // Attacks.cpp
    spellBurst();   // SpellBurst.cpp
    if (bursts) squidnovaSource();   // SpellBurst.cpp
    if (bursts) spellBurstTiming();   // SpellBurst.cpp
    if (bursts) squidnovaBuff();   // SpellBurst.cpp
    contingencyMachines();   // Escapist.cpp
    burstCritRating();   // SpellBurst.cpp
    forkingThunder();   // Projectiles.cpp
    castsRecently();   // Projectiles.cpp
    mainHandForSpells();   // Hit.cpp
    spellHit();   // Hit.cpp
    hitPortions();   // Hit.cpp
    spellCrit();   // Hit.cpp
    if (bursts) burstCasts();   // SpellBurst.cpp
    machineHits();   // Escapist.cpp
    channelledParts();   // Channelling.cpp
    if (channelled && (s.tags & bit(SkillTag::Spell))) channelledSpell();   // Channelling.cpp
    spellDps();   // Hit.cpp
    return std::move(r);
}

namespace {

SkillDpsResult calculateOnce(const BuildState& build) {
    return calc::CalcContext(build).run();
}

} // namespace

namespace {

// A hit's roll in its range over its average roll (mean 1), as the Dummy rolls it (Dummy.cpp rollFactor).
double rangeRoll(std::mt19937_64& rng, const SkillDpsResult& r) {
    if (r.hitSpread <= 0.0) return 1.0;
    const double share = std::clamp(r.hitRollShare, 0.01, 0.99);
    double u = static_cast<double>(rng() >> 11) * 0x1.0p-53;
    if (r.hitExtremes) u = u < share ? 1.0 : 0.0;
    else if (share > 0.5) u = std::pow(u, (1.0 - share) / share);
    else if (share < 0.5) u = 1.0 - std::pow(1.0 - u, share / (1.0 - share));
    return (1.0 + r.hitSpread * (2.0 * u - 1.0)) / (1.0 + r.hitSpread * (2.0 * share - 1.0));
}

// A Combo skill's hits frame by frame (owner, 2026-11-23: a Starter and a Finisher, and each Multistrike Count, differ
// far too much for one average size): chains of attacks walk the combo's order as comboAttack does, each attack at
// its stage's average over its own crit, Triple / Double Damage and range rolls. Scaled so the hits add up to the
// skill's hit DPS (the passes the calculation blends, Bull's Rage on and off, keep their share).
// ASSUMED: an attack's hits land in its frame (Soaring's repeat "after a brief delay" too).
void comboFrames(const SkillDpsResult& r, std::vector<double>& frame, std::mt19937_64& rng) {
    using namespace constants;
    const SkillDpsResult::ComboPlan& plan = r.combo;
    auto chance = [&rng]() { return static_cast<double>(rng() >> 11) * 0x1.0p-53; };
    auto rolls = [&](double p) { return p >= 1.0 || (p > 0.0 && chance() < p); };
    const double c = std::clamp(r.critChance, 0.0, 1.0);
    const double critAverage = (1.0 - c) + c * r.critHitRatio;
    const double seconds = static_cast<double>(frame.size()) / kFramesPerSecond;
    double t = 0.0, dealt = 0.0;
    std::size_t step = 0;
    while (t < seconds) {
        int chain = plan.chains.front().first;
        if (plan.chains.size() > 1 && chance() < plan.chains[1].second) chain = plan.chains[1].first;
        for (int k = 0; k < chain && t < seconds; ++k) {
            const SkillDpsResult::ComboStage& st = plan.stages[plan.order[step++ % plan.order.size()]];
            const int count = std::min(k + plan.initialCount, chain - 1);
            const double multiple = st.tripled * 3.0 + (1.0 - st.tripled) * (1.0 + st.doubled * (1.0 + 2.0 * st.quadShare));
            const double at = plan.countMultiplier[static_cast<std::size_t>(std::min<int>(count, static_cast<int>(plan.countMultiplier.size()) - 1))] *
                              (count >= 1 ? st.gained : 1.0);
            const double unit = st.damage * at / st.hits / (critAverage * multiple);   // one non-crit hit
            const auto f = static_cast<std::size_t>(t * kFramesPerSecond);
            for (int j = 0; j < st.hits && f < frame.size(); ++j) {
                double v = unit * rangeRoll(rng, r);
                if (rolls(c)) v *= r.critHitRatio;
                if (rolls(st.tripled)) v *= 3.0;
                else if (rolls(st.doubled)) v *= rolls(st.quadShare) ? 4.0 : 2.0;
                frame[f] += v;
                dealt += v;
            }
            t += st.time * (k == 0 ? 1.0 : st.extraTime);
        }
    }
    const double k = dealt > 0.0 ? (r.hitDps + r.rippleDps) * seconds / dealt : 0.0;
    for (double& v : frame) v *= k;
}

// Average DPS left after capping every 6-frame window at 3T, from 10 minutes of fighting frame by frame.
// ASSUMED (to test, see docs/mechanics/needs-dummy-testing.md):
// - Casts or attacks land evenly spaced; a Spell Burst's casts are spread like the others. Combo skills play their
//   stages in order instead (comboFrames).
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
    const int spread = std::max(1, static_cast<int>(std::lround(cfg.varOr("cast spread frames", 1.0))));
    const double c = std::clamp(r.critChance, 0.0, 1.0), d = std::clamp(r.doubleDamageChance, 0.0, 1.0);
    const double t = r.tripleDamageChance, q = r.quadrupleShare;
    const double perAction = rate > 0.0 ? (r.hitDps + r.rippleDps) / rate : 0.0;
    const double multiple = t * 3.0 + (1.0 - t) * (1.0 + d * (1.0 + 2.0 * q));
    const double unit = perAction / hits / (((1.0 - c) + c * r.critHitRatio) * multiple);   // a non-crit single hit

    std::vector<double> frame(frames, 0.0);
    std::mt19937_64 rng(20261027);
    auto rolls = [&rng](double p) { return p >= 1.0 || (p > 0.0 && static_cast<double>(rng() >> 11) * 0x1.0p-53 < p); };
    const bool combo = !r.combo.stages.empty() && !r.combo.order.empty() && !r.combo.chains.empty();
    if (combo) comboFrames(r, frame, rng);
    for (long i = 0; !combo && rate > 0.0 && unit > 0.0; ++i) {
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
// still compare. Config "damage cap" applies it to the average; "damage cap per window", alone or with it, window by
// window (owner, 2026-11-23: Legolas_V2 takes the window cap without the 15T one).
// Ill Omen's True Damage, like elimination and other life removal, is not capped (owner, 2026-10-30): it is set aside
// and added back after.
SkillDpsResult withDamageCap(SkillDpsResult r, const Config& cfg) {
    r.uncappedDps = r.dps;
    if (!cfg.flag("damage cap") && !cfg.flag("damage cap per window")) return r;
    const double uncapped = std::min((cfg.flag("ill omen") ? r.illOmenDps : 0.0) + (cfg.flag("onset of depravity") ? r.depravityDps : 0.0), r.dps);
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
    mix(r.critChanceUncapped, other.critChanceUncapped);
    if (r.ailments.size() == other.ailments.size())
        for (std::size_t i = 0; i < r.ailments.size(); ++i) mix(r.ailments[i].dps, other.ailments[i].dps);
    if (r.components.size() == other.components.size())
        for (std::size_t i = 0; i < r.components.size(); ++i) mix(r.components[i].dps, other.components[i].dps);
}

// Gemma's Purgatory (Flame of Pleasure; owner, 2026-11-10). It follows you, so the dummy is in it while it is up. It
// lasts its duration after Skill Effect Duration; each charge's cooldown (after Cooldown Recovery Speed) starts when it
// is used, and a new one is cast as soon as the last ends with a charge ready, so with N charges it is up N x duration
// out of every cooldown, at most all the time. Infernal Damnation counts the whole seconds since it was cast, from 0
// again in each one. A pass inside it and one outside (without its Scorch) are blended by its uptime; Config "purgatory
// uptime" (%) sets it. ASSUMED: a charge is used the moment one is ready (its 1 s auto-cast interval left out).
TOB_NOINLINE std::optional<SkillDpsResult> purgatoryBlend(const BuildState& build) {
    const EvalContext character{0, 0, &build.config, "", nullptr};
    const ModDB& db = build.mods;
    if (!db.flag("PurgatorySource", character) || build.config.flags.contains("purgatory done") || !build.config.flag("in purgatory"))
        return std::nullopt;
    const double base = db.sum(ModType::Base, {"PurgatoryDuration"}, character);
    const double cooldownBase = db.sum(ModType::Base, {"PurgatoryCooldown"}, character);
    if (base <= 0.0 || cooldownBase <= 0.0) return std::nullopt;
    const double duration = base * (1.0 + db.sum(ModType::Increased, {"SkillEffectDuration"}, character) / 100.0) *
                            db.more({"SkillEffectDuration"}, character);
    const double cooldown = cooldownBase / ((1.0 + db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, character) / 100.0) *
                                            db.more({"CooldownRecoverySpeed"}, character));
    const double charges = 1.0 + std::max(0.0, std::floor(db.sum(ModType::Base, {"PurgatoryCharges", "MaxCharges"}, character)));
    double uptime = std::min(1.0, charges * duration / cooldown);
    if (const auto set = build.config.var("purgatory uptime")) uptime = std::clamp(*set / 100.0, 0.0, 1.0);
    // The time-weighted whole seconds of one Purgatory: second k counts for min(1, duration - k) of its time.
    double seconds = 0.0;
    for (int k = 1; k < duration; ++k) seconds += k * std::min(1.0, duration - k);
    seconds /= duration;
    BuildState in = build;
    in.config.flags["purgatory done"] = true;
    if (!in.config.var("purgatory seconds")) in.config.vars["purgatory seconds"] = seconds;
    SkillDpsResult r = calculateMainOnly(in);
    if (uptime < 1.0) {
        std::vector<std::string> scorched;   // Banquet of Bliss' curse is on the dummy only inside it
        for (const Mod& m : db.mods())
            if (m.stat == "TriggeredSkill" && std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "in purgatory"; }))
                for (const std::string& c : build.curses)
                    if (normalizeText(c) == normalizeText(m.group)) scorched.push_back(c);
        BuildState out = withoutCurses(in, scorched);
        out.config.flags["in purgatory"] = false;
        if (out.curses.empty()) out.config.flags["cursed"] = false;
        blendResults(r, calculateMainOnly(out), 1.0 - uptime);
    }
    r.breakdown.add("Buffs", std::format("Purgatory: lasts {:.2f} s, {:g} charge(s) of {:.2f} s cooldown, up {:.0f}% of the time; "
                                         "{:.2f} whole seconds on average inside it",
                                         duration, charges, cooldown, uptime * 100.0, seconds));
    return r;
}

// The share of Ice-Fire Radiance left, (1 - tau / falloff) above 0, integrated from tau = a to b s after Rampage ends.
double radianceIntegral(double a, double b, double falloff) {
    if (falloff <= 0.0) return 0.0;
    a = std::clamp(a, 0.0, falloff);
    b = std::clamp(b, 0.0, falloff);
    return (b - a) - (b * b - a * a) / (2.0 * falloff);
}

// Gemma's Frostfire Rampage (Ice-Fire Fusion; owner, 2026-11-10, and the owner's clip of the same day: 13% Cooldown
// Recovery Speed, 18% Skill Effect Duration, Rampage 5.9 s, starts 8.93-9.03 s apart). It lasts its duration after
// Skill Effect Duration; its cooldown (after Cooldown Recovery Speed) starts when it starts; once it ends the N Fire or
// Cold casts are made again, and it starts on the next cast with both done. So a cycle is max(cooldown, duration + N
// casts) plus half a cast on average. Ice-Fire Radiance is full at each end and falls off evenly to 0 (owner: model the
// falloff); its average share goes into the pass outside Rampage, and into the one inside when the gap is shorter than
// the falloff. Config "frostfire rampage uptime" (%) sets the uptime. ASSUMED: the main skill's casts are the Fire and
// Cold casts; "Frostfire Rampage Duration" and "... Cooldown Recovery Speed" add to the general lines; the falloff is
// linear.
// Thea's Incarnation (owner, 2026-11-10): the dummy is deemed at Low Life for 6.5 s (x Skill Effect Duration) once every
// 10 s (/ Cooldown Recovery Speed), counted from the first damage. A pass with the dummy at Low Life and one without are
// blended by that uptime; Config "enemy low life uptime" (%) sets it. A line that always deems it so keeps it on.
TOB_NOINLINE std::optional<SkillDpsResult> incarnationBlend(const BuildState& build) {
    const EvalContext character{0, 0, &build.config, "", nullptr};
    const ModDB& db = build.mods;
    if (build.config.flags.contains("incarnation done") || !build.config.flag("enemy at low life") ||
        db.flag("DeemEnemyLowLife", character))
        return std::nullopt;
    const Mod* source = nullptr;
    for (const Mod& m : db.mods())
        if (m.stat == "IncarnationLowLife" && db.applies(m, character)) source = &m;
    if (!source || source->group.empty()) return std::nullopt;
    const double duration = source->value * (1.0 + db.sum(ModType::Increased, {"SkillEffectDuration"}, character) / 100.0) *
                            db.more({"SkillEffectDuration"}, character);
    const double cooldown = std::stod(source->group) / ((1.0 + db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, character) / 100.0) *
                                                        db.more({"CooldownRecoverySpeed"}, character));
    double uptime = cooldown > 0.0 ? std::min(1.0, duration / cooldown) : 1.0;
    if (const auto set = build.config.var("enemy low life uptime")) uptime = std::clamp(*set / 100.0, 0.0, 1.0);
    BuildState in = build;
    in.config.flags["incarnation done"] = true;
    SkillDpsResult r = calculateMainOnly(in);
    if (uptime < 1.0) {
        BuildState out = in;
        out.config.flags["enemy at low life"] = false;
        out.config.flags["enemy at low life or full life"] = out.config.flag("enemy at full life");
        blendResults(r, calculateMainOnly(out), 1.0 - uptime);
    }
    r.breakdown.add("Buffs", std::format("Incarnation: the enemy at Low Life {:.2f} s of every {:.2f} s, {:.0f}% of the time",
                                         duration, cooldown, uptime * 100.0));
    return r;
}

TOB_NOINLINE std::optional<SkillDpsResult> frostfireBlend(const BuildState& build) {
    const EvalContext character{0, 0, &build.config, "", nullptr};
    const ModDB& db = build.mods;
    const double casts = db.sum(ModType::Base, {"FrostfireCasts"}, character);
    if (casts <= 0.0 || build.config.flags.contains("frostfire done")) return std::nullopt;
    const double base = db.sum(ModType::Base, {"FrostfireDuration"}, character);
    const double cooldownBase = db.sum(ModType::Base, {"FrostfireCooldown"}, character);
    if (base <= 0.0 || cooldownBase <= 0.0) return std::nullopt;
    const double duration = base * std::max(0.0, 1.0 + db.sum(ModType::Increased, {"SkillEffectDuration", "FrostfireDurationPct"}, character) / 100.0) *
                            db.more({"SkillEffectDuration", "FrostfireDurationPct"}, character);
    const double cooldown = cooldownBase / ((1.0 + db.sum(ModType::Increased, {"CooldownRecoverySpeed", "FrostfireCooldownRecovery"}, character) / 100.0) *
                                            db.more({"CooldownRecoverySpeed", "FrostfireCooldownRecovery"}, character));
    double falloff = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "FrostfireRadianceSeconds" && db.applies(m, character)) falloff = std::max(falloff, m.value);
    BuildState in = build;
    in.config.flags["frostfire done"] = true;
    in.config.flags["frostfire rampage"] = true;
    BuildState out = in;
    out.config.flags["frostfire rampage"] = false;
    const auto setRadiance = in.config.var("frostfire radiance");
    // The Dummy steps Rampage itself ("frostfire rampage up", 1 or 0).
    if (const auto up = build.config.var("frostfire rampage up")) {
        BuildState& pass = *up >= 0.5 ? in : out;
        if (!setRadiance) pass.config.vars["frostfire radiance"] = 0.0;
        return calculateMainOnly(pass);
    }
    if (!setRadiance) in.config.vars["frostfire radiance"] = 0.0;
    SkillDpsResult r = calculateMainOnly(in);
    const double perCast = r.castsPerSecond > 0.0 ? 1.0 / r.castsPerSecond : 0.0;
    const double cycle = std::max({cooldown, duration + casts * perCast, 1e-6}) + 0.5 * perCast;
    double uptime = std::min(1.0, duration / cycle);
    if (const auto set = build.config.var("frostfire rampage uptime")) uptime = std::clamp(*set / 100.0, 0.0, 1.0);
    const double gap = std::max(0.0, cycle - duration);
    const double radianceIn = duration > 0.0 ? radianceIntegral(gap, gap + duration, falloff) / duration : 0.0;
    const double radianceOut = gap > 0.0 ? radianceIntegral(0.0, gap, falloff) / gap : 0.0;
    const double inPlain = r.dps;
    if (!setRadiance && radianceIn > 0.0) {
        in.config.vars["frostfire radiance"] = radianceIn * 100.0;
        r = calculateMainOnly(in);
    }
    if (uptime < 1.0) {
        if (!setRadiance) out.config.vars["frostfire radiance"] = radianceOut * 100.0;
        blendResults(r, calculateMainOnly(out), 1.0 - uptime);
    }
    r.breakdown.add("Buffs", std::format("Frostfire Rampage: lasts {:.2f} s, cooldown {:.2f} s, {:g} casts to build up, a cycle of {:.2f} s, "
                                         "up {:.0f}% of the time", duration, cooldown, casts, cycle, uptime * 100.0));
    if (falloff > 0.0)
        r.breakdown.add("Buffs", std::format("Ice-Fire Radiance: falls off over {:g} s; {:.0f}% of it on average outside Rampage, {:.0f}% inside",
                                             falloff, radianceOut * 100.0, radianceIn * 100.0));
    // The Dummy's Buff Timeline: Rampage on for its duration every cycle, Radiance falling off after each end. The Dummy
    // scales the two rows apart (their ratios multiply), so Radiance's held share is its average weighted by the DPS
    // without it in and out of Rampage: the rows then multiply back to this DPS.
    if (!build.config.var("frostfire rampage uptime") && uptime < 1.0) {
        r.chanceStates.push_back({"frostfire rampage up", "Frostfire Rampage", "Buffs", "frostfire", uptime, 0.0, 1.0 / cycle, 1.0, 1.0, duration, 0.0, true, ""});
        if (falloff > 0.0 && !setRadiance) {
            BuildState outPlain = out;
            outPlain.config.vars["frostfire radiance"] = 0.0;
            const double wIn = uptime * inPlain, wOut = (1.0 - uptime) * calculateMainOnly(outPlain).dps;
            const double held = wIn + wOut > 0.0 ? (wIn * radianceIn + wOut * radianceOut) / (wIn + wOut) : 0.0;
            r.chanceStates.push_back({"frostfire radiance", "Ice-Fire Radiance", "Buffs", "frostfire", held * 100.0, 100.0, 1.0 / cycle, 1.0, 1.0,
                                      duration, falloff, false, "frostfire"});
        }
    }
    return r;
}

constexpr const char* kMediumEventsVar = "medium events per second: ";

// Event Activation Media (owner, 2026-11-22): what they cast is renewed every max(the time between their events, its
// cooldown); with no events it is never cast. With Full DPS every part's events count. Multistrike fires on each attack chain that reaches its max Multistrike
// Count (each chain's last attack: chains a second; none without Multistrike), Spell Burst on each Spell Burst, Demolisher
// on each Demolisher Charge gained, Resonance each time the skill on Resonance Activation is used (the main skill's casts,
// or a buff's casts on its cycle). ASSUMED: Full DPS parts each fire them all fight long, as their DPS adds. Other Media fire on their
// cooldown (Elite and Boss on the dummy, Start / Root, Life / Energy Shield / Severe Injury: owner, 2026-11-22).
std::optional<double> mediumEvents(const std::string& medium, const SkillDpsResult& r, const BuildState& build) {
    // Full DPS pools the parts' events (calculateFullDps): every skill you use fires them.
    if (const auto pooled = build.config.var(std::string(kMediumEventsVar) + medium)) return *pooled;
    if (medium == "Activation Medium: Multistrike")
        return r.multistrikeAttacks > 1.0 && r.multistrikeAttacks > 0.0 ? r.castsPerSecond / r.multistrikeAttacks : 0.0;
    if (medium == "Activation Medium: Spell Burst") return r.spellBurstsPerSecond;
    if (medium == "Activation Medium: Demolisher") return r.demolisherEvery > 0.0 ? 1.0 / r.demolisherEvery : 0.0;
    if (medium == "Activation Medium: Resonance") {
        constexpr const char* kActivation = "Activation Medium: Resonance Activation";
        // ASSUMED: with neither (Selves of All Realms, whose casts are not modelled) it fires on its cooldown.
        bool known = build.main.medium == kActivation;
        double uses = known ? r.castsPerSecond : 0.0;
        for (const BuildState::BuffUptime& u : build.buffUptimes)
            if (u.medium == kActivation && u.cooldown > 0.0) {
                uses += 1.0 / u.cooldown;
                known = true;
            }
        return known ? std::optional<double>(uses) : std::nullopt;
    }
    return std::nullopt;
}

// Empower buffs and Warcries on an event Medium: their lines were loaded at the uptime of their cooldown; when the
// events come further apart, the lines are scaled down to duration / time between events and the pass is run again.
// Config "<skill> uptime" sets the uptime (read at load).
TOB_NOINLINE std::optional<SkillDpsResult> mediumEventBuffs(const BuildState& build) {
    constexpr const char* kDone = "medium event buffs";
    if (build.config.flags.contains(kDone)) return std::nullopt;
    const bool any = std::ranges::any_of(build.buffUptimes, [&](const BuildState::BuffUptime& u) {
        return !u.medium.empty() && !build.config.var(normalizeText(u.name) + " uptime") &&
               mediumEvents(u.medium, SkillDpsResult{}, build).has_value();
    });
    if (!any) return std::nullopt;
    BuildState on = build;
    on.config.flags[kDone] = true;
    SkillDpsResult r = calculateMainOnly(on);
    bool changed = false;
    std::vector<std::string> notes;
    for (BuildState::BuffUptime& u : on.buffUptimes) {
        if (u.medium.empty() || build.config.var(normalizeText(u.name) + " uptime")) continue;
        const std::optional<double> events = mediumEvents(u.medium, r, on);
        if (!events) continue;
        const double gap = *events > 0.0 ? 1.0 / *events : std::numeric_limits<double>::infinity();
        notes.push_back(std::format("{}: {}, {:.2f} events/s, renewed every {:.2f} s", u.name, u.medium, *events,
                                    std::max(gap, u.cooldown)));
        r.mediumEventRates[u.medium] = *events;
        if (gap <= u.cooldown) continue;
        r.mediumEventsShort = true;
        const double uptime = std::isfinite(gap) && u.duration > 0.0 ? std::min(1.0, u.duration / gap) : 0.0;
        if (uptime >= u.uptime - 1e-12 || u.uptime <= 0.0) continue;
        const double scale = uptime / u.uptime;
        for (Mod& m : on.mods.mutableMods())
            if (m.source == "Empower: " + u.name || m.source == "Warcry: " + u.name) m.value *= scale;
        u.uptime = uptime;
        u.cooldown = std::isfinite(gap) ? gap : 0.0;
        changed = true;
    }
    if (changed) {
        const std::map<std::string, double> rates = std::move(r.mediumEventRates);
        r = calculateMainOnly(on);
        for (const auto& [medium, rate] : rates) r.mediumEventRates[medium] = rate;
        r.mediumEventsShort = true;
    }
    for (const std::string& note : notes) r.breakdown.add("Buffs", note);
    return r;
}

// Curse uptime (owner, 2026-11-22): a curse lasts its card duration after Skill Effect Duration and Curse Duration and is
// renewed every
// - Preparation: max(its "Prepares ... every N s", its cooldown after Cooldown Recovery Speed) (owner's runs, 2026-10-30:
//   Biting Cold dropped off with less Duration; ASSUMED: Preparation waits for the cooldown);
// - an Activation Medium: max(the Medium's "every N s", if any, that cooldown), as a Medium's Empower buff is;
// - a gear or talent line's trigger: max(the line's own cooldown, the time between the main skill's hits);
// - cast by hand: its cooldown (owner, 2026-11-22), with its cast animation in the Dummy as a hand-cast buff's.
// A shorter duration leaves the enemy uncursed in between: the passes with and without the curse are blended by its
// uptime. Config "<curse> curse up" sets the uptime (the Dummy's timeline: 1 or 0).
TOB_NOINLINE std::optional<SkillDpsResult> curseUptime(const BuildState& build) {
    using By = BuildState::CurseTiming::By;
    for (const BuildState::CurseTiming& t : build.curseTimings) {
        const std::string done = "curse uptime: " + t.name;
        if (build.config.flags.contains(done) || std::ranges::find(build.curses, t.name) == build.curses.end()) continue;
        const EvalContext curseCtx{t.tags, 0, &build.config, t.name, nullptr};
        const double prepare = build.mods.sum(ModType::Base, {"PrepareInterval"}, curseCtx);
        const By by = prepare > 0.0 ? By::Medium : t.by;
        if (t.duration <= 0.0) continue;
        const double cooldown = t.cooldown / ((1.0 + build.mods.sum(ModType::Increased, {"CooldownRecoverySpeed"}, curseCtx) / 100.0) *
                                              build.mods.more({"CooldownRecoverySpeed"}, curseCtx));
        const double lasts = t.duration *
                             (1.0 + build.mods.sum(ModType::Increased, {"SkillEffectDuration", "CurseDuration"}, curseCtx) / 100.0) *
                             build.mods.more({"SkillEffectDuration", "CurseDuration"}, curseCtx);
        BuildState on = build;
        on.config.flags[done] = true;
        SkillDpsResult r = calculateMainOnly(on);
        double renewed = 0.0;
        std::string how;
        if (prepare > 0.0) {
            renewed = std::max(prepare, cooldown);
            how = std::format("Preparation {:g} s, cooldown {:.2f} s", prepare, cooldown);
        } else if (by == By::Medium) {
            const double every = build.mods.sum(ModType::Base, {"TriggerEvery"}, curseCtx);
            renewed = std::max(every, cooldown);
            how = every > 0.0 ? std::format("Activation Medium every {:g} s, cooldown {:.2f} s", every, cooldown)
                              : std::format("Activation Medium, cooldown {:.2f} s", cooldown);
            if (const std::optional<double> events = mediumEvents(t.medium, r, build)) {
                r.mediumEventRates[t.medium] = *events;
                if (*events <= 0.0 || 1.0 / *events > renewed) r.mediumEventsShort = true;
                renewed = *events > 0.0 ? std::max(renewed, 1.0 / *events) : std::numeric_limits<double>::infinity();
                how = std::format("{}, {:.2f} events/s, cooldown {:.2f} s", t.medium, *events, cooldown);
            }
        } else if (by == By::Hand) {
            renewed = cooldown;
            // A trait that prepares the installed Curses (Pungent Stimulant Salt) casts it, not you, as it does Empower
            // Skills (ASSUMED: on the cooldown, like those).
            const bool prepared = std::ranges::any_of(build.mods.mods(), [](const Mod& m) { return m.stat == "PreparesSkill" && m.value > 0.0; });
            how = std::format("{}, cooldown {:.2f} s", prepared ? "prepared by Pungent Stimulant Salt" : "cast by hand", cooldown);
            // Its cast animation pauses the main skill in the Dummy (ASSUMED: the card's Cast Speed with yours, as a spell's).
            double castSeconds = 0.0;
            if (t.cardCastSpeed > 0.0) {
                const double speed = t.cardCastSpeed * (1.0 + build.mods.sum(ModType::Increased, {"CastSpeed"}, curseCtx) / 100.0) *
                                     build.mods.more({"CastSpeed"}, curseCtx);
                if (speed > 0.0) castSeconds = 1.0 / speed;
            }
            if (!prepared && cooldown > 0.0) r.handCasts.push_back({t.name, cooldown, castSeconds});
        } else {
            const double hits = r.castsPerSecond * r.hitsPerCast * r.tangles;
            renewed = std::max(t.triggerCooldown, hits > 0.0 ? 1.0 / hits : 0.0);
            how = std::format("triggered, cooldown {:g} s, {:.2f} hits/s", t.triggerCooldown, hits);
        }
        const std::string upVar = normalizeText(t.name) + " curse up";
        const auto set = build.config.var(upVar);
        const double uptime = set ? std::clamp(*set, 0.0, 1.0) : renewed > 0.0 ? std::min(1.0, lasts / renewed) : 1.0;
        if (uptime < 1.0) {
            BuildState off = withoutCurses(on, {t.name});
            if (off.curses.empty()) off.config.flags["cursed"] = false;
            blendResults(r, calculateMainOnly(off), 1.0 - uptime);
        }
        r.breakdown.add("Buffs", std::format("{}: lasts {:.2f} s, renewed every {:.2f} s ({}), up {:.0f}% of the time", t.name, lasts,
                                             renewed, how, uptime * 100.0));
        // The Dummy's Debuff Timeline (owner, 2026-11-09, ruling 4): on from each cast for its duration, off until the
        // next. ASSUMED: the first cast is at the first hit.
        if (!set && uptime < 1.0 && std::isfinite(renewed))
            r.chanceStates.push_back({upVar, t.name, "Enemy debuffs", "", uptime, 0.0, 1.0 / renewed, 1.0, 1.0, lasts, 0.0, true, ""});
        return r;
    }
    return std::nullopt;
}

} // namespace

SkillDpsResult calc::calculateMainOnly(const BuildState& build) {
    if (auto events = mediumEventBuffs(build)) return std::move(*events);
    if (auto frostfire = frostfireBlend(build)) return std::move(*frostfire);
    if (auto purgatory = purgatoryBlend(build)) return std::move(*purgatory);
    if (auto incarnation = incarnationBlend(build)) return std::move(*incarnation);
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
    if (auto cursed = curseUptime(build)) return std::move(*cursed);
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

namespace calc {   // shared with the family files (CalcContext.h)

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
        numbOnCrit = numbOnCrit || m.stat == "InflictNumbedOnCrit" || m.stat == "ShadowNumbChance" ||
                     (m.stat == "NumbedOwnStacks" && m.group.starts_with("true body|")) ||   // True Body lands on uses
                     m.stat == "NumbedFromAgility" || m.stat.ends_with("BlessingSourceNonCrit") ||
                     m.stat == "BlessingCastBonus" || m.stat == "BlessingPeriodicConsume" || m.stat == "GodsBoon" ||
                     m.stat == "BlessingConsumePerCast" || m.stat == "BlessingVeryLucky" || m.stat == "MultistrikeMaxSpeed" ||
                     // Prophecy of Revelation's sources: on an ailing enemy, Regain, Mana spent, Warcries, chains.
                     (m.stat.find("BlessingSource") != std::string::npos && !m.group.empty()) ||
                     m.stat == "BanquetLoss" || m.stat == "MysticMercurySource" ||   // Rosa's Mercury cycle counts attacks
                     (m.per && m.per->var == "hits recently") || m.stat == "LifeConsumedPerCast" || m.stat == "ManaCostToLife" ||
                     (m.per && m.per->var == "mana consumed recently") ||
                     m.stat == "StabInTheBack" ||   // its share of casts with Blur needs casts per second
                     m.stat == "AuraBuffGain" ||   // Cruelty's stacks come from uses a second
                     (m.per && m.per->var == "double damage hits recently") ||
                     (m.per && m.per->var == "casts per second") ||
                     m.stat == "CritRetrigger" || m.stat == "CritDoublesProjectiles" ||   // the first pass's crit chance (J7)   // stacks gained a use (Relentless, owner 2026-12-04)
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
    // The next pass takes this one's rates. Rosa's Mercury cycle runs on the attack rate, which the cycle itself changes
    // (Realm's Attack Speed): it repeats until the rate settles (within 0.5%, at most 4 passes; GRosa2_Mana 2026-12-04).
    auto primed = [&](const SkillDpsResult& prev) {
        BuildState again = build;
        for (const AilmentDps& a : prev.ailments)
            if (!build.config.var(a.name + " stacks")) again.config.vars[a.name + " stacks"] = a.stacks;
        const double hits = prev.castsPerSecond * prev.hitsPerCast;
        again.config.vars["crit chance"] = prev.critChance;
        again.config.vars["hits per second"] = hits;
        again.config.vars["crit rolls per second"] = critRollsPerSecond(prev);
        again.config.vars["casts per second"] = prev.castsPerSecond;
        again.config.vars.try_emplace("mana consumed per second", prev.manaConsumedPerSecond);
        for (const std::string& a : prev.enemyAilments) {   // Blessing sources on an Ignited / Numbed / Frostbitten enemy
            const std::string flag = a == "Ignite" ? "ignited" : a == "Numbed" ? "numbed" : a == "Frostbite" ? "frostbitten" : "";
            if (!flag.empty()) again.config.flags["first pass " + flag] = true;
        }
        again.config.vars.try_emplace("shadow hits per second", prev.shadowHitsPerSecond);   // Thunder Spike: Numb
        // Double Damage hits of the last 4 s, and Deterioration stacks inflicted over "Lasts for N s" (owner, 2026-11-03).
        again.config.vars.try_emplace("double damage hits recently", hits * prev.doubleDamageChance * constants::kRecentlySeconds);
        for (const Mod& m : build.mods.mods())
            for (const Condition& c : m.conditions)
                if (c.var.starts_with("deterioration stacks in ") && !build.config.var(c.var))
                    again.config.vars[c.var] = prev.deteriorationStacksPerSecond * std::stod(c.var.substr(24));
        return again;
    };
    SkillDpsResult first = r;
    SkillDpsResult second = calculateOnce(primed(first));
    const bool mercury = std::ranges::any_of(build.mods.mods(), [](const Mod& m) { return m.stat == "MysticMercurySource"; });
    for (int pass = 0; mercury && pass < 2 && second.castsPerSecond > 0.0 &&
                       std::abs(second.castsPerSecond - first.castsPerSecond) > 0.005 * second.castsPerSecond;
         ++pass) {
        first = second;
        second = calculateOnce(primed(first));
    }
    const double hits = first.castsPerSecond * first.hitsPerCast;
    for (double secs : critBuffs)
        second.breakdown.add("Buffs", std::format("On Critical Strike for {:g} s: a crit lands within it {:.0f}% of the time "
                                                  "({:.1f}% crit, {:.2f} hits/s)", secs,
                                                  (1.0 - std::pow(1.0 - first.critChance, hits * secs)) * 100.0,
                                                  first.critChance * 100.0, hits));
    return second;
}

// Every DPS figure and rate times share (the time spent firing).
void scaleDps(SkillDpsResult& r, double share) {
    for (double* v : {&r.dps, &r.uncappedDps, &r.hitDps, &r.reapingDps, &r.explosionDps, &r.rippleDps, &r.deteriorationDps,
                      &r.baptismDps, &r.turbulenceDps, &r.illOmenDps, &r.depravityDps, &r.castsPerSecond, &r.actionsPerSecond,
                      &r.spellBurstsPerSecond, &r.deteriorationStacksPerSecond})
        *v *= share;
    for (AilmentDps& a : r.ailments) a.dps *= share;
    for (ComponentDps& c : r.components) c.dps *= share;
}

SkillDpsResult mixResults(const std::vector<MixPart>& parts) {
    SkillDpsResult out = *parts.front().result;
    double* dpsFields[] = {&out.dps, &out.uncappedDps, &out.hitDps, &out.reapingDps, &out.explosionDps, &out.rippleDps,
                           &out.deteriorationDps, &out.baptismDps, &out.turbulenceDps, &out.illOmenDps, &out.depravityDps, &out.averageHit};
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
                                  r.deteriorationDps, r.baptismDps, r.turbulenceDps, r.illOmenDps, r.depravityDps, r.averageHit};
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

} // namespace calc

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
SkillDpsResult calc::calculateWithCastShares(const BuildState& build) {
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
    const Mod* momentum = isMain ? first("MomentumDamage") : nullptr;
    const Mod* windfield = (tags & kStormTags) == kStormTags && build.mods.flag("StormSource", ctx) ? first("WindfieldDuration") : nullptr;
    const Mod* obliterate = isMain && !(tags & kNotObliterated) ? first("ObliterateInterval") : nullptr;
    const Mod* ash = (tags & bit(SkillTag::Fire)) ? first("AshEvery") : nullptr;
    if (!momentum && !windfield && !obliterate && !ash) return calculateMainOnly(build);

    const double casts = calculateMainOnly(build).castsPerSecond;
    auto oneCastEvery = [casts](double interval) { return casts * interval > 1.0 ? 1.0 / (casts * interval) : 1.0; };
    BuildState state = build;
    std::string notes;
    // Every "+X% for the next Main Skill every N s" (Momentum, Ronin): one use per interval gets it.
    if (momentum)
        for (const Mod& each : build.mods.mods()) {
            if (each.stat != "MomentumDamage" || !build.mods.applies(each, ctx)) continue;
            const double share = oneCastEvery(std::stod(each.group));
            Mod m;
            m.stat = "HitDamage";
            m.type = ModType::Additional;
            m.value = each.value * share;
            m.requiredTags = each.requiredTags;
            m.source = each.source + " (next Main Skill)";
            state.mods.add(std::move(m));
            notes += std::format("{} on {:.0f}% of {:.2f} casts a second. ", each.source, share * 100.0, casts);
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
        const double metres = std::clamp(build.config.varOr("metres from the dummy", kProximity), 0.0, kStormDistance);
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

namespace calc {   // shared with the family files (CalcContext.h)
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

} // namespace calc

static SkillDpsResult mainSkillDpsOnce(const BuildState& build);

// Seething Silhouette's Life (owner, 2026-11-09, rulings 9, 15-17): Life swings under self-damage and Life costs, and
// Regain gives it back (LifeSwing.cpp). Run when something takes Life (self-damage, "Consumes X% of current Life") or a
// line reads it (Hysteria's Rage, "per 1% Missing Life", "per X Life consumed recently", a Life consumed threshold).
static bool swingsLife(const ModDB& db) {
    auto readsLife = [](const std::string& var) {
        return var == "missing life" || var == "life lost" || var == "life consumed recently" || var == "life points consumed recently";
    };
    return std::ranges::any_of(db.mods(), [&](const Mod& m) {
        return m.stat == "SelfDamageCurrentLife" || m.stat == "RagePerDamageTaken" || m.stat == "RagePerLifeConsumed" ||
               m.stat == "LifeConsumedPerCast" || m.stat == "LifeConsumedPerSecond" || (m.per && readsLife(m.per->var)) ||
               std::ranges::any_of(m.conditions, [&](const Condition& c) { return !c.var.empty() && readsLife(c.var); });
    });
}

// "When inflicting Numbed, restores X% Missing Life ... Interval: Y s" (owner, 2026-12-04): a restore at each hit that
// inflicts Numbed, at most once an interval. ASSUMED: every hit of a pass that leaves the dummy Numbed inflicts it, and
// the Seething Spirit's hits count as yours (as for Regain).
static void numbedRestore(LifeLoad& load, const ModDB& db, const EvalContext& ctx, const SkillDpsResult& pass, double hitsPerSecond) {
    load.restoreShare = load.restoreEvery = 0.0;
    if (hitsPerSecond <= 0.0 || std::ranges::find(pass.enemyAilments, "Numbed") == pass.enemyAilments.end()) return;
    double interval = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "NumbedLifeRestore" && !m.group.empty() && db.applies(m, ctx)) {
            load.restoreShare += m.value;
            interval = std::max(interval, std::stod(m.group));
        }
    if (load.restoreShare > 0.0) load.restoreEvery = std::max(interval, 1.0 / hitsPerSecond);
}

// One part of the cycle's load: its self-damage, the skill's Life costs at `casts` uses a second, Regain (your hits, or
// Split Form's passive Regain) and restores on inflicting Numbed.
static LifeLoad berserkLifeLoad(const BuildState& build, const SkillDpsResult& pass, const EvalContext& ctx, double casts, bool hits) {
    const ModDB& db = build.mods;
    LifeLoad load;
    for (const Mod& m : db.mods())
        if (m.stat == "SelfDamageCurrentLife" && db.applies(m, ctx) && !m.group.empty()) {
            load.selfDamageShare += m.value;
            load.selfDamageInterval = std::stod(m.group);
        }
    load.casts = casts;
    load.perCastFlat = pass.lifeCostPerCast;
    load.perCastShare = pass.lifeConsumedPerCast;
    load.perSecondShare = pass.lifeConsumedPerSecond;
    load.regains = hits || db.flag("PassiveLifeRegain", ctx);
    numbedRestore(load, db, ctx, pass, hits ? casts * std::max(1.0, pass.hitsPerCast) : 0.0);
    return load;
}

// Hysteria: Rage for each share of Max Life + Max Energy Shield taken as damage (any self-damage, ruling 9) and for each
// share of Max Life consumed (Life costs, ruling 15). Rage a second, before "Rage gained" bonuses.
static double lifeRage(const BuildState& build, const Defences& d, const LifeSwing& life, const EvalContext& ctx) {
    const ModDB& db = build.mods;
    const double pool = std::max(0.0, d.maxLife) + std::max(0.0, d.maxEnergyShield);
    double rage = 0.0;
    for (const Mod& m : db.mods()) {
        if ((m.stat != "RagePerDamageTaken" && m.stat != "RagePerLifeConsumed") || m.group.empty() || !db.applies(m, ctx)) continue;
        const double share = std::stod(m.group) / 100.0;
        if (share <= 0.0) continue;
        if (m.stat == "RagePerDamageTaken" && pool > 0.0) rage += m.value * life.selfDamagePerSecond / (share * pool);
        else if (m.stat == "RagePerLifeConsumed" && d.maxLife > 0.0) rage += m.value * life.consumedPerSecond / (share * d.maxLife);
    }
    return rage;
}

// Rehan's Berserk (Anger: owner, 2026-11-09, docs/review/anger-questions.md 8-13; Seething Silhouette: owner, 2026-11-09,
// seething-silhouette-questions.md 1-3). Rage (Max Rage 100, tlidb) climbs for each use of a Melee Attack skill while not
// Berserk (Anger: 5 for each channelled stack; Seething Silhouette's 10 a use counts channelled skills too), with "Rage
// gained" bonuses; the dummy does not hit you, so taking damage gives none. At Max Rage you are Berserk: every per-Rage
// line reads twice Max Rage the whole time, and (Anger) attacks trigger Burst on hit (no more often than its cooldown).
// Berserk drains its Rage a second (Seething Silhouette: and the Rage each Melee Attack use costs) until it runs out
// (Righteous Fury: gains 40 a second instead, and each Burst costs 4; Frenzy Furious: 3 Rage for each Burst crit, once
// per 0.03 s at most), so it lasts Max Rage / the net drain, for ever when there is none. The time blends the build-up
// (per-Rage lines at Max Rage / 2) and Berserk, by their shares; Config "always berserk" counts Berserk alone. Rage, its
// uses and their cost come from one skill, the Melee Attack gaining the most Rage a second. ASSUMED: a channelled skill's
// stacks come at its casts a second; the other skills ticked for Full DPS read their Rage from Config.
//
// Each part's Life (the Life swing) is known only after its passes, but lines reading it can change those passes' speed
// (Warrior's "0.3% Attack Speed for every 1% of Life lost"): a first round finds the Life, each part settled on its own;
// the next runs every pass with it, the Life now one swing across the cycle's two parts at the last round's lengths
// (lifeCycle), and rounds go on while those lengths move.
namespace {
struct CycleLife {
    LifeSwing building, berserk;
    bool known = false;
    double maxLife = 0.0;
    LifeLoad berserkLoad;               // the last round's Berserk load
    double buildUp = 0.0, duration = 0.0;   // the last round's part lengths (0: none, each part settles on its own)
};
} // namespace

static SkillDpsResult berserkCycle(const BuildState& build, CycleLife& life);

// "Lost Life recently" from the Life swing (owner, 2026-11-09: Ritual of Offering's self-damage keeps Warrior's "+8%
// additional damage if you have lost Life recently" up; the dummy run standing still read 187.4K, the app 185.5K with it,
// 171.8K without): on in a part of the cycle that loses Life (self-damage or Life costs), and in the other part too when
// that one lasts no longer than "recently". The Config's own setting wins.
static void lostLifeRecently(Config& cfg, const Config& own, const LifeSwing& part, const LifeSwing& other, double partSeconds) {
    constexpr const char* kFlag = "lost life recently";
    if (own.flags.contains(kFlag)) return;
    auto loses = [](const LifeSwing& l) { return l.selfDamagePerSecond + l.consumedPerSecond > 0.0; };
    cfg.flags[kFlag] = loses(part) || (loses(other) && partSeconds > 0.0 && partSeconds <= constants::kRecentlySeconds);
}

// Low Life and Full Life from the Life swing (owner, 2026-11-09): each part of the cycle is at Low Life (under 35% of Max
// Life; any loss with "Non-Full Life state will be considered as Low Life") or Full Life (95% or more) when its Life is
// there at least half its time. ASSUMED: the switch goes by the larger share, not a blend of both states. The Config's
// own setting wins.
static void lifeStates(Config& cfg, const BuildState& build, const LifeSwing& part) {
    const EvalContext character{0, 0, &build.config, "", nullptr};
    if (!build.fullLifeSet) cfg.flags["full life"] = part.fullShare >= 0.5;
    if (!build.lowLifeSet)
        cfg.flags["low life"] = part.lowShare >= 0.5 || (part.fullShare < 0.5 && build.mods.flag("NonFullLifeIsLow", character));
}

// The Life consumed "recently" (the last 4 s) in a part of the cycle (owner, 2026-11-09): the cycle's parts are shorter
// than that, so at each moment the window reaches back through this part and the ones before it. Averaged over the part,
// `rate` (a second) for `seconds`, then the other part at `otherRate` for `otherSeconds`, over and over. A part with no
// length known (no cycle, or Berserk for ever) counts its own rate alone.
static double recentAcrossCycle(double rate, double seconds, double otherRate, double otherSeconds) {
    const double window = constants::kRecentlySeconds;
    if (seconds <= 0.0 || otherSeconds <= 0.0) return rate * window;
    constexpr int kSamples = 64;
    double sum = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        double left = window;
        const double now = std::min(left, (i + 0.5) / kSamples * seconds);
        double amount = now * rate;
        left -= now;
        for (bool other = true; left > 0.0; other = !other) {
            const double take = std::min(left, other ? otherSeconds : seconds);
            amount += take * (other ? otherRate : rate);
            left -= take;
        }
        sum += amount;
    }
    return sum / kSamples;
}

// The Seething Spirit casting a combo skill has no combo of its own: each of its attacks takes the next stage of yours, as
// each of yours does (owner's clip, 2026-12-04, Rehan2 Spectral Slash: after your one attack it does the next stage). Both
// attack at their own rates, so the stages fall to whoever attacks next; the Spirit takes some of your Finishers, and they
// lose what only your hits have (Fury's Onslaught's "+X% additional damage dealt by the player"). Each one's own combo
// plan (a stage's damage and time, its Multistrike chains) is played on one shared sequence over a long fight, both from
// its start, and again with a sequence each; each one's combo damage scales by the two's ratio. ASSUMED: Multistrike
// chains are drawn evenly from their chances (a golden-ratio sequence), you attack first, and ties go to you.
namespace {
struct ComboShares {
    double you = 1.0, spirit = 1.0;
};
} // namespace
TOB_NOINLINE static ComboShares sharedCombo(const SkillDpsResult::ComboPlan& you, const SkillDpsResult::ComboPlan& spirit) {
    auto usable = [](const SkillDpsResult::ComboPlan& p) {
        return !p.stages.empty() && !p.order.empty() && !p.chains.empty() && !p.countMultiplier.empty();
    };
    if (!usable(you) || !usable(spirit) || you.order.size() != spirit.order.size()) return {};
    constexpr double kSeconds = 600.0, kGolden = 0.6180339887498949;
    struct Actor {
        const SkillDpsResult::ComboPlan* plan;
        double next = 0.0, draws = 0.0, dealt = 0.0;
        int chainAt = 0, chainLength = 0;
        std::size_t step = 0;   // its own sequence's place (a sequence each)
    };
    auto play = [&](bool shared) {
        std::array<Actor, 2> a{Actor{&you}, Actor{&spirit}};
        std::size_t sharedStep = 0;
        while (true) {
            Actor& x = a[1].next < a[0].next ? a[1] : a[0];
            if (x.next >= kSeconds) break;
            const SkillDpsResult::ComboPlan& p = *x.plan;
            if (x.chainAt >= x.chainLength) {
                x.draws += kGolden;
                const double draw = x.draws - std::floor(x.draws);
                x.chainLength = p.chains.size() > 1 && draw < p.chains[1].second ? p.chains[1].first : p.chains.front().first;
                x.chainAt = 0;
            }
            std::size_t& step = shared ? sharedStep : x.step;
            const SkillDpsResult::ComboStage& st = p.stages[p.order[step++ % p.order.size()]];
            const int count = std::min(x.chainAt + p.initialCount, x.chainLength - 1);
            const std::size_t at = std::min<std::size_t>(static_cast<std::size_t>(std::max(0, count)), p.countMultiplier.size() - 1);
            x.dealt += st.damage * p.countMultiplier[at] * (count >= 1 ? st.gained : 1.0);
            x.next += std::max(1e-3, st.time * (x.chainAt == 0 ? 1.0 : st.extraTime));
            ++x.chainAt;
        }
        return std::pair{a[0].dealt, a[1].dealt};
    };
    const auto [youShared, spiritShared] = play(true);
    const auto [youAlone, spiritAlone] = play(false);
    return {youAlone > 0.0 ? youShared / youAlone : 1.0, spiritAlone > 0.0 ? spiritShared / spiritAlone : 1.0};
}

// A pass's hit damage times a factor (its ailments and other parts as they are).
static void scaleHits(SkillDpsResult& r, double factor) {
    const double cut = r.hitDps * (1.0 - factor);
    r.dps -= cut;
    r.uncappedDps -= cut;
    r.hitDps *= factor;
    r.averageHit *= factor;
    for (ComponentDps& c : r.components) c.dps *= factor;
}

// Fury's Onslaught's Spirit appears only some time into each Berserk (owner's recordings, 2026-11-09, the Rage number read
// frame by frame: at 5.9 attacks a second Rage fell by your uses alone down to 70, at 3.7 down to 85, both ~0.9 s in;
// "a fixed frame animation", owner), then casts at its rate. Until then Berserk drains by your uses alone. Berserk's
// length and the share of it the Spirit attacks in, from the drain with it and its own part (its casts' cost less the
// Rage they give).
namespace {
struct SpiritArrival {
    double duration, share;
};
} // namespace
constexpr double kArrivalSeconds = 0.9;
static SpiritArrival spiritArrival(double maxRage, double drain, double spiritDrain) {
    const double early = drain - spiritDrain;
    if (early > 0.0 && maxRage / early <= kArrivalSeconds) return {maxRage / early, 0.0};   // over before it comes
    if (drain <= 0.0) return {0.0, 1.0};                                                     // never ends
    const double duration = kArrivalSeconds + (maxRage - std::max(0.0, early) * kArrivalSeconds) / drain;
    return {duration, (duration - kArrivalSeconds) / duration};
}

// Command moves through the fight, and with Dark Gate's bursts so does Overload, from the same casts (owner, 2026-11-10):
// the troops' damage is the fight's average of the build at each frame's Command and Overload together, not the build
// at their averages (a speed step, the Machinist's +1% for every 2 Command, can lift Overload's attacks a whole 1/15 s
// tick from 50 Command: Moto1_Test's three runs 862K, 810K and 761K). The build is calculated at each whole Command the
// fight reaches and just below the next (Command lines step at whole values), straight lines between.
TOB_NOINLINE static SkillDpsResult commandTimeline(const BuildState& build, SkillDpsResult r) {
    constexpr double kSeconds = 300.0, kSkip = 30.0;   // a settled fight, past the hit-dependent gains' climb
    if (!build.command || !r.command || r.dps <= 0.0) return r;
    const std::vector<std::pair<double, double>> frames = dummy::settledCommandOverload(r, kSeconds);
    const auto from = static_cast<std::size_t>(kSkip * constants::kFramesPerSecond);
    if (frames.size() <= from) return r;
    const bool overloadMoves = r.overload.has_value();
    std::map<std::pair<int, double>, double> at;
    auto dpsAt = [&](int overload, double command) {
        const auto key = std::pair{overload, command};
        if (const auto it = at.find(key); it != at.end()) return it->second;
        BuildState s = build;
        s.config.vars["command"] = command;
        if (overloadMoves) s.config.vars["overload up"] = overload;
        return at[key] = mainSkillDpsOnce(s).dps;
    };
    constexpr double kBelow = 1e-3;
    double sum = 0.0;
    for (std::size_t f = from; f < frames.size(); ++f) {
        const auto [command, overloadValue] = frames[f];
        const int overload = static_cast<int>(std::lround(overloadValue));
        const double whole = std::floor(command + 1e-9);
        const double low = dpsAt(overload, whole), high = dpsAt(overload, whole + 1.0 - kBelow);
        sum += low + (high - low) * std::clamp((command - whole) / (1.0 - kBelow), 0.0, 1.0);
    }
    const double average = sum / static_cast<double>(frames.size() - from);
    const double k = average / r.dps;
    r.breakdown.add("Troops", std::format("Command and Overload through the fight: x{:.4f} on the build at their averages "
                                          "({} calculations)", k, at.size()));
    r.dps *= k;
    r.uncappedDps *= k;
    r.hitDps *= k;
    return r;
}

static SkillDpsResult mainSkillDpsCycled(const BuildState& build);

// The main skill not cast by hand, a Mobility skill that is (LoadContext::handMobilitySkill; owner, 2026-12-04): you cast
// the Mobility skill all the time, at its own rate, and its casts trigger the main skill ("Triggers the Main Shadow Strike
// Skill 2 time(s) when casting an Attack Mobility Skill": CalcContext::triggeredMainCasts); both skills' DPS. ASSUMED: each
// jump is one cast at the skill's own attack rate (with the Mobility falloff and Wrathful Vault's whole frames, Speed.cpp); the Mobility skill is worked out as a Full DPS part is (Berserk's cycle
// is the main skill's only).
static SkillDpsResult handMobilityDps(const BuildState& build) {
    const SkillDpsResult jumps = calculateMainSkillDps(*build.handMobility);
    BuildState main = build;
    main.handMobility.reset();
    main.config.vars["mobility casts per second"] = jumps.castsPerSecond;
    main.config.flags["used mobility skill recently"] = true;
    main.config.vars.try_emplace("mobility skills cast recently", jumps.castsPerSecond * constants::kRecentlySeconds);
    SkillDpsResult r = mainSkillDpsCycled(main);
    r.handMobilityDps = jumps.dps;
    r.dps += jumps.dps;
    r.uncappedDps += jumps.dps;
    r.breakdown.add("DPS", std::format("{} cast by hand all the time: {:.3g} casts a second, {:.4g} DPS (added)", build.mobility->name,
                                       jumps.castsPerSecond, jumps.dps));
    return r;
}

SkillDpsResult calculateMainSkillDps(const BuildState& build) {
    if (build.handMobility) return handMobilityDps(build);
    return mainSkillDpsCycled(build);
}

static SkillDpsResult mainSkillDpsCycled(const BuildState& build) {
    if (!build.berserkCycle) return commandTimeline(build, mainSkillDpsOnce(build));
    CycleLife life;
    SkillDpsResult r = berserkCycle(build, life);
    if (!life.known) return r;   // no line reads the Life swing
    constexpr int kRounds = 4;
    for (int round = 1; round < kRounds; ++round) {
        const double buildUp = life.buildUp, duration = life.duration;
        r = berserkCycle(build, life);
        auto moved = [](double was, double now) { return std::abs(now - was) > 0.01 * std::max(was, now); };
        if (round > 1 && !moved(buildUp, life.buildUp) && !moved(duration, life.duration)) break;
    }
    return r;
}

static SkillDpsResult berserkCycle(const BuildState& build, CycleLife& life) {
    constexpr double kMaxRage = 100.0;
    const ModDB& db = build.mods;
    const EvalContext character{0, 0, &build.config, "", nullptr};
    const double maxRage = kMaxRage + db.sum(ModType::Base, {"MaxRage"}, character);
    double berserkAuraUses = 0.0;   // set below: uses a second that roll for Cruelty's stacks while Berserk
    auto withRage = [&](const BuildState& from, double rage, bool berserk) {
        BuildState s = from;
        s.config.vars["rage"] = rage;
        s.config.flags["berserk"] = berserk;
        if (berserk && berserkAuraUses > 0.0) s.config.vars["aura stack uses"] = berserkAuraUses;
        if (life.known) {   // the first round's Life for this part (the Config's own values win)
            const LifeSwing& part = berserk ? life.berserk : life.building;
            for (const char* var : {"missing life", "life lost"})
                if (!build.config.var(var)) s.config.vars[var] = part.missingPercent;
            const LifeSwing& other = berserk ? life.building : life.berserk;
            const double seconds = berserk ? life.duration : life.buildUp, otherSeconds = berserk ? life.buildUp : life.duration;
            if (!build.config.var("life consumed recently") && life.maxLife > 0.0)
                s.config.vars["life consumed recently"] =
                    recentAcrossCycle(part.consumedPerSecond, seconds, other.consumedPerSecond, otherSeconds) / life.maxLife * 100.0;
            lostLifeRecently(s.config, build.config, part, other, seconds);
            lifeStates(s.config, build, part);
        }
        return s;
    };
    SkillDpsResult inBerserk = mainSkillDpsOnce(withRage(build, 2.0 * maxRage, true));
    std::vector<SkillDpsResult> othersBerserk;
    for (const auto& other : build.burstTriggers) othersBerserk.push_back(mainSkillDpsOnce(withRage(*other, 2.0 * maxRage, true)));
    // Seething Silhouette's Spirit casts your skill while Berserk (owner, 2026-11-09, rulings 4-8). With Ritual of Offering
    // you are Disarmed then: Berserk's DPS is the Spirit's alone, and you use no skill that costs Rage.
    const bool disarmed = build.seethingSpirit && build.seethingSpirit->config.flag("disarmed");
    std::optional<SkillDpsResult> spirit;
    if (build.seethingSpirit) spirit = mainSkillDpsOnce(withRage(*build.seethingSpirit, 2.0 * maxRage, true));
    // Cruelty's stacks are yours (CalcContext::auraBuffStacks): while Berserk your uses and the Spirit's casts both roll
    // for them. ASSUMED: the Spirit's hits count as yours for it.
    if (spirit && std::ranges::any_of(db.mods(), [](const Mod& m) { return m.stat == "AuraBuffGain"; })) {
        berserkAuraUses = (disarmed ? 0.0 : inBerserk.castsPerSecond) + spirit->castsPerSecond;
        inBerserk = mainSkillDpsOnce(withRage(build, 2.0 * maxRage, true));
        spirit = mainSkillDpsOnce(withRage(*build.seethingSpirit, 2.0 * maxRage, true));
    }
    SkillDpsResult playerBerserk = inBerserk;

    // Rage comes from the Melee Attack that gains the most a second, the main skill or one ticked for Full DPS (owner,
    // 2026-11-09: you use one skill at a time, so uses are never summed); its uses while Berserk are the ones that cost.
    const SkillDpsResult building = mainSkillDpsOnce(withRage(build, maxRage / 2.0, false));
    auto rageFrom = [&](const BuildState& s, const SkillDpsResult& res) {
        if (!(s.main.tags & bit(SkillTag::Melee)) || !(s.main.tags & bit(SkillTag::Attack))) return 0.0;
        double perUse = db.sum(ModType::Base, {"RagePerMeleeUse"}, character);
        if (s.main.tags & bit(SkillTag::Channeled))
            if (const double stack = db.sum(ModType::Base, {"RagePerChannelStack"}, character); stack > 0.0) perUse = stack;
        return perUse * res.castsPerSecond;
    };
    double perSecond = rageFrom(build, building);
    std::string rageSkill = perSecond > 0.0 ? build.main.name : std::string();
    double berserkUses = perSecond > 0.0 ? inBerserk.castsPerSecond : 0.0;
    for (std::size_t i = 0; i < build.burstTriggers.size(); ++i) {
        const BuildState s = withRage(*build.burstTriggers[i], maxRage / 2.0, false);
        if (const double v = rageFrom(s, mainSkillDpsOnce(s)); v > perSecond) {
            perSecond = v;
            rageSkill = s.main.name;
            berserkUses = othersBerserk[i].castsPerSecond;
        }
    }
    const double armedUses = berserkUses;
    if (disarmed) berserkUses = 0.0;
    // "Rage gained" bonuses, with the Sheet's Max Life for Split Form's "for every 40 Max Life" (owner, ruling 11).
    Config lifeCfg = build.config;
    if (!lifeCfg.var("max life")) lifeCfg.vars["max life"] = inBerserk.defences.maxLife;
    const EvalContext lifeCtx{0, 0, &lifeCfg, "", nullptr};
    const double rageMult = (1.0 + db.sum(ModType::Increased, {"RageGained"}, lifeCtx) / 100.0) * db.more({"RageGained"}, lifeCtx);
    const bool swinging = swingsLife(db);
    const Defences& defences = inBerserk.defences;
    LifeSwing buildingLife, berserkLife;
    double buildUpLifeRage = 0.0;
    const bool cycles = life.known && life.buildUp > 0.0 && life.duration > 0.0;
    const LifeLoad buildingLoad = berserkLifeLoad(build, building, character, building.castsPerSecond, true);
    if (swinging) {
        buildingLife = cycles ? lifeCycle(defences, buildingLoad, life.buildUp, life.berserkLoad, life.duration).first
                              : lifeSwing(defences, buildingLoad);
        buildUpLifeRage = lifeRage(build, defences, buildingLife, character);
    }
    const double gained = (perSecond + buildUpLifeRage) * rageMult;
    const double buildUp = gained > 0.0 ? maxRage / gained : 0.0;

    // Burst (Anger): triggered by the Attack you use with the most hits a second, the main skill or one ticked for Full DPS
    // (owner, 2026-11-09), while Berserk.
    double hits = 0.0, bursts = 0.0;
    std::string trigger;
    std::optional<SkillDpsResult> burst;
    if (build.burst) {
        if (build.main.tags & bit(SkillTag::Attack)) {
            hits = inBerserk.castsPerSecond * std::max(1.0, inBerserk.hitsPerCast);
            trigger = build.main.name;
        }
        for (std::size_t i = 0; i < build.burstTriggers.size(); ++i) {
            const SkillDpsResult& o = othersBerserk[i];
            if (const double h = o.castsPerSecond * std::max(1.0, o.hitsPerCast); h > hits) {
                hits = h;
                trigger = build.burstTriggers[i]->main.name;
            }
        }
        bursts = inBerserk.burstCooldown > 0.0 ? std::min(hits, 1.0 / inBerserk.burstCooldown) : hits;
        BuildState burstState = withRage(*build.burst, 2.0 * maxRage, true);
        burstState.config.vars["triggered casts per second"] = bursts;
        burst = calculateMainOnly(burstState);
    }

    // Berserk's net drain a second.
    Config berserkCfg = build.config;
    berserkCfg.flags["berserk"] = true;
    berserkCfg.vars["rage"] = 2.0 * maxRage;
    const EvalContext berserkCtx{build.main.tags, 0, &berserkCfg, build.main.name, nullptr};
    double drain = db.flag("BerserkNoDrain", berserkCtx) ? 0.0 : db.sum(ModType::Base, {"BerserkDrain"}, berserkCtx);
    if (const double gain = db.sum(ModType::Base, {"BerserkRageGain"}, berserkCtx); gain > 0.0)
        drain = db.sum(ModType::Base, {"BurstRageCost"}, berserkCtx) * bursts - gain;
    const double useCost = db.sum(ModType::Base, {"BerserkRagePerUse"}, berserkCtx) * db.more({"BerserkRagePerUse"}, berserkCtx);
    drain += useCost * berserkUses;
    if (burst)
        for (const Mod& m : db.mods())
            if (m.stat == "BurstCritRage" && db.applies(m, berserkCtx)) {
                const double interval = m.group.empty() ? 0.0 : std::stod(m.group);
                const double crits = bursts * std::min(1.0, burst->critChance);
                drain -= m.value * (interval > 0.0 ? std::min(crits, 1.0 / interval) : crits);
            }
    // Growing Anger (owner, 2026-11-09, ruling 10): Rage for each Spirit cast, twice on a Double Damage one, once per
    // interval at most. ASSUMED: "Rage gained" bonuses scale it, as they do the build-up's.
    double spiritRage = 0.0;
    if (spirit) {
        const BuildState& sp = *build.seethingSpirit;
        Config spiritCfg = sp.config;
        spiritCfg.vars["rage"] = 2.0 * maxRage;
        const EvalContext spiritCtx{sp.main.tags, 0, &spiritCfg, sp.main.name, nullptr};
        const double doubled = std::clamp(sp.mods.sum(ModType::Base, {"DoubleDamageChance"}, spiritCtx) / 100.0, 0.0, 1.0);
        for (const Mod& m : db.mods())
            if (m.stat == "SpiritCastRage" && db.applies(m, berserkCtx)) {
                const double interval = m.group.empty() ? 0.0 : std::stod(m.group);
                const double casts = interval > 0.0 ? std::min(spirit->castsPerSecond, 1.0 / interval) : spirit->castsPerSecond;
                spiritRage += m.value * (1.0 + doubled) * casts;
            }
        spiritRage *= rageMult;
        drain -= spiritRage;
        // Its casts cost Rage as your uses do, Disarmed or not (owner's recordings, 2026-11-09, the Rage globe: with Fury's
        // Onslaught Berserk lasted ~2.2 s, 5 for each of your 5.8 uses and its 4.0 casts a second, less Hysteria's; with
        // Ritual of Offering, Disarmed, 10 at each of its casts besides the natural 10 a second, 1.9-2.0 s).
        drain += useCost * spirit->castsPerSecond;
    }
    // ASSUMED: while Disarmed you use no skill and land no hit (no Life costs of your own), for the whole of Berserk even
    // when Rage Infusion arms you after 5 s. The Spirit's hits give you Regain (owner, 2026-11-09).
    double hysteriaRage = 0.0;
    if (swinging) {
        LifeLoad load = berserkLifeLoad(build, inBerserk, berserkCtx, disarmed ? 0.0 : berserkUses, !disarmed || spirit.has_value());
        if (spirit) {   // its casts cost your Life (owner's recordings, 2026-11-09)
            load.spiritCasts = spirit->castsPerSecond;
            load.spiritPerCastFlat = spirit->lifeCostPerCast;
            load.spiritPerCastShare = spirit->lifeConsumedPerCast;
            // Fury's Onslaught's Spirit arrives 0.9 s in (spiritArrival): its Life costs from then (owner, 2026-12-04).
            if (!disarmed && db.sum(ModType::Base, {"SeethingSpiritDuration"}, berserkCtx) > 0.0) load.spiritDelay = kArrivalSeconds;
            numbedRestore(load, db, berserkCtx, *spirit,
                          (disarmed ? 0.0 : berserkUses * std::max(1.0, inBerserk.hitsPerCast)) +
                              spirit->castsPerSecond * std::max(1.0, spirit->hitsPerCast));
        }
        berserkLife = cycles ? lifeCycle(defences, buildingLoad, life.buildUp, load, life.duration).second : lifeSwing(defences, load);
        life.building = buildingLife;
        life.berserk = berserkLife;
        life.known = true;
        life.maxLife = defences.maxLife;
        life.berserkLoad = load;
        hysteriaRage = lifeRage(build, defences, berserkLife, berserkCtx) * rageMult;
    }
    drain -= hysteriaRage;
    const bool always = build.config.flag("always berserk");
    double duration = drain > 0.0 ? maxRage / drain : 0.0;   // 0: never ends
    double spiritShare = 1.0;   // the share of Berserk the Spirit attacks in
    if (spirit && !disarmed && drain > 0.0 && db.sum(ModType::Base, {"SeethingSpiritDuration"}, berserkCtx) > 0.0) {
        const SpiritArrival a = spiritArrival(maxRage, drain, useCost * spirit->castsPerSecond - spiritRage);
        duration = a.duration;
        spiritShare = a.share;
    }
    // Rage Infusion with Ritual of Offering (owner, ruling 13): Disarmed for Berserk's first seconds only; then you attack
    // too, and your uses cost Rage. The share of Berserk you attack in scales your own Berserk DPS.
    double armedShare = disarmed ? 0.0 : 1.0;
    const double disarmedFor = disarmed ? db.sum(ModType::Base, {"DisarmedFor"}, berserkCtx) : 0.0;
    double armedDrain = drain;
    if (disarmedFor > 0.0 && !(drain > 0.0 && maxRage / drain <= disarmedFor)) {
        armedDrain = drain + useCost * armedUses;
        const double left = maxRage - disarmedFor * drain;
        if (armedDrain > 0.0) {
            duration = disarmedFor + left / armedDrain;
            armedShare = (duration - disarmedFor) / duration;
        } else {
            duration = 0.0;
            armedShare = 1.0;   // armed for ever after the first seconds
        }
        berserkUses = armedUses * armedShare;
    }
    if (swinging) {   // the next round's Life swings across both parts at these lengths
        life.buildUp = always ? 0.0 : buildUp;
        life.duration = always ? 0.0 : duration;
    }
    double uptime = 0.0;
    if (always || (gained > 0.0 && duration <= 0.0)) uptime = 1.0;
    else if (gained > 0.0) uptime = duration / (duration + buildUp);

    // Rage Infusion (owner, ruling 12): "Rage gained recently" is the last 4 s: the build-up's gain and Berserk's own.
    // ASSUMED: Berserk's stacks come only from what Berserk gains (Growing Anger, Hysteria), none carried over.
    constexpr double kRecently = 4.0;
    const bool readsRecent = std::ranges::any_of(db.mods(), [](const Mod& m) { return m.per && m.per->var == "rage gained recently"; });
    SkillDpsResult buildingPass = building;
    if (readsRecent || swinging) {
        // Each part's Rage gained recently, and its Life: the average Missing Life (sealed Life counts, as for "Life
        // lost") and the Life consumed in the last 4 s (Crimson King; self-damage is not consumed, ruling 15).
        auto recent = [&](BuildState s, double perSec, const LifeSwing& life, const LifeSwing& other, double seconds, double otherSeconds) {
            if (readsRecent) s.config.vars["rage gained recently"] = perSec * kRecently;
            if (swinging) {
                for (const char* var : {"missing life", "life lost"})
                    if (!build.config.var(var)) s.config.vars[var] = life.missingPercent;
                if (!build.config.var("life consumed recently") && defences.maxLife > 0.0)
                    s.config.vars["life consumed recently"] =
                        recentAcrossCycle(life.consumedPerSecond, always ? 0.0 : seconds, other.consumedPerSecond, always ? 0.0 : otherSeconds) /
                        defences.maxLife * 100.0;
                lostLifeRecently(s.config, build.config, life, other, always ? 0.0 : seconds);
                lifeStates(s.config, build, life);
            }
            return s;
        };
        const double berserkGain = spiritRage + hysteriaRage;
        buildingPass = mainSkillDpsOnce(recent(withRage(build, maxRage / 2.0, false), gained, buildingLife, berserkLife, buildUp, duration));
        playerBerserk = mainSkillDpsOnce(recent(withRage(build, 2.0 * maxRage, true), berserkGain, berserkLife, buildingLife, duration, buildUp));
        if (spirit) spirit = mainSkillDpsOnce(recent(withRage(*build.seethingSpirit, 2.0 * maxRage, true), berserkGain, berserkLife, buildingLife, duration, buildUp));
    }
    auto parts = std::make_shared<BerserkParts>();
    if (spirit && armedShare >= 1.0) {   // the Spirit continues your combo (sharedCombo); you are alone until it comes
        const ComboShares cs = sharedCombo(playerBerserk.combo, spirit->combo);
        scaleHits(playerBerserk, 1.0 - spiritShare * (1.0 - cs.you));
        scaleHits(*spirit, cs.spirit);
        if (cs.you != 1.0 || cs.spirit != 1.0)
            playerBerserk.breakdown.add("Combo", std::format("Combo shared with the Seething Spirit: your combo damage x{:.3f}, its x{:.3f}", cs.you, cs.spirit));
    }
    parts->buildUp = std::make_shared<const SkillDpsResult>(buildingPass);
    parts->berserk = std::make_shared<const SkillDpsResult>(playerBerserk);
    if (spirit) parts->spirit = std::make_shared<const SkillDpsResult>(*spirit);
    if (burst) parts->burst = std::make_shared<const SkillDpsResult>(*burst);
    if (armedShare < 1.0) scaleDps(playerBerserk, armedShare);
    if (spirit && spiritShare < 1.0) scaleDps(*spirit, spiritShare);
    SkillDpsResult r = uptime >= 1.0 ? playerBerserk
                       : uptime <= 0.0 ? buildingPass
                                       : mixResults({{uptime, 1.0, &playerBerserk}, {1.0 - uptime, 1.0, &buildingPass}});
    if (burst) {
        r.burstCooldown = inBerserk.burstCooldown;
        r.burstsPerSecond = uptime > 0.0 ? bursts : 0.0;
        r.burstDps = uptime * burst->dps;
        auto shown = std::make_shared<SkillDpsResult>(*burst);
        scaleDps(*shown, uptime);
        shown->breakdown.add("DPS", std::format("Burst: {:.3g} a second while Berserk, Berserk up {:.1f}% of the time: {:.4g} DPS over the time",
                                                bursts, uptime * 100.0, shown->dps));
        r.burst = std::move(shown);
        r.dps += r.burstDps;
        r.uncappedDps += uptime * burst->uncappedDps;
    }
    if (spirit) {
        r.seethingSpiritDps = uptime * spirit->dps;
        auto shown = std::make_shared<SkillDpsResult>(*spirit);
        scaleDps(*shown, uptime);
        // Its own group on its Sheet (owner, ruling 14): the skill it casts and its rates.
        const double outFor = db.sum(ModType::Base, {"SeethingSpiritDuration"}, berserkCtx);
        shown->sheet.insert(shown->sheet.begin(),
                            {{"Seething Spirit", "Skill cast", build.seethingSpirit->main.name, {}},
                             {"Seething Spirit", "Casts a second", std::format("{:.3f}", spirit->castsPerSecond), {{"While Berserk", ""}}},
                             {"Seething Spirit", "Out",
                              disarmed || outFor <= 0.0 ? std::string("The whole of Berserk")
                                                        : std::format("From {:.2f} s into Berserk ({:g} s after each use of your skill)",
                                                                      (1.0 - spiritShare) * duration, outFor),
                              {}},
                             {"Seething Spirit", "Berserk uptime", SheetRows::pct(uptime * 100.0), {}},
                             {"Seething Spirit", "DPS while Berserk", std::format("{:.4g}", spirit->dps), {}}});
        shown->breakdown.add("DPS", std::format("Seething Spirit: casts {} {:.3g} a second while Berserk, Berserk up {:.1f}% of the time: {:.4g} "
                                                "DPS over the time",
                                                build.seethingSpirit->main.name, spirit->castsPerSecond, uptime * 100.0, shown->dps));
        r.seethingSpirit = std::move(shown);
        r.seethingSpiritSkill = build.seethingSpirit->main.name;
        r.dps += r.seethingSpiritDps;
        r.uncappedDps += uptime * spirit->uncappedDps;
        if (disarmed)
            r.breakdown.add("DPS", std::format("Disarmed while Berserk (Ritual of Offering): you attack {:.1f}% of Berserk", armedShare * 100.0));
    }
    r.maxRage = maxRage;
    r.rageBuildUp = buildUp;
    r.berserkDuration = always ? 0.0 : duration;
    r.berserkUptime = uptime;
    parts->uptime = uptime;
    parts->maxRage = maxRage;
    parts->buildUpSeconds = uptime >= 1.0 ? 0.0 : buildUp;
    parts->berserkSeconds = r.berserkDuration;
    parts->armedShare = armedShare;
    if (swinging) {
        parts->buildUpLife = std::make_shared<const LifeLoad>(buildingLoad);
        parts->berserkLife = std::make_shared<const LifeLoad>(life.berserkLoad);
        parts->buildUpMissing = buildingLife.missingPercent;
        parts->berserkMissing = berserkLife.missingPercent;
    }
    parts->spiritShare = spirit ? spiritShare : 0.0;
    r.berserkParts = std::move(parts);
    if (!trigger.empty()) r.breakdown.add("DPS", std::format("Burst is triggered by {} ({:.3g} hits a second while Berserk)", trigger, hits));
    const std::string lasts = always ? std::string("Config \"always berserk\"")
                              : duration <= 0.0 ? std::string("it never ends") : std::format("lasts {:.2f} s", duration);
    if (burst)
        r.breakdown.add("DPS", std::format("Berserk: up {:.1f}% of the time ({}; build-up {:.2f} s at {:.3g} Rage a second); Burst {:.3g} a "
                                           "second while Berserk ({:.3f} s cooldown), {:.4g} per hit ({:.1f}% crit), {:.4g} DPS over the time",
                                           uptime * 100.0, lasts, buildUp, gained, r.burstsPerSecond, r.burstCooldown, burst->averageHit,
                                           burst->critChance * 100.0, r.burstDps));
    else
        r.breakdown.add("DPS", std::format("Berserk: up {:.1f}% of the time ({}; build-up {:.2f} s at {:.3g} Rage a second)", uptime * 100.0,
                                           lasts, buildUp, gained));
    // The Sheet's Berserk group (owner, Anger ruling 13).
    auto row = [&](const std::string& name, const std::string& value, std::vector<SheetSource> sources = {}) {
        r.sheet.push_back({"Berserk", name, value, std::move(sources)});
    };
    row("Max Rage", std::format("{:g}", maxRage));
    row("Rage while Berserk", std::format("{:g}", 2.0 * maxRage), {{"Twice Max Rage (Berserk)", ""}});
    row("Rage build-up", gained > 0.0 ? std::format("{:.2f} s", buildUp) : std::string("none"),
        {{"Rage a second", std::format("{:.3g}", gained)},
         {rageSkill.empty() ? std::string("No Melee Attack in use") : "From " + rageSkill + "'s uses", ""}});
    std::vector<SheetSource> drainSources{{"Net Rage drain a second", std::format("{:.3g}", std::max(0.0, drain))}};
    if (hysteriaRage > 0.0) drainSources.push_back({"Rage from Life lost and consumed (Hysteria)", std::format("-{:.3g} a second", hysteriaRage)});
    if (disarmedFor > 0.0 && armedShare > 0.0)
        drainSources.push_back({std::format("Disarmed for the first {:g} s, then", disarmedFor), std::format("{:.3g} a second", std::max(0.0, armedDrain))});
    if (spiritRage > 0.0) drainSources.push_back({"Rage from the Seething Spirit's casts", std::format("-{:.3g} a second", spiritRage)});
    if (useCost > 0.0)
        drainSources.push_back({std::format("{:g} Rage for each use of {}", useCost, rageSkill.empty() ? std::string("a Melee Attack") : rageSkill),
                                std::format("{:.3g} a second", berserkUses)});
    row("Berserk duration", always || duration <= 0.0 ? std::string("Always Up") : std::format("{:.2f} s", duration), std::move(drainSources));
    row("Berserk uptime", SheetRows::pct(uptime * 100.0));
    if (swinging) {
        row("Missing Life (build-up)", SheetRows::pct(buildingLife.missingPercent),
            {{"Average, as Life costs take it and Regain gives it back", ""},
             {"Life consumed a second", std::format("{:.4g}", buildingLife.consumedPerSecond)}});
        row("Missing Life (Berserk)", SheetRows::pct(berserkLife.missingPercent),
            {{"Average, as self-damage and Life costs take it and Regain gives it back", ""},
             {"Self-damage a second", std::format("{:.4g}", berserkLife.selfDamagePerSecond)},
             {"Life consumed a second", std::format("{:.4g}", berserkLife.consumedPerSecond)}});
    }
    if (spirit)
        row("Seething Spirit", std::format("{:.3f} casts a second", spirit->castsPerSecond),
            {{"Casts " + build.seethingSpirit->main.name + " while Berserk", ""},
             {disarmed ? std::string("You are Disarmed while Berserk") : std::string("You attack too while Berserk"), ""}});
    if (!burst) return r;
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

static SkillDpsResult mainSkillDpsAt(const BuildState& build);

// Numbed coming and going on a trigger's beat (owner, 2026-11-25; CalcContext::numbCycle): the DPS, after the damage cap,
// averaged over the counts the dummy holds. The first pass holds the count held the longest; its other numbers are kept.
static SkillDpsResult mainSkillDpsOnce(const BuildState& build) {
    SkillDpsResult r = mainSkillDpsAt(build);
    if (r.numbedCycle.steps.empty()) return r;
    const std::vector<std::pair<double, double>> shares = calc::numbedShares(r.numbedCycle);
    std::vector<SkillDpsResult> passes;
    passes.reserve(shares.size());
    std::size_t longest = 0;
    for (std::size_t i = 1; i < shares.size(); ++i)
        if (shares[i].second > shares[longest].second) longest = i;
    for (std::size_t i = 0; i < shares.size(); ++i) {
        if (i == longest) {
            passes.push_back(r);
            continue;
        }
        BuildState at = build;
        at.config.vars["numbed stacks"] = shares[i].first;
        passes.push_back(mainSkillDpsAt(at));
    }
    std::vector<MixPart> parts{{shares[longest].second, 1.0, &passes[longest]}};
    for (std::size_t i = 0; i < shares.size(); ++i)
        if (i != longest) parts.push_back({shares[i].second, 1.0, &passes[i]});
    SkillDpsResult out = mixResults(parts);
    out.cappedWindows = 0.0;
    for (std::size_t i = 0; i < shares.size(); ++i) out.cappedWindows += shares[i].second * passes[i].cappedWindows;
    out.breakdown.add("DPS", std::format("Numbed coming and going: {:.4g} DPS, against {:.4g} with {:.3g} stacks all the time", out.dps, r.dps,
                                         shares[longest].first));
    return out;
}

static SkillDpsResult mainSkillDpsAt(const BuildState& build) {
    SkillDpsResult r = magusGrowthAveraged(build);
    if (build.magi.vigilantPlain && build.main.minions.troops > 1) {
        const SkillDpsResult merged = r;
        const SkillDpsResult plain = magusGrowthAveraged(*build.magi.vigilantPlain);
        const double t = build.main.minions.troops;
        blendShares(r, {{1.0 / t, merged}, {(t - 1.0) / t, plain}});
        if (r.vigilant) r.vigilant->plainDps = plain.dps * (t - 1.0) / t;   // the Dummy: what is left while Reconjuring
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
        else if (f.gain == "moving") gains = build.config.varOr("metres moved per second", 0.0) / f.per;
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

// Event Activation Media with Full DPS (owner, 2026-11-22): the buffs and curses they cast are shared, so every part's
// events count. A part whose own events left one short is worked out again with the pooled rate (Config
// "medium events per second: <Medium>"). A part only a trigger casts is worked out again with Realm of Mercury's
// uptime from the others (sharedRealm).
// A part's build worked out again: the skill in the main skill's place, with Config vars added.
static SkillDpsResult partAgain(const GameData& data, const nlohmann::json& build, const std::string& skill,
                                const std::map<std::string, double>& vars) {
    const std::string main = build.value("skills", nlohmann::json::object()).value("main", "");
    nlohmann::json again = build;
    again["skills"]["main"] = skill;
    if (skill != main) again["skills"]["real_main"] = main;
    for (const auto& [name, value] : vars) again["config"]["vars"][name] = value;
    for (nlohmann::json s : build.value("skills", nlohmann::json::object()).value("passive", nlohmann::json::array()))   // a Spirit Magus part
        if (s.is_object() && s.value("name", "") == skill && skill != main) {
            s["passive"] = true;
            again["skills"]["active"].push_back(std::move(s));
        }
    return calculateMainSkillDps(loadBuild(data, again));
}

// Realm of Mercury with Full DPS (owner, 2026-11-26): a skill only a trigger casts (Thunder Spike on Activation Medium:
// Rhythm) fills no Mercury Pts but is affected by Realm, so it takes the uptime and Pts the skills you use keep up.
// ASSUMED: of several such skills, the one that keeps Realm up longest (each is worked out as if used alone). The Config's
// own "realm of mercury uptime" / "mercury pts" still win.
static std::map<std::string, double> sharedRealm(const nlohmann::json& build, const FullDpsResult& out) {
    std::map<std::string, double> vars;
    const FullDpsPart* best = nullptr;
    for (const auto& p : out.parts)
        if (p.result.mercuryPtsMax > 0.0 && !p.result.realmByTrigger && (!best || p.result.realmUptime > best->result.realmUptime))
            best = &p;
    if (!best) return vars;
    const nlohmann::json cfgVars = build.value("config", nlohmann::json::object()).value("vars", nlohmann::json::object());
    if (!cfgVars.contains("realm of mercury uptime")) vars["realm of mercury uptime"] = best->result.realmUptime * 100.0;
    if (!cfgVars.contains("mercury pts")) vars["mercury pts"] = best->result.mercuryPtsHeld;
    return vars;
}

static void pooledMediumEvents(const GameData& data, const nlohmann::json& build, FullDpsResult& out) {
    const std::map<std::string, double> realm = out.parts.size() < 2 ? std::map<std::string, double>{} : sharedRealm(build, out);
    auto takesRealm = [&](const FullDpsPart& p) { return !realm.empty() && p.result.realmByTrigger && p.result.mercuryPtsMax > 0.0; };
    const bool short_ = std::ranges::any_of(out.parts, [](const auto& p) { return p.result.mediumEventsShort; });
    if (out.parts.size() < 2 || (!short_ && std::ranges::none_of(out.parts, takesRealm))) return;
    std::map<std::string, double> pooled;
    if (short_)
        for (const auto& p : out.parts)
            for (const auto& [medium, rate] : p.result.mediumEventRates) pooled[kMediumEventsVar + medium] += rate;
    out.dps = 0.0;
    for (auto& p : out.parts) {
        if (p.result.mediumEventsShort || takesRealm(p)) {
            std::map<std::string, double> vars = p.result.mediumEventsShort ? pooled : std::map<std::string, double>{};
            if (takesRealm(p)) vars.insert(realm.begin(), realm.end());
            p.result = partAgain(data, build, p.skill, vars);
            p.dps = p.result.dps;
        }
        out.dps += p.dps;
    }
}

// Skills you cast by hand in a rotation share your time (owner, 2026-12-04): the Full DPS parts whose slot sets
// "rotation_casts" (the Skills tab's "Casts per rotation"), cast by hand (Hand Cast box on, not on an Activation Medium
// or a trigger), two or more of them. A part's share of the time is its casts x its seconds per cast (1 / its casts a
// second) over the round's; its DPS is scaled by it. Other parts stay at their full rate, as before, except a hand-cast
// Mobility skill (below). ASSUMED: a cast takes 1 / casts a second (triggered extra casts shorten it); one skill's debuffs
// on the dummy are not scaled by the other's share.
static void rotationShares(const GameData& data, const nlohmann::json& build, FullDpsResult& out) {
    if (out.parts.size() < 2) return;
    const nlohmann::json skills = build.value("skills", nlohmann::json::object());
    auto slotOf = [&](const std::string& name) -> nlohmann::json {
        for (const auto& slot : skills.value("active", nlohmann::json::array()))
            if (slot.is_object() && slot.value("name", "") == name) return slot;
        return nlohmann::json::object();
    };
    std::vector<std::size_t> byHand;
    for (std::size_t i = 0; i < out.parts.size(); ++i) {
        const FullDpsPart& p = out.parts[i];
        const nlohmann::json slot = slotOf(p.skill);
        if (!slot.value("hand_cast", true) || slot.value("rotation_casts", 0.0) <= 0.0 || p.result.castsPerSecond <= 0.0) continue;
        nlohmann::json one = build;
        one["skills"]["main"] = p.skill;
        if (!p.main) one["skills"]["real_main"] = skills.value("main", "");
        const BuildState state = loadBuild(data, one);
        if (state.main.autoCast || state.config.var("triggered casts per second")) continue;
        byHand.push_back(i);
    }
    // A Mobility skill you cast by hand beside the main skill, in no rotation (owner, 2026-12-04: Girth's Thunder Spike
    // with Rumbling Thunder): used as Mobility skills are, once every 4 s ("recently"), not all the time. ASSUMED: its
    // DPS is its full-rate DPS x (1 cast every 4 s / its casts a second); the main skill keeps its time.
    for (FullDpsPart& p : out.parts) {
        if (p.main || p.result.castsPerSecond <= 0.0) continue;
        const nlohmann::json slot = slotOf(p.skill);
        if (!slot.value("hand_cast", true) || slot.value("rotation_casts", 0.0) > 0.0) continue;
        nlohmann::json one = build;
        one["skills"]["main"] = p.skill;
        one["skills"]["real_main"] = skills.value("main", "");
        const BuildState state = loadBuild(data, one);
        if (!(state.main.tags & bit(SkillTag::Mobility)) || state.main.autoCast || state.config.var("triggered casts per second"))
            continue;
        // The main skill not cast by hand (the Wrathful Vault build): you cast this one all the time, and the main skill's
        // result already holds its DPS (handMobilityDps), so it adds nothing here.
        const FullDpsPart& mainPart = out.parts.front();
        if (mainPart.main && mainPart.result.handMobilityDps > 0.0) {
            p.rotationShare = 0.0;
            p.dps = 0.0;
            continue;
        }
        p.rotationShare = std::min(1.0, 1.0 / (constants::kRecentlySeconds * p.result.castsPerSecond));
        p.dps = p.result.dps * p.rotationShare;
    }
    out.dps = 0.0;
    for (const FullDpsPart& p : out.parts) out.dps += p.dps;
    if (byHand.size() < 2) return;
    double round = 0.0;
    for (std::size_t i : byHand) {
        FullDpsPart& p = out.parts[i];
        p.rotationCasts = slotOf(p.skill).value("rotation_casts", 0.0);
        round += p.rotationCasts / p.result.castsPerSecond;
    }
    if (round <= 0.0) return;
    out.dps = 0.0;
    for (std::size_t i : byHand) {
        FullDpsPart& p = out.parts[i];
        p.rotationShare = p.rotationCasts / p.result.castsPerSecond / round;
        p.dps = p.result.dps * p.rotationShare;
    }
    for (const FullDpsPart& p : out.parts) out.dps += p.dps;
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
    pooledMediumEvents(data, build, out);
    rotationShares(data, build, out);
    return out;
}

} // namespace tob
