// One hit: damage rolls, conversions, the enemy's mitigation, crit, and the spell hit.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// A skill's own step when its card has one (Burst: x1.1 a level past 20, owner 2026-11-09), else the usual.
double skillLevelDamage(const MainSkill& s) {
    if (s.levelDamageStep > 0.0) return std::pow(1.0 + s.levelDamageStep, std::max(0, s.level - 20));
    return skillLevelDamageMultiplier(s.level);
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

void CalcContext::enemySide() {
    // Goddess of Knowledge's Dirge: "The base main attribute no longer additionally increases damage".
    // Chromatic Shot: Lightchaser's "+25% additional damage ratio granted by the supported skill's main attribute".
    mainStatPerPoint =
        flagSet("NoMainStatDamage") ? 0.0 : kMainStatDamagePerPoint * db.more({"MainStatDamageRatio"}, ctx);
    // Shadowdancer's Dirge: "Converts Physical Damage taken by enemies within 10m to Lightning Damage". Physical damage is
    // mitigated as Lightning (resistance, Penetration, the non-physical armor cut, Lightning damage taken) but keeps its
    // Physical bonuses (owner, 2026-11-01).
    physicalTakenAsLightning = flagSet("PhysicalTakenAsLightning");
    // Gemma's Dress Licker: "Converts 100% of Physical Damage taken by enemies within the range of Purgatory to Fire
    // Damage", taken the same way. ASSUMED: like the Dirge, it keeps its Physical bonuses.
    physicalTakenAsFire = !physicalTakenAsLightning && flagSet("PhysicalTakenAsFire");
}

// The enemy's armor mitigation for a damage type, lowered by Juggernaut's "-10% additional Armor" stacks, which add
// up (owner, 2026-11-02). ASSUMED: the mitigation scales with the Armor (exact at -100%, where it is gone).
// After Armor Penetration from `d`. "Ignores Armor" (The Coward's Counterfire): the armor counts as 0 and Penetration
// does nothing (owner, 2026-11-05). It is your own line, so it is not in the troops' `d`.
double CalcContext::enemyArmor(const ModDB& d, DamageType t, const EvalContext& c) {
    if (d.flag("IgnoreEnemyArmor", c)) return 0.0;
    return (t == DamageType::Physical ? build.enemy.armorPhysical : build.enemy.armorNonPhysical) *
               std::max(0.0, 1.0 + db.sum(ModType::Increased, {"EnemyArmor"}, c) / 100.0) -
           d.sum(ModType::Base, {"ArmorPenetration"}, c);
}

// The enemy's resistance after Penetration. "-X% Resistance" cuts are read as Penetration, except where a line sets
// them apart: Sun's Embrace multiplies the resistance after the cuts and before true Penetration (owner, 2026-11-05).
// "ignores enemy Fire Resistance" (Dragon Breath Armor): it counts as 0 and Penetration does nothing (owner, 2026-11-05;
// needs a dummy check). Sun's Embrace has no cap (owner, 2026-11-05).
double CalcContext::enemyRes(const ModDB& d, const EvalContext& c) {
    if (d.flag("IgnoreEnemyResistance", c)) return 0.0;
    const double all = d.sum(ModType::Base, {"Penetration"}, c);
    // Ice to Blaze: "The Fire Resistance of Frostbitten enemies is fixed at -5%" (owner, 2026-11-10): "-X% Resistance"
    // cuts on the enemy do nothing then, your own Penetration still lowers it.
    for (const Mod& m : d.mods())
        if (m.stat == "EnemyResistanceFixed" && d.applies(m, c)) {
            double cuts = 0.0;
            for (const Mod& p : d.mods())
                if (p.stat == "Penetration" && p.type == ModType::Base && p.group == kEnemyDebuffGroup && d.applies(p, c))
                    cuts += d.effectiveValue(p, c);
            return m.value - (all - cuts);
        }
    const double increase = d.sum(ModType::Base, {"EnemyResistanceIncrease"}, c);
    if (increase == 0.0) return build.enemy.resistance - all;
    double cuts = 0.0;
    for (const Mod& m : d.mods())
        if (m.stat == "Penetration" && m.type == ModType::Base && m.group == kEnemyDebuffGroup && d.applies(m, c))
            cuts += d.effectiveValue(m, c);
    return (build.enemy.resistance - cuts) * (1.0 + increase / 100.0) - (all - cuts);
}

DamageType CalcContext::mitigatedAs(DamageType t) {
    if (t != DamageType::Physical) return t;
    return physicalTakenAsLightning ? DamageType::Lightning : physicalTakenAsFire ? DamageType::Fire : t;
}

// Lucky rolls the crit check twice and keeps the better, Unlucky the worse; both together cancel (owner).
double CalcContext::luckyCrit(double chance) {
    auto roll = [chance](bool lucky, bool unlucky) {
        if (lucky == unlucky) return chance;
        return lucky ? 1.0 - (1.0 - chance) * (1.0 - chance) : chance * chance;
    };
    const auto [lucky, luckyShare] = timeShared("LuckyCrit", ctx);
    const auto [unlucky, unluckyShare] = timeShared("UnluckyCrit", ctx);
    const double rest = std::max(0.0, 1.0 - luckyShare - unluckyShare);
    return rest * roll(lucky, unlucky) + luckyShare * roll(true, unlucky) + unluckyShare * roll(lucky, true);
}

void CalcContext::damageRolls() {
    // "Adds X% of <from> Damage as <to> Damage" (or "to <to> Damage"): extra damage of the new type on top,
    // counting as both types for additional AND increased mods, like converted damage (owner's character-sheet
    // tests with Scarlet Decree: the helmet's gain stayed the same with +41.5% additional Physical, and +81%
    // increased Physical raised the added Fire/Cold/Lightning in one bucket with Damage and Fire Damage Bonus).
    // Conversions from every source that applies ("ConvertDamage", group "<from>><to>"): the skill's own card, its
    // supports, gear and talents. Converted damage takes increased and additional mods of every type it has been
    // (owner's sheet tests, physical->lightning and lightning->cold); over-conversion is scaled down to 100%.
    // Law of Trinity / Edict of Trinity: one Elemental type per hit at 5x / 6x (trinityHit).
    trinity = base("TrinityMultiplier");
}

// Where the average damage roll sits in the range: n rolls keeping the best average n/(n+1) of it. Lucky rolls
// twice (2/3), Very Lucky three times (tlidb hover: "Roll damage three times and take the most favorable result",
// 3/4, and it replaces Lucky), Unlucky keeps the lower of two (1/3). Unlucky cancels Lucky, as it does for crits
// (owner); Very Lucky with Unlucky is Lucky (the game's manual 1000020920, TLI Toolkit's client data; owner, 2026-12-04).
// Asked in the hit's context, so a line Lucky only for casts by Spell Burst counts there.
// Extremity (No Gray Between): a hit deals its highest or lowest value, half each, so the rolls keep the better or worse
// of those: 1/4 Unlucky, 3/4 Lucky. ASSUMED: 7/8 Very Lucky (three rolls). It is on Hit Damage only.
// Very Lucky for a share of the time (Assassin's spent Agility, Blessings.cpp): the rolls with and without it, by that share.
double CalcContext::rollShare(const EvalContext& c, bool hit) {
    const auto [veryOn, veryShare] = timeShared("VeryLuckyDamage", c);
    const bool extreme = hit && db.flag("Extremity", c);
    auto rolls = [&](bool veryLucky) {
        auto share = [veryLucky, extreme](bool lucky, bool unlucky) {
            if (veryLucky && unlucky) return extreme ? 3.0 / 4.0 : 2.0 / 3.0;   // Lucky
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
    if (veryOn) return rolls(true);
    const double very = std::min(1.0, veryShare);
    return very > 0.0 ? (1.0 - very) * rolls(false) + very * rolls(true) : rolls(false);
}

// Average of one damage roll. "additional Min/Max Damage" scale that end of the range; Lucky damage
// rolls twice and keeps the higher, which averages min + 2/3 of the range (tlidb, confirmed). Applied to
// the whole hit, not per damage type (owner unsure). Ailments keep the plain average.
double CalcContext::rollAverage(double min, double max, const EvalContext& c) {
    const double lo = min * db.more({"MinDamage"}, c);
    const double hi = std::max(lo, max * db.more({"MaxDamage"}, c));
    return lo + (hi - lo) * rollShare(c, true);
}

// "Adds X% of Physical Damage as Fire Damage": from what is left of that type after conversion, so fully converted
// Physical adds nothing (owner, 2026-11-26: Physical to Fire on Grosa2_11_26's Thunder Spike, "after, as now").
TOB_NOINLINE std::vector<DamagePortion> CalcContext::withGained(std::vector<DamagePortion> portions) {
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
                                        {portions[i].damage.min * share, portions[i].damage.max * share}, portions[i].origin});
        }
    }
    // "You can only deal Cold Damage": what is left of any other type is lost, after conversion and gains.
    for (const Mod& m : db.mods()) {
        if (m.stat != "OnlyDealDamage" || !db.applies(m, ctx)) continue;
        const auto only = damageTypeMaskFromString(m.group);
        if (only) std::erase_if(portions, [&](const DamagePortion& p) { return !(bit(p.type) & *only); });
    }
    return portions;
}

