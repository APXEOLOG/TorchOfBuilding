// Rosa's traits: Unsullied Blade, Mystic Mercury.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

#include <numeric>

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
// gives +2% additional Attack Speed and +2% additional Elemental Damage per 10% Unsealed Max Mana held (realmMana).
// Realm's share of the time is worked out from that cycle, or set with Config "realm of mercury uptime" (%).
// Max Mercury Pts is 100 (owner, 2026-11-01; Config "max mercury pts" overrides it). ASSUMED: each Mystic phase
// starts at full Mana (Realm restores 15% per attack), and buffs on part of the time count by their share of it.
// Utmost Devotion (owner, 2026-11-11; docs/review/rosa-unsullied-blade-questions.md 1-5):
// - +10% Max Mercury Pts for each whole 1000 Unsealed Max Mana, up to its cap; filling works as without it.
// - The skills' Mana costs spend Mana too, eating into what Mystic Mercury takes. Realm still refills Mana to full before
//   the next Mystic phase.
// - Each whole 3000 Mana spent (Mystic Mercury's and the costs) gives 10% of Max Mercury Pts.
// - "0.08% additional Elemental Damage for every Mercury Pt you have" reads the cycle's time-average Pts (Config "mercury
//   pts"); the Dummy steps it frame by frame along the cycle (SkillDpsResult::mercuryCycle).
// ASSUMED: a cast pays its cost before Mystic Mercury takes its share, and a cost is paid with what Mana is left. The
// attacks come evenly, the first one 1/aps into the phase. Realm's drain and its gains from the costs are spread evenly.
// Realm's "+2% per 10% Unsealed Max Mana" reads the Mana you hold (owner, 2026-11-24) as a share of Unsealed Max Mana: the
// sheet, open while attacking, reads +20% Attack Speed and Elemental Damage at full Mana with 50% and with 70% sealed alike.
// Its fractions count, averaged over Realm's attacks. Each attack restores 15% of Unsealed Max Mana (less Born to Cleanse's
// 30%) and Mystic Mercury, still there at its retained effect, takes that share of its 10%, or of 1% while Mana is short:
// the sheet's +2.02% after the first attack, +1.3% for each one after. ASSUMED: the skills' costs do not slow the refill (the
// owner: it fills before the next Mystic phase).
// Realm's attacks one by one (the owner's 2026-11-24 rules above). With Utmost Devotion each attack also pays its
// cost and "Consumes X% of current Mana" (Fallen Starlight) before Mystic Mercury's retained take and Realm's restore
// (ASSUMED order). Mana that is full after an attack and stays full the next is full for the rest; otherwise the attacks
// run until 20000, the rest repeating the last 1000's average.
CalcContext::RealmMana CalcContext::realmMana(double start, double attacks, double cost, double pctMana) {
    constexpr std::size_t kRealmAttacksKept = 3000;
    const double restored = 0.15 * db.more({"RealmManaRestored"}, ctx), retained = base("MysticRetain") / 100.0;
    const bool freeBelow = flagSet("CostFreeBelowTenthMana");
    RealmMana out;
    if (attacks <= 0.0) return out;
    double held = start, sum = 0.0, spent = 0.0, taken = 0.0, done = 0.0, dip = 0.0;
    auto attack = [&](double h, double& paid, double& share, double& take) {
        paid = freeBelow && h < 0.1 - 1e-9 ? 0.0 : std::min(cost, h);
        share = pctMana / 100.0 * (h - paid);
        h -= paid + share;
        take = retained * (h >= 0.1 - 1e-9 ? 0.1 : 0.01);   // 1% while Mana is short: 10.1% after the first
        dip = std::max(0.0, h - take);
        return std::clamp(h + restored - take, 0.0, 1.0);
    };
    std::vector<double> lastHeld, lastSpent, lastTaken;
    for (double left = attacks; left > 0.0; left -= 1.0) {
        double paid = 0.0, share = 0.0, take = 0.0;
        if (held >= 1.0 || (left > 1e5 && cost <= 0.0 && pctMana <= 0.0)) {
            // Full: stays full while an attack's spending and take are within the restore (without costs, as before).
            const double next = attack(1.0, paid, share, take);
            if (held >= 1.0 && next >= 1.0) {
                sum += left, spent += left * (paid + share), taken += left * take, done += left;
                while (out.held.size() < kRealmAttacksKept && out.held.size() < attacks) out.held.push_back(1.0), out.dipped.push_back(dip);
                break;
            }
            if (held < 1.0) {   // a long Realm with no costs: full for the rest
                sum += left, done += left;
                break;
            }
        }
        if (done >= 20000.0 && !lastHeld.empty()) {   // the rest repeat the last attacks
            auto mean = [](const std::vector<double>& v) { return std::accumulate(v.begin(), v.end(), 0.0) / v.size(); };
            sum += left * mean(lastHeld), spent += left * mean(lastSpent), taken += left * mean(lastTaken), done += left;
            break;
        }
        const double w = std::min(1.0, left);
        held = attack(held, paid, share, take);
        sum += held * w, spent += (paid + share) * w, taken += take * w, done += w;
        if (out.held.size() < kRealmAttacksKept) out.held.push_back(held), out.dipped.push_back(dip);
        if (done > 19000.0) lastHeld.push_back(held), lastSpent.push_back(paid + share), lastTaken.push_back(take);
    }
    out.share = done > 0.0 ? sum / done : 1.0;
    out.spentPerAttack = done > 0.0 ? spent / done : 0.0;
    out.takenPerAttack = done > 0.0 ? taken / done : 0.0;
    return out;
}

