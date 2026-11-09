// Channelled skills: stacks, Barrage waves, channelled spells.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Channelling (tlidb manual, owner): channelled without a break on the dummy; one cast (at the skill's cast or attack
// speed) is one round, +1 stack. Skills that keep their stacks sit at max. Skills that spend them at max (Beams, and
// Whirlwind: owner) start again from the first round's 1 + Min stacks, so they hold (first + max) / 2 on average and reach max once
// every max - Min rounds. Config var "channeled stacks" sets the current stacks.
void CalcContext::channelling() {
    channelled = s.tags & bit(SkillTag::Channeled);
    // Path of Flames' card has no "Channels up to" line; its base is 5 (owner), taken for any such card.
    const double baseMaxChannel = base("BaseMaxChanneledStacks") > 0.0 ? base("BaseMaxChanneledStacks") : 5.0;
    maxChannel = channelled ? baseMaxChannel + base("MaxChanneledStacks") : 0.0;
    // Min is capped at Max - 1; the rest is excess (owner: +5 Min with Max 5 is 1 excess), read by "excess stack" lines.
    const double rawMinChannel = channelled ? std::max(0.0, base("MinChanneledStacks")) : 0.0;
    const double minChannel = std::min(rawMinChannel, std::max(0.0, maxChannel - 1.0));
    cfg.vars["excess min channeled stacks"] = rawMinChannel - minChannel;
    spendsChannel = channelled && ((s.tags & bit(SkillTag::Beam)) || s.name == "Whirlwind");
    channelRounds = std::max(1.0, maxChannel - minChannel);   // rounds per cycle, when spent at max
    // Barrage waves (owner, 2026-11-01): Inexhaustible Barrage drops 1 wave plus one per channeled stack on release, and
    // "+1 to Barrage Skill Total Waves" at its chance (ASSUMED: a chance past 100% adds no more). "+60% damage increase
    // per wave": each wave after the first takes 60% more increased damage than the one before, averaged over the waves.
    if (channelled && s.name == "Inexhaustible Barrage") {
        double extra = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "BarrageExtraWaves" && db.applies(m, ctx))
                extra += std::clamp(m.value / 100.0, 0.0, 1.0) * std::stod(m.group);
        barrageWaves = 1.0 + cfg.var("channeled stacks").value_or(maxChannel) + extra;
        const double perWave = db.sum(ModType::Increased, {"BarrageWaveDamage"}, ctx);
        if (perWave != 0.0 && barrageWaves > 1.0)
            db.add(builtin("Damage", ModType::Increased, perWave * (barrageWaves - 1.0) / 2.0, "Damage increase per wave"));
        r.breakdown.add("DPS", std::format("{:.3g} Barrage waves per release, +{:g}% damage per wave", barrageWaves, perWave));
    }
    // Fallen Star (owner, 2026-11-01): each wave of Comets is a fresh wave, so the per-wave increase does not build up;
    // the Comets' hits take the card's 80% of it as increased Hit Damage, a flat bonus on every wave (owner: the card).
    if (s.terra.barrageWaveToHit > 0.0) {
        const double perWave = db.sum(ModType::Increased, {"BarrageWaveDamage"}, ctx);
        if (perWave != 0.0) {
            db.add(builtin("HitDamage", ModType::Increased, s.terra.barrageWaveToHit * perWave, "Damage increase per wave on Comets"));
            r.breakdown.add("DPS", std::format("Comets: +{:g}% Hit Damage ({:g}% of +{:g}% damage increase per wave)",
                                               s.terra.barrageWaveToHit * perWave, s.terra.barrageWaveToHit * 100.0, perWave));
        }
    }
    cfg.vars["additional max channeled stacks"] = channelled ? base("MaxChanneledStacks") : 0.0;
    cfg.vars["seconds channeling"] = channelled ? std::numeric_limits<double>::max() / 4.0 : 0.0;
    if (!cfg.var("channeled stacks")) {
        const double first = std::min(maxChannel, 1.0 + minChannel);
        cfg.vars["channeled stacks"] = spendsChannel ? (first + maxChannel) / 2.0 : maxChannel;
    }
    if (channelled)
        r.breakdown.add("Channelling", std::format("Max {:g}, Min {:g} channeled stacks; {}, {:.2f} on average", maxChannel,
                                                   minChannel,
                                                   spendsChannel ? std::format("spent at max every {:g} rounds", channelRounds)
                                                                 : std::string("held at max"),
                                                   *cfg.var("channeled stacks")));
}

