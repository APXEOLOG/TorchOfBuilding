// Ill Omen and Spacetime Turbulence.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Ill Omen: the enemy can gain it when an Ominous curse ("Cursed enemies can gain Ill Omen", scoped to the curse) is
// on it. ASSUMED: the curse is always up. Non-Elites are eliminated at max stacks, which a dummy fight leaves out.
// The dummy's life is infinite, so its stack threshold is never reached (owner, 2026-10-30): its DPS leaves Ill Omen
// out and illOmenDps shows the prediction for an Elite with real life; Config "ill omen" counts it in the DPS.
void CalcContext::illOmenRounds() {
    illOmen = !cfg.flag("not fighting an elite") &&
              std::ranges::any_of(db.mods(), [](const Mod& m) { return m.stat == "IllOmen"; });
    illOmenCounted = illOmen && cfg.flag("ill omen");
    // One round of Ill Omen: it climbs from the minimum ("at least N stacks", ASSUMED: each round restarts there) to 9,
    // one stack per share of DoT, and the 10th is consumed at once. Black Hole's Endless Malice adds the stack after 8
    // at once (ASSUMED: also when a round starts on it). Each count held lasts one DoT stack (ASSUMED: evenly).
    {
        const int start = static_cast<int>(std::clamp(base("IllOmenMinStacks"), 0.0, kIllOmenMaxStacks - 1.0));
        const double extraAt = base("IllOmenExtraStackAt");
        double sum = 0.0;
        for (int stackIndex = start; stackIndex < static_cast<int>(kIllOmenMaxStacks); ++stackIndex) {
            if (extraAt > 0.0 && stackIndex == static_cast<int>(extraAt)) {
                omenRound.extra += 1.0;
                continue;
            }
            omenRound.dotStacks += 1.0;
            sum += stackIndex;
        }
        omenRound.held = omenRound.dotStacks > 0.0 ? sum / omenRound.dotStacks : 0.0;
    }
    // Config var "ill omen stacks" overrides the stacks held.
    if (illOmenCounted && !cfg.var("ill omen stacks")) cfg.vars["ill omen stacks"] = omenRound.held;
}

// Ill Omen (the game's Help, owner 2026-10-30): a stack each time the Damage Over Time the Elite takes adds up to 5%
// of its Max Life; at 10 stacks all are consumed for True Damage equal to 20% of its Max Life, so its Max Life
// cancels: True Damage = DoT x (1 + Cumulative Efficiency) x 20% / (5% x stacks per trigger). "At least N stacks"
// and Black Hole's free stack shorten each round (omenRound). Reap Purification instead deals X% of Max Life per
// stack gained.
// ASSUMED: Cumulative Efficiency scales the damage counted, True Damage takes no bonuses, and the converted effect
// still consumes the stacks at max so they keep coming.
// Youga's Spacetime Elapse (owner, 2026-10-30): Twisted Spacetime, cast by dealing Damage Over Time, records 50% of
// the Damage Over Time and Reaping dealt (and settled damage, not modelled); moving it shares the records out as
// Spacetime Turbulence, True Damage taking no bonuses. Moved once its Speed-up stacks are full, so everything
// recorded comes out with every "+X% to all recorded damage" bonus. Counted in Ill Omen (tlidb's hover).
void CalcContext::addTurbulence() {
    const double record = base("TurbulenceRecord");
    if (!flagSet("TwistedSpacetime") || record <= 0.0) return;
    double dot = r.reapingDps;
    for (const AilmentDps& a : r.ailments) dot += a.dps;
    const double bonus = base("TurbulenceRecordBonus");
    r.turbulenceDps = dot * record / 100.0 * (1.0 + bonus / 100.0);
    r.dps += r.turbulenceDps;
    r.breakdown.add("Spacetime Turbulence", std::format("{:g}% of {:.4g} DoT and Reaping DPS, +{:g}% recorded: {:.4g} True DPS",
                                                        record, dot, bonus, r.turbulenceDps));
}

// Onset of Depravity (owner, 2026-11-10): "deals True Damage equal to 15% of Max Life" the first time an Elite is
// Desecrated: never on the dummy (its Life is infinite). As Ill Omen, shown as what it is worth against an Elite with
// real Life: taking 15% off each Elite at once, the rest goes 1 / (1 - 15%) as fast, so dps x 15 / 85. ASSUMED. Config
// "onset of depravity" counts it in the DPS.
void CalcContext::addDepravity() {
    const double share = std::clamp(base("DepravityTrueDamage") / 100.0, 0.0, 0.95);
    if (share <= 0.0 || !enemyGets("InflictDesecration")) return;
    r.depravityDps = r.dps * share / (1.0 - share);
    if (cfg.flag("onset of depravity")) r.dps += r.depravityDps;
    r.breakdown.add("Onset of Depravity", std::format("{:g}% of an Elite's Max Life at its first Desecration: worth {:.4g} DPS{}", share * 100.0,
                                                      r.depravityDps, cfg.flag("onset of depravity") ? "" : " (predicted only, never on the dummy)"));
}

TOB_NOINLINE void CalcContext::addIllOmen() {
    if (!illOmen) return;
    // tlidb's hover (every language) also counts Reaping, Spacetime Turbulence and "additionally settled" damage
    // (额外结算: Approaching Nightfall's "Additionally settles 35% of the remaining total Damage Over Time"); of
    // those only Reaping is modelled.
    double dot = r.reapingDps + r.turbulenceDps;
    for (const AilmentDps& a : r.ailments) dot += a.dps;
    if (dot <= 0.0) return;
    // The game's Help: Cumulative Efficiency makes stacks come more often, up to 100%.
    const double counted =
        dot * (1.0 + std::min(kIllOmenMaxEfficiency, db.sum(ModType::Increased, {"IllOmenEfficiency"}, ctx)) / 100.0);
    const double stacksPerSecond = counted / (kIllOmenEliteThreshold / 100.0);   // in units of the enemy's Max Life
    const double perStack = base("IllOmenPerStack");
    // Reap Purification: every stack gained deals its share, the free ones too (ASSUMED).
    const double round = omenRound.dotStacks;
    const double rounds = round > 0.0 ? stacksPerSecond / round : 0.0;
    const double v = perStack > 0.0 ? rounds * (round + omenRound.extra) * perStack / 100.0
                                    : rounds * kIllOmenTrueDamage / 100.0;
    r.illOmenDps = v;
    if (illOmenCounted) r.dps += v;
    else r.breakdown.add("Ill Omen", "predicted only: the dummy's infinite life never gains a stack (Config \"ill omen\" counts it)");
    r.breakdown.add("Ill Omen", perStack > 0.0
        ? std::format("{:.4g} DoT DPS counted x{:.3f}: {:.0f}% of Max Life per stack -> {:.4g} True DPS", dot,
                      counted / dot, perStack, v)
        : std::format("{:.4g} DoT DPS counted x{:.3f}: {:g} stacks a round, {:.0f}% of Max Life -> {:.4g} True DPS", dot,
                      counted / dot, round, kIllOmenTrueDamage, v));
}

} // namespace tob::calc
