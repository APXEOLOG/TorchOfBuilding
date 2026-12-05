// preprocess(): rewrites that make wording uniform before any matching (ModParserLine.cpp calls it first).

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

// Selena, Storm Field and Tidewell lines whose "up to" / "for every" / "stacks up to" are not a cap or a per-stat on
// another line: rewritten whole so the condition splitting leaves them alone. In two parts, tried in order (the first
// rewrite that matches wins): follower Origin mods, gear, Modules, Sentries, Spacetime Illusion and Thunder Core first,
// then Shadow Strike, the owner's answers and rulings, and the other skill lines.
std::vector<std::pair<Re, std::string>> followerGearAndSentryRewrites() {
    return {
        // Follower Origin Tartarus mods (owner, 2026-11-03: their buffs to allies and debuffs on the target are always up
        // while the follower uses that skill).
        {re(R"(^(.+) for (?:this unit and |the follower and )?(?:nearby )?allies for [\d.]+ ?s(?: when this skill hits(?: an enemy)?)?$)"), "$1"},
        {re(R"(^(.+) for (?:this unit and )?allies when a steep strike from this skill hits an enemy\. lasts [\d.]+ ?s$)"), "$1"},
        {re(R"(^(.+) for allies against enemies affected by this skill for [\d.]+ ?s after casting this skill$)"), "$1"},
        {re(R"(^(.+) for you when this skill deals damage\. lasts [\d.]+ ?s$)"), "$1"},
        {re(R"(^(.+) for the follower and you$)"), "$1"},
        // Shackles of Malice: Defile: "When the supported skill hits a target, +43% additional Curse Effect for the target
        // for 4s": the dummy is hit all fight, so always up (owner, 2026-12-04: its own multiplier on the curse).
        {re(R"(^when the supported skill hits a target, (.+) for the target for [\d.]+ ?s$)"), "$1"},
        // Valkyrie's Night Patrol (owner, 2026-12-04): sustained casts fill the Hymn, so its max-stack bonus is up.
        {re(R"(^upon reaching max valkyrie's hymn stacks, (.+)$)"), "$1"},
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
         "skill buff max stacks $1 gain:hit"},
        // Cruelty, Precise: Cruelty: "2.5% additional Aura Effect per stack of the buff for 8 s. Stacks up to 40 time(s) (Not
        // affected by Aura Effects)": the stacks held come from the chance to gain them and the attack rate
        // (CalcContext::auraBuffStacks; owner, 2026-11-09); loadAura scopes it to the aura itself.
        {re(R"(^\+?([\d.]+)% additional aura effect per stack of the buff for ([\d.]+) ?s\. stacks up to (\d+) times?(?: \(not affected by aura effects\))?$)"),
         "aura buff stacks $1 $3 for $2"},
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
         "skill buff max stacks $1 gain:use"},
        // Arrow Einherjar: "Sentries placed by this skill gain 1 stack of buff every 1 s. Stacks up to 5 time(s)": at max,
        // every Sentry being up all the time (owner, 2026-10-30).
        {re(R"(^sentries placed by this skill gain 1 stack of buff every ([\d.]+) ?s\. stacks up to (\d+) times?$)"),
         "skill buff max stacks $2 gain:$1"},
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
        // Bladerunner: "70% of the bonuses for Movement Speed is also applied to the Attack and Cast Speed of Mobility
        // Skills" (and an Inverse Image copy of it).
        {re(R"(^([\d.]+)% of the bonuses for movement speed is also applied to the attack and cast speed of mobility skills$)"),
         "movement speed to mobility speed share $1%"},
        // "30% of the bonuses to Focus Speed is also applied to Movement Speed, up to +50% Movement Speed".
        {re(R"(^([\d.]+)% of the bonuses to focus speed is also applied to movement speed, up to \+([\d.]+)% movement speed$)"),
         "focus speed to movement speed share $1% cap $2%"},
        {re(R"(^damage dealt by sentries deployed is additionally increased based on the distance between them and the enemy, up to \+?([\d.]+)% additional damage to enemies in proximity$)"),
         "+$1% additional damage"},
        {re(R"(^while stalker is active, marks all enemies within \+?[\d.]+ ?m\. \+?([\d.]+)% mark effect$)"),
         "stalker marks enemies with $1% mark effect"},
        {re(R"(^for every time you used the supported skill recently, \+?([\d.]+)% mark effect, stacking up to (\d+) times?$)"),
         "supported skill use mark effect $1% at most $2"},
    };
}