// Mercury Baptism records the Elemental hit damage, so its Infiltration is the Elemental type the skill deals most of, after
// conversion (Frost Spike's Physical weapon damage, all Cold: Cold Infiltration, as GRosa2's Frost Spike clip showed on
// 2026-11-24). ASSUMED: its own type and each type it adds flat damage of count one unit each before conversion (ties go
// to the skill's own type, then Cold, Fire, Lightning); Lightning when it deals no Elemental damage.
DamageType CalcContext::baptismInfiltrationType() {
    double amount[3] = {0.0, 0.0, 0.0};
    constexpr DamageType kOrder[3] = {DamageType::Cold, DamageType::Fire, DamageType::Lightning};
    for (const DamagePortion& p : dealtPortions())
        for (int k = 0; k < 3; ++k)
            if (p.type == kOrder[k]) amount[k] += p.damage.min + p.damage.max;
    DamageType best = DamageType::Lightning;
    double most = 0.0;
    for (int k = 0; k < 3; ++k) {
        const double own = kOrder[k] == s.damageType ? 1e-9 : 0.0;   // ties: the skill's own type
        if (amount[k] + own > most + 1e-12) {
            most = amount[k] + own;
            best = kOrder[k];
        }
    }
    return best;
}

CalcContext::MercuryCycle CalcContext::mercuryCycle(double maxPts, double aps) {
    MercuryCycle c;
    if (aps <= 0.0 || maxPts <= 0.0) return c;
    const double unsealed = cfg.varOr("max mana", r.defences.maxMana) * std::max(0.0, 100.0 - r.defences.sealedManaPercent) / 100.0;
    const Mod* fromMana = nullptr;
    for (const Mod& m : db.mods())
        if (m.stat == "MercuryPtsFromMana" && db.applies(m, ctx)) fromMana = &m;
    const double per = fromMana && !fromMana->group.empty() ? std::stod(fromMana->group) : 0.0;
    const double gain = fromMana ? fromMana->value / 100.0 * maxPts : 0.0;   // Pts for each whole `per` Mana
    // Only Mystic Mercury takes Mana, unless Utmost Devotion lets the skills' costs and "Consumes X% of current Mana" take it
    // too (owner, 2026-12-04: all of them count as Mana consumed).
    const double cost = fromMana ? skillCostPerCast() : 0.0;
    double pctMana = 0.0;
    if (fromMana)
        for (const Mod& m : db.mods())
            if (m.stat == "ManaConsumedPerCast" && db.applies(m, ctx)) {
                const double every = m.group.empty() ? 0.0 : std::stod(m.group);   // at most one use an interval
                pctMana += m.value * (every > 0.0 ? std::min(1.0, 1.0 / (every * aps)) : 1.0);
            }
    const bool freeBelow = flagSet("CostFreeBelowTenthMana");
    // Mystic Mercury, attack by attack, from full Mana.
    double mana = unsealed, pts = 0.0, spent = 0.0, integral = 0.0, mysticTaken = 0.0;
    int attacks = 0;
    std::vector<double> after, manaAfter;   // Pts and Mana after each attack
    while (pts < maxPts - 1e-9 && attacks < 100000) {
        ++attacks;
        // "The cost is fixed at 0 when Mana is lower than 10%" (ASSUMED: 10% of Unsealed Max Mana).
        double used = freeBelow && mana < 0.1 * unsealed - 1e-9 ? 0.0 : std::min(cost, mana);
        mana -= used;
        const double share = pctMana / 100.0 * mana;   // ASSUMED: after the cost, before Mystic Mercury's share
        mana -= share;
        used += share;
        if (mana >= 0.1 * unsealed - 1e-9 && unsealed > 0.0) {
            mana -= 0.1 * unsealed;
            used += 0.1 * unsealed;
            pts += 10.0;
        } else {
            const double take = std::min(0.01 * unsealed, mana);
            mana -= take;
            used += take;
            pts += 5.0;
        }
        if (per > 0.0) pts += gain * (std::floor((spent + used) / per + 1e-9) - std::floor(spent / per + 1e-9));
        spent += used;
        pts = std::min(pts, maxPts);
        after.push_back(pts);
        manaAfter.push_back(mana);
    }
    mysticTaken = spent;
    c.mysticSeconds = attacks / aps;
    for (std::size_t k = 0; k + 1 < after.size(); ++k) integral += after[k] / aps;   // held from each attack to the next
    // Realm: drains its Pts a second, less Mercury Baptism's every 0.5 s and the Pts from the Mana spent each second.
    // Born to Cleanse (owner, 2026-11-22): Mystic Mercury stays inside Realm at its retained effect, so each attack still
    // grants Mercury Pts at that share of its 10 (Realm's 15% Mana per attack keeps Mana from running short). ASSUMED:
    // Mystic's Mana taken inside Realm does not count for Utmost Devotion's Mana-spent Pts. What the attacks spend (cost,
    // % of current Mana) depends on the Mana held, which depends on Realm's length: worked out twice.
    const double retainedPts = 10.0 * base("MysticRetain") / 100.0 * aps;
    const double start = unsealed > 0.0 ? mana / unsealed : 1.0, costShare = unsealed > 0.0 ? cost / unsealed : 0.0;
    double spendPerAttack = cost;   // Mana spent an attack inside Realm (cost, then the % of current Mana too)
    if (pctMana > 0.0) spendPerAttack += realmMana(start, 1e9, costShare, pctMana).spentPerAttack * unsealed;
    double drain = 0.0;
    RealmMana realm;
    for (int pass = 0; pass < 2; ++pass) {
        drain = base("RealmDrain") - 2.0 * base("BaptismPts") - (per > 0.0 ? gain * spendPerAttack * aps / per : 0.0) - retainedPts;
        if (drain <= 0.0) break;
        realm = realmMana(start, maxPts / drain * aps, costShare, pctMana);
        if (pctMana <= 0.0) break;
        spendPerAttack = realm.spentPerAttack * unsealed;
    }
    const auto toFloat = [](double v) { return static_cast<float>(v); };
    // Realm's Mana at `into` s into it. An attack's spending (cost, % of current Mana, Mystic's take) shows on its cast and
    // Realm's 15% a frame later (owner, 2026-12-05: in game the globe dips on the consume and refills almost at once).
    // ASSUMED: one frame; display only, the damage reads Mana after the restore (the sheet's Full Mana lines hold).
    const auto realmFrame = [&](double into) {
        const auto k = static_cast<std::size_t>(std::floor(into * aps + 1e-9));   // Realm's attacks landed by then
        if (k == 0) return mana;
        if (realm.held.empty()) return realm.share * unsealed;   // no costs: Realm's attacks are not stepped
        const std::size_t at = std::min(k, realm.held.size()) - 1;
        const bool dipping = into - static_cast<double>(k) / aps < 1.0 / 30.0 - 1e-9;   // past the kept ones: the last
        return (dipping && at < realm.dipped.size() ? realm.dipped[at] : realm.held[at]) * unsealed;
    };
    if (drain <= 0.0) {
        // Realm never ends: its Mana settles; the frames run the Mystic phase, then Realm's first attacks, the last held.
        // The Pts fill in the Mystic phase, then stay at max (the Dummy's Mercury Pts row; owner, 2026-12-05).
        c.realmSeconds = 1e9;
        c.averagePts = maxPts;
        realm = realmMana(start, 1e9, costShare, pctMana);
        c.realmMana = realm.share;
        c.consumedPerSecond = (realm.spentPerAttack + realm.takenPerAttack) * unsealed * aps;
        c.manaRepeats = false;
        // At least one Realm attack, then a second of Realm settled (its last attack's dip and restore), which the Dummy
        // repeats (with no costs Realm's attacks are not stepped: its Mana is its average share).
        const double seconds = c.mysticSeconds + static_cast<double>(std::max<std::size_t>(realm.held.size(), 1)) / aps;
        c.manaTail = 30;
        for (std::size_t f = 0; f <= static_cast<std::size_t>(std::ceil(seconds * 30.0)) + c.manaTail; ++f) {
            const double t = static_cast<double>(f) / 30.0;
            const auto k = static_cast<std::size_t>(std::floor((t < c.mysticSeconds ? t : t - c.mysticSeconds) * aps + 1e-9));
            c.frames.push_back(t >= c.mysticSeconds ? toFloat(maxPts) : k == 0 ? 0.0f : toFloat(after[std::min(k, after.size()) - 1]));
            if (t < c.mysticSeconds) c.mana.push_back(toFloat(k == 0 ? unsealed : manaAfter[std::min(k, manaAfter.size()) - 1]));
            else c.mana.push_back(toFloat(realmFrame(t - c.mysticSeconds)));
        }
        return c;
    }
    c.realmSeconds = maxPts / drain;
    c.realmMana = realm.share;
    const double realmAttacks = c.realmSeconds * aps;
    c.consumedPerSecond = (mysticTaken + (realm.spentPerAttack + realm.takenPerAttack) * unsealed * realmAttacks) /
                          (c.mysticSeconds + c.realmSeconds);
    integral += maxPts / 2.0 * c.realmSeconds;
    c.averagePts = integral / (c.mysticSeconds + c.realmSeconds);
    const auto frames = static_cast<std::size_t>(std::ceil((c.mysticSeconds + c.realmSeconds) * 30.0));
    c.frames.reserve(frames);
    c.mana.reserve(frames);
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f) / 30.0;
        if (t < c.mysticSeconds) {
            const auto k = static_cast<std::size_t>(std::floor(t * aps + 1e-9));   // attacks landed by t
            c.frames.push_back(k == 0 ? 0.0f : toFloat(after[std::min(k, after.size()) - 1]));
            c.mana.push_back(toFloat(k == 0 ? unsealed : manaAfter[std::min(k, manaAfter.size()) - 1]));
        } else {
            c.frames.push_back(toFloat(std::max(0.0, maxPts - drain * (t - c.mysticSeconds))));
            c.mana.push_back(toFloat(realmFrame(t - c.mysticSeconds)));
        }
    }
    return c;
}