void CalcContext::collectConversions() {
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
}

// Trinity: "Gains Elemental Resistance Penetration equal to your minimum effective Elemental Resistance": the lowest of
// the player's Fire, Cold and Lightning Resistance (owner, 2026-10-31).
void CalcContext::trinityPenetration() {
    if (flagSet("PenFromMinElementalResistance")) {
        const double lowest = std::min({r.defences.fire.effective, r.defences.cold.effective, r.defences.lightning.effective});
        Mod m = builtin("Penetration", ModType::Base, lowest, "Trinity: lowest Elemental Resistance");
        m.damageTypes = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
        db.add(m);
    }
}

// "21% of the Elemental Resistance Penetration of the supported skill is also applied to Erosion Resistance Penetration"
// (owner, 2026-12-04): that share of the skill's total Elemental Penetration, every source (Trinity's too), given as
// Erosion Penetration. Elemental Penetration is the lines for all three elements; enemy resistance cuts are not
// Penetration of the skill.
void CalcContext::erosionPenFromElemental() {
    const double share = base("ElementalPenToErosion");
    if (share <= 0.0) return;
    constexpr DamageTypeMask kElemental = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
    EvalContext elemental = ctx;
    elemental.damageTypes = kElemental;
    double pen = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "Penetration" && m.type == ModType::Base && m.group != kEnemyDebuffGroup &&
            (m.damageTypes & kElemental) == kElemental && db.applies(m, elemental))
            pen += db.effectiveValue(m, elemental);
    if (pen <= 0.0) return;
    Mod m = builtin("Penetration", ModType::Base, pen * share / 100.0, std::format("{:g}% of Elemental Penetration", share));
    m.damageTypes = bit(DamageType::Erosion);
    db.add(m);
}

