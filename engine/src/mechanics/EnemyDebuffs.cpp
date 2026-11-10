// Enemy debuffs: Infiltrations, Intimidated, Paralysis, Crowd Control, Marks, Frail, First Flake.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// An enemy debuff from the main skill or from another active skill (owner, 2026-11-01: any source counts).
bool CalcContext::enemyGets(std::string_view stat) {
    return flagSet(stat) || build.externalDebuffs.contains(std::string(stat));
}

// Enemy debuffs.
void CalcContext::frail() {
    if (enemyGets("InflictFrail")) {
        Mod m = builtin("DamageTaken", ModType::Additional, 15.0, "Frail");
        m.requiredTags = bit(SkillTag::Spell);
        m.effectStat = "FrailEffect";
        db.add(m);
        debuffRow("Frail");
    }
}

void CalcContext::infiltrationTypes() {
    // Grasp of Truth: each Infiltration for a type the skill deals.
    // "if you have dealt Cold Damage recently" (owner, 2026-11-06): on by itself for what the skill deals (Build.cpp has the other active
    // skills), and for Critical Strikes unless they cannot happen. A Config switch set off stays off.
    for (DamageType t : kAllDamageTypeList)
        if (const std::string key = "dealt " + normalizeText(std::string(toString(t))) + " damage recently"; !cfg.flags.contains(key) && skillDeals(t))
            cfg.flags[key] = true;
    if (!cfg.flags.contains("dealt a critical strike recently")) cfg.flags["dealt a critical strike recently"] = !flagSet("CannotCrit");
}

bool CalcContext::dealsInfiltrationType(DamageType type) {
    return enemyGets("InflictDealtInfiltration") && skillDeals(type);
}

// Infiltrations on the enemy, by type, as the share of the time each is up (Vajra Handguards); Config sets the count.
void CalcContext::infiltrationEffects() {
    infiltrationsSet = cfg.var("infiltration effects").has_value();
    if (enemyGets("InflictFireInfiltration") || dealsInfiltrationType(DamageType::Fire)) {
        hasInfiltration(DamageType::Fire, 1.0);
        Mod m = builtin("DamageTaken", ModType::Additional, 13.0, "Fire Infiltration");
        m.damageTypes = bit(DamageType::Fire);
        m.effectStat = "FireInfiltrationEffect";
        db.add(m);
        debuffRow("Fire Infiltration");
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
        debuffRow("Lightning Infiltration");
    }
    if (enemyGets("InflictColdInfiltration") || dealsInfiltrationType(DamageType::Cold)) {
        hasInfiltration(DamageType::Cold, 1.0);
        Mod m = builtin("DamageTaken", ModType::Additional, 13.0, "Cold Infiltration");
        m.damageTypes = bit(DamageType::Cold);
        m.effectStat = "ColdInfiltrationEffect";
        db.add(m);
        debuffRow("Cold Infiltration");
    }
    // Intimidated (tlidb, confirmed): +12% additional damage taken, scaled by Intimidating Effect.
    if (enemyGets("InflictIntimidated") || cfg.flag("intimidated")) {
        cfg.flags["intimidated"] = true;
        Mod m = builtin("DamageTaken", ModType::Additional, 12.0, "Intimidated");
        m.effectStat = "IntimidatingEffect";
        db.add(m);
        debuffRow("Intimidated");
    }
}

void CalcContext::hasInfiltration(DamageType type, double up) {
    infiltrations[type] = std::max(infiltrations[type], up);
    if (infiltrationsSet) return;
    double count = 0.0;
    for (const auto& [t, share] : infiltrations) count += share;
    cfg.vars["infiltration effects"] = count;
}

