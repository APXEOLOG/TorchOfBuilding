// Rehan's Anger: Burst.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Anger's Burst (owner, 2026-11-09; anger-questions.md 4-5): its cooldown (0.3 s) / Cooldown Recovery Speed, Burst's own
// lines ("burst skill": Artificial Moon's for every 10 Rage) and the build's. Rampaging: its share of your Attack Speed
// bonus is added, and each additional Attack Speed bonus counts at that share as an additional Cooldown Recovery Speed
// (Hasten's +8% at 110%: +8.8%). ASSUMED: the Attack Speed is an attack's without the main skill's own supports and
// lines (Burst's), as Vendetta's.
void CalcContext::angerBurst() {
    if (build.burst && base("BurstCooldown") > 0.0) {
        Config burstCfg = cfg;
        burstCfg.flags["burst skill"] = true;
        const EvalContext burst{bit(SkillTag::Attack) | bit(SkillTag::Melee) | bit(SkillTag::Physical) | bit(SkillTag::Area), 0, &burstCfg,
                                "Burst", &resolver};
        double increased = db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, burst);
        double more = db.more({"CooldownRecoverySpeed"}, burst);
        if (const double share = db.sum(ModType::Base, {"BurstCdrFromAttackSpeed"}, burst) / 100.0; share > 0.0) {
            increased += share * db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, burst);
            for (const auto& c : db.contributions(ModType::Additional, {"AttackSpeed", "Speed"}, burst)) more *= 1.0 + share * c.value / 100.0;
        }
        r.burstCooldown = base("BurstCooldown") / std::max(0.01, (1.0 + increased / 100.0) * more);
    }
}

} // namespace tob::calc
