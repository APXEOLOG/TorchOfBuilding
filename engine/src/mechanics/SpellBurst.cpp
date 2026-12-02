// Spell Burst: its cap, charge timing, wave bursts and the casts it adds.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// The other skills' uses a second (owner, 2026-11-03): the casts of the skills ticked for Full DPS, each worked out
// as the main skill. ASSUMED: a skill is used once per cast. Only builds with "chance to gain Spell Burst Charge when
// using a skill" have them (BuildState::otherSkillUses).
double CalcContext::otherUses() {
    if (!otherUsesCache) {
        otherUsesCache = 0.0;
        for (const auto& other : build.otherSkillUses) {
            const SkillDpsResult o = calculateMainSkillDps(*other);
            *otherUsesCache += o.castsPerSecond;
            r.breakdown.add("Spell Burst", std::format("{} used {:.3g} times a second (Full DPS)", other->main.name, o.castsPerSecond));
        }
    }
    return *otherUsesCache;
}

// "Halves Spell Burst Upper Limit" (ASSUMED: an odd Max Spell Burst rounds down).
void CalcContext::halveSpellBurst() {
    if (flagSet("HalveMaxSpellBurst"))
        if (const double most = std::floor(base("MaxSpellBurst")); most > 0.0)
            db.add(builtin("MaxSpellBurst", ModType::Base, std::floor(most / 2.0) - base("MaxSpellBurst"), "Halves Spell Burst Upper Limit"));
}

// An eruption (a wave) that finds Spell Burst full spends it for "+100% additional Hit Damage for these Fire Bombs
// for each stack consumed" (owner, 2026-11-03): every hit of the part the card names in that wave (all its Comets,
// the Fire Bombs, the Torrents, the Thunderstrike; "Area Damage": all of it). Spell Burst never casts the Terra
// skill (owner), so only the waves spend it. It fills in 2 s at base Charge Speed, plus "chance to gain Spell Burst
// Charge when using a skill" on every skill use (owner, 2026-11-03): the Terra skill's recasts and the casts of the
// other skills ticked for Full DPS (such as a fast Path of Flames). Fills a second / waves a second take Max
// Spell Burst x the bonus. Averaged over the waves, a multiplier on that part (waveBurstPart, "" = all).
void CalcContext::waveBursts() {
    for (const Mod& m : db.mods()) {
        if (m.stat != "WaveSpellBurst" || m.value <= 0.0 || r.castsPerSecond <= 0.0 || !db.applies(m, ctx)) continue;
        const double stacks = std::floor(base("MaxSpellBurst"));
        const double recharge = kSpellBurstRechargeSeconds / ((1.0 + db.sum(ModType::Increased, {"SpellBurstChargeSpeed"}, ctx) / 100.0) *
                                                              db.more({"SpellBurstChargeSpeed"}, ctx));
        const double uses = terraCastRate + otherUses();
        const double fills = stacks >= 1.0 ? (stacks / recharge + base("SpellBurstChargeOnCast") * uses) / stacks : 0.0;
        const double share = std::min(1.0, fills / r.castsPerSecond);
        waveBurst = 1.0 + share * m.value * stacks / 100.0;
        waveBurstPart = m.group;
        r.breakdown.add("Spell Burst", std::format("Eruptions spend full Spell Burst: {:.0f}% of {:.3g} a second, +{:g}% "
                                                   "additional Hit Damage for {} ({:g} stacks)", share * 100.0, r.castsPerSecond,
                                                   m.value * stacks, m.group.empty() ? "all its hits" : m.group, stacks));
    }
}

