// Vendetta's Sting: its timing, and the blend of your casts with the ones it triggers (calculateUncapped,
// a pass over the whole calculation).
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Vendetta's Sting (owner, 2026-11-08; docs/review/vendetta-questions.md 1-5): Vendetta (Attack, Melee, Area; "Cast
// Speed 1") is cast whenever its cooldown is up, with Cooldown Recovery Speed; a cast takes 1 s / its Attack Speed
// bonus. calculateUncapped blends the casts it triggers with your own. ASSUMED: its cooldown runs from the cast, so
// it is cast every max(cooldown, cast time).
// Incisive (tlidb hover: "up to +20% additional Attack Damage at 2 m. Lasts for 3s"), gained after each Vendetta: on
// every attack, scaled by Incisive Effect; the player stands within 2 m (owner); up min(1, duration / that gap), the
// duration with Skill Effect Duration (owner). Config "incisive uptime" (0-1) sets it.
void CalcContext::vendettaSting() {
    constexpr double kVendettaCastsPerSecond = 1.0, kIncisiveDamage = 20.0, kIncisiveSeconds = 3.0;
    const EvalContext vendetta{bit(SkillTag::Attack) | bit(SkillTag::Melee) | bit(SkillTag::Area), 0, &cfg, "Vendetta", &resolver};
    const double speed = (1.0 + db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, vendetta) / 100.0) *
                         db.more({"AttackSpeed", "Speed"}, vendetta);
    r.vendettaCastTime = 1.0 / std::max(0.01, kVendettaCastsPerSecond * speed);
    // Vendetta's own crit chance (Feline Fury reads it, not the main skill's; owner): an attack's, from the main hand's
    // rating with your crit bonuses, uncapped (the sheet's "100% (107%)").
    {
        Config hand = cfg;
        hand.flags["main hand"] = true;
        EvalContext vctx = vendetta;
        vctx.config = &hand;
        const double weaponRating = build.weapons.empty() ? 0.0 : build.weapons.front().critRating;
        r.vendettaCrit = std::max(0.0, (weaponRating + db.sum(ModType::Base, {"CritRating"}, vctx)) *
                                           (1.0 + db.sum(ModType::Increased, {"CritRating"}, vctx) / 100.0) *
                                           db.more({"CritRating"}, vctx) * constants::kCritChancePerRating);
        if (flagSet("GuaranteedCrit")) r.vendettaCrit = std::max(r.vendettaCrit, 1.0);
        if (flagSet("CannotCrit")) r.vendettaCrit = 0.0;
        const double effective = std::min(r.vendettaCrit, constants::kMaxCritChance) * 100.0;
        const double excess = std::max(0.0, r.vendettaCrit - constants::kMaxCritChance) * 100.0;
        // "For every 2% Effective Critical Strike Chance, 1% chance to trigger 1 additional time"; "For every 0.6% Excess
        // Critical Strike Chance, 1% chance to +100% additional Attack Damage": % steps count fractions (CLAUDE.md).
        for (const Mod& m : db.mods()) {
            if (!db.applies(m, ctx) || m.value <= 0.0) continue;
            if (m.stat == "VendettaExtraTrigger") r.vendettaTriggers += std::min(1.0, effective / m.value / 100.0);
            if (m.stat == "VendettaExcessDamage" && !m.group.empty())
                r.vendettaExcessFactor *= 1.0 + std::min(1.0, excess / m.value / 100.0) * std::stod(m.group) / 100.0;
        }
    }
    // Leisurely Stroll: no cooldown with Hasten. Swift Stalk: Endless Vendetta's burst of casts, cast k at (1 + (start +
    // step x k) / 100) times the speed, then its cooldown (owner: it starts after the last cast); its Vendettas come
    // every (burst + cooldown) / casts on average.
    const bool endless = build.vendetta.endlessRepeats > 0;
    double cooldown = (endless ? build.vendetta.endlessCooldown : build.vendetta.cooldown) / std::max(0.01, characterRecovery);
    if (flagSet("VendettaNoCooldown")) cooldown = 0.0;
    if (endless) {
        double burst = 0.0;
        for (int k = 0; k < build.vendetta.endlessRepeats; ++k)
            burst += r.vendettaCastTime / std::max(0.05, 1.0 + (build.vendetta.endlessStart + build.vendetta.endlessStep * k) / 100.0);
        r.endlessBurst = burst;
        r.endlessCasts = build.vendetta.endlessRepeats;
        r.vendettaInterval = (burst + cooldown) / build.vendetta.endlessRepeats;
        r.vendettaCastTime = burst / build.vendetta.endlessRepeats;
    } else {
        r.vendettaInterval = std::max(cooldown, r.vendettaCastTime);
    }
    r.vendettaPhantoms = base("VendettaPhantom");
    r.vendettaPhantomFactor = db.more({"PhantomDamage"}, ctx);
    if (flagSet("IncisiveSource")) {
        const double lasts = characterDuration(kIncisiveSeconds) *
                             (1.0 + db.sum(ModType::Increased, {"IncisiveDuration"}, character) / 100.0) *
                             db.more({"IncisiveDuration"}, character);
        // Endless Vendetta: up through the burst, and for its duration into the cooldown after the last cast.
        const double cycle = r.vendettaInterval * std::max(1, r.endlessCasts);
        const double up = r.endlessCasts > 0 ? (r.endlessBurst + std::min(lasts, cycle - r.endlessBurst)) / cycle : lasts / r.vendettaInterval;
        if (!cfg.var("incisive uptime")) cfg.vars["incisive uptime"] = std::min(1.0, up);
        Mod m = builtin("Damage", ModType::Additional, kIncisiveDamage, "Incisive");
        m.requiredTags = bit(SkillTag::Attack);
        m.effectStat = "IncisiveEffect";
        m.per = PerStat{.var = "incisive uptime", .per = 1.0, .exact = true};
        db.add(m);
        r.breakdown.add("Buffs", std::format("Incisive: lasts {:.2f} s from each Vendetta, cast every {:.2f} s: up {:.0f}% of the time",
                                             lasts, r.vendettaInterval, *cfg.var("incisive uptime") * 100.0));
    }
}

