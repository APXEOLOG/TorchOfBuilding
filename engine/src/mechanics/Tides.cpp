// Selena's Tides (Sing with the Tide; owner, 2026-11-10; docs/review/selena-sing-with-the-tide-questions.md).
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

#include <algorithm>
#include <format>

namespace tob::calc {

// What the Tide Effect lines need before the hit: Sea Foam Nocturne counts your "+1 max or min Channeled Stacks" lines
// (Config "channeled stack bonuses"; its 5 steps are the PerStat's), and Undersea Ballad adds your Skill Area's
// increase to Tide Effect, up to +130% (owner: the summed Skill Area). The bonuses add with the other plain Tide Effect
// lines; "additional" ones multiply (ModDB::effectScale).
void CalcContext::tides() {
    if (!cfg.var("channeled stack bonuses"))
        cfg.vars["channeled stack bonuses"] = std::max(0.0, base("MaxChanneledStacks")) + std::max(0.0, base("MinChanneledStacks"));
    for (const Mod& m : db.mods()) {
        if (m.stat != "UnderseaBallad" || !db.applies(m, ctx)) continue;
        const double area = std::min(m.value, db.sum(ModType::Increased, {"SkillArea"}, ctx));
        db.add(builtin("TideEffect", ModType::Increased, area, "Undersea Ballad: Skill Area as Tide Effect"));
        r.breakdown.add("Buffs", std::format("Undersea Ballad: {:+.4g}% Tide Effect from Skill Area", area));
        break;
    }
}

} // namespace tob::calc
