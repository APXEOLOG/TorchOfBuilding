# The DPS calculation's steps (calculateOnce)

`calculateOnce` (engine/src/SkillDps.cpp) makes a `CalcContext` (engine/src/CalcContext.h) from the build and runs
`CalcContext::run`: 88 steps in a fixed order (two of them, `troopsAndMagi` and `attackDps`, run 19 steps of their own),
each a member function in its mechanic family's file under engine/src/mechanics/. They were one 5,000-line function until 2026-11-09; the split changed no result (every
build's DPS, breakdown, Sheet and Config reads compared bit for bit, at 17 digits).

## Where things are
- `CalcContext.h`: what the steps share. Its members are the values one step sets and a later one reads, grouped by
  the file of the step that sets them, then each file's steps and helpers. Above the struct: the free functions the
  files share (`skillLevelDamage`, `trinityHit`, `nourishedShare`, `demolisherShare`, `elixirEffects`) and the passes
  over the whole calculation that a step runs again (`calculateFiring`, `calculateMainOnly`, `mixResults`, ...).
- `SkillDps.cpp`: `CalcContext::run` (the order: one line per step, with its file), and the passes over the whole
  calculation: Full DPS, cast shares (Storm, Obliterate, Ash, Momentum), curses, the damage cap, Rage and Anger, Focus
  strikes, and the public entry points.
