// Spirit Magi: the same rules as troops (owner, 2026-11-04), with Vigilant, Nourishment, Full Bloom, Euphoria;
// their Growth over time (withEmpowerGrowth, magusGrowthAveraged: passes over the whole calculation).
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// The share of a Magus' uses that have Nourishment: `gain` stacks every `interval` seconds, up to `maxStacks`, and each use at
// n stacks loses one at chance `loss` + n x `perStack`, after it has dealt its damage. Stepped use by use on the chance of each
// stack count, so it is the same every time.
double nourishedShare(double usesPerSecond, double interval, int gain, int maxStacks, double loss, double perStack, double* averageStacks) {
    if (usesPerSecond <= 0.0 || interval <= 0.0 || maxStacks <= 0 || gain <= 0) return 0.0;
    std::vector<double> stacks(static_cast<std::size_t>(maxStacks) + 1, 0.0), next(stacks.size(), 0.0);
    stacks[0] = 1.0;
    constexpr int kWarmup = 2000, kUses = 8000;
    double clock = 0.0, nourished = 0.0, held = 0.0;
    for (int use = 0; use < kWarmup + kUses; ++use) {
        clock += 1.0 / usesPerSecond;
        for (; clock >= interval; clock -= interval) {
            std::ranges::fill(next, 0.0);
            for (int k = 0; k <= maxStacks; ++k) next[static_cast<std::size_t>(std::min(maxStacks, k + gain))] += stacks[static_cast<std::size_t>(k)];
            stacks.swap(next);
        }
        if (use >= kWarmup) {
            nourished += 1.0 - stacks[0];
            for (int k = 1; k <= maxStacks; ++k) held += k * stacks[static_cast<std::size_t>(k)];
        }
        std::ranges::fill(next, 0.0);
        next[0] = stacks[0];
        for (int k = 1; k <= maxStacks; ++k) {
            const double chance = std::min(1.0, loss + perStack * k);
            next[static_cast<std::size_t>(k - 1)] += stacks[static_cast<std::size_t>(k)] * chance;
            next[static_cast<std::size_t>(k)] += stacks[static_cast<std::size_t>(k)] * (1.0 - chance);
        }
        stacks.swap(next);
    }
    if (averageStacks) *averageStacks = held / kUses;
    return nourished / kUses;
}

