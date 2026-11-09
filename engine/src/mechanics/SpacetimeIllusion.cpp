// Youga's Spacetime Illusion.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Youga's Spacetime Illusion (owner, 2026-10-30): each Illusion casts the main Spell skill (not a Channeled one)
// once every 1.5 s at its Cast Frequency (Me and Myself: +13% per 5% Cooldown Recovery Speed or 2.5% additional),
// or as fast as you cast it with Eeeendless Mana. Its casts are yours (Tangles, Spell Burst), each taking
// "additional Spacetime Illusion Damage" (I'm an Illusion; Make it Quick: 70% of the Cast Speed bonuses, up to 300%;
// Eeeendless Mana: 1.6% per 4% Cast Frequency). I'm an Illusion adds one and stops your own casts. The share of the
// damage that is the Illusion's weights the casts. ASSUMED: steps of Cooldown Recovery Speed and Cast Frequency
// round down.
void CalcContext::spacetimeIllusion() {
    const double illusions = 1.0 + std::max(0.0, base("SpacetimeIllusionLimit"));
    const double recoveryInc = db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx);
    const double recoveryMore = (db.more({"CooldownRecoverySpeed"}, ctx) - 1.0) * 100.0;
    const double frequencyInc = db.sum(ModType::Increased, {"IllusionCastFrequency"}, ctx) +
                                base("IllusionFrequencyPerRecovery") *
                                    (std::floor(recoveryInc / 5.0) + std::floor(std::max(0.0, recoveryMore) / 2.5));
    const double frequency = (1.0 + frequencyInc / 100.0) * db.more({"IllusionCastFrequency"}, ctx);
    const double each = flagSet("IllusionUnlimited") ? r.castsPerSecond : std::min(kMaxActionsPerSecond, frequency / kIllusionInterval);
    for (const Mod& m : db.mods()) {
        if (!db.applies(m, ctx)) continue;
        if (m.stat == "IllusionDamageFromCastSpeed")
            db.add(builtin("SpacetimeIllusionDamage", ModType::Additional,
                           std::min(std::stod(m.group), m.value / 100.0 * castInc), "Make it Quick"));
        else if (m.stat == "IllusionDamagePerFrequency")
            db.add(builtin("SpacetimeIllusionDamage", ModType::Additional,
                           m.value * std::floor(std::max(0.0, frequencyInc) / std::stod(m.group)), "Eeeendless Mana"));
    }
    const double illusionMore = db.more({"SpacetimeIllusionDamage"}, ctx);
    const double own = flagSet("CannotCastMainSkill") ? 0.0 : r.castsPerSecond;
    const double illusionCasts = illusions * each;
    r.castsPerSecond = std::min(kMaxActionsPerSecond, own + illusionCasts);
    illusionWeight = own + illusionCasts > 0.0 ? (own + illusionCasts * illusionMore) / (own + illusionCasts) : 1.0;
    r.breakdown.add("Speed", std::format("{:g} Spacetime Illusion(s) casting {:.3g} a second each (x{:.3f} Cast Frequency{}), "
                                         "{:.3g} of your own: their casts x{:.3f} damage",
                                         illusions, each, frequency, flagSet("IllusionUnlimited") ? ", unlimited" : "", own,
                                         illusionMore));
}

} // namespace tob::calc
