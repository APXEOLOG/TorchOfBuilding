// Pantheon's Elegy Dirges.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Prophet's Dirge: "+20 to Max Frostbite Rating for each damage type among Physical/Elemental/Erosion dealt
// recently": the kinds the main skill's hits deal (its weapons' or its own type, flat added damage, conversions and
// damage gained as another type). Config "damage types dealt" sets it. ASSUMED: only the main skill's hits count.
void CalcContext::damageTypesDealt() {
    DamageByType dealt{};
    for (DamageType t : kAllDamageTypeList) {
        EvalContext tctx = ctx;
        tctx.damageTypes = bit(t);
        double max = db.sum(ModType::Base, {"AddedDamageMax"}, tctx);
        if (s.tags & bit(SkillTag::Attack))
            for (const WeaponStats& w : build.weapons) max += w.damage[index(t)].max;
        else if (t == s.damageType)
            max += 1.0;
        dealt[index(t)] = {0.0, max};
    }
    bool physical = false, elemental = false, erosion = false;
    for (const DamagePortion& p : withGained(applyConversions(dealt, trinity > 0.0 ? std::vector<Conversion>{} : conversions))) {
        if (p.damage.max <= 0.0) continue;
        physical = physical || p.type == DamageType::Physical;
        erosion = erosion || p.type == DamageType::Erosion;
        elemental = elemental || (p.type != DamageType::Physical && p.type != DamageType::Erosion);
    }
    cfg.vars["damage types dealt"] = (physical ? 1.0 : 0.0) + (elemental ? 1.0 : 0.0) + (erosion ? 1.0 : 0.0);
}

// Goddess of Knowledge's Dirge: "+2% additional damage per 3 points of your lowest attribute among Strength,
// Dexterity, and Intelligence. (Up to 80%. If the lowest attributes are tied, the bonuses from each tied attribute
// multiply with one another)": whole steps of the lowest one, capped, once per attribute tied for lowest.
void CalcContext::lowestAttributeDirge() {
    for (const Mod& m : db.mods()) {
        if (m.stat != "LowestAttributeDamage" || !db.applies(m, ctx)) continue;
        const auto bar = m.group.find('|');
        const double per = std::stod(m.group.substr(0, bar)), cap = std::stod(m.group.substr(bar + 1));
        const double str = attribute("Strength"), dex = attribute("Dexterity"), intel = attribute("Intelligence");
        const double lowest = std::min({str, dex, intel});
        const int tied = (str == lowest) + (dex == lowest) + (intel == lowest);
        const double bonus = std::min(cap, m.value * std::floor(std::max(0.0, lowest) / per));
        db.add(builtin("Damage", ModType::Additional, (std::pow(1.0 + bonus / 100.0, tied) - 1.0) * 100.0,
                       std::format("{} (lowest attribute {:.0f}, {} tied)", m.source, lowest, tied)));
    }
}

} // namespace tob::calc
