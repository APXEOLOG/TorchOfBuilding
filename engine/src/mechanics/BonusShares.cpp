// Bonuses that also apply to something else ("X% of the bonus to A also applies to B").
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// "90% of the bonuses and additional bonuses for Max Damage is also applied to Damage Over Time": each Max Damage
// line at that share for DoT (owner, 2026-11-01).
void CalcContext::bonusShares() {
    if (const double share = base("MaxDamageToDot") / 100.0; share > 0.0) {
        if (const double maxDamageInc = db.sum(ModType::Increased, {"MaxDamage"}, ctx); maxDamageInc != 0.0)
            db.add(builtin("DotDamage", ModType::Increased, share * maxDamageInc, "Max Damage bonuses"));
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
    // Rumbling Thunder, Wrathful Vault: N% of the increased Movement Speed as additional Attack Speed for the skill, up to
    // its cap. The row names the support the line comes from ("Support: X (skill)" -> "Movement Speed (X)").
    for (const Mod& m : db.mods()) {
        if (m.stat != "MovementSpeedAttackSpeedShare" || !db.applies(m, ctx)) continue;
        std::string from = m.source.starts_with("Support: ") ? m.source.substr(9) : m.source;
        if (from.ends_with(')'))
            if (const auto open = from.rfind(" ("); open != std::string::npos && open > 0) from.resize(open);
        db.add(builtin("AttackSpeed", ModType::Additional,
                       std::min(std::stod(m.group), m.value / 100.0 * db.sum(ModType::Increased, {"MovementSpeed"}, ctx)),
                       std::format("Movement Speed ({})", from)));
        break;
    }
    // Bladerunner: "70% of the bonuses for Movement Speed is also applied to the Attack and Cast Speed of Mobility Skills",
    // as increased Attack and Cast Speed. Each line adds (the talent and an Inverse Image copy). The share line itself
    // requires the Mobility tag (ModParserRulesOffence.cpp), so a skill without it takes nothing.
    double mobilityShare = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "MovementSpeedMobilitySpeedShare" && db.applies(m, ctx)) mobilityShare += m.value;
    if (mobilityShare > 0.0) {
        const double bonus = mobilityShare / 100.0 * db.sum(ModType::Increased, {"MovementSpeed"}, ctx);
        for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
            Mod speed = builtin(stat, ModType::Increased, bonus, "Movement Speed (Mobility Skills)");
            speed.requiredTags = bit(SkillTag::Mobility);
            db.add(speed);
        }
    }
}

// Rhythm: the triggered cast gets +N% additional damage for every metre moved in the trigger interval, up to its cap.
// The metres: the player's Base Movement Speed, 6.5 m a second, x (1 + the increased Movement Speed bonuses) x each
// additional one (tlidb Movement Speed manual, owner 2026-11-11), over the interval. ASSUMED: you move the whole
// interval unless Config "standing still while attacking" is on, and only whole metres count.
void CalcContext::rhythmMovement() {
    constexpr double kBaseMovementSpeed = 6.5;
    const double every = base("TriggerEvery");
    if (every <= 0.0 || !cfg.flag("skill triggered") || cfg.flag("standing still while attacking")) return;
    for (const Mod& m : db.mods()) {
        if (m.stat != "RhythmMoveDamage" || !db.applies(m, ctx)) continue;
        const double speed = kBaseMovementSpeed * (1.0 + db.sum(ModType::Increased, {"MovementSpeed"}, ctx) / 100.0) *
                             db.more({"MovementSpeed"}, ctx);
        const double metres = speed * every;
        const double bonus = std::min(std::stod(m.group), m.value * std::floor(metres + 1e-9));
        const std::string source = m.source;   // db.add may move the mods `m` points into
        db.add(builtin("Damage", ModType::Additional, bonus, source));
        r.breakdown.add("Damage", std::format("{}: {:.2f} m/s x {:g} s = {:.2f} m moved a trigger, +{:g}% additional damage", source,
                                              speed, every, metres, bonus));
        break;
    }
}

// "25% of bonuses to Projectile Speed for this skill (up to 200%) also apply to this skill's additional damage"
// (Rain of Arrows): the increased Projectile Speed bonuses only, not additional Projectile Speed (owner,
// 2026-10-28); a support can set the share. ASSUMED: the cap is on the speed bonus counted.
void CalcContext::projectileSpeedShares() {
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
}

} // namespace tob::calc