void CalcContext::magusTraits() {
    magusCtx = EvalContext{troopTags, 0, &cfg, s.name, &resolver};
    // Vigilant (owner, 2026-11-07): a Merged Magus. Breeze is +16% additional damage a stack, the stacks adding (tlidb hover);
    // Happiest Reunion's "+5% additional damage (multiplies)" for every Spirit Magus there is, the Magi in the map. The stacks
    // come from the Life loop (calculateMainSkillDps) or Config "breeze stacks".
    merged = magus && build.magi.vigilant;
    tango = merged && magusStat("MergedUltimateNoCooldown") > 0.0;
    cannotUseUltimate = merged && magusStat("MagiCannotUseUltimate") > 0.0;
    softStorm = merged ? magusStat("SoftStormEvery") : 0.0;
    if (merged) {
        if (const double breeze = cfg.varOr("breeze stacks", 0.0); breeze > 0.0) {
            Mod m = builtin("Damage", ModType::Additional, kBreezeDamage * breeze, std::format("Breeze ({:.3g} stacks)", breeze));
            m.requiredTags = troopTags;
            troopDb.add(std::move(m));
        }
        if (const double each = magusStat("MergedDamagePerMagus"); each > 0.0) {
            const double more = (std::pow(1.0 + each / 100.0, s.minions.troops) - 1.0) * 100.0;
            Mod m = builtin("Damage", ModType::Additional, more, std::format("Happiest Reunion ({} Spirit Magi)", s.minions.troops));
            m.requiredTags = troopTags;
            troopDb.add(std::move(m));
        }
    }
    // World Within (owner, 2026-11-04): the Magus' element's uncapped Resistance, Armor for Rock.
    if (magus && magusStat("WorldWithinCap") > 0.0) {
        double from = r.defences.armor / std::max(1.0, magusStat("WorldWithinArmor"));
        if (s.tags & bit(SkillTag::Fire)) from = db.sum(ModType::Base, {"FireResistance"}, ctx);
        else if (s.tags & bit(SkillTag::Cold)) from = db.sum(ModType::Base, {"ColdResistance"}, ctx);
        else if (s.tags & bit(SkillTag::Lightning)) from = db.sum(ModType::Base, {"LightningResistance"}, ctx);
        else if (s.tags & bit(SkillTag::Erosion)) from = db.sum(ModType::Base, {"ErosionResistance"}, ctx);
        worldWithin = std::clamp(std::floor(from), 0.0, magusStat("WorldWithinCap"));
    }
    enhancedChance = !magus || magusStat("EnhancedChanceZero") > 0.0 ? 0.0 : std::clamp((s.minions.magusStage >= 2 ? 30.0 : 0.0) + worldWithin +
        troopDb.sum(ModType::Base, {"EnhancedSkillChance"}, magusCtx), 0.0, 100.0) / 100.0;
    if (magus) r.breakdown.add("Troops", std::format("Enhanced Skill chance {:.0f}%", enhancedChance * 100.0));
    // Double and Triple Casting (owner's clip, 2026-12-04: 3 to 6 hits a use): each back-to-back cast of an Enhanced use
    // doubles on its chance, a double triples on its own, and the extra castings come at once (no time added).
    if (magus) {
        const double twice = std::clamp(magusStat("MagusDoubleCastChance") / 100.0, 0.0, 1.0);
        const double thrice = std::clamp(magusStat("MagusTripleCastChance") / 100.0, 0.0, 1.0);
        magusCastings = 1.0 + twice * (1.0 + thrice);
        // Wicked Spirit (owner, 2026-12-04: per casting landed): a double's 2 hits each take +2X% additional Critical Strike
        // Damage, a triple's 3 hits +3X%, a single cast none; averaged over the Enhanced hits.
        if (const double each = magusStat("MagusCastingCritDamage"); each > 0.0 && twice > 0.0) {
            const double bonus = each * (twice * (1.0 - thrice) * 4.0 + twice * thrice * 9.0) / magusCastings;
            Mod m = builtin("CritHitDamage", ModType::Additional, bonus, "Wicked Spirit (each casting)");
            m.requiredTags = troopTags | bit(SkillTag::EnhancedSkill);
            troopDb.add(std::move(m));
            r.breakdown.add("Troops", std::format("Wicked Spirit: +{:.1f}% additional Critical Strike Damage on Enhanced hits on average", bonus));
        }
        if (twice > 0.0)
            r.breakdown.add("Troops", std::format("Double Casting {:.0f}%, Triple Casting {:.0f}% of those: {:.3g} castings an Enhanced cast",
                                                  twice * 100.0, thrice * 100.0, magusCastings));
    }
}

double CalcContext::magusStat(const char* stat) {
    return db.sum(ModType::Base, {stat}, magusCtx);
}

double CalcContext::nourishInterval() {
    return magusStat("NourishmentCooldown") /
           ((1.0 + db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx) / 100.0) * db.more({"CooldownRecoverySpeed"}, ctx));
}

