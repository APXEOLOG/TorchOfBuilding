#pragma once

#include "tob/Tags.h"

#include <optional>
#include <string>
#include <vector>

namespace tob {

// How a modifier combines with others of the same stat.
//
// Torchlight Infinite rules (confirmed by the project owner):
//   Base       - flat values, summed.
//   Increased  - all "increased" (written as "+X% Foo") summed into one bucket: (1 + sum/100).
//   Additional - every "+X% additional Foo" is its own multiplier: product of (1 + v/100).
//                Exception: mods sharing a non-empty `group` add together first and then
//                multiply as one (used for same-item stacking without "(multiplies)").
//   Bucket     - named special buckets such as "Tangle damage enhancement": summed within the
//                bucket named by `group`, then each bucket multiplies: product of (1 + sum/100).
//   Override   - replaces the computed value (first matching wins).
//   Flag       - boolean switch; value != 0 means set.
enum class ModType : std::uint8_t { Base, Increased, Additional, Bucket, Override, Flag };

std::string_view toString(ModType t);

// Value scales with a variable: value * floor(var / per), optionally capped at `limit`
// (the cap applies to the scaled result, matching "up to +X%" wording).
// Confirmed TLI rule: the steps of one mod add together into a single bonus. Only when the line
// says "(multiplies)" does each step compound, e.g. Double Rainbow's
// "+17% additional damage for every 2 types ... (multiplies)" -> (1.17)^steps.
struct PerStat {
    std::string var;            // canonical variable name, e.g. "focus blessing", "projectile speed"
    double per = 1.0;
    std::optional<double> limit;
    bool multiplies = false;    // compound per step (Additional mods only)
    // "Stacks up to N times": when the variable is not set, the config may assume full stacks.
    std::optional<double> maxStacks;
    // "For every 8 m moved recently ... Stacks up to 4 times": the steps stop at 4.
    std::optional<double> maxSteps;
    // "Per +3% Sealed Mana Compensation": a % step counts its fractions (owner, 2026-10-31: 52.5% gives 17.5 steps,
    // the sheet's 35% Aura Effect). Other steps count whole.
    bool exact = false;
};

// A mod only applies while its conditions hold. Either a named flag (set or, when negated, not
// set) or a variable threshold ("when having at least 6 unfired Frost Bolts").
struct Condition {
    std::string flag;           // canonical flag name, e.g. "frozen", "cursed", "spell aggression"
    bool negate = false;
    std::string var;            // when non-empty: condition is var >= atLeast
    double atLeast = 0.0;
};

// `group` of a Penetration mod that is really a debuff on the enemy ("-35% Elemental Resistance for enemies within
// 20m", Scorch): it lowers the enemy's resistance for everyone hitting it, minions too (owner, 2026-11-03).
inline constexpr const char* kEnemyDebuffGroup = "enemy debuff";

struct Mod {
    std::string stat;           // e.g. "Damage", "HitDamage", "CritRating", "Penetration"
    ModType type = ModType::Base;
    double value = 0.0;

    TagMask requiredTags = 0;           // skill must have ALL of these tags
    TagMask anyTags = 0;                // and, when set, at least ONE of these ("for Projectile and Beam Skills")
    DamageTypeMask damageTypes = 0;     // 0 = not damage-type specific
    std::string group;                  // see ModType comment

    std::vector<Condition> conditions;
    std::optional<PerStat> per;

    // Only applies when evaluating this skill (supports, a skill's own lines). Empty = global.
    std::string skillScope;
    // The value is scaled by (1 + Increased(effectStat)/100), evaluated in `effectScope`'s skill
    // context: curse values by CurseEffect, auras by AuraEffect, buffs by their own Effect stat.
    std::string effectStat;
    std::string effectScope;

    // A buff gained on Critical Strike for this many seconds: the value is scaled by the chance that a crit lands
    // within that time (owner). 0 = not such a buff.
    double critBuffSeconds = 0.0;
    // With an interval, each crit (at most one per interval) adds a stack with its own critBuffSeconds duration, and
    // the value is scaled by the mean stack count (Keep It Up, owner 2026-11-01). 0 = one buff, refreshed.
    double critBuffInterval = 0.0;
    // A buff gained when casting the skill for this many seconds: up min(1, casts per second x seconds) of the time.
    double castBuffSeconds = 0.0;
    // A Pactspirit effect up for timedSeconds (x the character's Skill Effect Duration) out of a fixed timedCooldown
    // (Cooldown Recovery Speed does not shorten it): Burning Heart, Excruciating Thunder (owner).
    double timedSeconds = 0.0;
    double timedCooldown = 0.0;

    std::string source;                 // human readable origin, e.g. "Talent: Elimination"
};

} // namespace tob
