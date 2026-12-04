// Projectiles: quantity, Shotgun, returning, forks.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Projectiles fired (owner, 2026-10-27): the card's base, +1 per +1 Projectile Quantity unless the card rules it
// out; Homing Frost Bolt adds a bolt per 2 Quantity (its card). Of those, the dummy takes them all only with a
// Shotgun Effect (the card's falloff, or a support's), later ones at (100 - falloff)% (confirmed); otherwise one.
// Config var "projectiles hitting the dummy" caps it (spread, angles).
void CalcContext::projectileCount() {
    double fired = s.projectiles.base;
    // Eruption skills: the hits of one eruption ("Each wave rains down 3 Comet(s)"). Fallen Star's Comets fall anywhere in
    // the Terra, so 1-3 land on the dummy (owner's clip); Config "projectiles hitting the dummy" lowers it.
    if (s.terra.eruptionHits > 0.0)
        fired = s.terra.eruptionHits;
    else if (s.projectiles.extraPer > 0)
        fired += std::min<double>(s.projectiles.extraCap, std::floor(base("ProjectileQuantity") / s.projectiles.extraPer));
    else if (s.projectiles.quantityApplies)
        fired += std::max(0.0, std::floor(base("ProjectileQuantity")));
    // Miraculous Gain's God of War's Blessing (owner, 2026-12-04): +2.5 Projectile Quantity while up, whole projectiles only.
    if (godOfWarUp > 0.0 && s.terra.eruptionHits <= 0.0 && s.projectiles.extraPer <= 0 && s.projectiles.quantityApplies) {
        const double quantity = std::max(0.0, base("ProjectileQuantity"));
        fired += godOfWarUp * (std::floor(quantity + 2.5) - std::floor(quantity));
    }
    // "+1 Base Projectile Quantity" (Arrow Einherjar's Arrowstorm) adds to the card's base, even where Projectile
    // Quantity bonuses do not count.
    if (s.terra.eruptionHits <= 0.0) fired += base("BaseProjectileQuantity");
    // Beams that can hit the same enemy (owner, 2026-11-03: High Energy Beam's all hit, with its Shotgun Effect).
    if (s.projectiles.beamsHitSame) fired += std::max(0.0, std::floor(base("Beams")));
    // "Projectile Quantity is fixed at 1": that many, whatever the Quantity bonuses (owner, 2026-11-03).
    if (const double fixedCount = base("BaseProjectilesFixed"); fixedCount > 0.0) fired = fixedCount;
    // Threads of Arrows: a chance equal to the crit chance to double the Projectile Quantity (first pass's chance);
    // Multishot: +1% chance per +1% Double Damage chance (owner, 2026-12-04: x(1 + chance), capped at doubling).
    {
        double doubling = flagSet("CritDoublesProjectiles") ? cfg.varOr("crit chance", 0.0) : 0.0;
        if (const double per = base("DoubleDamageDoublesProjectiles"); per > 0.0) doubling += per * base("DoubleDamageChance") / 100.0;
        doubling = std::clamp(doubling, 0.0, 1.0);
        if (doubling > 0.0) {
            fired *= 1.0 + doubling;
            r.breakdown.add("Projectiles", std::format("{:.1f}% chance to double the projectiles: {:.3g} on average", doubling * 100.0, fired));
        }
    }
    // A prism's "Projectile Quantity Upper limit: 5" (owner, 2026-12-04): no more than that many, whatever the bonuses.
    if (const double cap = base("ProjectileQuantityCap"); cap > 0.0) fired = std::min(fired, cap);
    const double supportFalloff = base("ShotgunFalloff");
    // Blitz Strike (owner, 2026-12-03): Shotgun Effect for 2 s of every 3 (the card's falloff); outside it one projectile
    // lands, so the later ones count for the buff's share of the time.
    const double blitzEvery = base("BlitzInterval");
    blitzShare = flagSet("ShotgunWhileBlitz") && blitzEvery > 0.0 ? std::clamp(base("BlitzDuration") / blitzEvery, 0.0, 1.0) : 0.0;
    // "Has Shotgun Effect" with no number (owner, 2026-12-04): the skill's own falloff when its card states one (Split
    // Shot: Volley, 77%, as Blitz Strike takes Corrosive Throw's), else the in-game tooltip's "most skills' subsequent on
    // hit damage is 36%" (Sparkle: Magnetic Field). A support's own number wins.
    constexpr double kDefaultShotgunFalloff = 64.0;
    const bool granted = flagSet("ShotgunGranted");
    const double cardFalloff = s.projectiles.shotgunFalloffPct;
    const bool ownShotgun = s.projectiles.hasShotgun || supportFalloff > 0.0 || granted;
    const bool shotgun = ownShotgun || blitzShare > 0.0;
    if (ownShotgun) blitzShare = 0.0;
    const double falloffPct = supportFalloff > 0.0                ? supportFalloff
                              : granted && cardFalloff <= 0.0     ? kDefaultShotgunFalloff
                                                                  : cardFalloff;
    projectiles = shotgun ? fired : std::min(fired, 1.0);   // landing on the dummy
    shotgunOn = shotgun;
    // A bomb fires its projectiles in all directions; Radiation Effect fires them all at the target (owner, 2026-11-07).
    // How many reach the dummy depends on the skill and how the bombs land, so the user sets it (owner): Config "bomb
    // projectiles hitting the dummy", 1 by default (all with Radiation Effect), up to what the Shotgun Effect allows.
    if (throwsBombs) {
        const double aimed = flagSet("BombsAimed") ? projectiles : std::min(projectiles, 1.0);
        projectiles = std::clamp(cfg.varOr("bomb projectiles hitting the dummy", aimed), 1.0, projectiles);
    } else if (const auto cap = cfg.var("projectiles hitting the dummy")) {
        projectiles = std::clamp(*cap, 1.0, projectiles);
    }
    // Frost Spike (owner, 2026-10-28): its projectiles are the Icy Blades fired on each thrust hit, 2 plus the card's
    // own +1 at 60 Frostbite Rating (bonuses add none). They do not hit the thrust's target, so on the dummy none land
    // (owner, 2026-12-04, Rehan Frost Spike clip: one number a thrust; this replaces counting them all, as for packs);
    // with Glaciate they hit it too, all of them. Config "icy blades hitting the dummy" sets the count. Later blades
    // fall off only with a Shotgun Effect (Glaciate). The thrust stays one hit.
    if (!s.projectiles.component.empty()) {
        const double own = std::max(0.0, base("OwnProjectileQuantity"));
        cfg.vars["own projectile quantity"] = own;
        fired = s.projectiles.base + own;
        // Fired on another part's hit (Frost Spike's thrust), not the hit itself (a plain shotgun card's own projectiles).
        const bool offTarget = s.attackComponents.size() > 1 && s.projectiles.component != s.attackComponents.front().name &&
                               !flagSet("IcyBladesHitThrustTarget");
        const double landing = std::clamp(cfg.varOr("icy blades hitting the dummy", offTarget ? 0.0 : fired), 0.0, fired);
        const double later = shotgun ? (1.0 - falloffPct / 100.0) * db.more({"ShotgunSubsequent"}, ctx) : 1.0;
        partProjectileHits = landing < 1.0 ? landing : 1.0 + (landing - 1.0) * later;
        projectiles = 1.0;
        r.breakdown.add("Speed", std::format("{:g} {}s per thrust hit, {:g} hit the dummy, {:.3g} hits' worth", fired,
                                             s.projectiles.component, landing, partProjectileHits));
    }
    r.projectiles = projectiles;
    firedProjectiles = fired;
    if (fired > 1.0)
        r.breakdown.add("Speed", std::format("{:g} projectiles fired, {:g} hit the dummy{}", fired, projectiles,
                                             shotgun ? std::format(" (Shotgun Effect, later ones at {:g}%)", 100.0 - falloffPct)
                                                     : " (no Shotgun Effect)"));
    r.doubleDamageChance = std::min(1.0, base("DoubleDamageChance") / 100.0);
    r.tripleDamageChance = std::clamp(base("TripleDamageChance") / 100.0, 0.0, 1.0);
    r.quadrupleShare = flagSet("QuadrupleFromOverflow") ? std::clamp(base("DoubleDamageChance") / 100.0 - 1.0, 0.0, 1.0) : 0.0;
    multipleDamage = multipleDamageNow();

    // Unfired bolts: the bolts of every cast still condensing when a bolt launches, its own cast included (see
    // docs/mechanics/homing_frost_bolt.md). ASSUMED (owner, 2026-10-27, to test further): a dummy test with 2
    // projectiles met Frost Barb's "at least 6 unfired Frost Bolts" (2T without Frost Barb, 2.8T with T1, 3.2T with
    // T0), which counting later casts only (4 bolts) does not. Each Tangle's copies of the bolts count too (owner,
    // 2026-10-30: a 1-projectile, 4-Tangle build's sheet loses additional damage when Frost Barb's 6-bolt line is taken
    // off).
    if (s.projectiles.condensationTime > 0 && !cfg.var("unfired bolts")) {
        const double condense = s.projectiles.condensationTime / (1.0 + s.projectiles.condensationCastSpeedEfficiency * castInc / 100.0);
        const double castsCondensing = std::floor(r.castsPerSecond * condense) + 1.0;
        cfg.vars["unfired bolts"] = std::min<double>(kUnfiredBoltHoldCap, fired * r.tangles * castsCondensing);
    }
    r.unfiredBolts = cfg.varOr("unfired bolts", 0.0);
    // Later hits' coefficient: (100 - falloff)%, times "base damage coefficient for subsequent effects of Shotgun
    // Effect" bonuses (owner's reading: multiplicative).
    laterHit = (1.0 - falloffPct / 100.0) * db.more({"ShotgunSubsequent"}, ctx);
    if (blitzShare > 0.0) {
        laterHit *= blitzShare;
        r.breakdown.add("Speed", std::format("Blitz Strike: Shotgun Effect {:.0f}% of the time", blitzShare * 100.0));
    }
}

