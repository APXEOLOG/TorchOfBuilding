// Rosa's traits: Unsullied Blade, Mystic Mercury.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Unsullied Blade: "Bonus and additional bonus to Spell Damage also apply to Attack Damage": every Spell Damage line,
// increased and additional, counts for attacks too (owner, 2026-10-31).
void CalcContext::unsulliedBlade() {
    if (std::any_of(db.mods().begin(), db.mods().end(), [](const Mod& m) { return m.stat == "SpellDamageAlsoAttack"; })) {
        std::vector<Mod> copies;
        for (const Mod& m : db.mods())
            if ((m.stat == "Damage" || m.stat == "HitDamage") && (m.requiredTags & bit(SkillTag::Spell)) &&
                !(m.requiredTags & bit(SkillTag::Attack))) {
                Mod c = m;
                c.requiredTags = (m.requiredTags & ~bit(SkillTag::Spell)) | bit(SkillTag::Attack);
                c.source += " (Unsullied Blade: also Attack Damage)";
                copies.push_back(std::move(c));
            }
        for (Mod& c : copies) db.add(std::move(c));
    }
}

// Rosa's Unsullied Blade (tlidb hovers, owner 2026-10-31). Mystic Mercury: each non-Channeled attack takes 10% of
// Unsealed Max Mana for 10 Mercury Pts (1% for 5 when Mana runs short); at max Pts it becomes Realm of Mercury, which
// drains 30 Pts a second (Mercury Baptism adds its Pts every 0.5 s), restores 15% Unsealed Max Mana per attack, and
// gives +2% additional Attack Speed and +2% additional Elemental Damage per 10% Unsealed Max Mana. Realm's share of
// the time is worked out from that cycle, or set with Config "realm of mercury uptime" (%).
// Max Mercury Pts is 100 (owner, 2026-11-01; Config "max mercury pts" overrides it). ASSUMED: each Mystic phase
// starts at full Mana (Realm restores 15% per attack), and buffs on part of the time count by their share of it.
void CalcContext::mysticMercury() {
    const double aps = cfg.var("casts per second").value_or(1.0);
    const double maxPts = cfg.var("max mercury pts").value_or(kDefaultMaxMercuryPts);
    const double attacksToFill = maxPts <= 100.0 ? maxPts / 10.0 : 10.0 + (maxPts - 100.0) / 5.0;
    const double mysticSeconds = aps > 0.0 ? attacksToFill / aps : 0.0;
    const double drain = base("RealmDrain") - 2.0 * base("BaptismPts");
    const double realmSeconds = drain > 0.0 ? maxPts / drain : 1e9;
    double realmShare = mysticSeconds + realmSeconds > 0.0 ? realmSeconds / (mysticSeconds + realmSeconds) : 0.0;
    if (const auto set = cfg.var("realm of mercury uptime")) realmShare = std::clamp(*set / 100.0, 0.0, 1.0);
    r.realmUptime = realmShare;
    // Mystic Mercury's effects: full while it is up, the retained share inside Realm.
    const double mystic = (1.0 - realmShare) + realmShare * base("MysticRetain") / 100.0;
    cfg.vars["realm of mercury uptime"] = realmShare * 100.0;
    Mod realmScale = builtin("RealmOfMercuryEffect", ModType::Increased, (realmShare - 1.0) * 100.0, "Realm of Mercury uptime");
    db.add(realmScale);
    db.add(builtin("MysticMercuryEffect", ModType::Increased, (mystic - 1.0) * 100.0, "Mystic Mercury uptime"));
    const double unsealedSteps = std::max(0.0, 100.0 - r.defences.sealedManaPercent) / 10.0;
    Mod speed = builtin("AttackSpeed", ModType::Additional, 2.0 * unsealedSteps, "Realm of Mercury");
    speed.effectStat = "RealmOfMercuryEffect";
    db.add(speed);
    Mod elemental = builtin("Damage", ModType::Additional, 2.0 * unsealedSteps, "Realm of Mercury");
    elemental.damageTypes = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
    elemental.effectStat = "RealmOfMercuryEffect";
    db.add(elemental);
    r.breakdown.add("Realm of Mercury",
                    std::format("{:.2f} s to fill {:g} Pts at {:.2f} attacks/s, {:.2f} s draining {:g} Pts/s: Realm up {:.0f}% of "
                                "the time; Mystic Mercury at {:.0f}% effect; {:.1f}% Unsealed Max Mana",
                                mysticSeconds, maxPts, aps, std::min(realmSeconds, 1e6), drain, realmShare * 100.0, mystic * 100.0,
                                unsealedSteps * 10.0));
    // Mercury Baptism inflicts the Infiltration of the highest recorded type while Realm is up; Infiltration lasts 6 s
    // (owner, 2026-11-01), so it is on for Realm's share plus 6 s of each cycle. Under Law of Trinity each hit is a
    // random Elemental type, so the recorded type swaps hit to hit and all three Infiltrations stay on (owner,
    // 2026-11-01). Otherwise ASSUMED: the skill's own type, Lightning for a non-Elemental card.
    if (flagSet("BaptismInfiltration") && realmShare > 0.0) {
        const double cycle = mysticSeconds + std::min(realmSeconds, 1e6);
        const double up = cycle > 0.0 ? std::min(1.0, realmShare + 6.0 / cycle) : realmShare;
        std::vector<DamageType> types;
        if (trinity > 0.0) types = {DamageType::Fire, DamageType::Cold, DamageType::Lightning};
        else types = {s.damageType == DamageType::Cold || s.damageType == DamageType::Fire ? s.damageType : DamageType::Lightning};
        for (const DamageType t : types) {
            const char* name = t == DamageType::Cold ? "Cold" : t == DamageType::Fire ? "Fire" : "Lightning";
            hasInfiltration(t, up);
            Mod m = builtin("DamageTaken", ModType::Additional, 13.0 * up, std::format("{} Infiltration (Mercury Baptism)", name));
            m.damageTypes = bit(t);
            m.effectStat = std::format("{}InfiltrationEffect", name);
            db.add(m);
        }
    }
}

} // namespace tob::calc
