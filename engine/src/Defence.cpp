#include "tob/Defence.h"

#include <algorithm>

namespace tob {

namespace {

// tlidb: players have 50 Max Life and 40 Max Mana, +13 and +5 for every level gained.
constexpr double kBaseLife = 50.0, kLifePerLevel = 13.0;
constexpr double kBaseMana = 40.0, kManaPerLevel = 5.0;

double scaled(const ModDB& db, const char* stat, double base, const EvalContext& ctx) {
    return (base + db.sum(ModType::Base, {stat}, ctx)) * (1.0 + db.sum(ModType::Increased, {stat}, ctx) / 100.0) *
           db.more({stat}, ctx);
}

} // namespace

Defences calculateDefences(const BuildState& build) {
    Defences d;
    const ModDB& db = build.mods;
    const EvalContext ctx{0, 0, &build.config, "", nullptr};
    const double levels = std::max(0, build.characterLevel - 1);

    d.maxLife = scaled(db, "MaxLife", kBaseLife + kLifePerLevel * levels, ctx);
    d.maxMana = scaled(db, "MaxMana", kBaseMana + kManaPerLevel * levels, ctx);
    // Off The Beaten Track: every support's Mana Multiplier is this % instead of its card's.
    const double fixedMultiplier = db.sum(ModType::Base, {"FixedSupportManaMultiplier"}, ctx);

    for (const BuildState::SealedSkill& s : build.sealedSkills) {
        const EvalContext skillCtx{s.tags, 0, &build.config, s.name, nullptr};
        double multiplier = 1.0;
        for (double m : s.supportMultipliers) multiplier *= fixedMultiplier > 0.0 ? fixedMultiplier / 100.0 : m;
        const double compensation =
            (1.0 + db.sum(ModType::Increased, {"SealedManaCompensation"}, skillCtx) / 100.0) *
            db.more({"SealedManaCompensation"}, skillCtx);
        const double percent = compensation > 0.0 ? s.sealedPct * multiplier / compensation : 0.0;
        const bool life = db.sum(ModType::Base, {"SealsLife"}, skillCtx) > 0.0;
        d.seals.push_back({s.name, percent, life});
        (life ? d.sealedLifePercent : d.sealedManaPercent) += percent;
    }
    d.manaSealNeeded = d.sealedManaPercent;
    d.lifeSealNeeded = d.sealedLifePercent;
    d.sealedManaPercent = std::min(d.sealedManaPercent, 100.0);
    d.sealedLifePercent = std::min(d.sealedLifePercent, 100.0);
    d.sealedMana = d.maxMana * d.sealedManaPercent / 100.0;
    d.sealedLife = d.maxLife * d.sealedLifePercent / 100.0;
    d.unsealedMana = d.maxMana - d.sealedMana;
    d.unsealedLife = d.maxLife - d.sealedLife;

    // "Adds 20% of Max Life to Energy Shield" and Ward's "Adds 13% of Sealed Mana/Life as Energy Shield": shares of
    // the final values, added after Energy Shield's own scaling (ASSUMED for Ward).
    d.maxEnergyShield = scaled(db, "MaxEnergyShield", 0.0, ctx) +
                        d.maxLife * db.sum(ModType::Base, {"LifeToEnergyShield"}, ctx) / 100.0 +
                        d.sealedMana * db.sum(ModType::Base, {"SealedManaToEnergyShield"}, ctx) / 100.0 +
                        d.sealedLife * db.sum(ModType::Base, {"SealedLifeToEnergyShield"}, ctx) / 100.0;
    return d;
}

} // namespace tob