// Sweeping Fury (a prism's core, owner 2026-12-04): "On hit, Main Ranged Horizontal Projectile Skills have a 100% chance to
// cast an additional Main Skill, whose projectiles fire in a ring and deal -60% additional damage ... Does not affect
// Sentry Skills, Vertical Skills, and Channeled Skills": one more cast a cast, at 40% damage, that triggers no other. With
// no Shotgun Effect one of its projectiles hits the dummy; with one, Config "sweeping fury projectiles hitting dummy" (1 by
// default), the first at full and later ones at the Shotgun falloff (ASSUMED), apart from the main cast's hits.
void CalcContext::sweepingFury() {
    const double weight = base("SweepingFuryRing");
    constexpr TagMask needs = bit(SkillTag::Ranged) | bit(SkillTag::Horizontal) | bit(SkillTag::Projectile);
    constexpr TagMask excluded = bit(SkillTag::Sentry) | bit(SkillTag::Vertical) | bit(SkillTag::Channeled);
    if (weight <= 0.0 || !isMain || sentry || (s.tags & needs) != needs || (s.tags & excluded)) return;
    const double ring = shotgunOn ? std::max(1.0, cfg.varOr("sweeping fury projectiles hitting dummy", 1.0)) : 1.0;
    const double hits = weight * (1.0 + (ring - 1.0) * laterHit);
    r.hitsPerCast += hits;
    r.breakdown.add("Speed", std::format("Sweeping Fury: a ring cast a cast, {:g} of its projectiles on the dummy: +{:.2f} hits' worth",
                                         ring, hits));
}

