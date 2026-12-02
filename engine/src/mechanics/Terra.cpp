// Terra skills and eruptions.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

void CalcContext::terra() {
    double maxCharges = s.terra.chargeMax + base("TerraChargeMax");
    if (const Mod* cap = db.findOverride("TerraChargeFromSpellBurst", ctx))
        maxCharges += std::min(base("MaxSpellBurst"), cap->value);
    maxCharges = std::max(0.0, maxCharges);
    double speed = 1.0 + db.sum(ModType::Increased, {"TerraChargeSpeed"}, ctx) / 100.0;
    if (const Mod* set = db.findOverride("TerraChargeSpeed", ctx)) speed = db.effectiveValue(*set, ctx) / 100.0;
    const double restore = speed > 0.0 ? s.terra.chargeRestore / speed : 0.0;
    const double critRatingPct = base("TerraDurationFromCritRating") / 100.0 * db.sum(ModType::Increased, {"CritRating"}, ctx);
    const double duration = s.terra.duration *
                            std::max(0.0, 1.0 + (db.sum(ModType::Increased, {"SkillEffectDuration"}, ctx) + critRatingPct) / 100.0) *
                            db.more({"SkillEffectDuration"}, ctx);
    const double reapPct = base("TerraRecastReap");
    const double recovery = (1.0 + db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx) / 100.0) *
                            db.more({"CooldownRecoverySpeed"}, ctx);
    double cooldown = recovery > 0.0 ? s.cardCooldown / recovery : s.cardCooldown;
    if (s.cooldownFloor > 0.0) cooldown = std::max(cooldown, s.cooldownFloor);   // the card's limits
    if (s.cooldownCeiling > 0.0) cooldown = std::min(cooldown, s.cooldownCeiling);
    // Config "cast terra at full charges" (owner, 2026-11-05) casts every Terra skill that way.
    const bool castAtFull = cfg.flag("cast terra at full charges") || flagSet("TerraMedium") || reapPct > 0.0 || duration <= 0.0;
    double recast = castAtFull ? std::max(cooldown, maxCharges * restore) : duration;
    recast = std::max(1e-3, cfg.varOr("terra recast interval", recast));
    terraCastRate = 1.0 / recast;
    double consumed = maxCharges;
    if (restore > 0.0) consumed = std::min(maxCharges, std::floor(recast / restore + 1e-9));
    // Crimson Gash (tlidb hover; owner, 2026-11-05): consuming charges gives Gash for 3 s, each stack -40% Terra Charge Recovery
    // Speed and +12% additional Terra Skill Damage (multiplies), so the charges restored and the stacks settle over the casts.
    // Stacks add and each keeps its own timer; at 8 a new stack replaces the oldest (owner, 2026-11-05).
    // Below 0 the speed makes a charge take longer. ASSUMED: base x (1 + what is below 0), so -320% is 4.2 times as long; the
    // cast that consumes the charges has the stacks, and the Terra deals their bonus for the 3 s.
    const Mod* gashLine = nullptr;
    for (const Mod& m : db.mods())
        if (m.stat == "GashPerTerraCharge" && db.applies(m, ctx)) gashLine = &m;
    if (gashLine && restore > 0.0 && !db.findOverride("TerraChargeSpeed", ctx)) {
        constexpr double kGashSeconds = 3.0, kGashStacks = 8.0, kGashSpeed = 40.0, kGashDamage = 12.0;
        constexpr int kSettle = 32, kAverage = 32;
        const double perCharges = std::stod(gashLine->group), bonuses = db.sum(ModType::Increased, {"TerraChargeSpeed"}, ctx);
        auto stacksFrom = [&](double charges) { return std::floor(charges / perCharges + 1e-9) * gashLine->value; };
        auto chargeTime = [&](std::size_t stacks) {
            if (stacks == 0) return restore;
            const double bonus = bonuses - kGashSpeed * static_cast<double>(stacks);
            return bonus >= 0.0 ? s.terra.chargeRestore / (1.0 + bonus / 100.0) : s.terra.chargeRestore * (1.0 - bonus / 100.0);
        };
        const bool fixedGap = !castAtFull || cfg.var("terra recast interval").has_value();
        std::vector<double> timers;   // each stack's seconds left, the oldest first
        double gained = stacksFrom(cfg.varOr("terra charges consumed", maxCharges));
        double totalCharges = 0.0, totalRecast = 0.0, totalWeighted = 0.0, totalStacks = 0.0;
        for (int i = 0; i < kSettle + kAverage; ++i) {
            for (double k = 0; k < gained; ++k) timers.push_back(kGashSeconds);
            if (timers.size() > static_cast<std::size_t>(kGashStacks))
                timers.erase(timers.begin(), timers.end() - static_cast<std::ptrdiff_t>(kGashStacks));
            const std::size_t held = timers.size();
            // To the next cast, in steps between stacks running out.
            double now = 0.0, restored = 0.0, weighted = 0.0;
            for (;;) {
                const auto next = std::ranges::find_if(timers, [&](double left) { return left > now + 1e-9; });
                const std::size_t stacks = static_cast<std::size_t>(timers.end() - next);
                const double each = chargeTime(stacks);
                const double target = fixedGap ? recast : std::max(cooldown, now + std::max(0.0, maxCharges - restored) * each);
                const double end = stacks > 0 ? std::min(*next, target) : target;
                restored = std::min(maxCharges, restored + (end - now) / each);
                weighted += (end - now) * std::pow(1.0 + kGashDamage / 100.0, static_cast<double>(stacks));
                now = end;
                if (now >= target - 1e-9) break;
            }
            const double gap = std::max(now, 1e-3);
            const double charges = std::floor(restored + 1e-9);
            std::erase_if(timers, [&](double& left) { left -= gap; return left <= 1e-9; });
            if (i >= kSettle) {
                totalCharges += charges;
                totalRecast += gap;
                totalWeighted += now > 0.0 ? weighted / now : 1.0;
                totalStacks += static_cast<double>(held);
            }
            gained = stacksFrom(cfg.varOr("terra charges consumed", charges));
        }
        consumed = totalCharges / kAverage;
        recast = totalRecast / kAverage;
        terraCastRate = 1.0 / recast;
        Mod gash = builtin("Damage", ModType::Additional, (totalWeighted / kAverage - 1.0) * 100.0, "Gash");
        gash.requiredTags = bit(SkillTag::Terra);
        db.add(gash);
        r.breakdown.add("Terra", std::format("Gash: {:.1f} stacks after each cast, for {:g} s", totalStacks / kAverage, kGashSeconds));
    }
    if (!cfg.var("terra charges consumed")) cfg.vars["terra charges consumed"] = consumed;
    r.breakdown.add("Terra", std::format("{:g} max Terra Charge, one restored every {:.3g} s{}, cast every {:.3g} s: {:g} "
                                         "consumed per cast",
                                         maxCharges, restore,
                                         duration > 0.0 ? std::format(", Terra lasts {:.3g} s", duration) : std::string(),
                                         recast, cfg.varOr("terra charges consumed", 0.0)));
    if (const Mod* moon = db.findOverride("TerraChargeBonus", ctx)) {
        const double perCharge = moon->value;
        for (Mod& m : db.mutableMods())
            if (m.per && m.per->var == "terra charges consumed" && m.source == "Skill: " + s.name) m.value = perCharge;
        r.breakdown.add("Terra", std::format("Artificial Moon: {:g}% additional damage per Terra Charge consumed", perCharge));
    }
    if (reapPct > 0.0 && duration > recast) {
        const double seconds = reapPct / 100.0 * (duration - recast);
        Mod reap = builtin("ReapSource", ModType::Base, seconds, "The Cycle I Resist");
        reap.group = "terracast|";
        db.add(reap);
    }
    const Mod* per = db.findOverride("CrimsonShadePer", ctx);
    const Mod* most = db.findOverride("CrimsonShadeMax", ctx);
    if (per && most && per->value > 0.0) {
        const double shades = std::min(most->value, std::floor(base("MaxSpellBurst") / per->value));
        const Mod* less = db.findOverride("CrimsonShadeDamage", ctx);
        const double each = 1.0 + (less ? less->value : 0.0) / 100.0;
        if (shades > 0.0) {
            db.add(builtin("Damage", ModType::Additional, shades * each * 100.0, "Crimson Shades"));
            r.breakdown.add("Terra", std::format("{:g} Crimson Shades, each a copy of the Terra at x{:.2f}", shades, each));
        }
    }
}