// Paralysis (owner, confirmed): +15% damage taken as its own multiplier, scaled by Paralysis Effect and Crowd
// Control Effects (ModDB::effectScale adds the latter).
void CalcContext::crowdControl() {
    if (enemyGets("InflictParalysis")) {
        // "against Paralyzed enemies" lines hold while the build Paralyzes (Config "paralyzed" can switch them off).
        if (!cfg.flags.contains("paralyzed")) cfg.flags["paralyzed"] = true;
        Mod m = builtin("DamageTaken", ModType::Additional, 15.0, "Paralysis");
        m.effectStat = "ParalysisEffect";
        db.add(m);
        debuffRow("Paralysis");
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
        for (const char* f : {"frostbitten", "frozen", "paralyzed", "knocked back", "weakened", "slowed", "taunted", "blinded",
                              "sacrificial pawn"})
            types += cfg.flag(f) ? 1.0 : 0.0;
        cfg.vars["crowd control types"] = types;
    }
    // Thea's Mountain of Sins (owner, 2026-11-10): -20% Erosion Resistance on the Desecrated dummy while it is under any
    // crowd control effect (Sacrificial Pawn among them), taken off its resistance as other cuts.
    if (flagSet("MountainOfSins") && cfg.flag("desecrated") && *cfg.var("crowd control types") > 0.0) {
        Mod m = builtin("Penetration", ModType::Base, 20.0, "Mountain of Sins");
        m.group = kEnemyDebuffGroup;
        m.damageTypes = bit(DamageType::Erosion);
        db.add(std::move(m));
        debuffRow("Mountain of Sins");
    }

    // Dance Step: Eternal Sleep (tlidb): +66% additional damage taken. Crimson Endless Dance picks a random Dance Step,
    // so it is a Config toggle, off by default (owner).
    if (flagSet("DanceStep") && cfg.flag("eternal sleep"))
        db.add(builtin("DamageTaken", ModType::Additional, 66.0, "Eternal Sleep"));
    if (cfg.flag("slowed")) debuffRow("Slow");
    if (cfg.flag("blinded")) debuffRow("Blind");
    if (cfg.flag("weakened")) debuffRow("Weaken");
    // Curses on the dummy (ruling 4: on-hit curses stay up); a Preparation curse's row comes from its recasts instead.
    if (cfg.flag("cursed"))
        for (const std::string& curse : build.curses) debuffRow(curse);

    // Enhanced Mark (tlidb): +15% additional Projectile Damage taken for 3 s; counts as Mark and replaces it.
    // ASSUMED: a Spirit Magus' steady hits keep it up the whole time.
    if (enemyGets("InflictEnhancedMark")) {
        cfg.flags["marked"] = true;
        Mod m = builtin("DamageTaken", ModType::Additional, 15.0, "Enhanced Mark");
        m.requiredTags = bit(SkillTag::Projectile);
        db.add(m);
        debuffRow("Enhanced Mark");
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
        debuffRow("Mark");
    }

    for (const BuildState::BuffUptime& u : build.buffUptimes) {
        r.breakdown.add("Buffs", std::format("{}: lasts {:.2f} s, cooldown {:.2f} s, up {:.0f}% of the time", u.name,
                                             u.duration, u.cooldown, u.uptime * 100.0));
        // The Dummy's Buff Timeline (owner, 2026-11-09, ruling 3): up from each cast for its duration, cast again on its
        // cooldown. Config "<skill> uptime" sets it. ASSUMED: the first cast is at the first hit.
        if (u.handCast && u.cooldown > 0.0) r.handCasts.push_back({u.name, u.cooldown, u.castSeconds});
        const std::string var = normalizeText(u.name) + " uptime";
        if (u.cooldown > 0.0 && u.duration > 0.0 && u.uptime < 1.0 && !cfg.var(var))
            addChanceState({var, u.name, "Buffs", "", u.uptime, 0.0, 1.0 / u.cooldown, 1.0, 1.0, u.duration, 0.0, true, ""});
    }
}

// Gemma's Condensed Frost (Glacial Night; tlidb hover, owner 2026-11-10): "+0.35% additional Cold Damage taken for each
// point of Frostbite Rating exceeding 120, up to +28%", on the dummy while it is Frostbitten. Only its actual rating
// counts (not First Flake's deemed rating, so this runs first); Frostbite Effect changes neither; "Condensed Frost
// Effect" scales the value and its cap together. Its own multiplier, on Cold Damage taken only (the final type).
void CalcContext::condensedFrost() {
    constexpr double kCondensedFrostPerPoint = 0.35, kCondensedFrostCap = 28.0;   // tlidb hover
    if (!flagSet("CondensedFrost") || !cfg.flag("frostbitten")) return;
    const double over = std::max(0.0, r.frostbiteRating - kFrostbiteRatingCap);
    if (over <= 0.0) return;
    Mod m = builtin("DamageTaken", ModType::Additional, std::min(kCondensedFrostCap, kCondensedFrostPerPoint * over), "Condensed Frost");
    m.damageTypes = bit(DamageType::Cold);
    m.effectStat = "CondensedFrostEffect";
    db.add(m);
}

// Gemma's First Flake of Strange Snow (owner, 2026-11-01): "Each type of Crowd Control Effect, Ailment, and Curse
// afflicting an enemy is deemed to have 50 additional Frostbite Rating, up to 350": every ailment, Curse and Crowd
// Control Effect on the dummy, Frostbite (and Freeze) counted once. The bonus is capped at 350 and goes past the
// Frostbite Rating's upper limit. ASSUMED: it adds to the Frostbite bonus only, not to Frozen (decided above).
void CalcContext::firstFlake() {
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
}

} // namespace tob::calc