void CalcContext::projectileHits() {
    r.hitsPerCast = 1.0 + (projectiles - 1.0) * laterHit;
    sweepingFury();
    // Thunder Core (owner, 2026-10-30): with the player by its Sentry each Jump hits the dummy again, at the card's
    // Shotgun falloff; Lightning Lasso fires its bolts instead (2, +1 at the dummy while it is Numbed, up to its cap),
    // all on the dummy.
    if (const double lasso = base("LassoBolts"); lasso > 0.0) {
        double cap = lasso;
        for (const Mod& m : db.mods())
            if (m.stat == "LassoBolts" && db.applies(m, ctx)) cap = std::stod(m.group);
        const double bolts = std::min(cap, lasso + (cfg.flag("numbed") ? 1.0 : 0.0));
        r.hitsPerCast = 1.0 + (bolts - 1.0) * laterHit;
        r.breakdown.add("Speed", std::format("Lightning Lasso: {:g} bolts a cast, later ones x{:.2f}", bolts, laterHit));
    } else if (s.projectiles.jumpsRepeat && jumps > 0.0) {
        r.hitsPerCast += jumps * laterHit;
        r.breakdown.add("Speed", std::format("{:g} Jumps back at the dummy, x{:.2f} each", jumps, laterHit));
    }
    // Returning Projectiles that "hit the enemies on their path again" (owner, 2026-11-03): the projectiles that landed
    // come back as new projectiles, one at full damage and the rest at the Shotgun falloff, so the cast's hits come twice;
    // "Returning Projectile Damage" scales only the returning ones.
    // A return chance (owner: any return means they hit again): that share of the projectiles comes back.
    const double returning = flagSet("ReturningProjectiles") ? 1.0 : std::clamp(base("ReturnChance") / 100.0, 0.0, 1.0);
    double back = 0.0;
    if ((s.tags & bit(SkillTag::Projectile)) && !s.projectiles.cannotReturn && returning > 0.0) {
        back = returning * db.more({"ReturningProjectileDamage"}, ctx);
        r.breakdown.add("Speed", std::format("Returning Projectiles hit again ({:.0f}% return): x{:.2f} hits' worth per cast",
                                             returning * 100.0, 1.0 + back));
    }
    // ASSUMED: a Return and a Recall are passes of their own, so their hits add.
    back += recalledPasses();
    r.hitsPerCast *= 1.0 + back;
}