// Nourishment (owner, 2026-11-04): while a Magus has any stack, each use, an Empower's Persistent damage too, deals the
// +30% additional: stacks are charges, and only the share of uses with one counts. ASSUMED: Empower and Origin Effect
// add up, and the Trait Skill is on its cooldown, shortened by your Cooldown Recovery Speed.
// With Gentle Zephyr only Ultimates lose stacks, and only they get the bonus (owner, 2026-11-04).
void CalcContext::magusNourishment() {
    const bool onlyUltimates = magusStat("NoNourishmentBonus") > 0.0;
    if (magus && magusStat("NourishmentGain") > 0.0 && magusStat("NourishmentDamage") > 0.0) {
        double uses = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const MainSkill::MinionSkill& ms = s.minions.skills[i];
            if (!onlyUltimates || ms.ultimate) uses += perSecond[i] * (ms.enhanced ? useHits(ms) / ms.sharedHits : 1.0);
        }
        const double interval = nourishInterval();
        const double share = nourishedShare(uses, interval, static_cast<int>(magusStat("NourishmentGain")),
                                            static_cast<int>(magusStat("NourishmentMaxStacks")), magusStat("NourishmentLoss") / 100.0,
                                            magusStat("NourishmentLossPerStack") / 100.0);
        EvalContext empowerCtx = ctx;
        empowerCtx.skillTags |= bit(SkillTag::Empower);
        const double effect = 1.0 + magusStat("NourishmentEmpowerShare") / 100.0 * db.sum(ModType::Increased, {"EmpowerEffect"}, empowerCtx) / 100.0 +
                              magusStat("NourishmentOriginShare") / 100.0 * db.sum(ModType::Increased, {"OriginEffect"}, ctx) / 100.0;
        const double bonus = magusStat("NourishmentDamage") * effect * share;
        if (onlyUltimates) {
            ultimateBonus = bonus;
        } else {
            Mod m = builtin("Damage", ModType::Additional, bonus, "Nourishment");
            m.requiredTags = troopTags;
            troopDb.add(std::move(m));
        }
        r.breakdown.add("Troops", std::format("Nourishment: {:g} stacks every {:.3g} s, on {:.0f}% of uses: +{:.1f}% additional damage on average",
                                              magusStat("NourishmentGain"), interval, share * 100.0, bonus));
    }
}

// Full Bloom (owner, 2026-11-04): 50% of the Magus' speed gain over its card is additional damage, by the skill's Attack or
// Cast Speed: x1.54 speed is +27%. The Ultimate also gets Nourishment under Gentle Zephyr.
void CalcContext::fullBloom() {
    if (magus && magusStat("FullBloom") > 0.0)
        for (std::size_t i = 0; i < n; ++i) {
            const MainSkill::MinionSkill& ms = s.minions.skills[i];
            const EvalContext mc = skillCtx(ms);
            const std::string_view speedStat = (ms.tags & bit(SkillTag::Attack)) ? "AttackSpeed" : "CastSpeed";
            const double gain = (1.0 + troopDb.sum(ModType::Increased, {speedStat, "Speed"}, mc) / 100.0) * troopDb.more({speedStat, "Speed"}, mc) - 1.0;
            if (gain > 0.0) {
                Mod m = builtin("Damage", ModType::Additional, 50.0 * gain, "Full Bloom");
                m.requiredTags = troopTags;
                skillDbs[i].add(std::move(m));
                r.breakdown.add("Troops", std::format("Full Bloom: +{:.1f}% additional damage for {}", 50.0 * gain, ms.name));
            }
            if (ms.ultimate && ultimateBonus > 0.0) {
                Mod m = builtin("Damage", ModType::Additional, ultimateBonus, "Nourishment");
                m.requiredTags = troopTags;
                skillDbs[i].add(std::move(m));
            }
        }
}

// Euphoria (Frost Release; owner's clip, 2026-11-04): each hit of the Magus' other skills takes a step, x1.81 down to
// x1.21 at Lv. 20's 81% and 15, so the bonus is the steps' sum over the hits of a cycle. They all land inside its
// Cold Penetration, which the average buff counts at its uptime: `together` puts that right.
void CalcContext::euphoria() {
    for (std::size_t i = 0; i < n; ++i) {
        const MainSkill::MinionSkill& ms = s.minions.skills[i];
        if (ms.euphoriaUses <= 0 || perSecond[i] <= 0.0) continue;
        double othersHitRate = 0.0, pen = 0.0;
        for (std::size_t j = 0; j < n; ++j)
            if (j != i) othersHitRate += perSecond[j] * useHits(s.minions.skills[j]);
        const int steps = std::min(ms.euphoriaUses, static_cast<int>(othersHitRate * ms.euphoriaSeconds));
        double sum = 0.0;
        for (int k = 0; k < steps; ++k) sum += std::max(0.0, ms.euphoriaPct - ms.euphoriaStep * k);
        for (const Mod& m : ms.buffs)
            if (m.stat == "Penetration") pen += m.value;
        const double uptime = std::min(1.0, perSecond[i] * ms.euphoriaSeconds);
        const double left = 100.0 - build.enemy.resistance;
        const double together = left > 0.0 ? (left + pen) / (left + pen * uptime) : 1.0;
        const double average = sum / (othersHitRate / perSecond[i]) * together;
        r.breakdown.add("Troops", std::format("Euphoria: {} hits a cycle take {:g}% of steps: +{:.1f}% additional Hit Damage on average",
                                              std::lround(othersHitRate / perSecond[i]), sum, average));
        for (std::size_t j = 0; j < n; ++j)
            if (j != i) {
                Mod m = builtin("HitDamage", ModType::Additional, average, ms.name);
                m.requiredTags = troopTags;
                skillDbs[j].add(std::move(m));
            }
    }
}

