// Sentries and Demolisher Charge.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Demolisher Charge (tlidb manual, owner 2026-10-27): a charge restores in `restore` seconds, counted only while the
// skill has none. Each cycle (a cast, or a channel and its release) can consume one at its start; a release-checked
// channel that found none at its start checks again when released. Share of cycles that consume a charge.
double demolisherShare(double restore, double cycle, bool checkAtRelease) {
    if (restore <= 0.0) return 1.0;
    if (cycle <= 0.0) return 0.0;
    // Counted after a warm-up, so the charge the fight starts with does not count.
    constexpr int kWarmup = 1000, kCycles = 12000;
    double readyAt = 0.0;
    int used = 0;
    for (int k = 0; k < kWarmup + kCycles; ++k) {
        const double start = k * cycle;
        bool consumed = false;
        if (start >= readyAt - 1e-9) {
            readyAt = start + restore;
            consumed = true;
        } else if (checkAtRelease && start + cycle >= readyAt - 1e-9) {
            readyAt = start + cycle + restore;
            consumed = true;
        }
        if (consumed && k >= kWarmup) ++used;
    }
    return static_cast<double>(used) / kCycles;
}

// "Demolisher Charge's Restoration Speed is set to 150% of the default value" replaces every other line (owner, 2026-11-06).
double CalcContext::demolisherSpeed() {
    const double fixed = base("DemolisherRestoreFixed");
    return fixed > 0.0 ? fixed / 100.0
                       : (1.0 + db.sum(ModType::Increased, {"DemolisherRestorationSpeed"}, ctx) / 100.0) * db.more({"DemolisherRestorationSpeed"}, ctx);
}

// Sentries (tlidb Sentry manual, owner 2026-10-30): the main skill's Sentries cast on their own, all of them up on
// the dummy at once: the card's base quantity + Max Sentry Quantity, at most 4 (like Tangles). Each casts at Cast
// Frequency, worked out like Attack or Cast Speed, which do not count: only Co-resonance's "Cast Speed bonus and
// 50% of additional bonus are also applied to Spell Sentries' Cast Frequency" carries all of the increased bonus and
// that share of the additional one.
void CalcContext::sentryCounts() {
    sentry = (s.tags & bit(SkillTag::Sentry)) && (s.sentry.interval > 0.0 || s.sentry.weaponSpeed);
    // Lone Vanguard caps how many its skill deploys ("can only deploy 1 Sentry"); its "for every +1 Max Sentry Quantity"
    // counts the card's quantity and the bonuses (ASSUMED: not capped at 4).
    const double maxSentryQuantity = std::max(1.0, s.sentry.baseQuantity) + base("MaxSentryQuantity");
    const Mod* sentryLimit = db.findOverride("SentryLimit", ctx);
    sentries =
        sentry ? std::clamp(maxSentryQuantity, 1.0, sentryLimit ? std::max(1.0, sentryLimit->value) : kMaxSentries) : 0.0;
    // Counts lines read: "for every 1 Sentry(ies) deployed by this skill" / "nearby Sentry" (the Sentries up), "for
    // every +1 to Max Sentry Quantity" (the bonus), "for every 1 Deployable Sentry Quantity Each Time" (placed per cast).
    // "Non-Sentry Active Skill damage" lines need the main skill not to be one.
    if (!cfg.var("sentries")) cfg.vars["sentries"] = sentries;
    if (!cfg.var("max sentry quantity bonus")) cfg.vars["max sentry quantity bonus"] = base("MaxSentryQuantity");
    if (!cfg.var("max sentry quantity")) cfg.vars["max sentry quantity"] = maxSentryQuantity;
    if (!cfg.var("sentries per cast")) cfg.vars["sentries per cast"] = 1.0 + base("SentriesPerCast");
    // Origin Tartarus's Bond of Archery: "for each Sentry you and your Followers have": yours and its one.
    if (!cfg.var("sentries with follower")) cfg.vars["sentries with follower"] = sentries + 1.0;
}

double CalcContext::sentryFrequency(const EvalContext& c, double speedInc, double speedMore) {
    const char* carry = (s.tags & bit(SkillTag::Attack)) ? "AttackSpeedToSentryFrequency" : "CastSpeedToSentryFrequency";
    const double share = db.sum(ModType::Base, {carry}, c) / 100.0;
    const double incShare = share > 0.0 ? 1.0 : 0.0;
    return (1.0 + (db.sum(ModType::Increased, {"SentryCastFrequency"}, c) + incShare * speedInc) / 100.0) *
           db.more({"SentryCastFrequency"}, c) * (1.0 + share * (speedMore - 1.0));
}

// Formation Breaker: "Gains Demolisher Charge when using Sentry Skills. Interval: 0.25s": every Sentry cast is a use
// (owner, 2026-10-30), so one cast in every interval (shortened by Restoration Speed) consumes a charge and takes the
// "when Demolisher Charge is consumed" bonuses. ASSUMED: the Sentries share the one charge. The factor on a hit's
// average damage.
TOB_NOINLINE double CalcContext::sentryDemolisher(double castsPerSecond) {
    const double every = base("SentryDemolisherInterval");
    if (!sentry || every <= 0.0 || castsPerSecond <= 0.0) return 1.0;
    const double restore = every / demolisherSpeed();
    const double share = std::min(1.0, 1.0 / (restore * castsPerSecond));
    Config demoCfg = cfg;
    demoCfg.flags["consuming demolisher charge"] = true;
    EvalContext demoCtx = ctx;
    demoCtx.config = &demoCfg;
    const double scale = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, demoCtx) / 100.0) /
                         (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, ctx) / 100.0) *
                         db.more({"Damage", "HitDamage"}, demoCtx) / db.more({"Damage", "HitDamage"}, ctx);
    r.breakdown.add("DPS", std::format("Demolisher Charge from Sentry casts every {:.2f} s: {:.0f}% of casts consume it, x{:.3f}",
                                       restore, share * 100.0, scale));
    return 1.0 - share + share * scale;
}

// Spell Sentries: each casts every sentry.interval s, sped up by Cast Frequency.
void CalcContext::spellSentries() {
    if (sentry && !s.sentry.weaponSpeed) {
        const double frequency = sentryFrequency(ctx, castInc, castMore);
        r.castsPerSecond = sentries * std::min(kMaxActionsPerSecond, frequency / s.sentry.interval);
        r.breakdown.add("Speed", std::format("{:g} Sentries, each casting every {:g} s at x{:.3f} Cast Frequency: {:.3g} casts per "
                                             "second", sentries, s.sentry.interval, frequency, r.castsPerSecond));
    }
}

} // namespace tob::calc