// --- Channelled spells (owner, 2026-10-27) ----------------------------------------------------------
// Rounds come at cast speed and still count as casts; some skills hit at their own rate instead:
// - Thundercloud: one cloud, one hit per second per stack, at most 9 (owner; dummy tests: 5 hits/s at 5 stacks, 8 at
//   8, still 8 at 4.67 casts/s instead of 3: cast speed does not change it).
// - Ring of Blades: one blade per round, up to 5; each blade passed the dummy about once a second (owner's dummy
//   test). Skill Area widens the orbit and likely changes this (owner), so Config var "ring of blades hits per
//   blade" overrides it, at most once per 0.25 s.
// - Howling Gale: one Gale while channelling, Base Attack Frequency 1.5 scaled by Cast Speed bonuses (card).
// Beams spend their stacks at max: the first part (Fire Beam, Cold Beam) hits every round and an at-max part
// (Fire Explosion, Icy Blade) once per trip. Icebound Beam's projectiles are its Icy Blades, not its beam.
void CalcContext::channelledParts() {
    firstHits = r.hitsPerCast;   // hits of the first part per landing cast
}

void CalcContext::channelledSpell() {
    const double stacks = cfg.var("channeled stacks").value_or(maxChannel);
    double rate = -1.0;
    if (s.name == "Thundercloud") {
        rate = std::min(stacks, kThundercloudMaxFrequencyStacks);
        r.breakdown.add("Channelling", std::format("Thundercloud: {:.2f} hits/s at {:.2f} stacks (1 per stack, "
                                                   "max at 9)", rate, stacks));
    } else if (s.name == "Ring of Blades") {
        const double blades = std::min(stacks, kRingOfBladesMaxBlades);
        const double perBlade = std::clamp(cfg.var("ring of blades hits per blade").value_or(1.0), 0.0, 4.0);
        rate = blades * perBlade;
        r.breakdown.add("Channelling", std::format("Ring of Blades: {:.2f} blades x {:.2f} hits/s", blades, perBlade));
    } else if (s.name == "Howling Gale") {
        rate = kHowlingGaleFrequency * (s.baseCastSpeed > 0.0 ? r.castsPerSecond / s.baseCastSpeed : 1.0);
        r.breakdown.add("Channelling", std::format("Howling Gale: {:.2f} attacks/s (1.5 x Cast Speed bonuses)", rate));
    }
    if (rate >= 0.0) {
        castsLanding = castDamage = rate;
        firstHits = 1.0;
    }
    if (spendsChannel && s.spellParts.size() >= 2) {
        const bool projectileParts = s.tags & bit(SkillTag::Projectile);
        const double trips = castsLanding / channelRounds;
        // Icebound Beam: 1 Icy Blade plus Projectile Quantity ("+1" on the card); blades after the first hit the
        // same target at the card's shotgun falloff.
        const double blades = projectileParts ? 1.0 + std::max(0.0, base("ProjectileQuantity")) : 1.0;
        const double bladeHits = 1.0 + (blades - 1.0) * laterHit;
        for (std::size_t i = 1; i < s.spellParts.size(); ++i) {
            const auto& p = s.spellParts[i];
            const double ratio = baseAvg > 0.0 ? rollAverage(p.min + addedMin, p.max + addedMax, hitCtx) / baseAvg : 0.0;
            const double hits = projectileParts ? bladeHits : 1.0;
            extraDamage += trips * ratio * hits;
            extraHits += trips * blades;
            extraAilmentHits += trips * hits;
            r.breakdown.add("Channelling", std::format("{}: {:.3f} per s at max, {:.3g}x the {} hit, {:.2f} hits each",
                                                       p.name, trips, ratio, s.spellParts[0].name, hits));
        }
        if (projectileParts) firstHits = 1.0;
    }
}

} // namespace tob::calc