SkillDpsResult withEmpowerGrowth(const BuildState& build) {
    SkillDpsResult r = calculateWithCastShares(build);
    // A Spirit Magus with an Empower Skill's Growth: the time up and the time down, each at its own Stage (owner, 2026-11-04).
    if (build.magi.empowerDown) {
        const SkillDpsResult down = calculateMainOnly(*build.magi.empowerDown);
        const double up = build.magi.empowerUptime;
        auto blend = [&](double a, double b) { return up * a + (1.0 - up) * b; };
        r.breakdown.add("Troops", std::format("Empower Growth up {:.0f}% of the time: Growth {:g} (Stage {}) {:.4g} DPS; down: Growth {:g} (Stage {}) {:.4g} DPS",
                                              up * 100.0, build.config.varOr("spirit magus growth", 0.0), build.main.minions.magusStage, r.dps,
                                              build.magi.empowerDown->config.varOr("spirit magus growth", 0.0),
                                              build.magi.empowerDown->main.minions.magusStage, down.dps));
        r.hitDps = blend(r.hitDps, down.hitDps);
        r.dps = blend(r.dps, down.dps);
        r.uncappedDps = blend(r.uncappedDps, down.uncappedDps);
        for (AilmentDps& a : r.ailments) {
            const auto low = std::ranges::find(down.ailments, a.name, &AilmentDps::name);
            a.dps = blend(a.dps, low != down.ailments.end() ? low->dps : 0.0);
        }
    }
    return r;
}

// The Vigilant Life loop (owner, 2026-11-07, and his clip): a Merged Magus loses its Vigilant drain (20%, Happiest Reunion's
// +6%) of Max Life a second and each Whirlwind Tango Ultimate's cost; at 0 it Reconjures, using no skills, until healed to
// full, then goes on (you stay Merged with it). Breeze: 5 on merging, +1 every second while not Reconjuring, -2 every second
// while Reconjuring, Whirlwind Tango's stacks per Ultimate, up to the Max: 10, Breeze's Whisper's +1 per Enhanced Skill (its
// interval) and Blowing Breeze's per Ultimate, both until Reconjuring, and Warmest Vigilance's +1 for every 3.5% of Max Life
// consumed recently (the last 4 s), fractions counted. Breeze's Whisper also restores Life per Enhanced Skill. Stepped
// through time; the result is each stack count's share of the time and the share spent Reconjuring.
// A Magus regenerates 4% of Max Life a second (owner), so the clip's 20% drain empties it in 6.2 s, not 5. ASSUMED: Reconjuring adds
// 30% a second (the clip) plus "While Reconjuring, Spirit Magi regenerate" lines, Config "reconjuring life restoration" sets the 30%;
// Config "merged magus life regeneration" (% a second) adds other regeneration (Nurturing Breeze); stacks above a lowered Max are
// lost; uses come at their average rate.
struct VigilantLoop {
    std::map<int, std::pair<double, double>> byStage;   // stage index -> (share of the time, average stacks)
    double reconjuring = 0.0;
    double cycle = 0.0;   // seconds between Reconjurings (0: never)
    double ultimateCost = 0.0;   // % of Max Life a second the Ultimates' costs take while not Reconjuring
    VigilantTimeline timeline;   // from the merge, each Dummy frame (owner, 2026-11-10)
};