double CalcContext::waveBurstFor(std::string part) {
    std::ranges::transform(part, part.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return waveBurstPart.empty() || part == waveBurstPart ? waveBurst : 1.0;
}

// --- Spell Burst timing ----------------------------------------------------------------------------
// tlidb: when fully charged, the next cast consumes every stack and casts the spell that many times.
// Owner (confirmed): a full recharge is 2 s at base speed whatever Max Spell Burst is; burst casts are
// instant; charging starts again after the burst, so a cast rate faster than the recharge waits for
// the next cast after it. The activating cast is one of the burst casts: 3 Spell Burst stacks cast the skill
// exactly 3 times (owner's Chain Lightning test). Tangled, channelled, summon and sentry skills cannot burst.
// tlidb's Chinese manual: skills with a cooldown, triggered skills (cast by an Activation Medium here) and Combo
// skills cannot activate it either, unless a line lets them ("The supported skill can activate Spell Burst").
// Canvas supports can lift it too: Serpent Beam: Torrent (Noble)'s "The Combo Finisher of the supported skill can
// burst" (owner, 2026-10-30). Only the Finisher bursts there, which is not modelled; that line stays unsupported.
// Worked out before the hit, for lines that count charges consumed.
void CalcContext::spellBurst() {
    const TagMask noBurst = bit(SkillTag::Channeled) | bit(SkillTag::Summon) |
                            (flagSet("SentrySpellBurst") ? TagMask{0} : bit(SkillTag::Sentry));   // "Sentries can activate Spell Burst"
    // Activation Medium: Burst Activation is the exception for triggered skills (owner, 2026-10-30; Activation Medium:
    // Spell Burst only triggers a skill when Spell Burst activates). Burst Activation's own rate (a trigger each time Spell Burst is full) is not modelled: the
    // skill keeps its cast rate.
    // Spell Burst never casts a Terra skill (owner, 2026-11-03); their eruptions can spend it instead (Terra canvas
    // supports, above).
    // A cooldown set by a support (Freezing Point's 2 s) blocks it as a card's does (ASSUMED).
    const bool burstBlocked = ((s.cardCooldown > 0.0 || base("SkillCooldownSet") > 0.0 || (s.autoCast && !s.triggerCanBurst) ||
                                (s.tags & bit(SkillTag::Combo))) &&
                               !flagSet("CanActivateSpellBurst")) ||
                              (s.tags & bit(SkillTag::Terra));
    bursts = (s.tags & bit(SkillTag::Spell)) && !(s.tags & noBurst) && !tangled && !burstBlocked &&
             base("MaxSpellBurst") >= 1.0 && r.castsPerSecond > 0.0;
}

// The recharge and the casts a second, with `extraMore` on Spell Burst Charge Speed (Hyper-Resonance while it is
// being worked out).
TOB_NOINLINE std::pair<double, double> CalcContext::burstTiming(double extraMore) {
    // Play Safe: a share of the Cast Speed bonuses (increased) and additional bonuses also count for the charge
    // speed, as their own entries in those buckets. Only the character's Cast Speed: Quick Decision (Cast Speed for
    // the supported skill) did not speed up the charge with Play Safe (owner's in-game test, 2026-10-30).
    const double castShare = base("CastSpeedToBurstCharge") / 100.0;
    double characterCastInc = 0.0;
    for (const auto& c : db.contributions(ModType::Increased, {"CastSpeed", "Speed"}, ctx))
        if (characterOnly(*c.mod)) characterCastInc += c.value;
    // Insatiable Greed: a share of the character's increased Attack Speed bonuses too (as Play Safe's, the character's
    // own: ASSUMED for Attack Speed).
    const double attackShare = base("AttackSpeedToBurstCharge") / 100.0;
    double characterAttackInc = 0.0;
    if (attackShare > 0.0)
        for (const auto& c : db.contributions(ModType::Increased, {"AttackSpeed", "Speed"}, ctx))
            if (characterOnly(*c.mod)) characterAttackInc += c.value;
    const double chargeInc = db.sum(ModType::Increased, {"SpellBurstChargeSpeed"}, ctx) + attackShare * characterAttackInc;
    const double chargeMore = db.more({"SpellBurstChargeSpeed"}, ctx) * extraMore;
    const double castMore = 1.0 + castShare * (db.more({"CastSpeed", "Speed"}, ctx, characterOnly) - 1.0);
    double recharge = kSpellBurstRechargeSeconds /
                      ((1.0 + (chargeInc + castShare * characterCastInc) / 100.0) * chargeMore * castMore);
    if (extraMore == 1.0)
        r.breakdown.add("Spell Burst", std::format("Charge Speed: +{:.4g}% increased (+{:.4g}% of it from Cast Speed, +{:.4g}% from Attack "
                                                   "Speed), x{:.4g} additional, x{:.4g} from additional Cast Speed: a full charge in {:.3f} s",
                                                   chargeInc + castShare * characterCastInc, castShare * characterCastInc,
                                                   attackShare * characterAttackInc, chargeMore, castMore, recharge));
    double casts = r.castsPerSecond;
    // "+50% chance to immediately gain 1 stack(s) of Spell Burst Charge when using a skill" adds charge on top of
    // the recharge (owner, 2026-10-30). ASSUMED: every cast rolls it, and charge comes in evenly: the stacks fill
    // at max / recharge + chance x stacks x casts a second.
    const double perCast = base("SpellBurstChargeOnCast");
    if (s.triggerCanBurst) {
        // Activation Medium: Burst Activation (owner, 2026-10-30): the skill is only cast when Spell Burst is full,
        // and that cast bursts, so it casts Max Spell Burst times per recharge and Cast Speed does not count.
        // ASSUMED: the triggered cast is one of the burst casts (as by hand), the attempt always bursts on a dummy,
        // and charge on cast rolls once per trigger: N charges a trigger = N / recharge + chance x stacks x triggers.
        // When that alone would refill it, the rate is unknown and the plain recharge stands.
        const double burstSize = r.spellBurstCasts;
        const double triggers = perCast < burstSize ? (burstSize / recharge) / (burstSize - perCast) : 1.0 / recharge;
        recharge = 1.0 / triggers;
        casts = triggers;
    } else if (perCast > 0.0) {
        // The other Full DPS skills' casts roll it too (owner, 2026-11-03).
        const double uses = r.castsPerSecond + otherUses();
        recharge = r.spellBurstCasts / (r.spellBurstCasts / recharge + perCast * uses);
    }
    return std::pair{recharge, casts};
}

void CalcContext::spellBurstTiming() {
    r.spellBurstCasts = std::floor(base("MaxSpellBurst"));
    if (flagSet("IngenuityOverload")) {
        const auto [hyper, hyperGroup] = groupOf("HyperResonance");
        const double hyperSeconds = std::atof(hyperGroup.c_str());
        double uptime = 0.0;
        EscapistRates e;
        for (int i = 0; i < 20; ++i) {
            const auto [recharge, casts] = burstTiming(1.0 + hyper / 100.0 * uptime);
            e = escapistRates(burstsFor(recharge, casts), casts, e.overloads);
            uptime = std::min(1.0, hyperSeconds * e.overloads);
        }
        overloadsPerSecond = e.overloads;
        r.breakdown.add("Escapist", std::format("Whimsy Essence {:.1f} a second, Whimsy Explosions {:.3f} a second ({:.3f} from Flash "
                                                "of Brilliance), Ingenuity Essence {:.1f} a second: an Ingenuity Overload every {:.2f} s",
                                                e.whimsyEssence, e.explosions, e.flash, e.ingenuity,
                                                e.overloads > 0.0 ? 1.0 / e.overloads : 0.0));
        if (hyper > 0.0 && uptime > 0.0) {
            // Its average over the fight: the extra speed x the share of the time it is up.
            db.add(builtin("SpellBurstChargeSpeed", ModType::Additional, hyper * uptime, "Hyper-Resonance Hypothesis"));
            r.breakdown.add("Escapist", std::format("Hyper-Resonance Hypothesis: +{:g}% additional Spell Burst Charge Speed, up "
                                                    "{:.0f}% of the time", hyper, uptime * 100.0));
        }
    }
    const auto [recharge, casts] = burstTiming(1.0);
    burstRecharge = recharge;
    r.castsPerSecond = casts;
    castsPerBurst = std::max(1.0, std::ceil(burstRecharge * r.castsPerSecond - 1e-9));
    r.spellBurstsPerSecond = r.castsPerSecond / castsPerBurst;
}

// Squidnova (Squiddle; owner, 2026-11-11): consuming Spell Burst with at least N Max Spell Burst grants it, a 10 s buff
// of +16% additional Hit Damage for skills cast by Spell Burst. Its "when having Squidnova" lines (+1 Max Spell Burst)
// follow the Config switch "squidnova", on by itself when the build bursts with enough Max Spell Burst (before
// Squidnova's own +1).
void CalcContext::squidnovaSource() {
    const double need = base("SquidnovaSource");
    if (need <= 0.0) return;
    const bool off = cfg.flags.contains("squidnova") && !cfg.flag("squidnova");
    if (!off && std::floor(base("MaxSpellBurst")) >= need) cfg.flags["squidnova"] = true;
}

// Its buff, up while a burst comes at least every 10 s (ASSUMED: each burst refreshes it); "Squidnova Effect" scales the
// 16% (ASSUMED: as Increased).
void CalcContext::squidnovaBuff() {
    if (base("SquidnovaSource") <= 0.0 || !cfg.flag("squidnova")) return;
    constexpr double kSquidnovaSeconds = 10.0, kSquidnovaDamage = 16.0;
    const double uptime = std::min(1.0, kSquidnovaSeconds * r.spellBurstsPerSecond);
    const double value = kSquidnovaDamage * (1.0 + db.sum(ModType::Increased, {"SquidnovaEffect"}, ctx) / 100.0);
    Mod buff = builtin("HitDamage", ModType::Additional, value * uptime, "Squidnova");
    buff.conditions.push_back({"cast by spell burst"});
    db.add(std::move(buff));
    r.breakdown.add("Spell Burst", std::format("Squidnova: +{:.3g}% additional Hit Damage for skills cast by Spell Burst, up {:.0f}% of the "
                                               "time", value, uptime * 100.0));
}

// "When activating Spell Burst, +40% Spell Critical Strike Rating for every 1 Spell Burst Charge stack consumed.
// Lasts 10s. Stacks up to 10 times": one stack per charge consumed (owner, 2026-10-30). ASSUMED: each stack lasts
// its own 10 s, so the stacks held are the charges consumed in that time, up to the cap.
void CalcContext::burstCritRating() {
    for (const Mod& m : db.mods())
        if (m.per && m.per->var.starts_with("spell burst charges consumed in "))
            cfg.vars[m.per->var] = r.spellBurstsPerSecond * r.spellBurstCasts *
                                   std::atof(m.per->var.substr(std::string("spell burst charges consumed in ").size()).c_str());
}

void CalcContext::burstCasts() {
    Config burstCfg = cfg;
    burstCfg.flags["cast by spell burst"] = true;
    EvalContext burstCtx = hitCtx;
    burstCtx.config = &burstCfg;
    // A burst cast's own damage lines, and its own roll ("Damage becomes Lucky" when enough charges are consumed).
    const double burstScale = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, burstCtx) / 100.0) /
                              (1.0 + inc / 100.0) * db.more({"Damage", "HitDamage"}, burstCtx) /
                              db.more({"Damage", "HitDamage"}, hitCtx) *
                              (baseAverage(hitCtx) > 0.0 ? baseAverage(burstCtx) / baseAverage(hitCtx) : 1.0);
    const double normalCasts = r.castsPerSecond - r.spellBurstsPerSecond;
    castsLanding = normalCasts + r.spellBurstsPerSecond * r.spellBurstCasts;
    castDamage = normalCasts + r.spellBurstsPerSecond * r.spellBurstCasts * burstScale;
    if (r.spellBurstsPerSecond > 0.0 && r.spellBurstCasts >= 1.0) {
        r.castsPerBurst = castsPerBurst;
        r.spellBurstScale = burstScale;
    }
    r.breakdown.add("Spell Burst", std::format("{:.3f} s recharge, every {:.0f} casts: {:.3f} bursts/s x {:.0f} casts, "
                                               "burst hits x{:.3f}",
                                               burstRecharge, castsPerBurst, r.spellBurstsPerSecond, r.spellBurstCasts,
                                               burstScale));
    // Ingenuity Overload (Escapist, owner 2026-11-07): one extra Spell Burst at 3x Max Spell Burst each.
    if (overloadsPerSecond > 0.0) {
        const double overloadCasts = overloadsPerSecond * kOverloadBurstMultiple * r.spellBurstCasts;
        castsLanding += overloadCasts;
        castDamage += overloadCasts * burstScale;
        if (r.castsPerSecond > 0.0) r.spellBurstExtraPerCast = overloadCasts * burstScale / r.castsPerSecond;
        r.breakdown.add("Escapist", std::format("Ingenuity Overload: {:.3f} a second x {:g} casts by Spell Burst", overloadsPerSecond,
                                                kOverloadBurstMultiple * r.spellBurstCasts));
    }
}

} // namespace tob::calc
