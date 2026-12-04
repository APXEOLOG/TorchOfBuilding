#pragma once

#include "tob/Build.h"

#include <string>
#include <vector>

namespace tob {

// The character's Max Life, Max Mana and Max Energy Shield, and the Mana (or Life) sealed by passive skills
// (tlidb Life, Mana, Shield, Seal and Sealed Mana Compensation; owner, 2026-10-27):
//   Max Life   = (50 + 13 x (level - 1) + flat) x (1 + increased %) x each additional
//   Max Mana   = (40 + 5 x (level - 1) + flat) x (1 + increased %) x each additional
//   Max ES     = (worn items' local Energy Shield + flat) x (1 + increased %) x each additional
//                + "Adds X% of Max Life to Energy Shield" of the final Max Life
//                + Ward's "Adds X% of Sealed Mana/Life as Energy Shield" (ASSUMED: also unscaled)
//   Each passive skill seals its card % x its supports' Mana Cost Multipliers (each fixed at 95% by Off The Beaten
//   Track) / Sealed Mana Compensation
//   (1 + increased, x each additional; the global lines and that skill's own "for the supported skill" ones).
//   Armor      = flat (gear Armor too) x (1 + increased) x each additional, at least 0. Damage reduction (tlidb Armor):
//                Armor / (0.9 x Armor + 3000 + 300 x min(enemy level, 90)); 60% of it (+ "Armor Effective Rate for
//                Non-Physical Damage") against non-Physical Damage. Each is capped at 80% after that (owner).
//   Evasion    = (2 per level gained + flat, gear Evasion too) x (1 + increased) x each additional. Evade chance (tlidb
//                Evade): 1 - (Accuracy x 1.15) / (Accuracy + 0.5 x Evasion^0.75), between 0 and 75%.
//   Resistance = the lines' sum (Elemental counts for Fire, Cold and Lightning); the effective one is at most the Max
//                Resistance, 60% + "Max ... Resistance" lines, never above 90% (tlidb Resistance).
//   Block      = Attack / Spell Block Chance up to 100%; Block Ratio 30% + lines, up to 60% + "Block Ratio Upper
//                Limit" lines, never above 80% (tlidb Block).
struct Defences {
    // The attributes after their bonuses, as the calculation reads them, and Movement Speed's increase (%, the Config's
    // "movement speed" when set): for summaries (shared builds' "reported"), not read by the calculation from here.
    double strength = 0.0, dexterity = 0.0, intelligence = 0.0;
    double movementSpeed = 0.0;
    double maxLife = 0.0;
    double maxMana = 0.0;
    double maxEnergyShield = 0.0;
    struct Seal {
        std::string skill;
        double percent = 0.0;   // of Max Mana, or of Max Life when it seals Life
        bool life = false;      // "Replaces Sealed Mana of the supported skill with Sealed Life"
    };
    std::vector<Seal> seals;
    double sealedManaPercent = 0.0;   // all seals of Mana together, at most 100
    double manaSealNeeded = 0.0;      // the same before that cap: over 100, the game would not let them all be on
    double lifeSealNeeded = 0.0;
    double sealedLifePercent = 0.0;
    double sealedMana = 0.0;
    double sealedLife = 0.0;
    double unsealedMana = 0.0;
    double unsealedLife = 0.0;

    double armor = 0.0;
    double armorReduction = 0.0;              // against Physical hits, 0-0.8
    double armorReductionNonPhysical = 0.0;
    double evasion = 0.0;
    double evadeChance = 0.0;                 // 0-0.75, against attacks
    double spellEvadeChance = 0.0;            // against spells: 60% of Evasion unless a line lifts that
    double avoidChance = 0.0;                 // Chance to Avoid Damage, 0-0.6
    // Fire, Cold, Lightning, Erosion: the lines' total, the cap, and what applies (the lower of the two).
    struct Resistance {
        double total = 0.0;
        double max = 60.0;
        double effective = 0.0;
    };
    Resistance fire, cold, lightning, erosion;
    double attackBlock = 0.0;   // %, at most 100
    double spellBlock = 0.0;
    double blockRatio = 30.0;   // %
    // Regain (tlidb Regain manual): on hit, this % of missing Life / Energy Shield at once, at most 30%, once per interval
    // (base 0.5 s, each its own). Twinblade Onslaught (owner, 2026-11-08) turns a share of both into Restoration Over Time,
    // in place of dual wielding's Attack Block: what is left as Regain, and that share. The shares add (Rebirth's too), up to
    // 100% (owner, 2026-11-08). ASSUMED: the 30% cap comes first.
    double lifeRegain = 0.0, shieldRegain = 0.0;
    double lifeRegainInterval = 0.5, shieldRegainInterval = 0.5;
    double lifeRegainAsRestoration = 0.0, shieldRegainAsRestoration = 0.0;
    // How the converted share restores (owner's clips, 2026-11-08, read from the HUD Life to the point): each Regain makes
    // a Restoration of that % of the missing Life at the hit, given evenly over 2 s in 0.1 s ticks, the first at once;
    // several run side by side. The share left as Regain comes at once, as usual.
    double regainRestorationSeconds = 2.0;
    // Life Regeneration a second (Life points): % of Max Life and flat, times Life Regeneration Speed (Defence.cpp).
    double lifeRegenPerSecond = 0.0;