// Fire Infiltration (in-game tooltip, owner 2026-10-28): +13% additional Fire Damage taken (its Skill Area
// reduction does nothing here).
// The types the skill deals in any amount: its own, its added damage, after conversion and gains.
bool CalcContext::skillDeals(DamageType type) {
    if (saints) return std::ranges::any_of(saintsPick, [&](const auto& pick) { return pick.first == type && pick.second > 0.0; });
    const auto portions = dealtPortions();
    return std::ranges::any_of(portions, [&](const DamagePortion& p) { return p.type == type; });
}

// A unit of the skill's own type and of each type it adds flat damage of, after conversion and gains.
std::vector<DamagePortion> CalcContext::dealtPortions() {
    DamageByType unit{};
    unit[index(s.damageType)] = {1.0, 1.0};
    for (DamageType t : kAllDamageTypeList) {
        EvalContext tc = ctx;
        tc.damageTypes = bit(t);
        if (db.sum(ModType::Base, {"AddedDamageMax"}, tc) > 0.0) unit[index(t)] = {1.0, 1.0};
    }
    return withGained(applyConversions(unit, conversions));
}

// --- One hit -------------------------------------------------------------------------------------
// Prisms and slates (owner, 2026-12-04): "Adds 100% of the Main-Hand Weapon damage to Spells": the weapon's own damage,
// its local lines included, as flat damage added to Spells (so scaled by the skill's added damage effectiveness);
// "Adds 75% of Main-Hand Weapon's Critical Strike Rating to the Base Critical Strike Rating of Spell Skills".
void CalcContext::mainHandForSpells() {
    if (!(s.tags & bit(SkillTag::Spell)) || build.weapons.empty()) return;
    const WeaponStats& w = build.weapons.front();
    if (const double share = base("MainHandToSpells"); share > 0.0)
        for (std::size_t t = 0; t < kDamageTypeCount; ++t) {
            if (w.damage[t].max <= 0.0) continue;
            for (const auto& [stat, value] : {std::pair{"AddedDamageMin", w.damage[t].min}, std::pair{"AddedDamageMax", w.damage[t].max}}) {
                Mod m = builtin(stat, ModType::Base, value * share / 100.0, std::format("{:g}% of the Main-Hand Weapon's damage", share));
                m.damageTypes = bit(static_cast<DamageType>(t));
                m.requiredTags = bit(SkillTag::Spell);
                db.add(m);
            }
        }
    if (const double share = base("MainHandCritToSpells"); share > 0.0 && w.critRating > 0.0) {
        Mod m = builtin("CritRating", ModType::Base, w.critRating * share / 100.0,
                        std::format("{:g}% of the Main-Hand Weapon's Critical Strike Rating", share));
        m.requiredTags = bit(SkillTag::Spell);
        db.add(m);
    }
}