// Unsullied Blade at level 5 (owner, 2026-11-11, question 6): a stack for each Mercury Baptism cast (every 0.5 s in Realm,
// with Baptism of Purity), up to 4, each lasting 8 s; they stop coming when Realm ends but last out their time. The stacks
// multiply: (1.02)^n. Their time-average over the cycle (casts of the cycle before counted) is one additional Attack Speed.
// With Config "realm of mercury uptime" (the Dummy's Cold Start ramp) the gain scales with the uptime set.
void CalcContext::baptismSpeed(double mysticSeconds, double realmSeconds, double realmShare) {
    const Mod* line = nullptr;
    for (const Mod& m : db.mods())
        if (m.stat == "BaptismAttackSpeed" && db.applies(m, ctx)) line = &m;
    if (!line || base("BaptismPts") <= 0.0) return;
    const double lasts = std::stod(line->group.substr(0, line->group.find('|')));
    const double most = std::stod(line->group.substr(line->group.find('|') + 1));
    const double each = 1.0 + line->value / 100.0;
    double average = std::pow(each, most);
    const double cycle = mysticSeconds + realmSeconds;
    if (realmSeconds < 1e9 && cycle > 0.0) {
        std::vector<double> casts;   // this cycle's and the one before's, from this cycle's start
        for (double from : {-cycle, 0.0})
            for (double t = from + mysticSeconds + 0.5; t <= from + cycle + 1e-9; t += 0.5) casts.push_back(t);
        constexpr int kSteps = 600;
        double sum = 0.0;
        for (int i = 0; i < kSteps; ++i) {
            const double t = cycle * (i + 0.5) / kSteps;
            const auto stacks = static_cast<double>(std::ranges::count_if(casts, [&](double c) { return c <= t && t < c + lasts; }));
            sum += std::pow(each, std::min(most, stacks));
        }
        average = sum / kSteps;
    }
    if (const auto set = cfg.var("realm of mercury uptime"); set && realmShare > 0.0)
        average = 1.0 + (average - 1.0) * std::min(1.0, std::clamp(*set / 100.0, 0.0, 1.0) / realmShare);
    db.add(builtin("AttackSpeed", ModType::Additional, (average - 1.0) * 100.0, line->source));
    r.breakdown.add("Realm of Mercury", std::format("Mercury Baptism's Attack Speed stacks: x{:.4f} on average", average));
}