    // Effective HP by incoming damage type (see calculateDefences).
    double ehpPool = 0.0;   // damage it takes to empty Life, before mitigation
    struct TypeEhp {
        double taken = 1.0;      // damage taken per 1 hit damage of this type, after conversion and mitigation
        double maxHit = 0.0;     // the biggest single hit survived: pool / taken
        double attackEhp = 0.0;  // average over many attack hits: evade and Attack Block count
        double spellEhp = 0.0;   // ... spell hits: Spell Block counts
        double dotEhp = 0.0;     // damage over time: resistance and damage-taken lines only
    };
    TypeEhp physicalEhp, fireEhp, coldEhp, lightningEhp, erosionEhp;
};

// Config "enemy level" (default 90, the formula's cap) and "enemy accuracy" (default: tli-dps-calc's monster Accuracy at
// that level, 130 at level 1 to 680 from level 90) set the attacker.
//
// EHP (a model, not a game number; proposed 2026-10-28, open questions marked ASSUMED):
//   pool       = min(x / (1 - f), x + unsealed Mana), x = unsealed Life + Max ES, or min(Life / b, Life + ES) when b of
//                the damage bypasses Energy Shield; f = "X% of damage is taken from Mana before Life" (at most 100%).
//   taken(T)   = sum over the types U a hit of type T becomes ("Converts X% of Physical Damage taken to Fire Damage";
//                "random Elemental" is a third each, owner: fair) of share x (1 - Armor reduction for U) x (1 - U's
//                effective resistance) x (1 + plain damage-taken lines) x each additional damage-taken line.
//   max hit    = pool / taken(T).
//                Taken conversion comes before mitigation and applies to every form of damage, over 100% scaled back
//                proportionally (tlidb Damage Type Conversion, Damage Form).
//   attack EHP = max hit / ((1 - evade) x (1 - avoid) x (1 - Attack Block chance x Block Ratio)).
//   spell EHP  = the same with Spell Block, and evade from 60% of Evasion (owner: spells reduce your Evasion by 40%
//                unless "Spell Damage will not additionally reduce Evasion by default"; "additional Evasion on Spell
//                Damage" multiplies it). Avoid = Chance to Avoid Damage, at most 60% (tlidb).
//   DoT EHP    = pool / taken(T) without Armor: no Armor, Block, Evade or Avoid (tlidb Damage Form).
Defences calculateDefences(const BuildState& build);
// A resistance as the sheet shows it: what applies, and past the max the lines' total in brackets, as the crit chance
// row does ("75% (112%)").
std::string resistanceText(const Defences::Resistance& res);
// Life Regeneration a second (Life points) from the build's lines, read with `ctx` (Defences::lifeRegenPerSecond; the
// calculation works it out again once Blessing stacks are known, for "per stack of Tenacity Blessing owned").
double lifeRegeneration(const ModDB& db, const EvalContext& ctx, double maxLife);

// A sealing skill's Sealed Mana Compensation: the stats of lines naming it ("for Steadfast", also read for its Precise
// version; "for Spirit Magus Skills" for a "Summon ... Magus" skill), and its total increased compensation asked as
// that skill (skillCtx carries its name and card tags, so "for the supported skill" and "for Aura Skills" count).
std::vector<std::string> namedCompensationStats(const std::string& skillName);
double sealedManaCompensation(const ModDB& db, const std::string& skillName, const EvalContext& skillCtx);

} // namespace tob