- `mechanics/*.cpp`, one mechanic family each: Ailments (and Deterioration), Anger (Rehan's Burst), Attacks, Blessings,
  BonusShares, Buffs (Warcry, Fervor, Blur, Aggression, Hasten, Ferocity, ...), Channelling, Context (the resolver and
  the queries every step uses, situation defaults), Dirges, Elixirs, EnemyDebuffs (Infiltrations, Marks, Frail, ...),
  Escapist (bombs, Whimsy), Hit (damage rolls, conversions, mitigation, crit), IllOmen, Legendaries (Three Saints,
  Sage's Insight, ...), Magazine (Divineshot, Heat Up), Magi (Spirit Magi), Projectiles, Rosa, Sentries, ShadowStrike,
  Sheet, SpacetimeIllusion, Speed (cast speed, Mobility skills, triggered casts), SpellBurst, Tangles, Terra, Troops
  (Synthetic Troops), Vendetta.

## Adding a mechanic
- A new step goes in its family's file (a new family gets a new file, listed in engine/CMakeLists.txt), is declared in
  CalcContext.h under that file's heading, and is called from `run` where what it reads is already set (the list
  below says which step sets what).
- A value a later step needs becomes a member, declared under the file of the step that sets it; everything else stays
  a local of the step.
- No function over about 400 lines: MSVC's Release optimizer is superlinear in a function's size (CLAUDE.md, "Compile
  time"). A step that grows past that splits into steps or helpers.

## Rules for the order
1. `varResolver` comes before everything that queries the ModDB: it sets `ctx` and `resolver`, which every query
   (`base`, `flagSet`, `db.sum`, ...) uses.
2. Built-in mods: a step marked "built-in mods" adds mods to `db`; every ModDB query after it (any step) sees them, and
   none before it does. A step that adds mods cannot move past one that queries the ModDB without changing results.
3. Config: what a step writes to `cfg` is read by later steps directly (listed below) and by every mod whose condition
   or "per" names it (ModDB queries; not listed). Most writes are `if (!cfg.var(x)) cfg.vars[x] = ...`: the Config's
   own value wins.
4. `r`: fields one step writes and a later one reads are listed. `r.castsPerSecond` is set by castRate and then
   rewritten by blessingTriggers, eruptions, spellSentries, spacetimeIllusion, triggeredCasts, attackRate and
   spellBurstTiming, in that order.
5. Members (CalcContext.h): set by the step that declares them, read by later steps.
6. `troopsAndMagi` (Synthetic Troops, Spirit Magi) and `attackDps` (attacks with a weapon) return the result: the steps
   after them run only for other skills. Their own steps are listed indented under them.

## The steps, in order
"if": the step runs only when its condition (in `run`) holds. "after X (a, b)": this step reads a, b, which X wrote
last. Worked out from the code with a script; a step's helpers are counted with it.

- `applyElixirs` (Elixirs.cpp): writes built-in mods; elixirs
- `unsulliedBlade` (Rosa.cpp): writes built-in mods
- `situationDefaults` (Context.cpp): writes Config "currents targets", "enemies in proximity", "enemies nearby", "enemy count", "life lost", "not in proximity of the enemy", "not nearby the enemy", "remnant stacks", "slow stacks", "types of elemental resistance with identical values", "types of resistance with identical values"; r.defences. after `applyElixirs` (elixirs)
- `escapistBombs` (Escapist.cpp): writes Config "throws bombs"; bombCritChance, throwsBombs
- `varResolver` (Context.cpp): writes ctx, resolver. after `situationDefaults` (r.defences); `escapistBombs` (bombCritChance, throwsBombs)
- `regainedRecently` (Context.cpp): writes Config "regained in the last 8s", "time you have regained in the last 8s". after `situationDefaults` (r.defences); `varResolver` (ctx)
- `enemySide` (Hit.cpp): writes mainStatPerPoint, physicalTakenAsLightning
- `sentryCounts` (Sentries.cpp): writes Config "max sentry quantity", "max sentry quantity bonus", "sentries", "sentries per cast", "sentries with follower"; sentries, sentry
- `movementAndStacks` (Context.cpp): writes Config "jumps", "non-sentry main skill", "stalker stacks", "twisted spacetime lasts"; built-in mods; jumps, movementSpeed, stalker, stalkerStacks
- `warcry` (Buffs.cpp): writes Config "enemies affected by warcry". after `situationDefaults` (Config enemy count)
- `illOmenRounds` (IllOmen.cpp): writes Config "ill omen stacks"; IllOmenRound, illOmen, illOmenCounted, omenRound
- `halveSpellBurst` (SpellBurst.cpp): writes built-in mods
- `attributes` (Context.cpp)
- `damageRolls` (Hit.cpp): writes conversions, duringMultistrike, trinity
- `collectConversions` (Hit.cpp): after `damageRolls` (conversions)
- `weaponSituation` (Context.cpp): writes Config "dual wielding", "unarmed"; built-in mods
- `tangleCount` (Tangles.cpp): writes Config "activated tangles"; built-in mods; r.tangles; tangled
- `blessingSources` (Blessings.cpp): writes Config "divine realm active", "hits recently", "inside divine realm", "outside divine realm"; agilityBonus, agilityToTenacity, castsPerSecond, critChance, desecrationMax, fixedMax, focusBonus, hasReaping, hitsPerSecond, kUnbounded, maxAgility, maxFocus, maxTenacity, nonCrits, tenacityToAgility
- `characterTiming` (Context.cpp): writes Config "skill effect duration scale"; character, characterRecovery
- `blessingCounts` (Blessings.cpp): writes built-in mods; agility, focus, tenacity. after `blessingSources` (agilityToTenacity, castsPerSecond, critChance, fixedMax, hasReaping, hitsPerSecond, kUnbounded, maxAgility, maxFocus, maxTenacity, nonCrits, tenacityToAgility); `characterTiming` (characterRecovery); `tangleCount` (tangled)
- `blessingEffects` (Blessings.cpp): writes Config "agility blessing max highest", "agility equals focus blessing", "focus blessing max highest", "highest blessing", "tenacity blessing max highest", "tenacity blessing on enemy", "total blessing"; built-in mods; r.defences; blessingsConsumed. after `blessingCounts` (agility, focus, tenacity); `blessingSources` (desecrationMax, maxAgility, maxFocus, maxTenacity); `applyElixirs` (elixirs)
- `fervor` (Buffs.cpp): writes Config "additional beams", "fervor", "fervor rating", "metres moved recently"; built-in mods
- `channelling` (Channelling.cpp): writes Config "additional max channeled stacks", "channeled stacks", "excess min channeled stacks", "seconds channeling"; built-in mods; barrageWaves, channelRounds, channelled, maxChannel, spendsChannel
- `blur` (Buffs.cpp): writes Config "blur", "blur rating"; built-in mods; r.blurCycle, r.blurRating, r.blurRefreshed. after `blessingSources` (hasReaping)
- `playerBuffs` (Buffs.cpp): writes Config "attack aggression", "night feather", "spell aggression", "torment"; built-in mods. after `tangleCount` (r.tangles); `movementAndStacks` (stalker, stalkerStacks)
- `bonusShares` (BonusShares.cpp): writes built-in mods. after `movementAndStacks` (movementSpeed)
- `hasten` (Buffs.cpp): writes Config "hasten"; built-in mods
- `angerBurst` (Anger.cpp): writes r.burstCooldown
- `vendettaSting` (Vendetta.cpp, if): writes Config "incisive uptime"; built-in mods; r.endlessBurst, r.endlessCasts, r.vendettaCastTime, r.vendettaCrit, r.vendettaExcessFactor, r.vendettaInterval, r.vendettaPhantomFactor, r.vendettaPhantoms, r.vendettaTriggers. after `characterTiming` (characterRecovery)
- `projectileSpeedShares` (BonusShares.cpp): writes built-in mods
- `mobilitySkills` (Speed.cpp): writes Config "mobility skills cast recently", "used attack mobility skill recently", "used mobility skill recently"; loopShare, mobilityInterval. after `blessingSources` (castsPerSecond); `tangleCount` (tangled)
- `ferocity` (Buffs.cpp): writes built-in mods
- `elementalAilments` (Ailments.cpp): writes noElementalAilments
- `damageTypesDealt` (Dirges.cpp, if): writes Config "damage types dealt". after `collectConversions` (conversions); `damageRolls` (duringMultistrike, trinity)
- `frostbite` (Ailments.cpp): writes Config "frostbite rating", "frostbitten", "frozen"; r.frostbiteRating. after `elementalAilments` (noElementalAilments)
- `iceCage` (Ailments.cpp, if): writes built-in mods. after `frostbite` (Config frostbitten)
- `trinityPenetration` (Hit.cpp): writes built-in mods. after `blessingEffects` (r.defences)
- `saintsPicks` (Legendaries.cpp): writes saints, saintsPick
- `threeSaints` (Legendaries.cpp, if): writes built-in mods. after `blessingEffects` (r.defences); `saintsPicks` (saints, saintsPick)
- `frail` (EnemyDebuffs.cpp): writes built-in mods
- `whimsySignal` (Escapist.cpp): writes built-in mods
- `ignite` (Ailments.cpp): writes Config "ignited"; built-in mods; r.igniteChance; minionAilments. after `elementalAilments` (noElementalAilments)
- `infiltrationTypes` (EnemyDebuffs.cpp): writes Config "dealt a critical strike recently". after `collectConversions` (conversions); `damageRolls` (duringMultistrike); `saintsPicks` (saints); `threeSaints` (saintsPick)
- `sagesInsight` (Legendaries.cpp): writes Config "cursed by biting cold"; built-in mods. after `collectConversions` (conversions); `damageRolls` (duringMultistrike); `saintsPicks` (saints); `threeSaints` (saintsPick)
- `infiltrationEffects` (EnemyDebuffs.cpp): writes Config "infiltration effects", "intimidated"; built-in mods; infiltrations, infiltrationsSet. after `collectConversions` (conversions); `damageRolls` (duringMultistrike); `saintsPicks` (saints); `threeSaints` (saintsPick)
- `stackBuffs` (Buffs.cpp): writes Config "feline stimulant"; built-in mods
- `mysticMercury` (Rosa.cpp, if): writes Config "infiltration effects", "realm of mercury uptime"; built-in mods; r.realmUptime, r.manaCycle; rosaManaPerSecond (the Mana cycle's Mana consumed a second, read by `skillCosts`). after `blessingEffects` (r.defences); `infiltrationEffects` (infiltrations, infiltrationsSet); `damageRolls` (trinity)
- `lowestAttributeDirge` (Dirges.cpp): writes built-in mods
- `mysticSpread` (Buffs.cpp): writes built-in mods
- `crowdControl` (EnemyDebuffs.cpp): writes Config "blinded", "crowd control types", "marked", "paralyzed", "slowed", "taunted", "weakened"; built-in mods. after `blur` (Config blur)
- `ailmentsOnEnemy` (Ailments.cpp): writes ailments. after `collectConversions` (conversions); `elementalAilments` (noElementalAilments)
- `numbed` (Ailments.cpp, if): writes Config "numbed", "numbed stacks"; built-in mods. after `ailmentsOnEnemy` (ailments)
- `ailmentTypeCounts` (Ailments.cpp): writes Config "affected by ailments", "ailment types", "ailment types without freeze", "elemental ailment types". after `frostbite` (Config frostbitten, Config frozen); `ignite` (Config ignited, minionAilments); `ailmentsOnEnemy` (ailments)
- `firstFlake` (EnemyDebuffs.cpp, if): writes Config "frostbite rating"; r.frostbiteRating. after `frostbite` (Config frostbite rating, r.frostbiteRating); `ailmentTypeCounts` (ailments)
- `troopsAndMagi` (Troops.cpp, branch)
  - `troopMods` (Troops.cpp): writes command, levelFactor, magus, troopDb, troopTags
  - `magusTraits` (Magi.cpp): writes cannotUseUltimate, enhancedChance, magusCtx, merged, softStorm, tango, worldWithin. after `blessingEffects` (r.defences); `troopMods` (magus, troopDb, troopTags)
  - `troopUses` (Troops.cpp): writes Config "minions on the field", "troops summoned"; life, recasts. after `characterTiming` (characterRecovery)
  - `troopOverload` (Troops.cpp): after `troopUses` (life, recasts); `troopMods` (troopDb, troopTags)
  - `troopRotation` (Troops.cpp): writes r.magusEnhancedPerSecond, r.magusUltimatePerSecond, r.magusUsesPerSecond; magusCycle, n, perSecond, speeds. after `magusTraits` (cannotUseUltimate, enhancedChance, magusCtx, merged, softStorm, tango); `troopUses` (life, recasts); `troopMods` (magus, troopDb, troopTags)
  - `magusNourishment` (Magi.cpp): writes ultimateBonus. after `magusTraits` (enhancedChance, magusCtx); `troopMods` (magus, troopDb, troopTags); `troopRotation` (n, perSecond)
  - `troopSkillMods` (Troops.cpp): writes skillDbs. after `troopRotation` (n); `troopMods` (troopDb, troopTags)
  - `fullBloom` (Magi.cpp): after `troopMods` (magus, troopDb, troopTags); `magusTraits` (magusCtx); `troopRotation` (n); `troopSkillMods` (skillDbs); `magusNourishment` (ultimateBonus)
  - `euphoria` (Magi.cpp): after `magusTraits` (enhancedChance); `troopRotation` (n); `magusNourishment` (perSecond); `fullBloom` (skillDbs); `troopMods` (troopTags)
  - `troopHits` (Troops.cpp): writes Config "troop life lost"; r.averageHit, r.critChance, r.critHitRatio, r.critMultiplier, r.dps, r.hitDps, r.sheetRanges; critShare, perTroop, sheetCritChance, sheetCritMultiplier, sheetHit, yourCritDamage, yourRating. after `frostbite` (Config frostbitten); `firstFlake` (r.frostbiteRating); `collectConversions` (conversions); `damageRolls` (duringMultistrike, trinity); `magusTraits` (enhancedChance); `troopMods` (levelFactor, troopDb, troopTags); `mobilitySkills` (loopShare); `enemySide` (mainStatPerPoint, physicalTakenAsLightning); `troopRotation` (n); `euphoria` (perSecond, skillDbs); `sentryCounts` (sentries, sentry)
  - `troopAilments` (Troops.cpp): writes r.ailments, r.dps. after `magusTraits` (enhancedChance); `troopMods` (levelFactor, troopTags); `enemySide` (mainStatPerPoint); `troopRotation` (n); `troopHits` (perSecond, skillDbs)
  - `troopSheet` (Troops.cpp): writes r.castsPerSecond. after `troopAilments` (perSecond, r.dps, skillDbs); `troopMods` (command, levelFactor, magus, troopDb, troopTags); `troopHits` (critShare, perTroop, sheetCritChance, sheetCritMultiplier, sheetHit, yourCritDamage, yourRating); `magusTraits` (enhancedChance, magusCtx, worldWithin); `troopRotation` (n, speeds); `troopUses` (recasts)
- `castRate` (Speed.cpp): writes Config "explosions recently"; r.castsPerSecond; castInc, castMore. after `troopSheet` (r.castsPerSecond); `channelling` (channelRounds, spendsChannel); `mobilitySkills` (loopShare)
- `fixedCooldownCasts` (Speed.cpp): writes r.castsPerSecond (a support's set cooldown, Freezing Point: cast on it with no casting action, else capped by it). after `castRate` (r.castsPerSecond)
- `blessingTriggers` (Blessings.cpp): writes r.castsPerSecond; BlessingTriggerTiming, triggerInc, triggerMore, triggerTiming. after `blessingSources` (maxAgility, maxFocus, maxTenacity)
- `skillBuffStacks` (Buffs.cpp): writes Config "skill buff stacks"; terraCastRate
- `terra` (Terra.cpp, if): writes Config "terra charges consumed"; built-in mods. after `skillBuffStacks` (terraCastRate)
- `eruptions` (Terra.cpp): writes r.castsPerSecond. after `blessingTriggers` (r.castsPerSecond); `castRate` (castInc, castMore)
- `waveBursts` (SpellBurst.cpp): writes waveBurst, waveBurstPart. after `eruptions` (r.castsPerSecond); `terra` (terraCastRate)
- `spellSentries` (Sentries.cpp): writes r.castsPerSecond. after `eruptions` (r.castsPerSecond); `castRate` (castInc, castMore); `sentryCounts` (sentries, sentry)
- `spacetimeIllusion` (SpacetimeIllusion.cpp, if): writes built-in mods; r.castsPerSecond. after `spellSentries` (r.castsPerSecond); `castRate` (castInc); `sentryCounts` (sentry)
- `triggeredCasts` (Speed.cpp): writes r.castsPerSecond. after `spacetimeIllusion` (r.castsPerSecond); `sentryCounts` (sentry). A main skill not cast by hand (`s.neverByHand`) has no casts of its own (`castRate`); `triggeredMainCasts` adds the Mobility skill's triggers from Config "mobility casts per second", which `handMobilityDps` (SkillDps.cpp, around the whole calculation) sets from the Mobility skill's own pass
- `skillCosts` (Context.cpp): writes Config "life consumed recently", "life points consumed recently", "mana consumed recently". after `triggeredCasts` (r.castsPerSecond); `mysticMercury` (rosaManaPerSecond)
- `projectileCount` (Projectiles.cpp): writes Config "own projectile quantity", "unfired bolts"; r.doubleDamageChance, r.projectiles, r.quadrupleShare, r.tripleDamageChance, r.unfiredBolts; laterHit, multipleDamage, partProjectileHits, projectiles. after `triggeredCasts` (r.castsPerSecond); `tangleCount` (r.tangles); `castRate` (castInc); `escapistBombs` (throwsBombs)
- `projectileHits` (Projectiles.cpp): writes r.hitsPerCast. after `numbed` (Config numbed); `movementAndStacks` (jumps); `projectileCount` (laterHit, projectiles)
- `castWaves` (Channelling.cpp): writes built-in mods (damage increase per wave); r.barrageWaves, r.hitsPerCast; barrageWaves, projectiles (Blizzard's waves a cast, each a hit, and their timing for the Dummy). after `projectileHits` (r.hitsPerCast); `projectileCount` (projectiles); `channelling` (channelled); `castRate` (castInc, castMore)
- `shadowAttacks` (ShadowStrike.cpp, if): writes r.hitsPerCast. after `projectileCount` (projectiles)
- `ailmentDefs` (Ailments.cpp): writes AilmentDef, explosion, fight, kAilments
- `burningShot` (Ailments.cpp): writes built-in mods. after `ailmentDefs` (explosion)
- `afflictionEffect` (Ailments.cpp, if): writes built-in mods
- `maxAffliction` (Ailments.cpp): writes built-in mods. after `ailmentDefs` (fight)
- `trueFlame` (Ailments.cpp): writes built-in mods. after `ignite` (Config ignited); `ailmentDefs` (fight)
- `attackDps` (Attacks.cpp, branch)
  - `weaponHands` (Attacks.cpp): writes mainCfg, offCfg, weapons
  - `attackStrike` (Attacks.cpp): writes built-in mods; r.castsPerSecond, r.critChance, r.critHitRatio, r.critMultiplier, r.sheetRanges; Strike, pct, plain. after `frostbite` (Config frostbitten); `firstFlake` (r.frostbiteRating); `escapistBombs` (bombCritChance, throwsBombs); `collectConversions` (conversions); `damageRolls` (duringMultistrike, trinity); `mobilitySkills` (loopShare); `enemySide` (mainStatPerPoint, physicalTakenAsLightning); `projectileCount` (multipleDamage, partProjectileHits); `sentryCounts` (sentries, sentry); `shadowAttacks` (shadowCount); `weaponHands` (weapons)
  - `multistrike` (Attacks.cpp): writes r.critChance, r.critHitRatio, r.critMultiplier, r.multistrikeAttacks, r.sheetRanges; allTypes, flat, increment, msAtMax, msChance, msDamage, msExtraChance, msFull. after `frostbite` (Config frostbitten); `attackStrike` (Strike, pct, plain, r.castsPerSecond); `firstFlake` (r.frostbiteRating); `collectConversions` (conversions); `damageRolls` (duringMultistrike, trinity); `mobilitySkills` (loopShare); `weaponHands` (mainCfg, weapons); `enemySide` (mainStatPerPoint, physicalTakenAsLightning); `movementAndStacks` (movementSpeed); `projectileCount` (multipleDamage); `sentryCounts` (sentries, sentry)
  - `comboAttack` (Attacks.cpp, branch): writes Config "combo points consumed", "deterioration stacks", "marked", "spectral slash mark", "wilt stacks recently"; built-in mods; r.ailments, r.averageHit, r.castsPerSecond, r.components, r.critChance, r.critHitRatio, r.critMultiplier, r.deteriorationDps, r.deteriorationStacksPerSecond, r.dps, r.explosionDps, r.hitDps, r.reapingDps, r.sheetRanges. after `frostbite` (Config frostbitten); `crowdControl` (Config marked); `troopAilments` (r.ailments, r.dps); `attackStrike` (Strike, pct, plain, r.castsPerSecond); `multistrike` (duringMultistrike, flat, increment, msExtraChance, msFull, r.critChance); `firstFlake` (r.frostbiteRating); `troopHits` (r.hitDps); `shadowAttacks` (projectiles, r.hitsPerCast); `tangleCount` (r.tangles); `ailmentDefs` (AilmentDef, explosion, fight, kAilments); `channelling` (channelRounds, spendsChannel); `collectConversions` (conversions); `mobilitySkills` (loopShare); `enemySide` (mainStatPerPoint, physicalTakenAsLightning); `projectileCount` (multipleDamage); `elementalAilments` (noElementalAilments); `sentryCounts` (sentries, sentry); `terra` (terraCastRate); `damageRolls` (trinity); `weaponHands` (weapons)
  - `attackRate` (Attacks.cpp): writes r.castsPerSecond; attacksPerSecond, dpsAt100, mirage. after `mobilitySkills` (Config used attack mobility skill recently, mobilityInterval); `comboAttack` (r.castsPerSecond); `shadowAttacks` (r.hitsPerCast, shadowCount, shadowShare); `multistrike` (msDamage, r.multistrikeAttacks); `tangleCount` (r.tangles); `attackStrike` (bombCritChance, plain); `escapistBombs` (throwsBombs)
  - `attackParts` (Attacks.cpp): writes Config "steep strike chance"; r.averageHit, r.components, r.dps, r.hitDps; includedHits. after `channelling` (Config channeled stacks, barrageWaves, channelRounds, channelled, maxChannel, spendsChannel); `frostbite` (Config frozen); `comboAttack` (r.dps); `attackRate` (attacksPerSecond, dpsAt100); `multistrike` (msAtMax, msChance, msDamage); `projectileCount` (partProjectileHits); `attackStrike` (plain); `sentryCounts` (sentry)
  - `attackResults` (Attacks.cpp): writes Config "deterioration stacks", "wilt stacks recently"; r.ailments, r.baptismDps, r.deteriorationDps, r.deteriorationStacksPerSecond, r.dps, r.explosionDps, r.illOmenDps, r.reapingDps, r.sheet, r.sheetRanges, r.turbulenceDps. after `comboAttack` (Config deterioration stacks, Config wilt stacks recently, r.ailments, r.critChance, r.critMultiplier, r.deteriorationDps, r.reapingDps); `frostbite` (Config frostbitten); `vendettaSting` (Config incisive uptime, r.endlessBurst, r.endlessCasts, r.vendettaCastTime, r.vendettaCrit, r.vendettaExcessFactor, r.vendettaInterval, r.vendettaPhantomFactor, r.vendettaPhantoms, r.vendettaTriggers); `attackRate` (r.castsPerSecond); `attackParts` (includedHits, r.dps, r.hitDps); `shadowAttacks` (projectiles, r.hitsPerCast); `mysticMercury` (r.realmUptime); `tangleCount` (r.tangles, tangled); `ailmentDefs` (AilmentDef, explosion, fight, kAilments); `blessingTriggers` (BlessingTriggerTiming, triggerInc, triggerMore, triggerTiming); `blessingCounts` (agility, focus, tenacity); `blessingSources` (agilityBonus, fixedMax, maxAgility, maxFocus, maxTenacity); `castRate` (castInc, castMore); `channelling` (channelRounds, spendsChannel); `characterTiming` (characterRecovery); `collectConversions` (conversions); `multistrike` (flat); `illOmenRounds` (illOmen, illOmenCounted, omenRound); `mobilitySkills` (loopShare); `enemySide` (mainStatPerPoint); `elementalAilments` (noElementalAilments); `attackStrike` (plain); `terra` (terraCastRate); `damageRolls` (trinity)
- `spellBurst` (SpellBurst.cpp): writes burstRecharge, bursts. after `attackRate` (r.castsPerSecond); `tangleCount` (tangled)
- `spellBurstTiming` (SpellBurst.cpp, if): writes built-in mods; r.castsPerSecond, r.spellBurstCasts, r.spellBurstsPerSecond. after `attackRate` (r.castsPerSecond); `spellBurst` (burstRecharge, bursts); `waveBursts` (otherUsesCache)
- `contingencyMachines` (Escapist.cpp): writes machineCasts. after `spellBurstTiming` (overloadsPerSecond)
- `burstCritRating` (SpellBurst.cpp): after `spellBurstTiming` (r.spellBurstCasts, r.spellBurstsPerSecond)
- `forkingThunder` (Projectiles.cpp): writes Config "projectiles generated recently", "remaining forks". after `spellBurstTiming` (r.castsPerSecond, r.spellBurstCasts, r.spellBurstsPerSecond)
- `spellHit` (Hit.cpp): writes r.factors; addedMax, addedMin, baseAvg, hitCtx, hitShares, inc, mainStat, perHitBase. after `situationDefaults` (Config currents targets); `frostbite` (Config frostbitten); `firstFlake` (r.frostbiteRating); `blessingEffects` (blessingsConsumed); `enemySide` (mainStatPerPoint, physicalTakenAsLightning); `waveBursts` (waveBurst, waveBurstPart)
- `hitPortions` (Hit.cpp): writes r.factors. after `frostbite` (Config frostbitten); `firstFlake` (r.frostbiteRating); `collectConversions` (conversions); `comboAttack` (duringMultistrike); `spellHit` (hitShares); `enemySide` (physicalTakenAsLightning); `saintsPicks` (saints); `threeSaints` (saintsPick); `damageRolls` (trinity)
- `spellCrit` (Hit.cpp): writes r.averageHit, r.critChance, r.critHitRatio, r.critMultiplier, r.factors; castDamage, castsLanding, onCrit. after `spellBurstTiming` (r.castsPerSecond); `comboAttack` (r.critChance, r.critHitRatio, r.critMultiplier); `hitPortions` (hitShares, r.factors); `shadowAttacks` (r.hitsPerCast); `projectileCount` (multipleDamage, r.quadrupleShare, r.tripleDamageChance); `spellHit` (baseAvg)
- `burstCasts` (SpellBurst.cpp, if): after `situationDefaults` (Config currents targets); `spellBurstTiming` (burstRecharge, castsPerBurst, overloadsPerSecond, r.castsPerSecond, r.spellBurstCasts, r.spellBurstsPerSecond); `spellHit` (addedMax, addedMin, hitCtx, inc, perHitBase); `spellBurst` (bursts); `spellCrit` (castDamage, castsLanding); `waveBursts` (waveBurst, waveBurstPart)
- `machineHits` (Escapist.cpp): after `burstCasts` (castDamage, castsLanding); `contingencyMachines` (machineCasts)
- `channelledParts` (Channelling.cpp): writes extraAilmentHits, extraDamage, extraHits, firstHits. after `shadowAttacks` (r.hitsPerCast)
- `channelledSpell` (Channelling.cpp, if): after `channelling` (Config channeled stacks, channelRounds, channelled, maxChannel, spendsChannel); `spellBurstTiming` (r.castsPerSecond); `spellHit` (addedMax, addedMin, baseAvg, hitCtx); `machineHits` (castDamage, castsLanding); `channelledParts` (extraAilmentHits, extraDamage, extraHits, firstHits); `projectileCount` (laterHit)
- `spellDps` (Hit.cpp): writes Config "deterioration stacks", "wilt stacks recently"; r.actionsPerSecond, r.ailments, r.deteriorationDps, r.deteriorationStacksPerSecond, r.dps, r.explosionDps, r.hitDps, r.illOmenDps, r.reapingDps, r.rippleDps, r.sheet, r.sheetRanges, r.turbulenceDps. after `attackResults` (Config deterioration stacks, Config wilt stacks recently, r.ailments, r.deteriorationDps, r.dps, r.reapingDps, r.sheet, r.turbulenceDps); `frostbite` (Config frostbitten); `vendettaSting` (Config incisive uptime, r.endlessBurst, r.endlessCasts, r.vendettaCastTime, r.vendettaCrit, r.vendettaExcessFactor, r.vendettaInterval, r.vendettaPhantomFactor, r.vendettaPhantoms, r.vendettaTriggers); `spellCrit` (r.averageHit, r.critChance, r.critMultiplier, r.factors); `spellBurstTiming` (r.castsPerSecond); `attackParts` (r.hitDps); `shadowAttacks` (projectiles, r.hitsPerCast); `tangleCount` (r.tangles, tangled); `projectileCount` (r.unfiredBolts); `ailmentDefs` (AilmentDef, explosion, fight, kAilments); `blessingTriggers` (BlessingTriggerTiming, triggerInc, triggerMore, triggerTiming); `blessingCounts` (agility, focus, tenacity); `blessingSources` (agilityBonus, fixedMax, maxAgility, maxFocus, maxTenacity); `spellHit` (baseAvg); `channelledSpell` (castDamage, castsLanding, extraAilmentHits, extraDamage, extraHits, firstHits); `castRate` (castInc, castMore); `channelling` (channelRounds, spendsChannel); `characterTiming` (characterRecovery); `collectConversions` (conversions); `illOmenRounds` (illOmen, illOmenCounted, omenRound); `spacetimeIllusion` (illusionWeight); `mobilitySkills` (loopShare); `enemySide` (mainStatPerPoint); `elementalAilments` (noElementalAilments); `sentryCounts` (sentry); `terra` (terraCastRate); `damageRolls` (trinity)