std::vector<std::pair<Re, std::string>> skillAndRulingRewrites() {
    return {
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
        // Raging Warcry: "+4% Demolisher Charge Recovery Speed for each enemy affected, stacking up to 8 times": the
        // Warcry's enemy count, the dummy's and the minimum bonus (owner, 2026-12-04).
        {re(R"(^(.+demolisher charge recovery speed) for each enemy affected(, stacking up to \d+ times?)$)"), "$1 for each enemy affected by warcry$2"},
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
        // Phantom: "For every 16% Life Sealed when at Full Mana, Main Skill's level +1" (loadBuild works out the Sealed Life
        // for it before the main skill's level is read).
        {re(R"(^for every ([\d.]+)% life sealed when at full mana, main skill's level \+(\d+)$)"),
         "+$2 main skill level for every $1% life sealed when at full mana"},
        // "+1 Mana per 6 Intelligence" (Arcanist, Goddess of Knowledge slate): Max Mana, as "+1 Max Mana per 6 Intelligence".
        {re(R"(^([+-]?[\d.]+) (mana|life) (per|for every) ([\d.]+) (strength|dexterity|intelligence)$)"), "$1 max $2 $3 $4 $5"},
        // Hasten's "+10% Attack Speed, Cast Speed, and Movement Speed when having Hasten" (Movement Speed does nothing here).
        {re(R"(^\+?([\d.]+)% attack speed, cast speed,? and movement speed when having hasten$)"), "+$1% attack and cast speed when having hasten"},
        // Third time's a charm (core talent): "When you have Hasten, +7% Attack Speed and Cast Speed for every 3m of
        // movement made recently. Stacks up to 3 time(s)": the condition read as it is elsewhere.
        {re(R"(^when you have hasten, (.+?)\. (stacks up to .+)$)"), "$1 when having hasten. $2"},
        {re(R"(^when you have hasten, (.+)$)"), "$1 when having hasten"},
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
        // A reach under Proximity's 4 m ("within 1 m", Banquet of Bliss) is read by Config "metres from the dummy" instead.
        {re(R"(^([+-]?[\d.]+)% additional (.*damage) taken by (?:nearby enemies|enemies within (?:[4-9]|\d{2,})(?:\.\d+)? ?m)$)"), "proximity debuff $1 $2"},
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
}

const std::vector<std::pair<Re, std::string>>& wholeRewrites() {
    static const std::vector<std::pair<Re, std::string>> kWhole = [] {
        std::vector<std::pair<Re, std::string>> all = followerGearAndSentryRewrites();
        for (std::pair<Re, std::string>& rewrite : skillAndRulingRewrites()) all.push_back(std::move(rewrite));
        return all;
    }();
    return kWhole;
}

// Labels, spacing, and lines with triggers and intervals (gear, hero traits, skills), up to taking the interval off.
TOB_NOINLINE void rewriteTriggerLines(std::string& s, ParseResult& result) {
    // Keyword labels some items put in front of a line: "[Beacon] +2 Max Spell Burst".
    static const Re kLabel = re(R"(^\[[^\]]+\] )");
    s = rxReplace(s, kLabel, "");
    // Attack Focus: "For every 10 Fervor Rating, the supported skill +3% Critical Strike Rating" -> "the supported skill
    // +3% Critical Strike Rating for every 10 Fervor Rating", as its additional damage line reads.
    static const Re kForEveryFirst = re(R"(^(for every [\d.]+ fervor rating), (the supported skill .+)$)");
    s = rxReplace(s, kForEveryFirst, "$2 $1");
    // "+20% additional Channeled Skill Damage and Ailment Damage dealt by Channeled Skills", "+12% additional Attack
    // Damage and Ailment Damage dealt by attacks": one damage bonus of that tag, which reaches its ailments too.
    static const Re kAndAilmentDamage =
        re(R"(\b(\w+)( skill)? damage and ailment damage dealt by (?:\w+ )?\w+ skills\b|\battack damage and ailment damage dealt by attacks\b)");
    if (std::smatch am; rxSearch(s, am, kAndAilmentDamage))
        s.replace(am.position(0), am.length(0), am[1].matched ? am[1].str() + am[2].str() + " damage" : std::string("attack damage"));
    static const Re kDivinity = re(R"(\(max active divinity: \d+\))");
    static const Re kPlusSpace = re(R"(\+ (\d))");
    static const Re kSpacePercent = re(R"((\d) %)");
    s = rxReplace(s, kSpacePercent, "$1%");
    // Formation Breaker: "Gains Demolisher Charge when using Sentry Skills. Interval: 0.25s" (a Sentry's own cast is a
    // use, owner 2026-10-30); read before the interval is taken off.
    static const Re kSentryDemolisher = re(R"(^gains demolisher charge when using sentry skills\. interval: ([\d.]+) ?s$)");
    s = rxReplace(s, kSentryDemolisher, "sentry demolisher interval $1");
    // Fallen Starlight: "Consumes 4% of current Mana when casting a Main Skill. Interval: 0.03s": the interval caps the uses
    // it takes Mana on (Mana consumed recently).
    static const Re kManaEvery = re(R"(^(consumes [\d.]+% of current mana (?:on skill use|when casting a main skill|when you use attack skills))\. interval: ([\d.]+) ?s$)");
    s = rxReplace(s, kManaEvery, "$1 every $2 s");
    // Activation Media whose interval is the trigger's rate (owner, 2026-11-22): Root Attack uses the skill every interval
    // (as Start and Root fire on theirs), Wind Rhythm on its cooldown; Critical Strike sends Instructions at most once an
    // interval. Read before the interval is taken off.
    static const Re kRootAttack = re(
        R"(^automatically attempts to use a supported attack skill on the closest enemy when stopping moving\. interval: ?([\d.]+) ?s$)");
    s = rxReplace(s, kRootAttack, "triggers the supported skill every $1 s");
    static const Re kWindRhythm = re(R"(^always attempts to trigger the supported skill on the closest enemy within [\d.]+ ?m\. cooldown: ?([\d.]+) ?s$)");
    s = rxReplace(s, kWindRhythm, "trigger cooldown $1");
    static const Re kCritInstruction = re(
        R"(^when the supported skill lands a critical strike, sends (\d+) instruction(?:\(s\)|s)?\. interval: ?([\d.]+) ?s\.?$)");
    s = rxReplace(s, kCritInstruction, "instructions on crit $1 interval $2");
    // Wordings of rules the parser has (2026-12-01): Carpet Bombardment's "The supported skill +20% damage increase per
    // wave" (it supports Barrage Skills), Groundshaker: Cripple's "When the cast of the Supported Skill consumes Demolisher
    // Charge, +45% additional damage for that cast", Ice Shot: Ice Blast's "When a Projectile of the supported skill hits,
    // for every 1 Frostbite Rating the enemy has, 0.3% additional damage, up to +30%" and Moon Strike's "... for the skill
    // for every 100 Max Mana".
    static const Re kWaveIncrease = re(R"(^the supported skill \+?([\d.]+)% damage increase per wave$)");
    s = rxReplace(s, kWaveIncrease, "barrage skills +$1% damage increase per wave");
    static const Re kCastConsumesDemolisher = re(R"(^when the cast of the supported skill consumes demolisher charge, (.+) for that cast$)");
    s = rxReplace(s, kCastConsumesDemolisher, "when consuming demolisher charge, $1");
    static const Re kProjectileFrostbite = re(
        R"(^when a projectile of the supported skill hits, for every 1 frostbite rating the enemy has, \+?([\d.]+)% additional damage, up to \+?([\d.]+)%$)");
    s = rxReplace(s, kProjectileFrostbite, "+$1% additional damage for every 1 frostbite rating the enemy has, up to +$2%");
    static const Re kForTheSkillPer = re(R"(^(\+?[\d.]+% additional damage) for the skill (for every [\d.]+ max mana, up to \+?[\d.]+%)$)");
    s = rxReplace(s, kForTheSkillPer, "$1 for this skill $2");
    // A gear trigger keeps its interval as a cooldown: "Triggers Lv. 20 Fearless Warcry when hitting an enemy. Interval: 8s".
    static const Re kTriggerInterval = re(R"(^((?:\+?[\d.]+% chance to )?triggers? lv\. \d+ .+?)\. interval: ?([\d.]+) ?s\.?$)");
    s = rxReplace(s, kTriggerInterval, "$1. cooldown: $2s");
    // Hunter's Hand: "Trigger the Main Skill for every 2 m of movement. Interval: 3 s": an extra cast of the main skill
    // every interval (owner, 2026-11-01).
    // "Triggers the Main Active Skill 0.5 s after using an Attack Horizontal Projectile Skill. Interval: 1 s" too.
    static const Re kMainTriggerMove = re(R"(^trigger the main skill for every [\d.]+ ?m of movement\. interval: ?([\d.]+) ?s$)");
    static const Re kMainTriggerAfter =
        re(R"(^triggers the main active skill [\d.]+ ?s after using an attack horizontal projectile skill\. interval: ?([\d.]+) ?s$)");
    s = rxReplace(s, kMainTriggerMove, "triggers the main active skill every $1 s");
    // God of Machines's Dirge: "Continuously triggers the Main Active Skill. Interval: 0.2s", the same kind of trigger.
    static const Re kMainTriggerContinuous = re(R"(^continuously triggers the main active skill\. interval: ?([\d.]+) ?s$)");
    s = rxReplace(s, kMainTriggerContinuous, "triggers the main active skill every $1 s");
    s = rxReplace(s, kMainTriggerAfter, "triggers the main active skill every $1 s");
    // "Every 3 time(s) Lightning Damage is dealt, inflicts 2 stack(s) of Numbed on enemies within 10 m nearby. Interval:
    // 1 s" keeps its interval (owner, 2026-11-10: another way of Numbing, Ailments.cpp otherNumbStacks).
    static const Re kNumbEveryLightning = re(
        R"(^every \d+ time(?:\(s\)|s)? lightning damage is dealt, inflicts (\d+) stack(?:\(s\)|s)? of numbed on enemies within [\d.]+ ?m nearby\. interval: ?([\d.]+) ?s$)");
    s = rxReplace(s, kNumbEveryLightning, "numbed stacks $1 every $2 s from lightning damage");
    // Gemma's Cold Pulse (Frostbitten Heart, Blooming Frost Flower): its triggers keep their intervals.
    static const Re kColdPulseTrigger =
        re(R"(^when dealing cold damage, triggers cold pulse at the enemy's location\. interval: ?([\d.]+) ?s$)");
    static const Re kColdPulseOnFrostbite =
        re(R"(^upon inflicting frostbite, additionally casts cold pulse at the frostbitten target once\. interval: ?([\d.]+) ?s for the same target$)");
    s = rxReplace(s, kColdPulseTrigger, "cold pulse interval $1");
    s = rxReplace(s, kColdPulseOnFrostbite, "cold pulse on frostbite interval $1");
    // Backup Power's restore on inflicting Numbed keeps its interval (owner, 2026-12-04: the Life swing reads it).
    static const Re kNumbedRestore =
        re(R"(^when inflicting numbed, restores ([\d.]+)% missing life(?: and energy shield)?\. interval: ?([\d.]+) ?s$)");
    s = rxReplace(s, kNumbedRestore, "numbed life restore $1 interval $2");
    // Dance of Frost: "Enemies +8% additional Cold Damage taken for every Cold Pulse hit they took recently. Lasts for
    // 8 s. Stacks up to 4 time(s)." (whole, before its "lasts" and "stacks" are split off).
    static const Re kColdPulseStacks = re(
        R"(^enemies \+?([\d.]+)% additional cold damage taken for every cold pulse hit they took recently\. lasts for [\d.]+ ?s\. stacks up to (\d+) time(?:\(s\)|s)?\.?$)");
    s = rxReplace(s, kColdPulseStacks, "cold pulse hit cold damage taken $1 cap $2");
    // When Winter Comes (whole, before its "stacks" and "lasts" are split off).
    static const Re kWinterStacks = re(
        R"(^-([\d.]+)% elemental resistance for enemies when a barrage skill hits\. stacks up to (\d+) time(?:\(s\)|s)?\. lasts for [\d.]+ ?s\.?$)");
    s = rxReplace(s, kWinterStacks, "barrage hit elemental resistance cut $1 cap $2");
    // Escapist (Creative Genius), whole, before their intervals and stacks are taken off.
    static const Re kWhimsyOnBurst = re(
        R"(^instantly restores ([\d.]+) whimsy essence when activating spell burst, and restores ([\d.]+) additional whimsy essence for every (\d+) stacks of spell burst charge consumed\. interval: ([\d.]+) ?s$)");
    s = rxReplace(s, kWhimsyOnBurst, "whimsy essence on spell burst $1 plus $2 per $3 charges interval $4");
    static const Re kFlashWhimsy = re(
        R"(^casting a main skill has a ([\d.]+)% chance to trigger whimsy explosion without consuming whimsy essence\. interval: ([\d.]+) ?s$)");
    s = rxReplace(s, kFlashWhimsy, "whimsy explosion on main skill cast $1% interval $2");
    static const Re kContingency = re(
        R"(^summons (\d+) contingency inspiration machines when casting ingenuity overload\. their skill interval: ([\d.]+) ?s$)");
    s = rxReplace(s, kContingency, "contingency inspiration machines $1 interval $2");
    static const Re kSpareBombs = re(
        R"(^when bombs deal damage, they can generate (\d+) additional spare bomb(?:\(s\)|s)?, with a chance equal to ([\d.]+)% of the bomb's critical strike chance\. ([+-]?[\d.]+)% additional spare bomb damage$)");
    s = rxReplace(s, kSpareBombs, "spare bombs $1 at $2% of crit chance with $3% damage");
    static const Re kCoupling = re(
        R"(^for every (\d+) empower or defensive skill\(s\) affecting you, \+(\d+) max spell burst\. stacks up to (\d+) time(?:\(s\)|s)?\.?$)");
    s = rxReplace(s, kCoupling, "max spell burst $2 for every $1 empower or defensive skills affecting you cap $3");
    // Divineshot's magazine lines (owner, 2026-11-08), whole, before their commas split them.
    static const Re kRangerReload = re(R"(^click the trait skill to reload the magazine\. base reloading time is ([\d.]+) ?s$)");
    s = rxReplace(s, kRangerReload, "base reloading time is $1 s");
    static const Re kLethalReload = re(R"(^always auto-reload ammo, reloading (\d+) ammo each time\. reload time: ([\d.]+) ?s$)");
    s = rxReplace(s, kLethalReload, "reload quantity $1 with reload time $2");
    static const Re kLethalInterrupt = re(R"(^projectile skills can be cast while reloading, but will interrupt the reloading process$)");
    s = rxReplace(s, kLethalInterrupt, "projectile skills can be cast while reloading");
    static const Re kZealotMagazine = re(
        R"(^for every \+1 projectile quantity or \+1 split quantity, \+(\d+) magazine capacity \(excludes the projectile quantity and split quantity provided by the skill itself and linked support skills\)$)");
    s = rxReplace(s, kZealotMagazine, "magazine capacity $1 per outside projectile quantity");
    // Special Ammo and Magic Shot (owner, 2026-11-08), whole, before their interval and conditions are taken off.
    static const Re kMagicShotGain = re(
        R"(^(\d+)% chance to gain magic shot for ([\d.]+) ?s when consuming a special ammo\. interval: ([\d.]+) ?s\.?$)");
    s = rxReplace(s, kMagicShotGain, "magic shot chance $1 for $2 interval $3");
    static const Re kLandslide = re(R"(^while magic shot is active, using or triggering projectile skills consume all ammo in the magazine$)");
    s = rxReplace(s, kLandslide, "magic shot consumes the whole magazine");
    static const Re kNeverStopping = re(
        R"(^while magic shot is active, for every special ammo consumed, extends magic shot's duration by ([\d.]+) ?s$)");
    s = rxReplace(s, kNeverStopping, "magic shot extended $1 per special ammo");
    static const Re kWellPrepared = re(
        R"(^\+(\d+) special ammo slot(?:\(s\))?\. these slots can be installed with projectile-exclusive magnificent and noble support skills$)");
    s = rxReplace(s, kWellPrepared, "+$1 special ammo slot");
    // Ranger of Glory's Artificial Moon: two lines in one.
    static const Re kRangerMoon = re(R"(^\+([\d.]+)% chance to reload special ammo\. \+([\d.]+)% magic shot duration$)");
    s = rxReplace(s, kRangerMoon, "special ammo chance $1 with magic shot duration $2");
    // Heat Up (Zealot of War; owner, 2026-11-08), whole, before "while having ammo" and "while active" are taken off as
    // conditions.
    static const Re kHeatUpGain = re(R"(^while having ammo, for every ammo consumed, gains 1 stack of heat up$)");
    s = rxReplace(s, kHeatUpGain, "gains heat up for every ammo consumed");
    static const Re kCeasefireOverheated = re(R"(^while active, overheated can last without forcing reload$)");
    s = rxReplace(s, kCeasefireOverheated, "overheated never forces a reload");
    // Vendetta's Sting's two-in-one lines.
    static const Re kVendettaMoon = re(R"(^\+([\d.]+)% vendetta skill area\. \+([\d.]+)% additional attack damage for skills triggered by vendetta$)");
    s = rxReplace(s, kVendettaMoon, "vendetta skill area $1 with triggered attack damage $2");
    // Twinblade Onslaught and Feline Fury (owner, 2026-11-08; vendetta-questions.md 7-10), whole, before their commas,
    // "while" and "for every" are taken off.
    static const Re kTwinSpeed = re(R"(^no additional attack speed bonus is granted while dual wielding\. instead, \+?([\d.]+)% additional attack damage$)");
    s = rxReplace(s, kTwinSpeed, "dual wielding attack speed becomes $1% additional attack damage");
    static const Re kTwinBlock = re(
        R"(^no attack block chance bonus is granted while dual wielding\. instead, converts ([\d.]+)% of life regain and shield regain to restoration over time$)");
    s = rxReplace(s, kTwinBlock, "dual wielding block becomes $1% of regain as restoration over time");
    static const Re kFelineTrigger = re(
        R"(^for every ([\d.]+)% effective critical strike chance, vendetta has a 1% chance to trigger main melee attack skill 1 additional time$)");
    s = rxReplace(s, kFelineTrigger, "vendetta extra trigger per $1 effective crit");
    static const Re kFelineExcess = re(
        R"(^for every ([\d.]+)% excess critical strike chance, 1% chance to \+?([\d.]+)% additional attack damage for skills triggered by vendetta$)");
    s = rxReplace(s, kFelineExcess, "vendetta excess crit damage $2 per $1");
    // Feline Fury: "+20% additional attack damage for Critical Strikes", crit hits only (owner: Critical Strike Damage x 1.2).
    static const Re kCritStrikes = re(R"(^\+?([\d.]+)% additional attack damage for critical strikes\b)");
    s = rxReplace(s, kCritStrikes, "+$1% additional attack critical strike damage");
    // Leisurely Stroll, Swift Stalk and Vengeful Night Wraith (owner, 2026-11-08; questions 11-13), whole.
    static const Re kStrollL1 = re(R"(^vendetta has no cooldown when you have hasten$)");
    s = rxReplace(s, kStrollL1, "vendetta has no cooldown with hasten and 0% attack speed");
    static const Re kStroll = re(R"(^when having hasten, vendetta has no cooldown and vendetta gains \+?([\d.]+)% additional attack speed$)");
    s = rxReplace(s, kStroll, "vendetta has no cooldown with hasten and $1% attack speed");
    static const Re kManual = re(R"(^([+-]?[\d.]+)% additional damage for manually used main skills while incisive is active$)");
    s = rxReplace(s, kManual, "manual main skill damage $1% with incisive");
    static const Re kEndlessElites = re(
        R"(^skills triggered by vendetta deal \+?([\d.]+)% additional damage to elites while endless vendetta is active$)");
    s = rxReplace(s, kEndlessElites, "endless vendetta triggered damage $1%");
    static const Re kPhantom = re(
        R"(^for every (\d+) casts of vendetta, generates (\d+) phantoms? that casts? vendetta (\d+) additional times? on a random target within [\d.]+ ?m$)");
    s = rxReplace(s, kPhantom, "vendetta phantom $2 casting $3 every $1 casts");
    static const Re kSwiftStalk = re(R"(^\+([\d.]+)% additional incisive duration\. \+([\d.]+)% incisive effect$)");
    s = rxReplace(s, kSwiftStalk, "incisive duration $1 with incisive effect $2");
    // Weightless Step: where jumps may go (its +1 Jumps is its own line).
    static const Re kGroundJump = re(R"(^projectiles can jump off the ground, but cannot jump toward enemies they have hit before$)");
    s = rxReplace(s, kGroundJump, "projectiles can jump off the ground");
    static const Re kInterval = re(R"(\.? ?interval(?: for each enemy)?: [\d.]+ ?s.*$)");
    static const Re kIntervalValue = re(R"(interval(?: for each enemy)?: ([\d.]+) ?s)");
    if (std::smatch im; rxSearch(s, im, kIntervalValue)) result.interval = std::stod(im[1].str());
    s = rxReplace(s, kDivinity, "");
    s = rxReplace(s, kPlusSpace, "+$1");
    // Valerie's refresh keeps its interval (its value) and, Corroded, the Blur Effect after it.
    if (!s.starts_with("refreshes blur upon gaining blur")) s = rxReplace(s, kInterval, "");
}

// "(s)", names of one word, the skill a line is for, conditions and other wordings, and last the whole-line rewrites.
TOB_NOINLINE void rewriteWordings(std::string& s, ParseResult& result) {
    strip(s, "(s)");
    // Multi-word names that act as a single qualifier.
    for (std::size_t pos; (pos = s.find("clockwork core")) != std::string::npos;) s.replace(pos, 14, "clockworkcore");
    // I Will Hunt You Down: "-50% additional Cast Speed for Clockwork Core while ..." as the qualifier form.
    for (std::size_t pos; (pos = s.find("% additional cast speed for clockworkcore")) != std::string::npos;)
        s.replace(pos, 41, "% additional clockworkcore cast speed");
    // The Slash-Strike tag as one word, so qualifier and "dealt by" patterns take it.
    for (std::size_t pos; (pos = s.find("slash-strike")) != std::string::npos;) s.replace(pos, 12, "slashstrike");

    if (strip(s, " (multiplies)")) result.multiplies = true;
    // Combo stages, before the strips below: "for the Combo Finisher of this skill", "for the supported skill's
    // Combo Starter", "for this skill's Combo Starter", "for Combo Finishers" all become "for combo <stage>",
    // a condition the engine sets while working out that stage (owner).
    {
        static const Re kStage = re(R"( for (the supported skill's |this skill's |the )?combo (starter \d|starters?|finishers?))"
                                            R"(( of (?:this|the supported) skill)?)");
        std::smatch sm;
        if (rxSearch(s, sm, kStage)) {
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
        static const Re kFollowerOwn = re(R"(^(?:close guard sentry|sensory deprivation|chain shockwave) : .*$)");
        static const Re kFollowerMod = re(R"(^[a-z][a-z' -]* : )");
        if (rxMatch(s, kFollowerOwn)) s = "follower's own skill only";
        else s = rxReplace(s, kFollowerMod, "");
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
        static const Re kNearSentry =
            re(R"(^if (?:you are|the player is) within \d+ ?m from the sentry(?: placed by (?:the|this) skill)?, the sentry (?:has |deals )?)");
        if (rxSearch(s, kNearSentry)) {
            s = rxReplace(s, kNearSentry, "");
            result.selfScoped = true;
        }
        static const Re kDeployed = re(R"(([+-]?[\d.]+% (?:additional )?)([a-z ]+?) for deployed sentries)");
        s = rxReplace(s, kDeployed, "$1sentry $2");
    }
    {
        static const Re kToTangle = re(R"(^\+(\d+) to max tangle quantity)");
        s = rxReplace(s, kToTangle, "+$1 max tangle quantity");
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
        static const Re kBare = re(R"(^this skill ([\d.]+) ?% )");
        std::smatch sm;
        if (rxSearch(s, sm, kBare)) {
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
    static const Re kFollowerBuff =
        re(R"( for (?:this unit and )?(?:nearby )?allies(?: for [\d.]+ ?s)?(?: when (?:casting this skill|this skill is used))?$)");
    s = rxReplace(s, kFollowerBuff, "");
    // A follower skill's debuff on what it hits ("Enemies take +12% additional Spell Damage when this skill hits").
    // A skill card's own line read whole ("Gains Fervor when this skill hits", "Inflicts Fire Infiltration when this skill
    // hits", "Gains 5 Fervor Rating when this skill hits", "Reaps 1 s of all Damage Over Time when this skill hits") keeps
    // its ending.
    static const Re kWhenHits = re(R"( when this skill hits$)");
    static const Re kFervorOnHit = re(R"(^(?:gains \d+ fervor rating|reaps .*) when this skill hits$)");
    if (!flagLines().contains(s) && !rxMatch(s, kFervorOnHit)) s = rxReplace(s, kWhenHits, "");
    // A buff for a few seconds after a Critical Strike: "+30% additional Numbed Effect on Critical Strike with
    // Lightning Damage for 2 s", "(The supported skill) gains a buff on Critical Strike: +66% Numbed Effect for 2 s".
    {
        static const Re kOnCrit = re(R"(^(.+) on critical strike(?: with [a-z]+ damage)? for ([\d.]+) ?s$)");
        static const Re kBuffOnCrit = re(R"(^gains a buff on critical strike: (.+) for ([\d.]+) ?s$)");
        std::smatch cm;
        if (rxMatch(s, cm, kBuffOnCrit) || rxMatch(s, cm, kOnCrit)) {
            result.critBuffSeconds = std::stod(cm[2].str());
            s = cm[1].str();
        }
        // A skill card's buff: "Gains a buff when casting this skill: +60% Skill Area and +40% additional Area Damage
        // for 4 s" (the loader joins the card's label line to the next).
        static const Re kBuffOnCast =
            re(R"(^gains a buff when casting this skill: (.+?)(?: for ([\d.]+) ?s|\.? lasts (?:for )?([\d.]+) ?s)$)");
        if (rxMatch(s, cm, kBuffOnCast)) {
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
    // is one of its effects, scaled by its uptime and the effect it keeps inside Realm (SkillDps: MysticMercuryEffect).
    // "While Mystic Mercury is active, +34% additional damage for Main-Hand Weapon" is not one of its effects, so it
    // counts in full whenever Mystic Mercury exists, Born to Cleanse's Realm too (owner, 2026-11-22; MysticMercuryActive).
    static const Re kMystic = re(R"(^(?:mystic mercury gains an additional effect: (.+)|while mystic mercury is active, (.+))$)");
    if (std::smatch mm; rxMatch(s, mm, kMystic) && s.find("grants mercury pts") == std::string::npos) {
        s = std::string(mm[1].matched ? mm[1].str() : mm[2].str());
        result.effectStat = mm[1].matched ? "MysticMercuryEffect" : "MysticMercuryActive";
    }
    // Heat Up (owner, 2026-11-08; divineshot-questions.md 11-15): "Heat Up: For every stack of Heat Up, +3% additional
    // Projectile Skill Damage and 0.1 Projectile Max Deviation Angle" and Eternal Flames' "Heat Up gains an additional
    // effect: For every stack of Heat Up, 0.4% additional Attack and Cast Speed": per stack (SkillDps sets the stacks),
    // scaled by Heat Up Effect. The spread has no DPS effect (as elsewhere).
    static const Re kHeatUp = re(
        R"(^heat up(?: gains an additional effect)?: for every stack of heat up, (.+?)(?: and [\d.]+ projectile max deviation angle)?$)");
    if (std::smatch hm; rxMatch(s, hm, kHeatUp)) {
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
    static const Re kOrigin = re(R"(^gains origin of [a-z ]+?(?::|, giving the summoner) (.+?)(?: to the summoner)?$)");
    if (std::smatch om; rxMatch(s, om, kOrigin)) {
        s = std::string(om[1].str());
        result.playerBuff = true;
        result.effectStat = "OriginEffect";
    }
    // Modularization: Sever (Noble): "+1.2% additional damage for the summoner when there is at least 1 Minion summoned
    // by the supported skill", a buff on you. The Module's minion is always there (owner, 2026-10-28).
    static const Re kSummonerBuff =
        re(R"(^(.+) for the summoner when there (?:is|are) at least 1 minions? summoned by the supported skill$)");
    if (std::smatch sm; rxMatch(s, sm, kSummonerBuff)) {
        s = std::string(sm[1].str());
        result.playerBuff = true;
    }
    // Heart of Magic: "Gains 1 stack of Focus Blessing every 0.5 s. Loses Focus Blessing instead if you have not
    // dealt any Critical Strikes recently": a Focus Blessing source while you crit.
    static const Re kFocusOverTime = re(
        R"(^gains 1 stack of focus blessing every [\d.]+ ?s\. loses focus blessing instead if you have not dealt any critical strikes recently$)");
    if (rxMatch(s, kFocusOverTime)) s = "gains focus blessing over time";
    // Pantheon's Elegy's Assassin's Dirge (tlidb Numbed page).
    if (s == "assassin's dirge") s = "changes the base effect of numbed to: +8% additional damage taken";
    // Blessing conditions, reworded into the "while"/"when having at least" forms the condition parser reads.
    // "+10% additional Spell Damage at Max Focus Blessings", "... when at max Tenacity Blessing", "... when Agility
    // Blessing reaches max stacks", "Has Hasten when reaching Max Agility Blessing stacks": the regular stacks are at
    // their max (canonicalFlag "<type> blessing at max").
    static const Re kAtMaxBlessing = re(
        R"(^(.*?),? (?:when )?(?:at max|when reaching max) (focus|agility|tenacity) blessings?(?: stacks)?$)");
    s = rxReplace(s, kAtMaxBlessing, "$1 while $2 blessing is at max");
    static const Re kReachesMax = re(R"(^(.*?),? when (focus|agility|tenacity) blessing reaches max stacks$)");
    s = rxReplace(s, kReachesMax, "$1 while $2 blessing is at max");
    // "When Tenacity Blessing is at least at 5 stack(s), +300 Attack Critical Strike Rating and ...".
    static const Re kLeadingAtLeast = re(R"(^when (focus|agility|tenacity) blessing is at least at (\d+) stacks?, (.+)$)");
    s = rxReplace(s, kLeadingAtLeast, "$3 when having at least $2 stacks of $1 blessing");
    // Will: "... when any Blessing is at least at 6 stack(s)": the type with the most stacks (canonicalVar).
    static const Re kAnyAtLeast = re(R"(^(.*) when any blessing is at least at (\d+) stacks?$)");
    s = rxReplace(s, kAnyAtLeast, "$1 when having at least $2 stacks of highest blessing");
    // Elementalist (Prophecy of Revelation): "If you have dealt Fire Damage recently, 0.6% additional ...".
    static const Re kLeadingDealt = re(R"(^if you have dealt (\w+) damage recently, (.+)$)");
    s = rxReplace(s, kLeadingDealt, "$2 if you have dealt $1 damage recently");
    // Crossed Lightning: "When having at least 240 Dexterity, +44% additional damage": the trailing form.
    static const Re kLeadingHavingAtLeast =
        re(R"(^when having at least (\d+) (strength|dexterity|intelligence|max life|max mana|max energy shield), (.+)$)");
    s = rxReplace(s, kLeadingHavingAtLeast, "$3 when having at least $1 $2");
    // "+35.5% additional damage for the supported skill when it lands a Critical Strike": the same as "additional damage
    // on Critical Strike".
    static const Re kWhenItCrits = re(R"(^([+-]?[\d.]+% additional (?:hit )?damage) when it lands a critical strike$)");
    s = rxReplace(s, kWhenItCrits, "$1 on critical strike");
    // Inexhaustible Barrage: "... for the supported skill when using a gun / a cannon": the worn weapon's switch
    // (load/Gear.cpp weaponConditions).
    static const Re kWhenUsingGun = re(R"(^(.*) when using an? (gun|cannon)$)");
    s = rxReplace(s, kWhenUsingGun, "$1 while wielding a $2");
    // Kismet: War Hammer: "... when wielding a hammer": the same switch as "while wielding a Hammer" (load/Gear.cpp).
    static const Re kWhenWielding = re(R"(^(.*) when wielding (an? (?:sword|axe|hammer|dagger)|claws)$)");
    s = rxReplace(s, kWhenWielding, "$1 while wielding $2");
    // "When having Agility Blessing, has Hasten".
    static const Re kLeadingHaving = re(R"(^when having (focus|agility|tenacity) blessing, (.+)$)");
    s = rxReplace(s, kLeadingHaving, "$2 while $1 blessing is active");
    // Providential Grace: "... if the max stacks of Focus Blessing is not lower than the stacks of other Blessings",
    // max stacks against max stacks (owner).
    static const Re kMaxNotLower = re(
        R"(^(.*) if the max stacks of (focus|agility|tenacity) blessing is not lower than the stacks of other blessings$)");
    s = rxReplace(s, kMaxNotLower, "$1 while $2 blessing max stacks are the highest");
    // Starcatcher: "+6% additional Cast Speed per second when an Elite is Nearby, up to +18%". It reaches the cap
    // within seconds of an Elite (the dummy counts as one, owner), so the cap applies while one is nearby.
    static const Re kPerSecondNearElite =
        re(R"(^[+-]?[\d.]+% (.+?) per second when an elite is nearby, up to (\+?[\d.]+%)$)");
    s = rxReplace(s, kPerSecondNearElite, "$2 $1 while an elite is nearby");
    // Thrive in Adversity: "when there is an Elite within 20 m" / "when there are no Elites within 20 m" (the dummy is
    // an Elite in reach).
    static const Re kEliteWithin = re(R"( when there is an elite within [\d.]+ ?m$)");
    static const Re kNoEliteWithin = re(R"( when there are no elites within [\d.]+ ?m$)");
    s = rxReplace(s, kEliteWithin, " while an elite is nearby");
    s = rxReplace(s, kNoEliteWithin, " while no elite is nearby");
    // ASSUMED (not confirmed): a "at max channeled stacks" bonus counts in full for Channeled skills.
    static const Re kMaxChanneled = re(R"(^at max channeled stacks, (.+) for [\d.]+ ?s$)");
    s = rxReplace(s, kMaxChanneled, "$1");
    // Domain Expansion: "... when there are at least 5 enemies within 10 m": the dummy, an Elite, counts as 5 (owner).
    static const Re kAtLeastEnemies = re(R"(^(.+) when there are at least [1-5] enemies within [\d.]+ ?m$)");
    s = rxReplace(s, kAtLeastEnemies, "$1");

    // "+19% additional Elemental Damage dealt by Spell Skills" -> "+19% additional spell elemental damage";
    // "+62% additional Ailment Damage dealt by Projectiles" -> "+62% additional projectile ailment damage".
    // Other wordings of lines read below: "+30% additional damage to Elites" (against Elites), "Inflicts Cold Infiltration
    // on hit" (when dealing damage: a hit deals damage).
    static const Re kToElites = re(R"(^(.*% additional damage) to elites$)");
    s = rxReplace(s, kToElites, "$1 against elites");
    // "Against Legendary enemy units": Legendary is Elite here, so the dummy is one (owner, 2026-11-03).
    static const Re kLegendaryUnits = re(R"(^(.*) against legendary enemy units$)");
    s = rxReplace(s, kLegendaryUnits, "$1 against elites");
    static const Re kInfiltrationOnHit = re(R"(^inflicts (\w+) infiltration on hit$)");
    s = rxReplace(s, kInfiltrationOnHit, "inflicts $1 infiltration when dealing damage");
    // "+30% additionalSpell Burst Charge Speed": a missing space in the game's text.
    static const Re kAdditionalJoined = re(R"(% additional(?=[a-z]))");
    s = rxReplace(s, kAdditionalJoined, "% additional ");
    // "-20% additional Spell Burst Hit Damage": hit damage for skills cast by Spell Burst.
    static const Re kBurstHit = re(R"(^([+-]?[\d.]+% additional) spell burst hit damage$)");
    s = rxReplace(s, kBurstHit, "$1 hit damage for skills cast by spell burst");
    // A canvas's "... for skills cast by Spell Burst when Spell Burst is activated by the supported skill": the main
    // skill is the only one that activates Spell Burst here, so its bursts are the ones meant.
    static const Re kActivatedBySupported = re(R"( when spell burst is activated by the supported skill$)");
    s = rxReplace(s, kActivatedBySupported, "");
    // A per clause after it stays: "5.9% additional damage dealt by Slash-Strike skills for each enemy affected, ...".
    static const Re kDealtBy =
        re(R"(^(.*?% (?:additional )?)(.*?)damage dealt by (\w+?)s?(?: skills)?((?: for each | for every | per |, ).*)?$)");
    std::smatch m;
    if (rxMatch(s, m, kDealtBy)) s = m[1].str() + m[3].str() + " " + m[2].str() + "damage" + m[4].str();
    // Terra Charge bonus (owner: the per-charge bonuses add up, and last the whole Terra): "+26% additional damage for
    // the skill for every Terra Charge consumed", Frost Terra's "For each Terra Charge consumed when this skill is cast,
    // that cast deals 26% additional damage", Corrosive Shot's "... this skill +26% additional damage dealt to enemies
    // on the Terra" (the dummy stands on it) -> "+26% additional damage for every terra charge consumed".
    static const Re kTerraBonus = re(
        R"(^(?:([+-]?[\d.]+% additional damage) for the skill for every terra charge consumed|)"
        R"(for each terra charge consumed when this skill is cast, that cast deals ([+-]?[\d.]+)% additional damage|)"
        R"(for every stack of terra charge consumed, this skill ([+-]?[\d.]+)% additional damage dealt to enemies on the terra)$)");
    if (rxMatch(s, m, kTerraBonus)) {
        const std::string pct = m[1].matched ? m[1].str() : (m[2].matched ? m[2].str() : m[3].str()) + "% additional damage";
        s = pct + " for every terra charge consumed";
    }
    // A follower Origin mod's name ahead of its text: "Elemental Intensification : +12% Elemental Damage ...".
    static const Re kModName = re(R"(^[a-z' -]+ : (.+)$)");
    s = rxReplace(s, kModName, "$1");
    // The first whole-line rewrite that matches (wholeRewrites(), above).
    const std::vector<std::pair<Re, std::string>>& kWhole = wholeRewrites();
    for (const auto& [from, to] : kWhole)
        if (rxMatch(s, from)) {
            s = rxReplace(s, from, to);
            break;
        }
}

} // namespace

// Rewrites that make wording uniform before any matching.
std::string preprocess(std::string_view line, ParseResult& result) {
    std::string s = normalizeText(line);
    rewriteTriggerLines(s, result);
    rewriteWordings(s, result);
    return trim(s);
}

} // namespace tob::parser
