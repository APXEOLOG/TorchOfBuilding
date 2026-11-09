// Escapist: bombs (Blast Nova), Whimsy, Ingenuity and Overload, the Contingency machines.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// --- Escapist's bombs (Blast Nova; owner, 2026-11-07; docs/review/escapist-questions.md) ------------------------
// A non-channeled, non-Sentry Main Attack Projectile skill throws bombs instead; each bomb is one use of the skill,
// its own projectiles fired on detonation. Throws replace the skill's attack rate: 1 a second (the card), raised by
// all of the Attack Speed bonuses and additional bonuses (100%), and by additional Bomb Throwing Speed; 2 bombs a
// throw, plus Blast Barrage's chance of 2 more. "Throws bombs" holds the bomb lines (damage, Paralysis and Slow).
void CalcContext::escapistBombs() {
    const EvalContext bombCtx{s.tags, 0, &cfg, s.name, nullptr};
    throwsBombs = db.sum(ModType::Base, {"BombsPerThrow"}, bombCtx) > 0.0 && (s.tags & bit(SkillTag::Attack)) &&
                  (s.tags & bit(SkillTag::Projectile)) && !(s.tags & (bit(SkillTag::Channeled) | bit(SkillTag::Sentry)));
    if (throwsBombs) cfg.flags.try_emplace("throws bombs", true);
    // Bing's Big Bang Pack (owner, 2026-11-07): each bomb (not a Spare one) rolls once, at the line's share of its
    // Critical Strike Chance, for Spare Bombs: more uses of the skill at the line's additional damage, with the bomb
    // lines; they count as bombs thrown recently but not toward Phantom Delivery's limit. {Spare Bombs per bomb, their
    // damage factor}. The attack's crit chance is taken from a first pass (bombCritChance).
}

double CalcContext::bombThrowsPerSecond(const EvalContext& c) {
    const double share = db.sum(ModType::Base, {"AttackSpeedToBombSpeed"}, c) / 100.0;
    const double rate = db.sum(ModType::Base, {"BombThrowRate"}, c) *
                        (1.0 + share * db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, c) / 100.0) *
                        (1.0 + share * (db.more({"AttackSpeed", "Speed"}, c) - 1.0)) * db.more({"BombThrowSpeed"}, c);
    return std::min(kMaxActionsPerSecond, rate);
}

double CalcContext::bombsPerThrow(const EvalContext& c) {
    double extra = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "BombQuantityChance" && db.applies(m, c))
            extra += std::min(1.0, db.effectiveValue(m, c) / 100.0) * std::atof(m.group.c_str());
    return db.sum(ModType::Base, {"BombsPerThrow"}, c) + extra;
}

std::pair<double, double> CalcContext::spareBombs(const EvalContext& c) {
    double perBomb = 0.0, damage = 1.0;
    for (const Mod& m : db.mods()) {
        if (m.stat != "SpareBombs" || !db.applies(m, c)) continue;
        const auto bar = m.group.find('|');
        const double share = std::atof(m.group.substr(0, bar).c_str()) / 100.0;
        perBomb += db.effectiveValue(m, c) * std::min(1.0, share * bombCritChance);
        if (bar != std::string::npos) damage = 1.0 + std::atof(m.group.substr(bar + 1).c_str()) / 100.0;
    }
    return std::pair{perBomb, damage};
}

// Whimsy Signal (Escapist, owner 2026-11-07): its own multiplier on Spell damage, up all the time on the dummy (a
// Whimsy Explosion is ready as often as the Signal lasts). tlidb hover: +20% additional Spell Damage taken; Trouble
// Maker's "enhanced to" value replaces it.
void CalcContext::whimsySignal() {
    if (flagSet("WhimsySignalSource")) {
        const Mod* enhanced = db.findOverride("WhimsySignalBase", ctx);
        Mod m = builtin("DamageTaken", ModType::Additional, enhanced ? enhanced->value : kWhimsySignalBase,
                        enhanced ? "Whimsy Signal (" + enhanced->source + ")" : std::string("Whimsy Signal"));
        m.requiredTags = bit(SkillTag::Spell);
        m.effectStat = "WhimsySignalEffect";
        db.add(m);
    }
}