// Vendetta's Sting (owner, 2026-11-08; vendetta-questions.md 1-2): Vendetta, cast every I s and taking t s, triggers the
// main skill once each time; those casts are triggered skills ("skill triggered", "triggered by vendetta": its +30% and
// the trait's bonuses). Your own casts fill the rest of the time, 1 - t / I. Only a non-Channeled, non-Mobility Main
// Melee Attack skill can be triggered (tlidb).
SkillDpsResult calculateUncapped(const BuildState& build) {
    constexpr TagMask kNotVendetta = bit(SkillTag::Channeled) | bit(SkillTag::Mobility);
    const TagMask tags = build.main.tags;
    if (build.vendetta.cooldown <= 0.0 || !(tags & bit(SkillTag::Attack)) || !(tags & bit(SkillTag::Melee)) || (tags & kNotVendetta))
        return calculateMagazine(build);
    BuildState own = build, triggered = build;
    own.config.flags["triggered by vendetta"] = false;
    triggered.config.flags["triggered by vendetta"] = true;
    triggered.config.flags["skill triggered"] = true;
    const SkillDpsResult mine = calculateMagazine(own), theirs = calculateMagazine(triggered);
    const double interval = mine.vendettaInterval, cast = mine.vendettaCastTime;
    if (interval <= 0.0 || theirs.castsPerSecond <= 0.0) return mine;
    const double ownShare = std::max(0.0, 1.0 - cast / interval);
    // Feline Fury (owner, 2026-11-08): extra triggered casts get Vendetta's bonuses too; excess crit's damage on average.
    const double vendettas = mine.vendettaTriggers / interval;
    // Vengeful Night Wraith (owner, 2026-11-08): the Phantom's Vendettas trigger your main skill too, x its Phantom Damage.
    // ASSUMED: Feline Fury's extra trigger and excess crit reach them as they do yours.
    const double phantoms = vendettas * mine.vendettaPhantoms;
    std::vector<MixPart> parts{{ownShare, 1.0, &mine}, {vendettas / theirs.castsPerSecond, mine.vendettaExcessFactor, &theirs}};
    if (phantoms > 0.0) parts.push_back({phantoms / theirs.castsPerSecond, mine.vendettaExcessFactor * mine.vendettaPhantomFactor, &theirs});
    SkillDpsResult out = mixResults(parts);
    out.breakdown.add("Speed", std::format("Vendetta: cast every {:.2f} s, taking {:.3f} s, triggers the main skill {:.3g} times a second "
                                           "({:.2f} a Vendetta, x{:.3f} damage from excess crit); your own casts {:.3g} a second ({:.1f}% of the time)",
                                           interval, cast, vendettas, mine.vendettaTriggers, mine.vendettaExcessFactor,
                                           mine.castsPerSecond * ownShare, ownShare * 100.0));
    return out;
}

} // namespace tob::calc