// Eruptions: the Terra hits every interval, shortened by Cast Speed (plain only, like Immolating World, unless the
// card says additional Cast Speed applies too); the recasts themselves deal no hit (the Terra does the damage).
// Barrage skills (Fallen Star) also take Barrage Wave Interval (owner); Nether Grasp's interval is fixed (owner).
void CalcContext::eruptions() {
    if (s.terra.eruptionInterval > 0.0) {
        // Flame Jet (owner, 2026-12-02): "Eruption Interval" bonuses x (1 + bonus); Scorched Earth fixes it against Cast Speed.
        const bool fixed = s.terra.eruptionFixed || flagSet("EruptionNoCastSpeed");
        const double speedFactor = fixed ? 1.0 : (1.0 + castInc / 100.0) * (s.terra.eruptionMoreCastSpeed ? castMore : 1.0);
        double interval = s.terra.eruptionInterval * std::max(0.0, 1.0 + db.sum(ModType::Increased, {"EruptionInterval"}, ctx) / 100.0);
        if (s.tags & bit(SkillTag::Barrage))
            interval *= std::max(0.0, 1.0 + db.sum(ModType::Increased, {"BarrageWaveInterval"}, ctx) / 100.0);
        r.castsPerSecond = interval > 0.0 ? std::min(kMaxActionsPerSecond, speedFactor / interval) : kMaxActionsPerSecond;
        r.breakdown.add("Speed", std::format("Erupts every {:.3g} s{}: {:.3g} per second", interval,
                                             fixed ? "" : ", shortened by Cast Speed", r.castsPerSecond));
    }
}

} // namespace tob::calc