void CalcContext::spellHit() {
    hitCtx = ctx;
    hitCtx.damageTypes = bit(s.damageType);

    // Flat added damage scales with the skill's added damage effectiveness (confirmed).
    addedMin = db.sum(ModType::Base, {"AddedDamageMin"}, hitCtx) * s.addedDamageEffectiveness;
    addedMax = db.sum(ModType::Base, {"AddedDamageMax"}, hitCtx) * s.addedDamageEffectiveness;
    // True Flame Immolation: its base damage per stack consumed. ASSUMED: flat added damage counts once per hit.
    perHitBase = s.damagePerBlessingConsumed ? blessingsConsumed : 1.0;
    baseAvg = baseAverage(hitCtx);
    {   // the hit's range, for the Dummy simulator
        const double lo = (s.baseMin * perHitBase + addedMin) * db.more({"MinDamage"}, hitCtx);
        const double hi = std::max(lo, (s.baseMax * perHitBase + addedMax) * db.more({"MaxDamage"}, hitCtx));
        r.hitSpread = hi + lo > 0.0 ? (hi - lo) / (hi + lo) : 0.0;
        r.hitRollShare = rollShare(hitCtx, true);
        r.hitExtremes = db.flag("Extremity", hitCtx);
    }
    for (const MainSkill::ExtraHit& e : s.extraHits)
        if (e.minTargets <= 0.0 || cfg.varOr("currents targets", 0.0) >= e.minTargets)
            r.breakdown.add("Hit", std::format("{} x{:g} lands with each hit", e.name, e.count));
    factor(std::format("Skill level {}", s.level), skillLevelDamageMultiplier(s.level));
    mainStat += mainStatPoints(s.mainStats);
    factor(std::format("Main stats ({:.0f})", mainStat), 1.0 + mainStatPerPoint * mainStat / 100.0);
    inc = db.sum(ModType::Increased, {"Damage", "HitDamage"}, hitCtx);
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
}

void CalcContext::factor(std::string name, double v) {
    r.factors.push_back({std::move(name), v});
}

double CalcContext::baseAverage(const EvalContext& c) {
    double avg = rollAverage(s.baseMin * perHitBase + addedMin, s.baseMax * perHitBase + addedMax, c) *
                 waveBurstFor(s.spellParts.empty() ? std::string("hit") : s.spellParts.front().name);
    for (const MainSkill::ExtraHit& e : s.extraHits)
        if (e.minTargets <= 0.0 || cfg.varOr("currents targets", 0.0) >= e.minTargets)
            avg += (e.count + (e.name == "Fire Bomb" ? std::max(0.0, base("EruptedFireBombs")) : 0.0)) *
                   rollAverage(e.min + addedMin, e.max + addedMax, c) * waveBurstFor(e.name);
    return avg;
}