VigilantLoop vigilantLoop(const std::function<int(double)>& stageOf, const std::function<std::pair<double, double>(double)>& rates,
                          const std::function<double(const char*)>& stat, double heal, double regen) {
    constexpr double kStep = 1.0 / 120.0, kWarmup = 60.0, kSpan = 600.0;
    const double drain = stat("VigilantDrain"), gain = stat("BreezeGain"), loss = stat("BreezeLoss"), baseCap = stat("BreezeGainCap");
    const double whisperLife = stat("WhisperLife"), whisperEvery = stat("WhisperInterval"), whisperCap = stat("WhisperCap");
    const double warmestPer = stat("WarmestPer"), warmestCap = stat("WarmestPerCap");
    const double blowingPer = stat("BlowingPer"), blowingCap = stat("BlowingPerCap");
    const double ultimateCost = stat("UltimateLifeCost"), ultimateBreeze = stat("UltimateBreeze");
    double life = 100.0, stacks = stat("VigilantBreeze"), tick = 0.0, enhancedDue = 0.0, ultimateDue = 0.0, lastWhisper = -1e9;
    double whisper = 0.0, blowing = 0.0, ultimatesSince = 0.0, ultimateSpent = 0.0;
    bool reconjuring = false;
    std::deque<std::pair<double, double>> consumed;   // (time, % of Max Life)
    double consumedSum = 0.0, reconjuringTime = 0.0, counted = 0.0, lastStart = -1.0, cycles = 0.0, cycleTime = 0.0;
    VigilantLoop out;
    auto consume = [&](double now, double pct) {
        consumed.emplace_back(now, pct);
        consumedSum += pct;
    };
    constexpr int kStepsPerFrame = 4;   // 1/120 s steps, the Dummy's 1/30 s frames
    out.timeline.settledFrom = kWarmup;
    int step = 0;
    for (double now = 0.0; now < kWarmup + kSpan; now += kStep, ++step) {
        if (step % kStepsPerFrame == 0) {
            out.timeline.stacks.push_back(static_cast<float>(stacks));
            out.timeline.reconjuring.push_back(reconjuring ? 1 : 0);
        }
        while (!consumed.empty() && consumed.front().first <= now - constants::kRecentlySeconds) {
            consumedSum -= consumed.front().second;
            consumed.pop_front();
        }
        tick += kStep;
        const bool second = tick >= 1.0 - 1e-9;
        if (second) tick -= 1.0;
        if (reconjuring) {
            life += (heal + regen) * kStep;
            if (second) stacks = std::max(0.0, stacks - loss);
            if (life >= 100.0) {
                life = 100.0;
                reconjuring = false;
            }
        } else {
            const double spent = drain * kStep;
            life += regen * kStep - spent;
            consume(now, spent);
            if (second) stacks += gain;
            const auto [enhancedRate, ultimateRate] = rates(stacks);
            enhancedDue += enhancedRate * kStep;
            ultimateDue += ultimateRate * kStep;
            for (; enhancedDue >= 1.0; enhancedDue -= 1.0)
                if (whisperEvery <= 0.0 || now - lastWhisper >= whisperEvery - 1e-9) {
                    lastWhisper = now;
                    life += whisperLife;
                    whisper = std::min(whisperCap, whisper + 1.0);
                }
            for (; ultimateDue >= 1.0; ultimateDue -= 1.0) {
                life -= ultimateCost;
                if (now >= kWarmup) ultimateSpent += ultimateCost;
                consume(now, ultimateCost);
                stacks += ultimateBreeze;
                if (blowingPer > 0.0 && ++ultimatesSince >= blowingPer) {
                    ultimatesSince -= blowingPer;
                    blowing = std::min(blowingCap, blowing + 1.0);
                }
            }
            life = std::min(100.0, life);
            if (life <= 0.0) {
                life = 0.0;
                reconjuring = true;
                whisper = blowing = ultimatesSince = 0.0;
                if (now >= kWarmup) {
                    if (lastStart >= 0.0) {
                        cycleTime += now - lastStart;
                        cycles += 1.0;
                    }
                    lastStart = now;
                }
            }
        }
        stacks = std::min(stacks, baseCap + whisper + blowing + (warmestPer > 0.0 ? std::min(warmestCap, consumedSum / warmestPer) : 0.0));
        if (now < kWarmup) continue;
        counted += kStep;
        if (reconjuring) reconjuringTime += kStep;
        else {
            auto& [share, average] = out.byStage[stageOf(stacks)];
            share += kStep;
            average += stacks * kStep;
        }
    }
    for (auto& [k, v] : out.byStage) {
        v.second /= std::max(kStep, v.first);
        v.first /= counted;
    }
    out.reconjuring = reconjuringTime / counted;
    out.cycle = cycles > 0.0 ? cycleTime / cycles : 0.0;
    out.ultimateCost = counted > reconjuringTime ? ultimateSpent / (counted - reconjuringTime) : 0.0;
    return out;
}

