// Youga's Chains of Enslavement and Governance (The Ultimate One's Spacetime Conqueror branch).
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

namespace {
constexpr double kBaseLinks = 4.0;          // Supreme Descent: "links to up to 4 enemies" (tlidb)
constexpr double kBaseTransferPct = 12.0;   // Chains of Enslavement: "12% of the damage is transferred" (tlidb hover)
constexpr double kBonusPerLinkPct = 100.0;  // each link below the max: +100% transferred damage (owner, 2026-11-10)
constexpr double kStackSeconds = 4.0;       // Governance "lasts 4s" (tlidb hover)
} // namespace

// Chains of Enslavement (owner, 2026-11-10): while the dummy is linked (Config "chains of enslavement linked", as
// Stasis Vault and Selves of All Realms), the share of your damage that is transferred "to all linked enemies" is dealt
// to the dummy again, so it adds that share as additional damage. I Gather the Threads of Causality: an 18% share, and
// +100% transferred damage for each link below the max (4, +2), up to +500%: a dummy alone (Config "chains linked
// enemies", 1) takes all of it. ASSUMED: it reaches all your damage, hits and damage over time alike.
void CalcContext::chainsOfEnslavement() {
    if (!flagSet("SpacetimeConqueror") || !cfg.flag("chains of enslavement linked")) return;
    const double maxLinks = kBaseLinks + std::max(0.0, base("ChainsMaxLinks"));
    const double linked = std::clamp(cfg.var("chains linked enemies").value_or(1.0), 1.0, maxLinks);
    const double ratio = std::max(kBaseTransferPct, base("ChainsTransferRatio"));
    const double bonus = std::min(base("ChainsTransferBonusCap"), (maxLinks - linked) * kBonusPerLinkPct);
    const double extra = ratio * (1.0 + bonus / 100.0);
    db.add(builtin("Damage", ModType::Additional, extra, "Chains of Enslavement"));
    r.breakdown.add("Buffs", std::format("Chains of Enslavement: {:g}% of the damage transferred to the dummy again, +{:g}% "
                                         "transferred damage ({:g} of {:g} links): +{:.0f}% additional damage",
                                         ratio, bonus, linked, maxLinks, extra));
}

// I Command All: 2 Governance for each hit on the linked dummy (an Elite, owner), each set lasting 4 s on its own as
// Centralization's do, up to 36. ASSUMED: the stacks held are those gained in the last 4 s.
void CalcContext::governance() {
    const double perHit = base("GovernancePerHit");
    if (perHit <= 0.0 || cfg.var("governance stacks") || !flagSet("SpacetimeConqueror") || !cfg.flag("chains of enslavement linked"))
        return;
    const double linkedHits = r.castsPerSecond * r.tangles * r.hitsPerCast;   // a second
    cfg.vars["governance stacks"] = std::min(base("MaxGovernance"), std::floor(perHit * linkedHits * kStackSeconds));
    r.breakdown.add("Buffs", std::format("Governance: {:.1f} hits a second on the linked dummy, {:g} stacks", linkedHits,
                                         cfg.vars["governance stacks"]));
}

} // namespace tob::calc