// --- Escapist: Whimsy and Ingenuity (owner, 2026-11-07; docs/review/escapist-questions.md) ----------------------
// Whimsy Explosions a second: Whimsy Essence (20 a second x Whimsy Essence Recovery Speed, plus Inspiration
// Overflow's restores on activating Spell Burst, at most once per its interval) / 100, plus Flash of Brilliance's free
// ones. Each restores 25 Ingenuity Essence (x Ingenuity Essence restoration); each Ingenuity Overload takes 100 (Law
// of Ingenuity: a chance to keep it) and casts the Main Skill with 3x Max Spell Burst, on top of the normal bursts.
// Hyper-Resonance is up 10 s after each Overload, so it and the bursts are worked out together.
// ASSUMED: an Overload counts as activating Spell Burst for Inspiration Overflow, with its 3x charges; Flash of
// Brilliance rolls on casts by hand (not those by Spell Burst or the machines): after its interval, the next success
// comes in 1 / (chance x casts) seconds; Law of Ingenuity lowers the average cost (100 x (1 - chance)).
std::pair<double, std::string> CalcContext::groupOf(std::string_view stat) {
    double total = 0.0;
    std::string group;
    for (const Mod& m : db.mods())
        if (m.stat == stat && db.applies(m, ctx)) {
            total += db.effectiveValue(m, ctx);
            group = m.group;
        }
    return {total, group};
}

TOB_NOINLINE auto CalcContext::escapistRates(double burstsPerSecond, double casts, double overloads) -> EscapistRates {
    EscapistRates e;
    const double maxBursts = std::floor(base("MaxSpellBurst"));
    e.whimsyEssence = base("WhimsyEssenceRegen") * (1.0 + db.sum(ModType::Increased, {"WhimsyEssenceRecovery"}, ctx) / 100.0);
    const auto [onBurst, onGroup] = groupOf("WhimsyOnBurst");
    const auto [perCharges, perGroup] = groupOf("WhimsyPerBurstCharges");
    const double activations = burstsPerSecond + overloads;
    if ((onBurst > 0.0 || perCharges > 0.0) && activations > 0.0) {
        const double interval = std::atof(onGroup.c_str());
        const double step = std::max(1.0, std::atof(perGroup.c_str()));
        auto restore = [&](double charges) { return onBurst + perCharges * std::floor(charges / step); };
        const double perActivation = (burstsPerSecond * restore(maxBursts) + overloads * restore(kOverloadBurstMultiple * maxBursts)) / activations;
        e.whimsyEssence += perActivation * (interval > 0.0 ? std::min(activations, 1.0 / interval) : activations);
    }
    const auto [flashChance, flashGroup] = groupOf("FlashWhimsyChance");
    if (flashChance > 0.0 && casts > 0.0)
        e.flash = 1.0 / (std::atof(flashGroup.c_str()) + 1.0 / (std::min(1.0, flashChance / 100.0) * casts));
    e.explosions = e.whimsyEssence / kWhimsyExplosionCost + e.flash;
    e.ingenuity = e.explosions * kIngenuityPerExplosion * (1.0 + db.sum(ModType::Increased, {"IngenuityRestoration"}, ctx) / 100.0);
    const double keep = std::clamp(base("IngenuityKeepChance") / 100.0, 0.0, 0.99);
    e.overloads = e.ingenuity / (kIngenuityOverloadCost * (1.0 - keep));
    return e;
}

// Contingency Inspiration Delivery: its machines cast the Main Skill after each Overload for 5 s; their casts deal the
// Main Skill's damage and cannot activate Spell Burst (owner, 2026-11-07, with a clip). Each casts once per its
// Skill Interval, which the trait's level sets (0.9 s at level 1 to 0.4 s at 6; owner: it changes per level). The
// clip: all three together about every 0.96 s.
void CalcContext::contingencyMachines() {
    if (overloadsPerSecond > 0.0) {
        const auto [machines, machineGroup] = groupOf("ContingencyMachines");
        const double interval = std::atof(machineGroup.c_str());
        if (machines > 0.0 && interval > 0.0) {
            const double uptime = std::min(1.0, kContingencyMachineSeconds * overloadsPerSecond);
            machineCasts = machines / interval * uptime;
            r.breakdown.add("Escapist", std::format("Contingency Inspiration Machines: {:g} up {:.0f}% of the time, {:.3f} casts a second",
                                                    machines, uptime * 100.0, machineCasts));
        }
    }
}

// The Contingency Inspiration Machines' casts: plain casts of the Main Skill.
void CalcContext::machineHits() {
    castsLanding += machineCasts;
    castDamage += machineCasts;
}

} // namespace tob::calc