// A Merged Magus' Life regeneration, % of Max Life a second (owner, 2026-11-07): the Magi's own 4%, your auras' regeneration
// (Rejuvenation's flat amount against the Magus' Max Life, Precise: Rejuvenation's %) and Minion lines, all times its Life
// Regeneration Speed, which takes Minion lines and Nurturing Breeze's share of yours. Your own regeneration reaches it only through
// Nurturing Breeze's share. ASSUMED: an "additional" bonus counts at the share too.
double magusRegeneration(const BuildState& build) {
    const EvalContext magus{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus) | build.main.tags, 0, &build.config, build.main.name, nullptr};
    const EvalContext you{0, 0, &build.config, "", nullptr};
    const double share = build.mods.sum(ModType::Base, {"NurturingRegenShare"}, magus) / 100.0;
    double pct = kMagusLifeRegen, flat = 0.0, inc = 0.0, more = 1.0;
    for (const Mod& m : build.mods.mods()) {
        if (m.stat != "LifeRegenPct" && m.stat != "LifeRegenFlat" && m.stat != "LifeRegenSpeed") continue;
        const bool minion = (m.requiredTags & bit(SkillTag::Minion)) != 0;
        const EvalContext& ctx = minion ? magus : you;
        if (!build.mods.applies(m, ctx)) continue;
        const double weight = minion || m.effectStat == "AuraEffect" ? 1.0 : share;
        const double v = build.mods.effectiveValue(m, ctx) * weight;
        if (m.stat == "LifeRegenPct") pct += v;
        else if (m.stat == "LifeRegenFlat") flat += v;
        else if (m.type == ModType::Increased) inc += v;
        else if (m.type == ModType::Additional) more *= 1.0 + v / 100.0;
    }
    if (build.magi.maxLife > 0.0) pct += flat / build.magi.maxLife * 100.0;
    return std::max(0.0, pct * (1.0 + inc / 100.0) * more);
}

// The Dummy's Growth row (owner, 2026-11-10): Breeze's Growth at its average (its stacks stay averaged), and the extra
// Growth values where the DPS bends: either side of each Stage, for each Breeze state and with the Empower up or down,
// and every 10 Growth between (the "per N Growth" lines; straight lines between them).
static void publishGrowthCycle(SkillDpsResult& r, const BuildState& build, MagusGrowthCycle cycle,
                        const std::vector<std::pair<double, double>>& breeze) {
    double weight = 0.0, stacks = 0.0;
    for (const auto& [w, s] : breeze) {
        weight += w;
        stacks += w * s;
    }
    const double perBreeze = build.magi.growthPerBreeze, held = weight > 0.0 ? stacks / weight : 0.0;
    const double base = build.magi.growthBase - (build.magi.empowerDown ? cycle.empower : 0.0);
    cycle.base = std::clamp(base + perBreeze * held, 100.0, 1000.0);
    cycle.perBreeze = perBreeze;
    cycle.breezeHeld = held;
    if (cycle.savageUses > 0.0) {
        const double lo = std::min(cycle.savageFrom, cycle.savageTo), hi = std::max(cycle.savageFrom, cycle.savageTo);
        std::vector<double> e{0.0};
        for (double v = lo; v < hi; v += 10.0) e.push_back(v);
        e.push_back(hi);
        for (const auto& [w, s] : breeze)
            for (const double start : {base, base + cycle.empower})
                for (int k = 1; k <= 5; ++k)
                    if (const double at = 100.0 * k - start - perBreeze * s; at > lo && at <= hi) e.insert(e.end(), {at - 0.01, at});
        std::ranges::sort(e);
        e.erase(std::unique(e.begin(), e.end(), [](double a, double b) { return std::abs(a - b) < 1e-6; }), e.end());
        cycle.steps = std::move(e);
    }
    if (cycle.empower > 0.0 || cycle.savageUses > 0.0 || (build.magi.vigilant && perBreeze > 0.0)) r.magusGrowth = std::move(cycle);
}