void CalcContext::mysticMercury() {
    // A skill only a trigger casts (an Activation Medium) fills no Mercury Pts but is affected by Realm (owner, 2026-11-26):
    // with Full DPS it takes the uptime and Pts of the skills you use (calculateFullDps), on its own none.
    r.realmByTrigger = build.config.var("triggered casts per second").has_value();
    const double aps = r.realmByTrigger ? 0.0 : cfg.varOr("casts per second", 1.0);
    double maxPts = cfg.varOr("max mercury pts", kDefaultMaxMercuryPts);
    if (!cfg.var("max mercury pts"))
        for (const Mod& m : db.mods()) {
            if (m.stat != "MaxMercuryPtsPerMana" || !db.applies(m, ctx)) continue;
            const double step = std::stod(m.group.substr(0, m.group.find('|')));
            const double cap = std::stod(m.group.substr(m.group.find('|') + 1));
            const double unsealed = cfg.varOr("max mana", r.defences.maxMana) * std::max(0.0, 100.0 - r.defences.sealedManaPercent) / 100.0;
            maxPts *= 1.0 + std::min(cap, m.value * std::floor(unsealed / step + 1e-9)) / 100.0;
        }
    const MercuryCycle cycle = mercuryCycle(maxPts, aps);
    const double mysticSeconds = cycle.mysticSeconds, realmSeconds = cycle.realmSeconds;
    const double drain = realmSeconds > 0.0 && realmSeconds < 1e9 ? maxPts / realmSeconds : 0.0;
    double realmShare = mysticSeconds + realmSeconds > 0.0 ? realmSeconds / (mysticSeconds + realmSeconds) : 0.0;
    // Cold Start (owner, 2026-11-11, question 7): Realm comes only after the first Mystic fill, so its uptime ramps from 0 to
    // its share over that fill.
    if (!cfg.var("realm of mercury uptime") && realmShare > 0.0 && mysticSeconds > 0.0)
        r.coldRamps.push_back({"realm of mercury uptime", "Realm of Mercury", realmShare * 100.0, 100.0, realmShare * 100.0 / mysticSeconds, 5.0});
    const double computedShare = realmShare;
    // The Dummy steps the Pts along the cycle when a line reads them and the Config does not set them.
    const bool ptsSet = cfg.var("mercury pts").has_value();
    const bool readsPts = std::ranges::any_of(db.mods(), [](const Mod& m) { return m.per && m.per->var == "mercury pts"; });
    cfg.vars.try_emplace("mercury pts", cycle.averagePts);
    r.mercuryPtsHeld = *cfg.var("mercury pts");
    r.mercuryPtsMax = maxPts;
    if (!ptsSet && readsPts) r.mercuryCycle = cycle.frames;
    // The Mana cycle (owner, 2026-12-04): Mana consumed recently counts Mystic Mercury's Mana and, with Utmost Devotion,
    // the skills' costs and "Consumes X% of current Mana" (skillCosts reads it); the Dummy shows current Mana from it.
    if (aps > 0.0) {
        rosaManaPerSecond = cycle.consumedPerSecond;
        r.manaCycle = cycle.mana;
        r.manaCycleRepeats = cycle.manaRepeats;
        r.manaCycleMysticFrames = static_cast<std::size_t>(std::ceil(cycle.mysticSeconds * 30.0));
        r.manaCycleTail = cycle.manaTail;
    }
    if (const auto set = cfg.var("realm of mercury uptime")) realmShare = std::clamp(*set / 100.0, 0.0, 1.0);
    r.realmUptime = realmShare;
    baptismSpeed(mysticSeconds, realmSeconds, computedShare);
    // Mystic Mercury's effects: full while it is up, the retained share inside Realm.
    const double mystic = (1.0 - realmShare) + realmShare * base("MysticRetain") / 100.0;
    cfg.vars["realm of mercury uptime"] = realmShare * 100.0;
    Mod realmScale = builtin("RealmOfMercuryEffect", ModType::Increased, (realmShare - 1.0) * 100.0, "Realm of Mercury uptime");
    db.add(realmScale);
    db.add(builtin("MysticMercuryEffect", ModType::Increased, (mystic - 1.0) * 100.0, "Mystic Mercury uptime"));
    // "While Mystic Mercury is active" lines: in full while it exists, inside Realm too with Born to Cleanse (owner, 2026-11-22).
    const double active = (1.0 - realmShare) + (base("MysticRetain") > 0.0 ? realmShare : 0.0);
    db.add(builtin("MysticMercuryActive", ModType::Increased, (active - 1.0) * 100.0, "Mystic Mercury uptime"));
    // Never out of Realm (worked out or set in the Config): Mana stays full.
    const double unsealedSteps = 10.0 * (realmShare >= 1.0 ? 1.0 : cycle.realmMana);
    Mod speed = builtin("AttackSpeed", ModType::Additional, 2.0 * unsealedSteps, "Realm of Mercury");
    speed.effectStat = "RealmOfMercuryEffect";
    db.add(speed);
    Mod elemental = builtin("Damage", ModType::Additional, 2.0 * unsealedSteps, "Realm of Mercury");
    elemental.damageTypes = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
    elemental.effectStat = "RealmOfMercuryEffect";
    db.add(elemental);
    r.breakdown.add("Realm of Mercury",
                    std::format("{:.2f} s to fill {:g} Pts at {:.2f} attacks/s, {:.2f} s draining {:.3g} Pts/s: Realm up {:.0f}% of "
                                "the time; Mystic Mercury at {:.0f}% effect; {:.1f}% of Unsealed Max Mana held in Realm; {:.1f} Pts on average",
                                mysticSeconds, maxPts, aps, std::min(realmSeconds, 1e6), drain, realmShare * 100.0, mystic * 100.0,
                                unsealedSteps * 10.0, cycle.averagePts));
    if (aps > 0.0)
        r.breakdown.add("Realm of Mercury", std::format("{:.4g} Mana consumed a second over the cycle (Mystic Mercury{})",
                                                        cycle.consumedPerSecond,
                                                        std::ranges::any_of(db.mods(), [&](const Mod& m) {
                                                            return m.stat == "MercuryPtsFromMana" && db.applies(m, ctx);
                                                        })
                                                            ? ", the skills' costs and % of current Mana: Utmost Devotion"
                                                            : " only"));
    // Mercury Baptism inflicts the Infiltration of the highest recorded type while Realm is up; Infiltration lasts 6 s
    // (owner, 2026-11-01), so it is on for Realm's share plus 6 s of each cycle. Under Law of Trinity each hit is a
    // random Elemental type, so the recorded type swaps hit to hit and all three Infiltrations stay on (owner,
    // 2026-11-01). Otherwise the Elemental type the skill deals most of (baptismInfiltrationType).
    if (flagSet("BaptismInfiltration") && realmShare > 0.0) {
        const double cycleSeconds = mysticSeconds + std::min(realmSeconds, 1e6);
        const double up = cycleSeconds > 0.0 ? std::min(1.0, realmShare + 6.0 / cycleSeconds) : realmShare;
        std::vector<DamageType> types;
        if (trinity > 0.0) types = {DamageType::Fire, DamageType::Cold, DamageType::Lightning};
        else types = {baptismInfiltrationType()};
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