// Stasis Vault (Spacetime Dictator; owner, 2026-11-10): while it is up (Config "stasis vault active", as Selves of All
// Realms), every Projectile of a Clockwork Core skill Recalls at the vault's edge, once (+1 a Jump, up to +2, with I Will
// Hunt You Down), unless its card says it cannot be Recalled, and hits the dummy again on the way back, as a returning
// one does; "Recalled Projectiles" lines scale those hits. I Come to Claim My Due: each Recall adds its stacks of
// Centralization, each set lasting 4 s on its own and the oldest refreshed at the cap, so the stacks held are the
// ones gained in the last 4 s, up to the cap. ASSUMED: every fired Projectile (Tangles' too) reaches the edge, and
// each Recall past the first brings it back again. Returns the recalled hits, as a share of the cast's.
double CalcContext::recalledPasses() {
    if (!flagSet("SpacetimeDictator") || !(s.tags & bit(SkillTag::ClockworkCore)) || !(s.tags & bit(SkillTag::Projectile)) ||
        s.projectiles.cannotRecall || !cfg.flag("stasis vault active"))
        return 0.0;
    const double recalls = 1.0 + std::max(0.0, std::floor(base("MaxRecallCount")));
    const double more = db.more({"RecalledProjectileDamage"}, ctx);
    if (const double perRecall = base("CentralizationPerRecall"); perRecall > 0.0 && !cfg.var("centralization stacks")) {
        const double recallsPerSecond = r.castsPerSecond * r.tangles * firedProjectiles * recalls;
        cfg.vars["centralization stacks"] = std::min(base("MaxCentralization"), std::floor(perRecall * recallsPerSecond * kRecentlySeconds));
        r.breakdown.add("Buffs", std::format("Centralization: {:.1f} Recalls a second, {:g} stacks", recallsPerSecond, cfg.vars["centralization stacks"]));
    }
    r.breakdown.add("Speed", std::format("Stasis Vault: Projectiles Recalled {:g} time(s), hitting again at x{:.2f}", recalls, more));
    return recalls * more;
}