// A Spirit Magus whose Growth comes and goes (owner, 2026-11-07): Vigilant Breeze's stacks (+6 Growth each with Artificial Moon,
// +16% additional damage each) and Savage Growth's buff. Each Magus counts its own uses: after the buff ends, 8 more give it again,
// for 5 s, its Growth falling in a straight line from +150 to +60 (ASSUMED: straight, counted on 6 steps, uses at their average
// rate). The Merged Magi's Breeze and Reconjuring come from the Life loop; Reconjuring deals nothing. Each combination of Breeze
// and buff is worked out in the state of its Stage at its own Growth, and the DPS averaged by the time.
// The Dummy's Growth row (owner, 2026-11-10): the Empower Skill's Growth with its cast timing, else none.
static MagusGrowthCycle empowerGrowthCycle(const BuildState& build) {
    MagusGrowthCycle g;
    g.base = build.config.varOr("spirit magus growth", 100.0);
    if (!build.magi.empowerDown || build.magi.empowerGrowth <= 0.0) return g;
    for (const BuildState::BuffUptime& u : build.buffUptimes)
        if (u.name == build.magi.empowerGrowthSkill && u.cooldown > 0.0 && u.duration > 0.0) {
            g.base = build.magi.empowerDown->config.varOr("spirit magus growth", g.base);
            g.empower = build.magi.empowerGrowth;
            g.empowerSeconds = u.duration;
            g.empowerCooldown = u.cooldown;
            g.empowerSkill = u.name;
        }
    return g;
}