void CalcContext::hitPortions() {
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
}

void CalcContext::spellCrit() {
    const double flatCrit = ((s.tags & bit(SkillTag::Spell)) ? kBaseSpellCritRating : 0.0) + base("CritRating");
    const double critRating = flatCrit * (1.0 + db.sum(ModType::Increased, {"CritRating"}, ctx) / 100.0) *
                              db.more({"CritRating"}, ctx);
    r.critChanceUncapped = std::max(0.0, critRating * constants::kCritChancePerRating);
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
    onCrit = r.critHitRatio / r.critMultiplier;
    factor(std::format("Crit ({:.1f}% chance, x{:.2f}, x{:.2f} on crit)", r.critChance * 100.0, r.critMultiplier, onCrit),
           (1.0 - r.critChance) + r.critChance * r.critMultiplier * onCrit);
    factor(r.tripleDamageChance > 0.0 || r.quadrupleShare > 0.0 ? "Double, Triple and Quadruple Damage" : "Double Damage", multipleDamage);
    // A chance to hit again (Deep Chill's nova of secondary Icy Blades, owner): one more hit of the same damage, at most
    // once per cast, shared by the cast's hits.
    // It fires only while the target is Frost-Sealed (owner's recording, 2026-10-25): 1 s in every 3 s by default,
    // or the config var "frost-seal uptime".
    if (const double extra = base("ExtraHitChance"); extra > 0.0) {
        // Frost-Seal Duration lengthens the seal (Prophecy of Revelation's Prophet; ASSUMED: within the same 3 s).
        const double sealFor = kFrostSealDuration * (1.0 + db.sum(ModType::Increased, {"FrostSealDuration"}, ctx) / 100.0);
        const double sealed = std::clamp(cfg.varOr("frost-seal uptime", sealFor / kFrostSealInterval), 0.0, 1.0);
        factor(std::format("Extra hit chance (once per cast, Frost-Sealed {:.0f}% of the time)", sealed * 100.0),
               1.0 + std::min(1.0, extra / 100.0) * sealed / r.hitsPerCast);
    }

    r.averageHit = baseAvg;
    for (const DpsFactor& f : r.factors) r.averageHit *= f.value;
    // --- Spell Burst ---------------------------------------------------------------------------------
    castsLanding = r.castsPerSecond;   // casts per second including those cast by Spell Burst
    castDamage = r.castsPerSecond;     // the same, weighted by burst-only hit damage
}

void CalcContext::spellDps() {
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
        EvalContext allTypesCtx = ctx;
        allTypesCtx.damageTypes = kAllDamageTypesMask;
        const double flatAvg =
            (db.sum(ModType::Base, {"AddedDamageMin"}, allTypesCtx) + db.sum(ModType::Base, {"AddedDamageMax"}, allTypesCtx)) / 2.0;
        addAilments(landingHits * r.tangles, flatAvg, landingHits > 0.0 ? (castsLanding * firstHits + extraAilmentHits) / landingHits : 1.0);
    }

    for (const DpsFactor& f : r.factors) r.breakdown.add("Hit", std::format("{}: x{:.3f}", f.name, f.value));
    r.breakdown.add("DPS", std::format("{:.0f} base x factors = {:.4g} per hit", baseAvg, r.averageHit));
    r.breakdown.add("DPS", std::format("{:.2f} hits/cast ({:.0f} projectiles), {:.2f} casts/s, {:.0f} Tangles, {:.0f} unfired bolts",
                                       r.hitsPerCast, projectiles, r.castsPerSecond, r.tangles, r.unfiredBolts));
    addTurbulence();
    addIllOmen();
    addDepravity();   // IllOmen.cpp
    r.breakdown.add("DPS", std::format("DPS {:.4g}", r.dps));
    fillSheet();
}

} // namespace tob::calc