// "For each time it was cast recently" (Forking Thunder: Swift Bolt): the skill's casts of the last 4 s, Spell Burst's
// casts included (owner, 2026-11-11).
void CalcContext::castsRecently() {
    if (cfg.var("skill casts recently") || !readsVar("skill casts recently")) return;
    const double casts = r.castsPerSecond + r.spellBurstsPerSecond * std::max(0.0, r.spellBurstCasts - 1.0);
    cfg.vars["skill casts recently"] = casts * kRecentlySeconds;
    r.breakdown.add("Buffs", std::format("Cast {:.1f} times in the last {:g} s", casts * kRecentlySeconds, kRecentlySeconds));
}

// Forking Thunder (owner, 2026-10-30): the spear hits the dummy with all its forks left ("for each remaining fork"),
// then forks into 2 (+ Projectile Quantity, up to +6) projectiles that miss the dummy, each forking again at max
// distance, up to the card's forks in all. "For each Projectile generated by this skill recently" counts the forked
// ones, not the spear, over the last 4 s (Spell Burst casts included).
void CalcContext::forkingThunder() {
    if (s.projectiles.forks > 0 && s.projectiles.forkProjectiles > 0.0) {
        const double perFork = s.projectiles.forkProjectiles + std::clamp(std::floor(base("ProjectileQuantity")), 0.0, s.projectiles.forkQuantityCap);
        double generated = 0.0, forkGeneration = 1.0;
        for (int i = 0; i < s.projectiles.forks; ++i) generated += (forkGeneration *= perFork);
        const double casts = r.castsPerSecond + r.spellBurstsPerSecond * (r.spellBurstCasts - 1.0);
        if (!cfg.var("remaining forks")) cfg.vars["remaining forks"] = s.projectiles.forks;
        if (!cfg.var("projectiles generated recently"))
            cfg.vars["projectiles generated recently"] = generated * casts * kRecentlySeconds;
        r.breakdown.add("Forks", std::format("{:g} forks of {:g} projectiles: {:g} forked projectiles per cast, {:.1f} in the last "
                                             "{:g} s; the spear hits with {:d} forks left",
                                             static_cast<double>(s.projectiles.forks), perFork, generated, generated * casts * kRecentlySeconds,
                                             kRecentlySeconds, s.projectiles.forks));
    }
}


// Triple Damage is rolled first; a hit that is not Triple can be Double, and with the overflow line a Double is
// Quadruple at the Double chance past 100% (owner, 2026-11-03). Read under the current Config, so a combo stage's
// own lines count ("+1.8% Double Damage Chance for Combo Finishers for every 1 Combo Point(s) consumed").
double CalcContext::multipleDamageNow() {
    const double dbl = std::min(1.0, base("DoubleDamageChance") / 100.0);
    const double triple = std::clamp(base("TripleDamageChance") / 100.0, 0.0, 1.0);
    const double quadruple =
        flagSet("QuadrupleFromOverflow") ? std::clamp(base("DoubleDamageChance") / 100.0 - 1.0, 0.0, 1.0) : 0.0;
    return triple * 3.0 + (1.0 - triple) * (1.0 + dbl * (1.0 + 2.0 * quadruple));
}

} // namespace tob::calc
