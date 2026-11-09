// Legendary lines with their own mechanics: The Three Saints, Sage's Insight, Ralph's Dreadcrest.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// The Three Saints (tlidb hover; owner, 2026-11-05): each Fire, Cold and Lightning Skill Level, up to 9 each, multiplies that
// element's Spell Hit Damage. A Spell's hit is forcibly converted to one element at random, the lower levels picked more
// often and all equally when the levels are equal. ASSUMED: chance (1 - share) / 2 of the three levels' total, Law of
// Trinity's weighting (the owner: it works like Trinity); levels from resistance count whole.
void CalcContext::saintsPicks() {
    saints = flagSet("SaintsConversion") && (s.tags & bit(SkillTag::Spell));
    saintsPick = std::array<std::pair<DamageType, double>, 3>{{{DamageType::Fire, 1.0 / 3.0}, {DamageType::Cold, 1.0 / 3.0}, {DamageType::Lightning, 1.0 / 3.0}}};
}

void CalcContext::threeSaints() {
    constexpr int kMaxSaintsLevels = 9;
    const SkillTag tags[] = {SkillTag::Fire, SkillTag::Cold, SkillTag::Lightning};
    const double effective[] = {r.defences.fire.effective, r.defences.cold.effective, r.defences.lightning.effective};
    const double step = base("SaintsLevelPerResistance");
    double levels[3] = {}, total = 0.0;
    for (int i = 0; i < 3; ++i) {
        if (step > 0.0) levels[i] = std::floor(std::max(0.0, effective[i]) / step + 1e-9);
        for (const Mod& m : db.mods()) {
            if (m.stat != "SkillLevel" || m.type != ModType::Base || !((m.requiredTags | m.anyTags) & bit(tags[i]))) continue;
            EvalContext own = ctx;
            own.skillTags = m.requiredTags | m.anyTags;
            own.skillName = m.skillScope;
            if (db.applies(m, own)) levels[i] += db.effectiveValue(m, own);
        }
        levels[i] = std::max(0.0, levels[i]);
        total += levels[i];
    }
    for (int i = 0; i < 3; ++i) {
        if (total > 0.0) saintsPick[i].second = (1.0 - levels[i] / total) / 2.0;
        Mod m = builtin("HitDamage", ModType::Additional,
                        (std::pow(1.0 + base("SaintsDamage") / 100.0, std::min(levels[i], static_cast<double>(kMaxSaintsLevels))) - 1.0) * 100.0,
                        "The Three Saints");
        m.damageTypes = bit(saintsPick[i].first);
        m.requiredTags = bit(SkillTag::Spell);
        db.add(m);
        r.breakdown.add("Additional damage", std::format("The Three Saints: {} at {:g} levels, picked {:.1f}% of the time",
                                                         toString(saintsPick[i].first), levels[i], saintsPick[i].second * 100.0));
    }
}

// Sage's Insight (owner, 2026-11-05): each line whose type the Spell deals cuts its three other types, so a skill
// dealing Fire and Cold cuts Fire once, Cold once, Lightning and Erosion twice. Cuts, read as Penetration. The Spell is
// yours: a troop skill's hits are its troops'.
void CalcContext::sagesInsight() {
    if (!(s.tags & (bit(SkillTag::SyntheticTroop) | bit(SkillTag::SpiritMagus)))) {
        EvalContext anyType = ctx;
        anyType.damageTypes = kElementalMask | bit(DamageType::Erosion);
        std::vector<Mod> cuts;
        for (const Mod& m : db.mods())
            if (m.stat == "SpellHitResistanceCut" && db.applies(m, anyType))
                for (DamageType t : kAllDamageTypeList)
                    if (damageTypeMaskFromString(m.group) == bit(t) && skillDeals(t)) {
                        Mod cut = builtin("Penetration", ModType::Base, m.value, m.source);
                        cut.damageTypes = m.damageTypes;
                        cut.group = kEnemyDebuffGroup;
                        cuts.push_back(std::move(cut));
                    }
        for (Mod& cut : cuts) db.add(std::move(cut));
    }
    // Broken Dream reads this for its Cold Infiltration.
    cfg.flags["cursed by biting cold"] = cfg.flag("cursed") && std::ranges::find(build.curses, "Biting Cold") != build.curses.end();
    // Ralph's Dreadcrest (tlidb hover; owner, 2026-11-05): Laceration's stacks add, +8% additional Physical Damage each, and its
    // Effect counts each stack of Trauma, which follows "+N Trauma limit". ASSUMED: 30 stacks while the build inflicts Trauma,
    // Config "laceration stacks" sets them; Trauma at its limit until the ailments are worked out.
    if (flagSet("LacerationSource") && groupSum("AilmentChance", "trauma") > 0.0 && !flagSet("CannotInflictTrauma")) {
        constexpr double kLacerationDamage = 8.0, kMaxLaceration = 30.0;
        const double trauma = cfg.var("trauma stacks").value_or(1.0 + groupSum("AilmentLimit", "trauma"));
        const double effect = 1.0 + base("LacerationEffectPerTrauma") / 100.0 * trauma;
        Mod m = builtin("Damage", ModType::Additional, kLacerationDamage * cfg.var("laceration stacks").value_or(kMaxLaceration) * effect, "Laceration");
        m.damageTypes = bit(DamageType::Physical);
        db.add(m);
    }
}

} // namespace tob::calc