SkillDpsResult magusGrowthAveraged(const BuildState& build) {
    if (build.magi.growthStages.empty()) {
        SkillDpsResult r = withEmpowerGrowth(build);
        if (!build.magi.growthSet)
            if (MagusGrowthCycle g = empowerGrowthCycle(build); g.empower > 0.0) r.magusGrowth = std::move(g);
        return r;
    }
    const double perBreeze = build.magi.growthPerBreeze;
    const auto& stages = build.magi.growthStages;
    auto at = [&](const BuildState& state, double stacks, double extra) {
        auto set = [&](BuildState& v) {
            v.config.vars["breeze stacks"] = stacks;
            v.config.vars["spirit magus growth"] = std::clamp(v.magi.growthBase + extra, 100.0, 1000.0);
        };
        BuildState v = state;
        set(v);
        if (v.magi.empowerDown) {
            BuildState down = *v.magi.empowerDown;
            set(down);
            v.magi.empowerDown = std::make_shared<const BuildState>(std::move(down));
        }
        return withEmpowerGrowth(v);
    };
    auto stageOf = [&](double extra) {
        int k = 0;
        for (std::size_t i = 0; i < stages.size(); ++i)
            if (extra + 1e-9 >= stages[i].first) k = static_cast<int>(i);
        return k;
    };
    std::vector<SkillDpsResult> first;
    for (const auto& [e, state] : stages) first.push_back(at(*state, 0.0, e));
    const EvalContext magusCtx{bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus), 0, &build.config, build.main.name, nullptr};
    auto stat = [&](const char* name) { return build.mods.sum(ModType::Base, {name}, magusCtx); };
    std::vector<std::string> notes;

    // Breeze: (share of the time, stacks); what is left of the time is Reconjuring.
    std::vector<std::pair<double, double>> breeze{{1.0, build.config.varOr("breeze stacks", 0.0)}};
    std::optional<VigilantTimeline> r0Vigilant;
    if (build.magi.vigilant && !build.config.var("breeze stacks")) {
        const double heal = build.config.varOr("reconjuring life restoration", kReconjuringHeal) + stat("ReconjuringRegen");
        const double regen = magusRegeneration(build) + build.config.varOr("merged magus life regeneration", 0.0);
        const VigilantLoop loop = vigilantLoop(
            [&](double stacks) { return stageOf(perBreeze * stacks); },
            [&](double stacks) {
                const SkillDpsResult& f = first[static_cast<std::size_t>(stageOf(perBreeze * stacks))];
                return std::pair{f.magusEnhancedPerSecond, f.magusUltimatePerSecond};
            },
            stat, heal, regen);
        breeze.clear();
        r0Vigilant = loop.timeline;
        std::string shares;
        for (const auto& [k, v] : loop.byStage) {
            breeze.emplace_back(v.first, v.second);
            shares += std::format("{}{:.0f}% at {:.1f} stacks", shares.empty() ? "" : ", ", v.first * 100.0, v.second);
        }
        notes.push_back(std::format("Vigilant: Reconjuring {:.0f}% of the time{} (heals {:.3g}% of Max Life a second, drains {:.3g}%{}); Breeze: {}",
                                    loop.reconjuring * 100.0, loop.cycle > 0.0 ? std::format(", every {:.3g} s", loop.cycle) : "",
                                    heal + regen, stat("VigilantDrain") - regen,
                                    loop.ultimateCost > 0.0 ? std::format(" and {:.3g}% for its Ultimates", loop.ultimateCost) : "",
                                    shares.empty() ? "none" : shares));
    }
    // Savage Growth's buff: (share of the time, extra Growth). Config "savage growth extra" holds it at one extra (the Dummy).
    std::vector<std::pair<double, double>> savage{{1.0, 0.0}};
    MagusGrowthCycle cycle = empowerGrowthCycle(build);
    const std::optional<double> savageSet = build.config.var("savage growth extra");
    if (const double uses = stat("SavageGrowthUses"); savageSet) {
        savage = {{1.0, std::max(0.0, *savageSet)}};
    } else if (uses > 0.0) {
        const double perSecond = first[static_cast<std::size_t>(stageOf(0.0))].magusUsesPerSecond;
        const double lasts = stat("SavageGrowthSeconds"), from = stat("SavageGrowthFrom"), to = stat("SavageGrowthTo");
        if (perSecond > 0.0 && lasts > 0.0) {
            const double up = lasts / (lasts + uses / perSecond);
            constexpr int kSteps = 6;
            savage = {{1.0 - up, 0.0}};
            for (int k = 0; k < kSteps; ++k) savage.emplace_back(up / kSteps, from + (to - from) * (k + 0.5) / kSteps);
            cycle.savageUses = uses;
            cycle.savageUsesPerSecond = perSecond;
            cycle.savageSeconds = lasts;
            cycle.savageFrom = from;
            cycle.savageTo = to;
            notes.push_back(std::format("Savage Growth: its buff up {:.0f}% of the time ({:g} uses at {:.3g} a second, then {:g} s), "
                                        "+{:g} Growth falling to +{:g}", up * 100.0, uses, perSecond, lasts, from, to));
        }
    }
    std::vector<std::pair<double, SkillDpsResult>> blend;
    for (const auto& [wb, stacks] : breeze)
        for (const auto& [ws, growth] : savage) {
            if (wb * ws <= 0.0) continue;
            const double extra = perBreeze * stacks + growth;
            blend.emplace_back(wb * ws, at(*stages[static_cast<std::size_t>(stageOf(extra))].second, stacks, extra));
        }
    SkillDpsResult r = blend.empty() ? first.front() : blend.front().second;
    double weighed = 0.0;
    for (const auto& [w, p] : blend) weighed += w;
    blendShares(r, blend);
    for (const std::string& n : notes) r.breakdown.add("Troops", n);
    if (!savageSet) publishGrowthCycle(r, build, std::move(cycle), breeze);
    if (r0Vigilant) {
        double weight = 0.0, stacks = 0.0;
        for (const auto& [w, s] : breeze) {
            weight += w;
            stacks += w * s;
        }
        r0Vigilant->held = weight > 0.0 ? stacks / weight : 0.0;
        r.vigilant = std::move(r0Vigilant);
    }
    r.breakdown.add("Troops", std::format("Growth that comes and goes: {} states, {:.4g} DPS on average over the time{}", blend.size(), r.dps,
                                          weighed < 0.999 ? std::format(" ({:.0f}% of it Reconjuring)", (1.0 - weighed) * 100.0) : ""));
    return r;
}

} // namespace tob::calc
