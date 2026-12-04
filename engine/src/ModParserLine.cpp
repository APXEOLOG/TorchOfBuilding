// parseUncached(): one line, not cached. Lines read whole first (ModParserRaw.cpp), then preprocess() and the
// whole-line rules, conditions and per clauses, and rules() on each part of the line.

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

// Lines recognised as having no effect on damage: defence, utility and descriptive skill text.
const std::vector<Re>& inertPatterns() {
    static const std::vector<Re> k = {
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
           // Vendetta's Sting and Swift Stalk: load/Hero.cpp puts Vendetta / Endless Vendetta in the third slot.
           R"(replace the skill in the third slot with vendetta$|replace vendetta with endless vendetta$|)"
           // Gargoyle Horn (Special Ingredient): Block Chance and the self damage after a block, no DPS on the dummy.
           R"(additionally increases block chance by .*mitigated damage every second after each successful block$|)"
           // Prophecy of Revelation: load/Talents.cpp swaps the 4th page's talents (owner, 2026-11-10).
           R"(replaces some talents on the no\. 4 activated talent panel|)"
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
           // No DPS effect on the dummy (2026-12-01): defensive or for allies only, other targets (the dummy is one),
           // movement, the UI, tlidb's placeholders, headers whose effect is in the lines after them, and limits the loader
           // or the engine reads itself (cooldownLimits; kElectricFieldPerStack, kThundercloudMaxFrequencyStacks).
           R"(^#skillstone, \d+, affix#$|^click it again(?: while casting to interrupt)?\.?$|)"
           R"(^can only be used when a non-channeled, non-mobility, or main melee attack skill is equipped\.?$|)"
           R"(^at the end of the skill channeling, generates an area that follows the caster\. sentries within this area gain euphoria:$|)"
           R"(^sentry grants euphoria to nearby allies within [\d.]+ ?m:$|^summon trog \d+(?:st|nd|rd|th) general:$|)"
           R"(^when casting the supported skill, gains the buff:$|)"
           R"(^cooldown cannot be (?:reduced below|increased above) [\d.]+ ?s\.?$|)"
           R"(^each channeled stack grants \+?[\d.]+ ?s electric field duration\.?$|)"
           R"(^thundercloud's attack frequency reaches max at \d+ channeled stacks\.?$|^thundercloud attacks up(?: to \d+ targets?)?\.?$|)"
           R"(^-[\d.]+% all max resistances for [\d.]+ ?s$|)"
           R"(^-[\d.]+% additional damage dealt by enemies (?:outside the circle as the buff lasts|within [\d.]+ ?m nearby)$|)"
           R"(^\+?[\d.]+% reaping duration for the follower and allies$|)"
           R"(^marked rain of arrows' explosion deals a small amount of attack fire damage to you\. each skill can only hit once$|)"
           R"(^no more thunderbolts will be generated after reaching the upper limit\.?$|)"
           R"(^the replenished barrage wave will not trigger this effect$|^the skill triggered by this effect won't trigger this effect again$|)"
           R"(^the skill and some mobility skills share the same cooldown\.?$|^(?:the supported skill )?can now be triggered$|)"
           R"(^(?:the supported skill )?can now only hit 1 enemy$|^(?:the supported skill )?does not take effect on other allies$|)"
           R"(^(?:the supported skill )?gains [\d.]+ charging progress when suffering a severe injury$|)"
           R"(^deals damage to the target and all other enemies that have serpent bind\.?$|)"
           R"(^when there are no enemies within [\d.]+ ?m, the supported skill cannot consume demolisher charge$|)"
           R"(^after the supported skill hits an enemy, blinks to the enemy\.(?: effect)?$|)"
           // Event Media (owner, 2026-11-22): SkillDps renews what they cast from the event's rate, by the Medium's name.
           R"(^triggers the supported skill (?:when suffering a severe injury|upon gaining demolisher charge|)"
           R"(when activating spell burst|when resonance is activated)$|)"
           // Lock On / Track's lock: the dummy is one enemy, always locked on. Still Attack and Motionless use the skill
           // while standing still (Speed.cpp); Still Attack's Willpower is added by the loader.
           R"(^locks on enemies within [\d.]+ ?m when you use the supported skill$|^always locks on enemies within [\d.]+ ?m\.?$|)"
           R"(^automatically use the supported attack skill to continuously attack the nearest enemy within [\d.]+ ?m(?: while standing still)?$|)"
           R"(^automatically and continuously cast the supported skill at the nearest enemy within [\d.]+ ?m(?: while standing still)?$|)"
           R"(^(?:the supported skill )?is supported by lv\. \d+ willpower$|)"
           // Activation Medium: Tangle casts the skill as a Spell Tangle (the flag); its extra Tangle is read below.
           R"(^when the number of tangles within [\d.]+ ?m is below the upper limit, triggers the supported skill, creating it in the form of a tangle$|)"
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
           // "[+1 Max Youga Count in the Universe]": a fourth trait at level 5, which the Hero editor adds to the nodes.
           R"(most believe activating three traits is the absolute ceiling\b|\+1 max youga count in the universe|)"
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
        // Cruelty's stacks for defeating an enemy: the dummy is never defeated (its Elite chance: ModParserWholeGear).
        re(R"(^gains \d+ stacks? of buffs upon defeating an enemy$)"),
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
           // Selena: placement, the medium's exclusivity and the Dance Step timer.
           R"(^the main terra skill is always centered on you and follows you$|)"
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
           R"(^the projectile lasts for [\d.]+ ?s$|)"   // Star Stalker's own projectile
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
        // A support giving or taking a tag ("The supported skill now has the Projectile tag", "becomes an Empower
        // Skill", "Removes the Area tag from the supported skill"): the loader reads it from the card
        // (supportTagChange). Tags the engine has no name for (Hit, Damage Over Time) are not passed over.
        re(R"(^(?:now )?(?:has|gains) the (?:projectile|chain|mobility|persistent|empower|channeled|area|melee|ranged|)"
           R"(spell|attack|horizontal|parabolic|cold|fire|lightning|erosion|physical) tag\.?)"
           R"((?: wind blade quantity is not affected by projectile quantity bonuses)?$|)"
           R"(^becomes an? (?:empower|channeled) skill\.?$|)"
           R"(^removes the \w+ tag from the supported skill$)"),
        // Groundshaker: Wrathful Vault: the jump is the skill's cast (as a Mobility skill, or all the time when the main
        // skill is not cast by hand); the skill is never triggered by anything in the engine.
        re(R"(^is now cast when jumping forward and creates fissures upon landing\. the supported skill can no longer be triggered$)"),
        // Psychic (owner, 2026-12-04): "+X% additional Damage Over Time against enemies with Max Affliction. Lasts for 4 s.
        // Only takes effect once on each enemy": up the first seconds against the one dummy, so off (it would count in a
        // Cold Start run only, which does not add it yet).
        re(R"(against enemies with max affliction\. lasts for [\d.]+ ?s\. only takes effect once on each enemy)"),
        // Violent Blast's "The skill triggered by this effect won't trigger this effect again": the one repeat a crit
        // gives (CalcContext::triggeredCasts).
        re(R"(^the skill triggered by this effect won't trigger this effect again$)"),
        // A prism's "Gains 1 Lv. 1 random curse for 5 s after casting a Curse Skill": the curse is on you (owner, 2026-12-04:
        // curses on the player follow no curse limit), so it is defensive only.
        re(R"(^gains \d+ lv\. \d+ random curses? for [\d.]+ ?s after casting a curse skill$)"),
        // A Memory Revival affix's hero restriction ("Hero Trait Exclusive: Scent Weaver Sage|Licorice Note").
        re(R"(^hero trait exclusive: .*$)"),
    };
    return k;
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

// The rules tried on each part of a line once its conditions and per clause are taken off, in their three parts:
// the first rule that matches wins, so the order of the parts (and of the rules in each) matters.
const std::vector<Rule>& rules() {
    static const std::vector<Rule> kRules = [] {
        std::vector<Rule> r;
        addOffenceRules(r);   // ModParserRulesOffence.cpp
        addDefenceRules(r);   // ModParserRulesDefence.cpp
        addAilmentRules(r);   // ModParserRulesAilments.cpp: the broadest damage lines last
        return r;
    }();
    return kRules;
}

// Whole lines matched before the condition and per clauses are taken off, which would split them, in four parts
// tried in order (the first rule that matches wins).
const std::vector<Rule>& wholeLineRules() {
    static const std::vector<Rule> kRules = [] {
        std::vector<Rule> r;
        addBlessingLineRules(r);   // ModParserWholeBlessings.cpp
        addHeroLineRules(r);       // ModParserWholeHeroes.cpp
        addMinionLineRules(r);     // ModParserWholeMinions.cpp
        addGearLineRules(r);       // ModParserWholeGear.cpp
        return r;
    }();
    return kRules;
}

namespace {

// What parseUncached takes off a line before it reads the line's parts, shared by its steps below.
struct Clauses {
    std::vector<Condition> conditions;
    std::smatch m;
    // Set by "... for Projectile and Beam Skills" (skills with either tag), and by "Fervor gains an additional base
    // effect: ..." and "... This effect is affected by Fervor Effect".
    TagMask anyTags = 0;
    std::string effectStat, effectFlag;
    // "Stacks up to N times" and caps.
    std::optional<double> maxStacks;
    std::optional<double> limit;
};

// parseUncached's steps, each true once it has read the line (`result` is then the answer). Cut for compile time:
// MSVC's optimizer is superlinear in a function's size (CLAUDE.md, "Compile time"). Put new rules in a step, or a
// new one, not in parseUncached itself.

// Whole lines: fixed lines, lines with no DPS effect and the whole-line rules.
TOB_NOINLINE bool readWholeLine(const std::string& s, ParseResult& result, const std::string& source) {
    // A Spirit Magus' own Enhanced Skill damage (before the fixed patterns, which would stop at "enhanced").
    static const Re kSpiritMagusEnhanced = re(R"(^\+?\(?(?:[\d.]+–)?([\d.]+)\)?% additional (?:\w+ )?spirit magus enhanced skill damage\b.*$)");
    if (std::smatch em; rxMatch(s, em, kSpiritMagusEnhanced)) {
        Mod mod = make("Damage", ModType::Additional, std::stod(em[1].str()));
        mod.requiredTags = bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | bit(SkillTag::EnhancedSkill);
        mod.source = std::string(source);
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return true;
    }
    if (tryFixed(s, result, source)) return true;
    // Whole lines with no DPS effect whose later sentence would otherwise parse on its own. Centralize: "Consumes half
    // of current Fervor Rating when hit. -0.8% additional damage per 1 point consumed" (the dummy never hits you).
    // Brisk Wind and Stoneskin are Defensive skills (tlidb: Evasion and Movement Speed; absorbing damage taken) triggered
    // by moving, which the dummy test never does; mobility skill charges only change how often one can be used.
    static const Re kInertWhole = re(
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
    static const Re kDummyRules = re(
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
        // Recalled Projectiles hit the dummy again anyway (owner); Stasis Vault is taken as up while Config says so.
        R"(projectiles track enemies within the range of stasis vault when recalled|)"
        R"(upon recall, projectiles extend stasis vault duration by [\d.]+ ?s\b.*|)"
        // Supreme Descent's own cooldown (a Mobility Skill) and Absolute Dominion (the dummy takes no action anyway).
        R"(the further the current chains of enslavement links are below the maximum limit, the more the cooldown reduction effect\b.*|)"
        R"(supreme descent also inflicts absolute dominion\b.*|)"
        // Purgatory: one at a time, following you, cast whenever a charge is ready (its uptime is worked out in SkillDps);
        // Dress Licker's +30% is the enemies' own Fire Damage (owner).
        R"(purgatory's upper limit becomes 1\b.*|attempts to auto-cast purgatory when\b.*|)"
        // Selena's Bard (owner, 2026-11-10): the switch itself (Config "loud song"), what Bard forbids or moves.
        R"(click the trait slot to switch between bard and loud song|)"
        R"(in the bard state, attack channeled skills and attack mobility skills cannot be used|)"
        R"(in the bard state, the main skill is auto channeled while moving|)"
        R"(the bubble leaves a tide where it bursts and at the feet of enemies it collides with\b.*|)"
        R"(in the bard state, the bubble no longer leaves a tide; instead, you will leave a tide along your path\b.*|)"
        R"(after losing all tides, automatically switch to bard|)"
        // Erika's Lightning Shadow: the trait skill's reset (owner, 2026-11-10: Electrify is held at max).
        R"(click the trait skill again to reset the effect|)"
        R"([+-]?[\d.]+% additional fire damage for enemies within the range of purgatory|)"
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
    static const Re kRulings = re(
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
        // Rosa's Holy Domain support slot: an Activation Medium there casts it by itself (owner, 2026-11-10); the
        // Domain is held up anyway.
        R"(gains a skill slot, in which a support skill or activation medium support skill can be installed to support trait skill (?:holy domain|charge calling)|)"
        // Moto's Mechanical Parts are picked up by themselves (Charge Calling).
        R"(player will automatically pick up nearby mechanical parts|)"
        // The dummy is an Elite: effects that only pick Elites as targets.
        R"(massive fangs only target elites)$)");
    if (rxMatch(s, kInertWhole) || rxMatch(s, kDummyRules) || rxMatch(s, kRulings)) {
        result.ok = true;
        result.inert = true;
        return true;
    }
    for (const Rule& rule : wholeLineRules()) {
        std::smatch wm;
        if (!rxMatch(s, wm, rule.pattern)) continue;
        if (!rule.build(wm, result.mods, result.error)) return true;
        for (Mod& mod : result.mods) {
            mod.source = source;
            // A Blessing source's rate: "<trigger>|0|<stacks>" -> "<trigger>|<interval>|<stacks>".
            if (const auto bar = mod.group.find("|0|"); result.interval > 0 && mod.stat.find("BlessingSource") != std::string::npos &&
                                                        bar != std::string::npos)
                mod.group.replace(bar, 3, std::format("|{:g}|", result.interval));
            // True Body's interval: "true body|0" -> "true body|<interval>" (1 s when the line has none).
            if (mod.stat == "NumbedOwnStacks" && mod.group == "true body|0")
                mod.group = std::format("true body|{:g}", result.interval > 0 ? result.interval : 1.0);
        }
        // "..., the supported skill deals ..." in the middle of the line.
        if (s.find("the supported skill") != std::string::npos) result.supportScoped = true;
        result.ok = true;
        return true;
    }
    return false;
}

// Rewrites, reaps, sources, Multistrike and leading conditions.
TOB_NOINLINE bool readLeadingClauses(std::string& s, ParseResult& result, const std::string& source, Clauses& clauses) {
    std::vector<Condition>& conditions = clauses.conditions;
    std::smatch& m = clauses.m;
    TagMask& anyTags = clauses.anyTags;
    std::string& effectStat = clauses.effectStat;
    std::string& effectFlag = clauses.effectFlag;
    // "+35% additional damage for Projectile and Beam Skills": skills with either tag.
    static const Re kForTwoKinds = re(R"(^(.*) for (\w+) and (\w+) skills$)");
    if (rxMatch(s, m, kForTwoKinds)) {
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
    static const Re kForKind = re(
        R"(^(.*?% (?:additional )?)(.*?)(damage|resistance penetration|penetration|critical strike rating|attack and cast speed|)"
        R"(attack speed|cast speed) for (\w+) skills$)");
    // Cast Speed for Sentry Skills only places Sentries (owner, 2026-10-30): left for its inert rule.
    if (rxMatch(s, m, kForKind) && !(m[4].str() == "sentry" && m[3].str().ends_with("speed")))
        s = m[1].str() + m[4].str() + " " + m[2].str() + m[3].str();
    // Two or three skill tags: "+20% Attack Speed for Attack Projectile Skills", "+20% Cast Speed for Spell Projectile
    // Skills" (Archery Bond), "+15% additional damage for Attack Horizontal Projectiles" (Dual Kismet: Star-Chasing
    // Arrow): skills with every tag named, as "+20% Attack Projectile Attack Speed". Only when each word is a tag.
    static const Re kForTags = re(
        R"(^(.*?% (?:additional )?)(.*?)(damage|critical strike rating|attack and cast speed|attack speed|cast speed) )"
        R"(for ((?:\w+ ){1,2})(?:(projectile)s|(\w+) skills)$)");
    if (rxMatch(s, m, kForTags)) {
        const std::string tags = m[4].str() + (m[5].matched ? m[5].str() : m[6].str());
        bool allTags = true;
        for (std::size_t from = 0; from < tags.size();) {
            const std::size_t to = std::min(tags.find(' ', from), tags.size());
            allTags = allTags && skillTagFromString(tags.substr(from, to - from)).has_value();
            from = to + 1;
        }
        if (allTags) s = m[1].str() + tags + " " + m[2].str() + m[3].str();
    }
    // "Damage penetrates 35% Elemental Resistance of Frostbitten enemies": a condition on the target.
    static const Re kPenOf = re(R"(^(damage penetrates .*resistance) of (\w+) enemies$)");
    if (rxMatch(s, m, kPenOf)) s = m[1].str() + " against " + m[2].str() + " enemies";

    // Vow's Grasp (owner, 2026-11-05): exactly 1 Aura.
    static const Re kOneAura = re(R"( when the character is only affected by 1 aura$)");
    if (rxSearch(s, m, kOneAura)) {
        conditions.push_back({"", false, "auras", 1.0});
        conditions.push_back({"", true, "auras", 2.0});
        s = trim(m.prefix().str());
    }
    // Precise: Concentrated: "The supported skill +35% Aura Effect when the character is affected by no more than 2
    // Auras": the build's Aura count (load/Skills.cpp, Config "auras"), as Vow's Grasp's.
    static const Re kAtMostAuras = re(R"( when the character is affected by no more than (\d+) auras?$)");
    if (rxSearch(s, m, kAtMostAuras)) {
        conditions.push_back({"", true, "auras", std::stod(m[1].str()) + 1.0});
        s = trim(m.prefix().str());
    }
    // Strayed Healer's Waistguard (owner, 2026-11-05): true unless the build has a Restoration Skill (Build.cpp).
    static const Re kNoRestoration = re(R"( if you haven't used any restoration skills recently$)");
    if (rxSearch(s, m, kNoRestoration)) {
        conditions.push_back({"used restoration skill recently", true});
        s = trim(m.prefix().str());
    }

    // "for combo <stage>", left by preprocess wherever it sits in the line: true while that stage is worked out.
    static const Re kComboStage = re(R"( for combo (starter \d|starter|finisher)\b)");
    if (rxSearch(s, m, kComboStage)) {
        conditions.push_back({"combo " + m[1].str()});
        s = trim(m.prefix().str() + m.suffix().str());
    }

    // Reap sources: "Reaps 0.3 s of Damage Over Time when the skill hits. The effect has a 6 s Recovery
    // Time against the same target". Matched before the generic condition clauses, which would read
    // "against the same target" as a condition. Mod value = seconds reaped; group = "<trigger>|<recovery s>".
    static const Re kReap = re(
        R"(^reaps (\d+(?:\.\d+)?) ?s of (?:all )?damage over time (when (?:the|this) skill hits|when dealing damage over time|)"
        R"(from nearby enemies within \d+ ?m that have full affliction)(?:\.? the effect has an? (\d+(?:\.\d+)?) ?s )"
        R"(recovery time against the same target)?(?:\..*)?$)");
    // Beams: "Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time." and the card's "Cooldown: 1.25s"
    // joined on (Wilting Beam): the cooldown is the reap's recovery time.
    static const Re kReapBeam = re(R"(^reaps enemies within the \w+ area, dealing (\d+(?:\.\d+)?) ?s of damage over time)"
                                           R"((?:\.? cooldown: ?(\d+(?:\.\d+)?) ?s)?$)");
    // Cutthroat: "Reaps 0.039 s of Damage Over Time when the supported skill hits. Only Reaps Trauma Damage" (rewritten
    // in preprocessing); group "hit||trauma".
    static const Re kReapOne = re(R"(^reaps (\d+(?:\.\d+)?) s of (trauma|ignite|wilt) on hit$)");
    // Belts: "Reaps 0.2 s of Damage Over Time when inflicting Ignite" (or "an Ailment") reaps every DoT on the target,
    // triggered by inflicting that ailment; weapons: "Reaps 0.16 s of Ignite Damage when dealing Damage Over Time"
    // reaps only that ailment (owner, 2026-10-29). Groups "inflict:<ailment or any>|<s>" and "dot|<s>|<ailment>".
    static const Re kReapInflict = re(R"(^reaps (\d+(?:\.\d+)?) ?s of damage over time when inflicting )"
                                              R"((trauma|ignite|wilt|an ailment)\.? the effect has an? (\d+(?:\.\d+)?) ?s )"
                                              R"(recovery time against the same target$)");
    static const Re kReapTyped = re(R"(^reaps (\d+(?:\.\d+)?) ?s of (trauma|ignite|wilt) damage when dealing damage )"
                                            R"(over time\.? the effect has an? (\d+(?:\.\d+)?) ?s recovery time against the same target$)");
    if (rxMatch(s, m, kReapInflict) || rxMatch(s, m, kReapTyped)) {
        const bool inflict = s.find("when inflicting") != std::string::npos;
        const std::string ailment = m[2].str() == "an ailment" ? "any" : m[2].str();
        Mod mod = make("ReapSource", ModType::Base, std::stod(m[1].str()));
        mod.group = inflict ? "inflict:" + ailment + "|" + m[3].str() : "dot|" + m[3].str() + "|" + ailment;
        mod.source = source;
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return true;
    }
    // Standing still (owner, 2026-10-29), under the Config's "standing still while attacking" (on by default). Hammers:
    // "+33% additional Attack Damage after standing still for 0.1s. -15% additional Attack Speed": the damage while
    // standing still, the Attack Speed always. The Brave: Static: "+12% additional damage every 0.25s while standing
    // still, up to +48% additional damage": at its cap.
    static const Re kStillHammer = re(R"(^([+-]?\d+(?:\.\d+)?)% additional attack damage after standing still for )"
                                              R"([\d.]+ ?s\.? ([+-]?\d+(?:\.\d+)?)% additional attack speed$)");
    static const Re kStillStacking = re(R"(^[+-]?\d+(?:\.\d+)?% additional damage every [\d.]+ ?s while standing still, )"
                                                R"(up to ([+-]?\d+(?:\.\d+)?)% additional damage$)");
    if (rxMatch(s, m, kStillHammer) || rxMatch(s, m, kStillStacking)) {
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
            return true;
        }
    }
    // "+16% Trauma Reaping Duration" lengthens the Trauma part of every reap (owner). "Reaping Recovery Speed is fixed at
    // 375% of the default value"; "When Reaping, +10% additional Reaping Duration for each type of Damaging Ailment the
    // enemy has" (Ignite, Wilt, Trauma).
    static const Re kReapTypedDuration =
        re(R"(^([+-]?\d+(?:\.\d+)?)% (additional )?(trauma|ignite|wilt) reaping duration$)");
    static const Re kReapFixed = re(R"(^reaping recovery speed is fixed at (\d+(?:\.\d+)?)% of the default value$)");
    static const Re kReapPerAilment = re(R"(^when reaping, ([+-]?\d+(?:\.\d+)?)% additional reaping duration for each )"
                                                 R"(type of damaging ailment the enemy has$)");
    if (rxMatch(s, m, kReapTypedDuration) || rxMatch(s, m, kReapFixed) ||
        rxMatch(s, m, kReapPerAilment)) {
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
        return true;
    }
    if (rxMatch(s, m, kReapOne)) {
        Mod mod = make("ReapSource", ModType::Base, std::stod(m[1].str()));
        mod.group = "hit||" + m[2].str();
        mod.source = source;
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return true;
    }
    if (rxMatch(s, m, kReap) || rxMatch(s, m, kReapBeam)) {
        const bool beam = m.size() == 3;
        std::string trigger = beam ? "channel" : (m[2].str().find("hits") != std::string::npos ? "hit"
                                              : m[2].str().find("affliction") != std::string::npos ? "affliction" : "dot");
        Mod mod = make("ReapSource", ModType::Base, std::stod(m[1].str()));
        mod.group = trigger + "|" + (beam ? (m[2].matched ? m[2].str() : "") : m[3].matched ? m[3].str() : "");
        mod.source = source;
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return true;
    }

    // Sources with numbers in them.
    static const Re kFervorGain = re(R"(^gains (\d+) fervor rating when .*hits?(?: an enemy)?$)");
    static const Re kIntimidateNear = re(R"(^enemies within \d+ ?m are intimidated$)");
    static const Re kDivineBlessing = re(R"(^gain a divine blessing every [\d.]+ ?s in the following order: .*$)");
    for (auto [pattern, flags] : {std::pair{&kFervorGain, std::vector<std::string>{"FervorSource"}},
                                  std::pair{&kIntimidateNear, std::vector<std::string>{"InflictIntimidated"}},
                                  std::pair{&kDivineBlessing, std::vector<std::string>{"FocusBlessingSource", "AgilityBlessingSource", "TenacityBlessingSource"}}}) {
        std::smatch gain;
        if (!rxMatch(s, gain, *pattern)) continue;
        for (const std::string& f : flags) {
            Mod mod = make(f, ModType::Flag, 1.0);
            mod.source = source;
            // Fervor gained a hit, for the Dummy tab's Cold Start (owner, 2026-11-09: Fervor builds up from 0 in combat).
            if (pattern == &kFervorGain) mod.group = gain[1].str();
            result.mods.push_back(std::move(mod));
        }
        result.ok = true;
        return true;
    }

    // "Fervor gains an additional base effect: +3% additional Attack Damage for every 4 Fervor Rating":
    // a player buff while Fervor (Blur) is active, scaled by Fervor (Blur) Effect (confirmed).
    static const Re kGainsEffect = re(R"(^(fervor|blur|torment) gains an additional (?:base )?effect: (.+)$)");
    if (rxMatch(s, m, kGainsEffect)) {
        effectFlag = m[1].str();
        effectStat = effectFlag == "fervor" ? "FervorEffect" : effectFlag == "blur" ? "BlurEffect" : "TormentEffect";
        s = m[2].str();
        result.playerBuff = true;
    }
    // "While having Fervor, ... for the supported skill. This effect is affected by Fervor Effect" (Focused Fervor).
    static const Re kAffectedByEffect = re(R"(^(.+)\. this effect is affected by (fervor|blur) effect$)");
    if (rxMatch(s, m, kAffectedByEffect)) {
        effectStat = m[2].str() == "fervor" ? "FervorEffect" : "BlurEffect";
        s = m[1].str();
    }
    // Ghost Slaughter: "+1% additional Attack and Ailment Damage for every 1 Fervor Rating" is two lines, attack damage and
    // ailment damage, each with the per clause.
    static const Re kAttackAndAilment = re(R"(^([+-]?[\d.]+%) (additional )?attack and ailment damage\b)");
    s = rxReplace(s, kAttackAndAilment, "$1 $2attack damage and $1 $2ailment damage");

    // Multistrike. Matched before the condition and per clauses, which would misread "for every attack
    // made during Multistrike" and "when performing Multistrikes". Attack speed during Multistrike does not
    // grow per strike (confirmed): both speed wordings are one flat bonus on the extra attacks.
    static const Re kMsChance = re(R"(^\+?(-?\d+(?:\.\d+)?)% (?:multistrike chance|chance to (?:trigger )?multistrike)$)");
    static const Re kMsIncrement = re(R"(^multistrikes deal (-?\d+(?:\.\d+)?)% increasing damage$)");
    static const Re kMsMoreIncrement = re(R"(^\+?(-?\d+(?:\.\d+)?)% additional multistrike damage increment$)");
    static const Re kMsSpeedPerAttack = re(R"(^\+?(-?\d+(?:\.\d+)?)% attack speed for every attack made during multistrike$)");
    static const Re kMsSpeed = re(R"(^\+?(-?\d+(?:\.\d+)?)% attack speed when performing multistrikes$)");
    // "+3% additional Attack Speed when performing Multistrikes", "... when the supported skill launches Multistrikes".
    static const Re kMsMoreSpeed = re(
        R"(^\+?(-?\d+(?:\.\d+)?)% additional attack speed when (?:performing multistrikes|(?:the supported skill )?launch(?:es)? multistrikes)$)");
    // Ghost Blade Einherjar: "Multistrikes deal 15% increasing damage for every 1 Sentry(ies) deployed by this skill".
    // Its Heroes support: "+12% additional Multistrike Damage Increment for every 1 Sentry(ies) deployed by the supported
    // skill".
    static const Re kMsPerSentry = re(
        R"(^(?:multistrikes deal (-?\d+(?:\.\d+)?)% increasing damage|\+?(-?\d+(?:\.\d+)?)% (additional) multistrike damage increment))"
        R"( for every (\d+) sentr(?:y|ies|y\(ies\)) deployed(?: by this skill)?$)");
    if (rxMatch(s, m, kMsPerSentry)) {
        Mod mod = make("MultistrikeIncrement", m[3].matched ? ModType::Additional : ModType::Base,
                       std::stod(m[m[1].matched ? 1 : 2].str()));
        mod.source = source;
        mod.per = PerStat{.var = "sentries", .per = std::stod(m[4].str())};
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return true;
    }
    // Bladerunner's Dirge: "Multistrikes deal 40% increasing damage while wielding a Sword": that weapon's switch.
    static const Re kMsWielding = re(R"(^(.+) while (wielding (?:an? \w+|claws))$)");
    std::string wielding;
    if (std::smatch wm; rxMatch(s, wm, kMsWielding) && wm[1].str().starts_with("multistrike")) {
        wielding = wm[2].str();
        s = wm[1].str();
    }
    for (auto [pattern, stat, type] : {std::tuple{&kMsChance, "MultistrikeChance", ModType::Base},
                                       std::tuple{&kMsIncrement, "MultistrikeIncrement", ModType::Base},
                                       std::tuple{&kMsMoreIncrement, "MultistrikeIncrement", ModType::Additional},
                                       std::tuple{&kMsSpeedPerAttack, "MultistrikeAttackSpeed", ModType::Base},
                                       std::tuple{&kMsSpeed, "MultistrikeAttackSpeed", ModType::Base},
                                       std::tuple{&kMsMoreSpeed, "MultistrikeAttackSpeed", ModType::Additional}}) {
        if (!rxMatch(s, m, *pattern)) continue;
        Mod mod = make(stat, type, std::stod(m[1].str()));
        mod.source = source;
        if (!wielding.empty()) mod.conditions.push_back({wielding});
        result.mods.push_back(std::move(mod));
        result.ok = true;
        return true;
    }
    if (!wielding.empty()) s += " while " + wielding;   // not a Multistrike line after all

    // Buffs a support grants the player, e.g. Periodic Burst: "Gains a stack of buff when using the
    // supported skill every 6s: +34.5% Attack and Cast Speed after using a Mobility Skill".
    static const Re kBuffOnUse = re(R"(^gains a stack of buff when using the supported skill every [\d.]+ ?s: (.+?) after using an? (\w+) skill$)");
    if (rxMatch(s, m, kBuffOnUse)) {
        conditions.push_back({"used " + m[2].str() + " skill recently"});
        s = m[1].str();
        result.playerBuff = true;
        result.supportScoped = false;
    }

    // Leading conditions.
    static const Re kWhileFor = re(R"(^while (.+?) is active and for \d+s after its effect ends, (.*)$)");
    static const Re kWhilePrefix = re(R"(^while (.+?), (.*)$)");
    static const Re kTargetPrefix = re(R"(^upon dealing damage to an? (\w+) target, (.*)$)");
    static const Re kEnemyPrefix = re(R"(^(cursed|frozen) enemies (.*)$)");
    if (rxMatch(s, m, kEnemyPrefix)) {
        // Keep "enemies" so the line still reads as an enemy debuff.
        conditions.push_back({canonicalFlag(m[1].str())});
        s = "enemies " + m[2].str();
    } else if (rxMatch(s, m, kWhileFor) || rxMatch(s, m, kWhilePrefix) ||
               rxMatch(s, m, kTargetPrefix)) {
        conditions.push_back({canonicalFlag(m[1].str())});
        s = m[2].str();
    }
    if (tryFixed(s, result, source)) {
        for (Mod& mod : result.mods) mod.conditions = conditions;
        return true;
    }
    return false;
}

// "Stacks up to N times" and caps; trailing conditions.
TOB_NOINLINE bool readTrailingClauses(std::string& s, ParseResult& result, Clauses& clauses) {
    std::vector<Condition>& conditions = clauses.conditions;
    std::smatch& m = clauses.m;
    std::optional<double>& maxStacks = clauses.maxStacks;
    std::optional<double>& limit = clauses.limit;
    // Swift Claw: "For every 4 stack(s) of Numbed inflicted on the enemy, +2% Movement Speed, +3% additional damage, and
    // +7% Feline Figure Area. Stacks up to 10 time(s). Lasts for 10 s". Each proc refreshes the duration, so with
    // Numbed inflicted it sits at max stacks (owner).
    static const Re kPerNumbedInflicted = re(
        R"(^for every \d+ stacks? of numbed inflicted on the enemy, (.+?)\. stacks up to (\d+) times?(?:\. lasts for [\d.]+ ?s)?$)");
    if (rxMatch(s, m, kPerNumbedInflicted)) {
        conditions.push_back({"numbed"});
        maxStacks = std::stod(m[2].str());
        s = m[1].str();
    }

    // "Stacks up to N times": the value counts once per stack.
    static const Re kStacks = re(R"(^(.*?)(?:(?:,|\.)? (?:stacking|stacks)|,) up to (\d+) times?$)");
    if (!maxStacks && rxMatch(s, m, kStacks)) {
        // A leading count with only ", up to N time(s)": the cap must not stand in for a count the engine does not
        // work out. Scorching Beam: Shockwave's explosions recently are worked out (owner).
        static const Re kStackWord = re(R"((stacking|stacks) up to)");
        if (m[1].str().starts_with("for every ") && !rxSearch(s, kStackWord) &&
            !m[1].str().starts_with("for every explosion generated by the supported skill recently, ")) {
            result.error = "leading count capped by \"up to N times\", not modelled";
            return true;
        }
        maxStacks = std::stod(m[2].str());
        s = trim(m[1].str());
    }

    // Thea's Prophecy of Truth: "+3% additional damage for each Legendary Medium Talent allocated, up to 8": up to 8
    // talents, not 8% (tlidb /cn/: "上限 8 个", 个 counting the talents; issue #7, 2026-12-03).
    static const Re kTalentCount = re(R"(^(.* for each legendary medium talent allocated), up to (\d+)$)");
    if (!maxStacks && rxMatch(s, m, kTalentCount)) {
        maxStacks = std::stod(m[2].str());
        s = trim(m[1].str());
    }

    // "0.5% Elemental Resistance per 3000 Armor. Stacks up to 6%": a cap on the value, not a stack count.
    static const Re kStacksPercent = re(R"(^(.*?)\. stacks up to \+?(\d+(?:\.\d+)?)%$)");
    if (rxMatch(s, m, kStacksPercent)) {
        limit = std::stod(m[2].str());
        s = m[1].str();
    }
    static const Re kLimit = re(R"(^(.*?),? \(?up to \+?(\d+(?:\.\d+)?)%?\)?$)");
    // "..., up to +50% additional damage": the cap restates the stat (Indifference).
    static const Re kLimitRestated = re(R"(^(.*?),? up to \+?(\d+(?:\.\d+)?)% additional damage$)");
    if (rxMatch(s, m, kLimit) || rxMatch(s, m, kLimitRestated)) {
        limit = std::stod(m[2].str());
        s = m[1].str();
    }
    // A leading Block Chance, Knockback distance, Max Life/Mana/Energy Shield or Shockwave explosion count scaling clause (Crosser, Endless Frenzy): "For every +3% Attack or Spell Block Chance, +2% additional
    // damage" reads as "+2% additional damage for every +3% Attack or Spell Block Chance". Only values the engine
    // computes: other leading "for every" clauses stay unsupported until their value is modelled.
    static const Re kLeadingPer =
        re(R"(^for every (\+?[\d.]+% (?:(?:attack or spell |attack |spell )block chance|knockback distance)|)"
           R"(explosion generated by the supported skill recently|[\d.]+ max (?:life|mana|energy shield)(?: you have)?|)"
           // "For every 1% Fire Resistance, +3% Critical Strike Damage, up to +600%": the uncapped total (owner, 2026-11-02).
           R"([\d.]+% (?:fire|cold|lightning|erosion) resistance), ([+-]?\d.*)$)");
    if (rxMatch(s, m, kLeadingPer)) s = m[2].str() + " for every " + m[1].str();

    // Trailing conditions, repeatedly ("... against Frozen enemies for ..." etc.).
    // "when having at least 3 ...", "when you have at least 8 stack(s) of Agility Blessing".
    static const Re kAtLeast =
        re(R"(^(.*) (?:when|while) (?:having|you have|there are) at least (\d+) (?:stacks? of )?(.+)$)");
    static const Re kOrMore = re(R"(^(.*) when affected by (\d+) or more (.+)$)");
    static const Re kWhenHaving = re(R"(^(.*) when (?:having|you have) (.+)$)");
    static const Re kWhile = re(R"(^(.*) while (not )?(.+)$)");
    // Onslaughter (owner, 2026-11-10): "when the Main Skill has the Strength tag, but lacks both Dexterity and Intelligence
    // tags", read from the main skill's tags (Context.cpp situationDefaults sets the flag).
    static const Re kMainSkillTags = re(R"(^(.*) when the main skill has the (\w+) tag, but lacks both (\w+) and (\w+) tags$)");
    // "+12% Spell Damage when holding a Shield": a Config switch, like "dual wielding".
    static const Re kWhenHolding = re(R"(^(.*) when holding an? (shield|one-handed weapon|two-handed weapon)$)");
    // Prophet: Mind Blade's "Adds 30% Physical Damage as Cold Damage when not wielding a Wand or Tin Staff" and "+25%
    // additional Cold Damage when wielding a Wand or Tin Staff": the worn weapon's switch (Build.cpp).
    static const Re kWhenWieldingWand = re(R"(^(.*) when (not )?wielding a wand or tin staff$)");
    // "+10% additional Base Damage for Two-Handed Weapons": the same switch as "when holding a two-handed weapon".
    static const Re kForTwoHanded = re(R"(^(.*) for two-handed weapons?$)");
    // "+25% additional damage for Main-Hand Weapons", "Adds 92 - 122 Physical Damage to the Main-Hand Weapon",
    // "+25% Main-Hand Weapon Attack Speed": only that hand's swings (owner: the sheet shows each hand's crit).
    static const Re kForHand = re(R"(^(.*?) (?:for|to) (?:the )?(main|off)-hand weapons?$)");
    static const Re kHandPrefix = re(R"(^([+-]?\d+(?:\.\d+)?% )(main|off)-hand weapon (.+)$)");
    // "+4% Cast Speed when Focus Blessing is active": the same as "while ... is active".
    static const Re kWhenActive = re(R"(^(.*) when (.+ is active)$)");
    static const Re kAgainstAffected = re(R"(^(.*) against enemies affected by (.+)$)");
    static const Re kAgainst = re(R"(^(.*) (?:against|to) (\w+) (?:enemies|targets?)$)");
    // "+20% additional Erosion Area Damage against Elites": the dummy is an Elite (owner); see kNotElite.
    static const Re kAgainstElites = re(R"(^(.*) against elites?$)");
    static const Re kIfCursed = re(R"(^(.*) if affected by curses.*$)");
    // "when unarmed": set when the build holds no weapon. "to enemies with Elemental Ailments": while the target has
    // one. "when no enemies are nearby": a Config switch, off against the dummy. "for manually used supported skill":
    // not a triggered cast (Config "skill triggered" off).
    static const Re kUnarmed = re(R"(^(.*) when unarmed$)");
    // "+(120–150)% Lightning Damage when your off-hand weapon slot is empty" (Thunder Branch): set from the worn gear.
    static const Re kOffHandEmpty = re(R"(^(.*) when your off-hand weapon slot is empty$)");
    // "When an Attack Skill is equipped in the second slot, +10% damage": the active skill slots in order (owner,
    // 2026-11-01); set from the build's skills. ASSUMED: the bonus is for every skill, not only that one.
    static const Re kSlotEquipped =
        re(R"(^when an? (attack|spell|empower) skill is equipped in the (second|third|fourth|fifth) slot, (.+)$)");
    static const Re kElementalAilments = re(R"(^(.*) to enemies with elemental ailments$)");
    static const Re kNoEnemiesNearby = re(R"(^(.*) when no enemies are (nearby|in proximity)$)");
    static const Re kWhenElite = re(R"(^(.*) when (?:there is )?an elite is (nearby|in proximity)$)");
    static const Re kLoneEnemy = re(R"(^(.*) near a lone enemy$)");
    static const Re kManuallyUsed = re(R"(^(.*) for manually used supported skill$)");
    // Life consumed recently (owner, 2026-11-01: worked out from the build's Life costs, SkillDps): "if you have consumed
    // more than 100% Life recently", "... more than +100% of Max Life recently", "if more than 15000 Life has been
    // consumed recently". Var "life consumed recently" is % of Max Life.
    static const Re kLifeConsumedPct =
        re(R"(^(.*) if you have consumed more than \+?([\d.]+)% (?:of max )?life recently$)");
    static const Re kLifeConsumedPoints = re(R"(^(.*) if more than ([\d.]+) life has been consumed recently$)");
    // "+50% Numbed Effect if Agility Blessing was consumed recently" (owner, 2026-11-03: up while something consumes that
    // Blessing; SkillDps sets the flag).
    static const Re kBlessingConsumed = re(R"(^(.*) if (focus|agility|tenacity) blessing was consumed recently$)");
    static const Re kBlessingConsumedFirst = re(R"(^if (focus|agility|tenacity) blessing was consumed recently, (.*)$)");
    static const Re kIfYouHave = re(R"(^(.*) if you have (.+)$)");
    static const Re kComboConsumed =
        re(R"(^(.*) if the combo finisher cast recently consumes at least (\d+) combo points?$)");
    // Never true for the main skill, which is cast, not triggered.
    static const Re kTriggered = re(R"(^(.*) when this skill is triggered$)");
    // "+20% additional Hit Damage for (the supported) skills cast by Spell Burst", "... for skills cast by
    // Spell Burst during the next 2 Spell Burst(s) activated after casting the supported skill".
    static const Re kCastByBurst = re(
        R"(^(.*) (?:for|to|dealt by) skills cast by (?:your )?spell burst)"
        R"((?: during the next \d+ spell burst activated after casting the supported skill)?((?: for every| for each| per) .+)?$)");
    // "+45% additional damage for 5 s after using Mobility Skills": a config switch, like Periodic Burst's buff.
    static const Re kAfterUsing = re(R"(^(.*) for [\d.]+ ?s after using (?:an? )?(\w+) skills?$)");
    // "+(110–150)% Attack Damage when Attack Block Chance is greater than 60%": a threshold on a computed value.
    static const Re kGreaterThan = re(R"(^(.*) when (.+) is greater than \+?(\d+(?:\.\d+)?)%?$)");
    // "+20% Sentry Damage when moving", "+27% additional damage ... after moving for more than 2 s".
    static const Re kMoving = re(R"(^(.*) (?:when moving|after moving for more than [\d.]+ ?s)$)");
    // "+15% Skill Effect Duration when on the Tide": a Config switch ("on the tide").
    static const Re kWhenOnThe = re(R"(^(.*) when on the (\w+)$)");
    // Demolisher: "+215% additional Hit Damage when the skill consumes Demolisher Charge", "... when Demolisher Charge is
    // consumed", "When consuming Demolisher Charge, this skill deals +90% additional Hit Damage". The engine applies
    // them to the share of casts that consume a charge.
    static const Re kConsumesDemolisher =
        re(R"(^(.*?)(?: for this skill)? when (?:the skill consumes|this skill consumes|consuming) demolisher charge$|)"
           R"(^(.*?)(?: for this skill)? when demolisher charge is consumed$)");
    static const Re kConsumingDemolisherFirst = re(R"(^when consuming demolisher charge, (?:this skill deals )?(.+)$)");
    if (rxMatch(s, m, kConsumingDemolisherFirst)) {
        conditions.push_back({"consuming demolisher charge"});
        s = m[1].str();
    }
    // Caged Fury: "If you have moved 12m or more in the last 1s, ..." / "If you have moved less than 12m in the last
    // 1s, ...": a Config switch, "moved 12 m in the last 1 s", off by default (owner, 2026-10-28).
    static const Re kMovedInLast =
        re(R"(^if you have moved (?:(\d+(?:\.\d+)?) ?m or more|less than (\d+(?:\.\d+)?) ?m) in the last ([\d.]+) ?s, (.+)$)");
    if (rxMatch(s, m, kMovedInLast)) {
        const bool less = m[2].matched;
        conditions.push_back({"moved " + (less ? m[2].str() : m[1].str()) + " m in the last " + m[3].str() + " s", less});
        s = m[4].str();
    }
    // Life, Mana and Energy Shield states (owner, 2026-11-02): Config switches worked out from the seals (Build.cpp).
    // "+20% Spell Damage at Low Mana", "... when not at Full Mana", "... when the Energy Shield is not low",
    // "... against Low Life enemies", "... against enemies at Low Life or Full Life".
    static const Re kLifeState = re(R"(^(.*?),? (?:when |while |if you are )?(not )?(?:at|on) (full|low) (life|mana|energy shield)$)");
    static const Re kShieldNotLow = re(R"(^(.*?),? when (?:the )?energy shield is (not )?low$)");
    static const Re kEnemyLowLife =
        re(R"(^(.*?) (?:against|to) (?:low life enemies|enemies at low life( or full life)?)$)");
    for (bool changed = true; changed;) {
        changed = false;
        if (rxMatch(s, m, kLifeState)) {
            conditions.push_back({m[3].str() + " " + m[4].str(), m[2].matched});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kShieldNotLow)) {
            conditions.push_back({"low energy shield", m[2].matched});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kEnemyLowLife)) {
            conditions.push_back({m[2].matched ? "enemy at low life or full life" : "enemy at low life"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kConsumesDemolisher)) {
            conditions.push_back({"consuming demolisher charge"});
            s = m[1].matched ? m[1].str() : m[2].str();
            changed = true;
        } else if (rxMatch(s, m, kWhenOnThe)) {
            conditions.push_back({"on the " + m[2].str()});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kMoving)) {
            conditions.push_back({"moving while attacking"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kGreaterThan)) {
            const double above = std::stod(m[3].str());
            conditions.push_back({{}, false, canonicalVar(m[2].str()), std::nextafter(above, above + 1.0)});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kAfterUsing)) {
            conditions.push_back({"used " + m[2].str() + " skill recently"});
            s = std::string(m[1].str());
            changed = true;
        } else if (rxMatch(s, m, kCastByBurst)) {
            conditions.push_back({"cast by spell burst"});
            s = m[1].str() + m[2].str();   // a per clause after it stays
            changed = true;
        } else if (rxMatch(s, m, kMainSkillTags)) {
            conditions.push_back({"main skill tags +" + m[2].str() + " -" + m[3].str() + " -" + m[4].str()});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kAtLeast) || rxMatch(s, m, kOrMore)) {
            conditions.push_back({{}, false, canonicalVar(m[3].str()), std::stod(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kWhenHaving)) {
            conditions.push_back({canonicalFlag(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kWhile)) {
            conditions.push_back({canonicalFlag(m[3].str()), m[2].matched});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kForHand)) {
            conditions.push_back({m[2].str() + " hand"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kHandPrefix)) {
            conditions.push_back({m[2].str() + " hand"});
            s = m[1].str() + m[3].str();
            changed = true;
        } else if (rxMatch(s, m, kForTwoHanded)) {
            conditions.push_back({"holding a two-handed weapon"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kWhenHolding)) {
            conditions.push_back({"holding a " + m[2].str()});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kWhenWieldingWand)) {
            conditions.push_back({"wielding a wand or tin staff", m[2].matched});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kWhenActive)) {
            conditions.push_back({canonicalFlag(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kAgainstAffected)) {
            conditions.push_back({canonicalFlag("affected by " + m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kAgainstElites)) {
            conditions.push_back({kNotElite, true});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kAgainst) && !m[1].str().ends_with(" chance")) {  // not "chance to Ignite targets"
            conditions.push_back({canonicalFlag(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kIfCursed)) {
            conditions.push_back({"cursed"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kUnarmed)) {
            conditions.push_back({"unarmed"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kSlotEquipped)) {
            conditions.push_back({m[1].str() + " skill in " + m[2].str() + " slot"});
            s = m[3].str();
            changed = true;
        } else if (rxMatch(s, m, kOffHandEmpty)) {
            conditions.push_back({"off-hand slot empty"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kElementalAilments)) {
            conditions.push_back({{}, false, "elemental ailment types", 1.0});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kNoEnemiesNearby)) {
            conditions.push_back({m[2].str() == "nearby" ? kNotNearby : kNotInProximity});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kLoneEnemy)) {
            // A check for one enemy: the dummy counts as one (owner), while the player is nearby.
            conditions.push_back({kNotNearby, true});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kWhenElite)) {
            conditions.push_back({kNotElite, true});
            conditions.push_back({m[2].str() == "nearby" ? kNotNearby : kNotInProximity, true});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kManuallyUsed)) {
            conditions.push_back({"skill triggered", true});
            result.supportScoped = true;
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kComboConsumed)) {
            conditions.push_back({{}, false, "combo points consumed", std::stod(m[2].str())});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kTriggered)) {
            conditions.push_back({"skill triggered"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kBlessingConsumed)) {
            conditions.push_back({m[2].str() + " blessing consumed recently"});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kBlessingConsumedFirst)) {
            conditions.push_back({m[1].str() + " blessing consumed recently"});
            s = m[2].str();
            changed = true;
        } else if (rxMatch(s, m, kLifeConsumedPct)) {
            conditions.push_back({{}, false, "life consumed recently", std::stod(m[2].str()) + 1e-6});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kLifeConsumedPoints)) {
            conditions.push_back({{}, false, "life points consumed recently", std::stod(m[2].str()) + 1e-6});
            s = m[1].str();
            changed = true;
        } else if (rxMatch(s, m, kIfYouHave)) {
            conditions.push_back({canonicalFlag(m[2].str())});
            s = m[1].str();
            changed = true;
        }
    }
    return false;
}

// The per clause, the line cut into its parts and rules() on each part; `result` is the answer.
TOB_NOINLINE void readParts(std::string& s, ParseResult& result, const std::string& source, Clauses& clauses) {
    std::vector<Condition>& conditions = clauses.conditions;
    std::smatch& m = clauses.m;
    TagMask& anyTags = clauses.anyTags;
    std::string& effectStat = clauses.effectStat;
    std::string& effectFlag = clauses.effectFlag;
    std::optional<double>& maxStacks = clauses.maxStacks;
    std::optional<double>& limit = clauses.limit;
    std::optional<PerStat> per;
    static const Re kPer = re(R"(^(.*) (?:for every|for each|per) \+?(\d+(?:\.\d+)?)?(%?) ?(.+)$)");
    // "per second" is a rate, not a scaling clause; a count running into another sentence ("for each stack of buff. +8%
    // Attack Speed") would swallow that sentence.
    static const Re kSecondStat = re(R"(\. [+-]?\d)");
    if (rxMatch(s, m, kPer) && m[4].str() != "second" && !rxSearch(m[4].str(), kSecondStat)) {
        PerStat p;
        p.per = m[2].matched ? std::stod(m[2].str()) : 1.0;
        p.exact = !m[3].str().empty();
        p.var = canonicalVar(m[4].str());
        // Counts worked out from the build's rates are averages over time (0.5 Warcries cast recently: one, half the
        // time), so they count their fractions.
        if (p.var == "warcries cast recently" || p.var == "hits recently" || p.var == "mana consumed recently" || p.var == "mobility skills cast recently" ||
            p.var == "follower steep strikes recently" || p.var == "follower sweep slashes recently")
            p.exact = true;
        // Blade-dancer's Fingers: a stack each time another 3300 Life has been consumed, each lasting 4 s (owner's clip,
        // 2026-12-04: 1.39 stacks on average, bursts of 2, never 0), so on average the Life consumed in 4 s / 3300.
        if (p.var == "life points consumed recently") p.exact = true;
        // Ralph's Journey (its sheet reads +10% per 10 Dexterity with the Dexterity's fractions) and Magnus' Scar's Fire
        // Damage per 10 Strength (owner, 2026-11-24). Other attribute steps count whole.
        if ((p.var == "dexterity" && m[1].str().ends_with("additional lightning damage")) ||
            (p.var == "strength" && m[1].str().ends_with("additional fire damage")))
            p.exact = true;
        p.limit = limit;
        p.multiplies = result.multiplies;
        if (p.var == "metres moved recently" && !maxStacks && !limit) {   // fully on when moved recently: needs a cap
            result.error = "distance moved recently with no stack cap";
            return;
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
    // "+100% Wilt chance and Adds 5 - 5 Base Wilt Damage" too.
    static const Re kAnd = re(R"(^(.+?)(?: and ((?:adds )?[+-]?\d.*)|\. ([+-]\d.*)|; ([+-]?\d.*))$)");
    if (rxMatch(s, m, kAnd)) {
        cores = {trim(m[1].str()), trim(m[m[2].matched ? 2 : m[3].matched ? 3 : 4].str())};
    } else {
        cores = {s};
    }
    // Lists: "-10% additional Attack Speed, -30% Attack Block Chance, and +55% additional Melee Damage".
    static const Re kListItem = re(R"(^([+-]?\d.+?),(?: and)? ([+-]\d.*)$)");
    for (std::size_t i = 0; i < cores.size(); ++i) {
        std::string c = cores[i];
        while (!c.empty() && c.back() == ',') c.pop_back();
        cores[i] = trim(c);
        if (rxMatch(cores[i], m, kListItem)) {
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
            if (!rxMatch(core, m, rule.pattern)) continue;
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
            const bool inert = !penetration && !compensation && std::ranges::any_of(inertPatterns(), [&](const Re& r) {
                                   return rxSearch(core, r);
                               });
            if (inert) {
                ++inertCores;
                continue;
            }
            result.error = firstError.empty() ? "no matching pattern for '" + core + "'" : firstError;
            return;
        }
    }
    if (inertCores == cores.size()) {
        result.ok = true;
        result.inert = true;
        return;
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
        // "+16% additional damage for Main-Hand Weapons" multiplies that weapon's own damage, not flat damage from other
        // gear nor Joined Force's share of the off-hand weapon (owner, 2026-11-24; GRosa2's sheet to every digit).
        if (mod.stat == "Damage" && mod.type == ModType::Additional && mod.damageTypes == 0 &&
            std::any_of(mod.conditions.begin(), mod.conditions.end(), [](const Condition& c) { return c.flag == "main hand"; }))
            mod.stat = "WeaponBaseDamage";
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
                return;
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
}

} // namespace

ParseResult parseUncached(std::string_view line, const std::string& source) {
    ParseResult result;
    result.line = std::string(line);
    // Lines read whole as written, before preprocess() (ModParserRaw.cpp).
    if (std::optional<ParseResult> raw = parseRawLine(line, source, result)) return std::move(*raw);
    std::string s = preprocess(line, result);
    if (s.empty()) {
        result.error = "empty line";
        return result;
    }
    if (readWholeLine(s, result, source)) return result;
    Clauses clauses;
    if (readLeadingClauses(s, result, source, clauses)) return result;
    if (readTrailingClauses(s, result, clauses)) return result;
    readParts(s, result, source, clauses);
    return result;
}

} // namespace tob::parser
