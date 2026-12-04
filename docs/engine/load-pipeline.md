# Loading a build's steps (loadBuild)

`loadBuild` (engine/src/Build.cpp) makes a `LoadContext` (engine/src/LoadContext.h) from the build file and runs
`LoadContext::run`: 38 steps in a fixed order, each a member function in its source's file under engine/src/load/.
They were one 1,600-line function until 2026-11-09; the split changed no result (every build's mods, Config, lines and
BuildState fields compared bit for bit, at 17 digits).

## Where things are
- `LoadContext.h`: the constants and types the files share (`kBaseSkillLevel`, `kCanvasStarDamage`, `LineOptions`,
  `CommandBurst`), the helpers they share (`addLine`, `addLines`, `arr`, `cardTags`, `levelText`, `firstCore`; defined
  in Build.cpp), and `LoadContext`: the values one step sets and a later one reads, grouped by the file of the step
  that sets them, then each file's steps.
- `Build.cpp`: the shared helpers, `LoadContext::run` (the order: one line per step, with its file), `loadBuild`, and
  the rest of the file as it was (`inactiveGrafts`, `loadBuildFile`, the Activation Medium groups).
- `load/*.cpp`, one source each, with the helpers only that file uses in its anonymous namespace: Config (the user's
  Config, and the flags and values the build sets in it), Gear (weapons, worn items, Energy, Realm Beyond Reach),
  Talents, Hero (traits, Hero Memories, Alternate Spacetime, Special Ammo, Cold Pulse, Rehan's Anger), Slates,
  Pactspirits, Follower, Skills (slots, the main skill and its supports, triggered skills, Empower buffs, Elixirs,
  passives and auras, Focus strikes, the skills Spell Burst casts; `loadMainSkillCard`, `loadSupports`, ...), Minions
  (Synthetic Troops and Spirit Magi: `loadTroops`, `loadMagus`, Bond, Command, Merging Stream).

## Adding a source or a mechanic
- New content needs parser patterns, not code (CLAUDE.md). A new step goes in its source's file, is declared in
  LoadContext.h under that file's heading, and is called from `run` where what it reads is already loaded.
- A value a later step needs becomes a member, declared under the file of the step that sets it; everything else stays
  a local of the step. A helper used by one file stays in that file's anonymous namespace; one used by several goes to
  Build.cpp, declared in LoadContext.h.
- No function over about 400 lines (CLAUDE.md, "Compile time").

## Rules for the order
1. Lines first, skills last: a skill's level counts every "+X Skill Level" mod, so every step that adds the build's own
   lines (talents, traits, gear, slates, Pactspirits, Hero Memories, follower, the Config's extra lines) comes before
   `skillSlots`.
2. A step marked "reads mods" queries the ModDB (or `b.lines`): it sees the lines of every step before it, none after.
3. Config: the user's flags and values are copied in first (`readConfig`); later steps mostly write with `try_emplace`,
   so the user's own value wins. What a step writes is read by later steps (listed) and by every mod whose condition or
   "per" names it (not listed).
4. `b` (BuildState) fields and LoadContext members one step writes and a later one reads are listed.
5. Some steps load another build whole, with a LoadContext of its own: `specialAmmoSlots`, `coldPulseTrait`,
   `rehansAnger`, `mergingStream`, `focusStrikeSkills` and `spellBurstSkillUses`.
6. Sealed Life is known only from the seals (Defence.cpp, after the whole load). When a "+X Skill Level" line counts it
   ("for every 16% Life Sealed", Phantom) and Config "life sealed" does not set it, `loadBuild` loads the build twice:
   the second time with the first load's Sealed Life in Config.

## The steps, in order
"after X (a, b)": this step reads a, b, which X wrote last. Worked out from the code with a script; what the helpers
outside the steps read and write (`loadWeaponItem`, `loadTroops`, ...) is not all listed.

- `filledValues` (Filled.cpp): reads only the build file; writes `b.filled` (nothing else reads it)
- `readConfig` (Config.cpp): writes cfg
- `weaponConditions` (Gear.cpp): writes Config "holding a one-handed weapon", "holding a shield", "holding a two-handed weapon", "off-hand slot empty", "only 1 ring equipped", "unique type of weapon equipped", "wielding a wand or tin staff"
- `enemyConfig` (Config.cpp): writes b.enemy.armorNonPhysical, b.enemy.armorPhysical, b.enemy.resistance
- `talentTrees` (Talents.cpp): writes mods (lines)
- `heroTraits` (Hero.cpp): writes mods (lines)
- `wornGear` (Gear.cpp): writes mods (lines); b.auraExtras, b.characterLevel, b.lines; energy, wornItems; reads mods (every line-adding step before it)
- `divinitySlates` (Slates.cpp): writes mods (lines); b.lines; reads mods (every line-adding step before it)
- `pactspiritLines` (Pactspirits.cpp): writes mods (lines)
- `heroMemories` (Hero.cpp): writes mods (lines)
- `followerLines` (Follower.cpp): writes Config "follower max spell burst", "follower steep strikes recently", "follower sweep slashes recently", "projectile amplification"; mods (lines); b.externalAilments
- `extraLines` (Config.cpp): writes mods (lines)
- `skillSlots` (Skills.cpp): writes b.main; skills; reads mods (every line-adding step before it)
- `realMainSkill` (Skills.cpp): writes EmpowerBuff, empowerBuffs, realMain. after `skillSlots` (b.main, skills)
- `gearCurses` (Skills.cpp): writes Config "has minions", "has synthetic troops". after `skillSlots` (skills)
- `auraAllies` (Skills.cpp): writes Config "allies affected", "gains tenacity blessing", "has terra skill", "moved recently", "stands still to trigger gear skills", "you are ignited"; reads mods (every line-adding step before it). after `skillSlots` (skills)
- `ignitedSelf` (Config.cpp): writes Config "you are ignited"; reads mods (every line-adding step before it)
- `realmBeyondReach` (Gear.cpp): writes Config "corrosion affixes"; mods (lines); reads mods (every line-adding step before it). after `wornGear` (wornItems)
- `triggeredSkills` (Skills.cpp): writes Config "cursed"; mods (lines); b.curses, b.lines; reads mods (every line-adding step before it). after `realMainSkill` (EmpowerBuff, empowerBuffs); `skillSlots` (skills)
- `activeSkillCards` (Skills.cpp): writes Config "cursed", "focus skill in active slot"; mods (lines); b.activeSkills, b.curseTimings, b.curses, b.externalAilments, b.externalDebuffs, b.installedCurses, b.installedEmpowers, b.lines, b.main, b.mobility, b.skillLevelMakeup, b.skillLevels; reads mods (every line-adding step before it). after `triggeredSkills` (b.curses, empowerBuffs); `skillSlots` (b.main, skills); `realMainSkill` (EmpowerBuff, realMain)
- `mainSkillTags` (Skills.cpp): writes Config "different warcries cast"; mods (lines); reads mods (every line-adding step before it). after `activeSkillCards` (b.main); `skillSlots` (skills)
- `handMobilitySkill` (Skills.cpp, 2026-12-04; runs after `intervalMedium`): writes b.handMobility (loads the build with the Mobility skill as the skill, "real_main" set). after `activeSkillCards` (b.main.neverByHand, b.mobility); `realMainSkill` (realMain); `skillSlots` (skills). `rehansAnger` reads it (the Mobility skill fills Rage)
- `alternateSpacetime` (Hero.cpp): writes mods (lines). after `activeSkillCards` (b.main)
- `elixirSkills` (Skills.cpp): writes b.elixirs, b.lines; reads mods (every line-adding step before it). after `skillSlots` (skills)
- `passiveSkills` (Skills.cpp): writes Config "affected by origin of spirit magus", "empower or defensive skills affecting you", "focus skill in passive slot"; mods (lines); b.lines, b.sealedSkills, b.skillLevelMakeup, b.skillLevels; FocusPassive, auras, focusPassives; reads mods (every line-adding step before it). after `activeSkillCards` (b.main); `skillSlots` (skills)
- `auraCount` (Skills.cpp): writes Config "auras"; aurasSet. after `passiveSkills` (auras)
- `empowerUptime` (Skills.cpp): writes Config "crimson tide", "cursed", "warcries cast recently"; mods (lines); b.buffUptimes, b.lines, b.main, b.sealedSkills, b.summonCycles; commandBursts; reads mods (every line-adding step before it). after `activeSkillCards` (b.main, empowerBuffs); `realMainSkill` (EmpowerBuff); `skillSlots` (skills)
- `bond` (Minions.cpp): writes Config "having bond", "stack of bond"; reads mods (every line-adding step before it). after `empowerUptime` (b.lines)
- `syntheticTroops` (Minions.cpp): writes Config "command", "synthetic troop max life", "synthetic troop minions"; mods (lines); b.skillLevels; reads mods (every line-adding step before it). after `gearCurses` (Config has synthetic troops); `activeSkillCards` (b.activeSkills); `empowerUptime` (b.main, commandBursts); `passiveSkills` (b.skillLevels); `skillSlots` (skills)
- `mergingStream` (Minions.cpp): writes mods (lines); b.magi.cap, b.magi.inMap, b.magi.empowerDown, b.magi.growthStages, b.magi.merged, b.magi.vigilantPlain; reads mods (every line-adding step before it). after `empowerUptime` (b.main); `skillSlots` (skills)
- `situationFlags` (Config.cpp): writes Config "cast terra at full charges", "curses on enemy", "moved recently", "renown stacks", "sentry skill cast recently", "stalker active", "standing still while attacking", "used restoration skill recently", "weakness infiltration minion bug"; mods (lines); reads mods (every line-adding step before it). after `activeSkillCards` (b.curses, b.mobility); `empowerUptime` (b.main); `skillSlots` (skills)
- `specialAmmoSlots` (Hero.cpp): writes b.skillLevels, b.specialAmmo. after `empowerUptime` (b.main); `skillSlots` (skills)
- `coldPulseTrait` (Hero.cpp): writes Config "cold pulse hits recently"; b.coldPulse, b.externalAilments; reads mods (every line-adding step before it). after `realMainSkill` (realMain); `skillSlots` (skills)
- `rehansAnger` (Hero.cpp): writes b.burst, b.burstTriggers; reads mods (every line-adding step before it). after `empowerUptime` (b.main); `realMainSkill` (realMain); `skillSlots` (skills)
- `focusStrikeSkills` (Skills.cpp): writes b.focusStrikes, b.main; reads mods (every line-adding step before it). after `empowerUptime` (b.main); `passiveSkills` (FocusPassive, focusPassives); `realMainSkill` (realMain); `skillSlots` (skills)
- `instructions` (Skills.cpp, 2026-11-22; runs after `fullDpsNumbed`): writes Config "instructions per trigger"; mods (lines); b.lines; reads mods, and loads and calculates each skill on Activation Medium: Critical Strike / Channel (not in those passes: "instructions_only"). after every line-adding step
- `spellBurstSkillUses` (Skills.cpp): writes b.otherSkillUses; reads mods (every line-adding step before it). after `focusStrikeSkills` (b.main); `realMainSkill` (realMain); `skillSlots` (skills)
- `recentlyLines` (Config.cpp): writes Config "auras", "moving while attacking"; reads mods (every line-adding step before it). after `situationFlags` (Config standing still while attacking); `auraCount` (aurasSet); `skillSlots` (skills)
- `dualWielding` (Config.cpp): writes Config "dual wielding"
- `lifeAndManaStates` (Config.cpp): writes Config "enemy at full life", "enemy at low life", "enemy at low life or full life", "full energy shield", "full life", "full mana", "low energy shield", "low life", "low mana"; reads mods (every line-adding step before it)
- `supportSlotEnergy` (Config.cpp): writes Config "energy", "energy spent", "remaining energy"; reads mods (every line-adding step before it). after `focusStrikeSkills` (b.main); `wornGear` (energy); `skillSlots` (skills)
