// Rosa's Holy Domain (High Court Chariot; owner, 2026-11-10; docs/review/rosa-high-court-chariot-questions.md).
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace tob::calc {

namespace {
constexpr double kMaxMurderousIntent = 100.0;   // tlidb: "The base upper limit of Murderous Intent is 100"
// Desperation's channel, a channeled stack at a time (owner's clip, 2026-11-10: 3 stacks a round in 0.49 s).
constexpr double kDesperationStackSeconds = 0.165;
constexpr double kNoGuardSeconds = 8.0;   // "No Guard lasts for 8s"
constexpr double kBaseBlockRatio = 30.0, kBaseMaxBlockRatio = 60.0, kBlockRatioCap = 80.0;   // as Defence.cpp

// Seconds to restore Murderous Intent from `from` to `to` at regen x (1 + (a + c x MI) / 100) a second.
double restoreSeconds(double regen, double a, double c, double from, double to) {
    const double b = regen * (1.0 + a / 100.0), k = regen * c / 100.0;
    if (b <= 0.0) return 0.0;
    return k > 1e-12 ? std::log((b + k * to) / (b + k * from)) / k : (to - from) / b;
}
} // namespace

// The Holy Domain is up all fight with you and the dummy inside (Config "inside the holy domain" turns it off), and
// Murderous Intent sits at its max (Config "murderous intent"). Its restoration ("+2% ... for every 1% Block Ratio",
// Divine Intervention's "+1% ... for every 1 Murderous Intent") only sets how fast both come on the Dummy's Cold Start:
// from none, the Domain is cast once the cost (15) is in and Murderous Intent then refills to its max. ASSUMED:
// Murderous Intent starts at 0 from town; the climb to the max is drawn as a straight line.
void CalcContext::holyDomain() {
    const double cost = base("HolyDomainSource");
    if (cost <= 0.0) return;
    cfg.flags.try_emplace("inside the holy domain", true);
    if (!cfg.var("holy domain up")) cfg.vars["holy domain up"] = 1.0;
    if (!cfg.var("block ratio")) {
        const double maxRatio = std::min(kBlockRatioCap, kBaseMaxBlockRatio + base("MaxBlockRatio"));
        cfg.vars["block ratio"] = std::clamp(kBaseBlockRatio + base("BlockRatio"), 0.0, maxRatio);
    }
    const std::optional<double> set = cfg.var("murderous intent");
    cfg.vars["murderous intent"] = 0.0;
    const double a = db.sum(ModType::Increased, {"MurderousIntentRestoration"}, ctx);
    cfg.vars["murderous intent"] = kMaxMurderousIntent;
    const double c = (db.sum(ModType::Increased, {"MurderousIntentRestoration"}, ctx) - a) / kMaxMurderousIntent;
    const double held = std::clamp(set.value_or(kMaxMurderousIntent), 0.0, kMaxMurderousIntent);
    cfg.vars["murderous intent"] = held;
    r.breakdown.add("Buffs", std::format("Holy Domain {}; Murderous Intent {:g}", cfg.flag("inside the holy domain") ? "up" : "off", held));
    if (flagSet("NoGuardSource") && cfg.flag("inside the holy domain")) {
        const double lost = cfg.var("no guard stacks lost").value_or(0.0);
        r.breakdown.add("Enemy debuffs", std::format("No Guard (Desperation): {:g} channeled stacks lost, Block Ratio {:g}%",
                                                     lost, *cfg.var("block ratio")));
        // Channelled once every No Guard duration (8 s) to keep it up; it stops a main skill you cast or attack with by
        // hand, not a triggered one (owner, 2026-11-10). ASSUMED: a fixed 0.165 s a stack (the owner's clip), not
        // sped up by Cast Speed.
        if (mainCastByHand()) {
            const double channel = lost * kDesperationStackSeconds;
            loopShare = std::max(0.0, loopShare - channel / kNoGuardSeconds);
            r.breakdown.add("Speed", std::format("Desperation's channel: {:.2f} s every {:g} s", channel, kNoGuardSeconds));
        }
    }

    const double regen = base("MurderousIntentRegen");
    const double toCast = restoreSeconds(regen, a, c, 0.0, cost);
    if (regen <= 0.0 || toCast <= 0.0) return;
    const double toMax = toCast + restoreSeconds(regen, a, c, 0.0, kMaxMurderousIntent);
    r.coldRamps.push_back({"holy domain up", "Holy Domain", 1.0, 0.0, 1.0 / toCast, 1.0});
    if (held > 0.0) r.coldRamps.push_back({"murderous intent", "Murderous Intent", held, kMaxMurderousIntent, kMaxMurderousIntent / toMax, 5.0});
}

} // namespace tob::calc
