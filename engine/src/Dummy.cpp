// The Dummy simulator (docs/review/dummy-simulator-questions.md): a training-dummy run hit by hit, read as the game's
// damage meter reads it.
//
// Each pass of the calculation (the main skill's, or with Rehan's Berserk the build-up's, Berserk's, Burst's and the
// Seething Spirit's) lands its uses evenly at its uses a second while it acts; each use lands its hits (projectiles x
// Tangles) in one frame, each rolling Triple / Double / Quadruple Damage and its damage within its range (owner,
// 2026-11-10: each damage type's range after its own multipliers, Min / Max Damage in; Lucky keeps the best of its
// rolls; a dual-wielder's hands in turn, each with its own range, size and crit chance). A hit's size is set so that the
// pass's hits average its hit DPS exactly; the rest of its DPS comes evenly, every frame. ASSUMED: one roll for the
// whole hit, not one per damage type. Crit rolls once a use and damage source (owner, 2026-12-04): a cast's
// projectiles share it; each Spell Tangle group and each Shadow rolls its own.
// The run is laid out skill by skill, then played in time order (play), so the chance-based buffs and debuffs the engine
// averages are rolled on the run's own uses, hits and crits (DummyChance.cpp, addChanceStates); the rest of what the
// engine averages stays averaged here: ailment damage (built up from none in a Cold Start), Incisive and the
// other cycles with no Config knob, Vendetta's and the Spacetime Illusion's casts, Multistrike chains and Burst's
// cooldown are in the passes' rates and hit sizes, not rolled; a Combo skill's chains are walked stage by stage, each
// attack at its stage's time and size (comboUses, owner 2026-11-23). Spell Burst is played: the casts you make land, and
// every castsPerBurst-th starts its burst, whose casts land kSpellBurstCastGap apart (ASSUMED; addPass, play). ASSUMED: uses land evenly spaced from time 0.
#include "tob/Dummy.h"

#include "tob/SkillDps.h"

#include "CalcContext.h"
#include "DummyInternal.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace tob {

namespace {

constexpr double kFps = kDummyFramesPerSecond;

struct HitSource;

// A use of a skill: its hits land together in its frame.
struct Use {
    double at = 0.0;
    std::size_t frame = 0, skill = 0, source = 0;   // source: Timeline::sources
    std::size_t hand = 0;                           // the weapon attacking (hands in turn)
    bool burst = false;                             // a cast that activates Spell Burst
    // A Combo skill's attack (comboUses): its hits' size over the source's unit and its stage (-1: not a combo).
    double size = 1.0;
    int stage = -1;
};

// Where a Combo skill is in its combo and its Multistrike chain; it runs on across the passes like the use timer.
struct ComboCursor {
    std::size_t step = 0;
    int chainAt = 0, chainLength = 0;
};

struct Timeline {
    std::vector<double> frames;   // damage landing in each frame
    std::mt19937_64 rng;
    bool windowCap = false;       // DummySettings::damageCap
    bool cold = false;            // a Cold Start: ailments build up from none
    // Laid out skill by skill, then played in time order (play): every skill's uses, what each use's hits are, and each
    // skill's steady damage a frame.
    std::size_t skill = 0;        // the skill being laid out
    std::vector<Use> uses;
    std::vector<HitSource> sources;
    std::vector<std::vector<double>> steady;   // [skill][frame]
    double uniform() { return static_cast<double>(rng() >> 11) * 0x1.0p-53; }
    bool rolls(double p) { return p >= 1.0 || (p > 0.0 && uniform() < p); }
};

// A pass's hits and steady damage, worked out once.
struct HitSource {
    double rate = 0.0;     // uses a second
    int hits = 1;          // hits a use, landing together
    int perRoll = 1;       // of them, those sharing one crit roll: a Spell Tangle group's projectiles (all of them untangled)
    double unit = 0.0;     // a non-crit, single-damage hit at the middle of its range
    bool silent = false;   // its uses deal nothing (every damage part excluded) but still drive the rolled states
    double steady = 0.0;   // the pass's other damage a second (ailments, Reaping, ...), spread evenly
    double critRatio = 1.0, doubled = 0.0, tripled = 0.0, quadShare = 0.0;
    double rollShare = 0.5;   // where a roll averages in the range (Lucky 2/3)
    bool extremes = false;    // Extremity: the highest or the lowest
    // Shadow Strike's Shadows (a fraction: a chance for one more): each attacks with the use, its hits rolled on their own.
    double shadowCount = 0.0, shadowScale = 1.0;
    // Each hand in turn (one for spells): its hits' size over the unit, its range and its crit chance.
    std::vector<SkillDpsResult::HandHit> hands;
    // Acting time still owed before the next use, and the uses so far (whose hand is next). They run on only while the
    // pass acts, across the cycle's parts, so a short part gets its share of uses on average, not one extra at its start.
    double owed = 0.0;
    long used = 0;
    // Damaging ailments that build up from none in a Cold Start: their DPS (in `steady`) and seconds to build up.
    std::vector<std::pair<double, double>> ramps;
    // Spell Burst: every `burstEvery`-th cast you make casts `burstCasts` times, 0.15 s apart, each `burstScale` x a normal
    // cast; `burstExtra` (Ingenuity Overloads' bursts) comes on every cast, evenly. 0: no Spell Burst.
    long burstEvery = 0, burstPhase = -1;
    int burstCasts = 1;
    double burstScale = 1.0, burstExtra = 0.0;
    double castWeight(bool burst) const { return (burst ? burstCasts * burstScale : 1.0) + burstExtra; }
    // A Combo skill (owner, 2026-11-23): its attacks come stage by stage at their own times and sizes (comboUses).
    SkillDpsResult::ComboPlan combo;
    ComboCursor cursor;
    // A Barrage spell's waves (Blizzard): each cast rolls its chance waves, then lands its waves `waveFrames` apart, the
    // Nth x(1 + bonus x (N - 1)) over `waveMean` (the waves' expected total, so a cast still averages the unit).
    SkillDpsResult::BarrageWaves waves;
    int waveFrames = 0;
    double waveMean = 1.0;
};

// A Combo skill's chain attack: its stage, and its hits' average non-crit, single-damage size (Multistrike Count in).
struct ComboAttack {
    std::size_t stage = 0;
    double hitSize = 0.0, time = 0.0;
};

// Takes the next attack of the combo, starting a new Multistrike chain when the last one is done.
ComboAttack nextComboAttack(const SkillDpsResult::ComboPlan& plan, ComboCursor& c, double critAverage, double draw) {
    if (c.chainAt >= c.chainLength) {
        c.chainLength = plan.chains.front().first;
        if (plan.chains.size() > 1 && draw < plan.chains[1].second) c.chainLength = plan.chains[1].first;
        c.chainAt = 0;
    }
    ComboAttack a;
    a.stage = plan.order[c.step++ % plan.order.size()];
    const SkillDpsResult::ComboStage& st = plan.stages[a.stage];
    const int count = std::min(c.chainAt + plan.initialCount, c.chainLength - 1);
    const std::size_t at = std::min<std::size_t>(static_cast<std::size_t>(count), plan.countMultiplier.size() - 1);
    const double multiple = st.tripled * 3.0 + (1.0 - st.tripled) * (1.0 + st.doubled * (1.0 + 2.0 * st.quadShare));
    a.hitSize = st.damage * plan.countMultiplier[at] * (count >= 1 ? st.gained : 1.0) / st.hits / (critAverage * multiple);
    a.time = st.time * (c.chainAt == 0 ? 1.0 : st.extraTime);
    ++c.chainAt;
    return a;
}

bool hasCombo(const SkillDpsResult::ComboPlan& plan) {
    return !plan.stages.empty() && !plan.order.empty() && !plan.chains.empty() && !plan.countMultiplier.empty();
}

// A hit's roll in its range, over the range's average roll (so its mean is 1). Lucky keeps the best of n rolls (n/(n+1)
// on average): u^(1/n), with n from the roll share, a mix of shares in between; Unlucky the worst; Extremity the highest
// at the share, else the lowest.
double rollFactor(Timeline& t, const HitSource& s, double spread) {
    if (spread <= 0.0) return 1.0;
    const double share = std::clamp(s.rollShare, 0.01, 0.99);
    double u = t.uniform();
    if (s.extremes) u = u < share ? 1.0 : 0.0;
    else if (share > 0.5) u = std::pow(u, (1.0 - share) / share);
    else if (share < 0.5) u = 1.0 - std::pow(1.0 - u, share / (1.0 - share));
    return (1.0 + spread * (2.0 * u - 1.0)) / (1.0 + spread * (2.0 * share - 1.0));
}

// A Barrage use's waves landing on the dummy (Config cap, else all) for `n` dropped.
double wavesLanding(const SkillDpsResult::BarrageWaves& w, double n) {
    return w.landing > 0.0 ? std::min(n, w.landing) : n;
}

// Their total size: the Nth wave 1 + bonus x (N - 1), or every wave the last one's (Avalanche).
double waveTotal(const SkillDpsResult::BarrageWaves& w, double n) {
    const double k = wavesLanding(w, n);
    return w.lastWave ? k * (1.0 + w.bonus * (n - 1.0)) : k + w.bonus * k * (k - 1.0) / 2.0;
}

// Its expected total over the chance waves (every combination, weighed), as the calculation averages it.
double waveTotalMean(const SkillDpsResult::BarrageWaves& w) {
    const std::size_t count = std::min<std::size_t>(w.chances.size(), 12);
    double mean = 0.0;
    for (std::size_t mask = 0; mask < (std::size_t{1} << count); ++mask) {
        double weight = 1.0, n = w.fixed;
        for (std::size_t i = 0; i < count; ++i) {
            const bool on = (mask >> i) & 1U;
            weight *= on ? w.chances[i].first : 1.0 - w.chances[i].first;
            if (on) n += w.chances[i].second;
        }
        mean += weight * waveTotal(w, n);
    }
    return mean > 0.0 ? mean : 1.0;
}

HitSource sourceOf(const SkillDpsResult& p, bool windowCap) {
    HitSource s;
    // The game's damage cap (Config "damage cap") lowers the pass's average: every hit and the steady part take the
    // share it keeps.
    const double kept = !windowCap && p.uncappedDps > 0.0 ? std::min(1.0, p.dps / p.uncappedDps) : 1.0;
    const double total = p.uncappedDps > 0.0 ? p.uncappedDps : p.dps;
    const double hitDps = std::clamp(p.hitDps + p.rippleDps, 0.0, total);
    s.rate = p.actionsPerSecond > 0.0 ? p.actionsPerSecond : p.castsPerSecond;
    // A skill whose damage parts are all left out (Config "exclude <part>": Thunder Spike kept for its Numbed) is still
    // used: its uses and crits place no damage but still roll the chance-based states (Cruelty's stacks, buffs on crit),
    // as the calculation's averages count them (owner, 2026-11-22: with Thunder Spike excluded they barely rolled).
    const bool allExcluded = !p.components.empty() &&
                             std::ranges::none_of(p.components, [](const ComponentDps& c) { return c.included; });
    if (s.rate <= 0.0 || (hitDps <= 0.0 && !allExcluded)) {   // no uses to place (troops, damage over time alone): all of it evenly
        s.rate = 0.0;
        s.steady = total * kept;
        return s;
    }
    s.hits = std::max(1, static_cast<int>(std::lround(p.projectiles * p.tangles)));
    // One crit roll a use and damage source (owner, 2026-12-04): a cast's projectiles share it, each Tangle rolls its own.
    s.perRoll = p.tangles > 1.0 ? std::clamp(static_cast<int>(std::lround(p.projectiles)), 1, s.hits) : s.hits;
    s.critRatio = p.critHitRatio;
    s.doubled = std::clamp(p.doubleDamageChance, 0.0, 1.0);
    s.tripled = std::clamp(p.tripleDamageChance, 0.0, 1.0);
    s.quadShare = std::clamp(p.quadrupleShare, 0.0, 1.0);
    s.rollShare = p.hitRollShare;
    s.extremes = p.hitExtremes;
    s.hands = p.hands;
    if (s.hands.empty()) s.hands.push_back({1.0, p.hitSpread, p.critChance});
    for (auto& h : s.hands) {
        h.spread = std::clamp(h.spread, 0.0, 1.0);
        h.critChance = std::clamp(h.critChance, 0.0, 1.0);
    }
    const double multiple = s.tripled * 3.0 + (1.0 - s.tripled) * (1.0 + s.doubled * (1.0 + 2.0 * s.quadShare));
    double expected = 0.0;   // a hit over the unit, on average over the hands in turn
    for (const auto& h : s.hands)
        expected += h.share * ((1.0 - h.critChance) + h.critChance * s.critRatio) * multiple / static_cast<double>(s.hands.size());
    // Spell Burst (SpellBurst.cpp): the casts you make land, every castsPerBurst-th bursting; a hit is sized so that
    // they average the pass's hit DPS.
    double perCast = 1.0;   // a cast you make, on average, over a normal cast
    if (p.castsPerBurst >= 1.0 && p.spellBurstCasts >= 1.0 && p.castsPerSecond > 0.0) {
        s.rate = p.castsPerSecond;
        s.burstEvery = std::lround(p.castsPerBurst);
        s.burstCasts = static_cast<int>(std::lround(p.spellBurstCasts));
        s.burstScale = p.spellBurstScale;
        s.burstExtra = p.spellBurstExtraPerCast;
        perCast = (s.castWeight(true) + static_cast<double>(s.burstEvery - 1) * s.castWeight(false)) / static_cast<double>(s.burstEvery);
    }
    // Shadow Strike (2026-11-26: Thunder Spike's casts in the owner's clip spread as each hit rolling its own crit and
    // range): the Shadows attack with each use, the first at full damage and the rest at kShadowLaterHit, times their
    // Shadow Damage. The calculation folds them into the hit's size; here each is its own hits. A fractional count
    // rolls one more Shadow at its fraction, which keeps the average (the weight is straight between whole counts).
    double perUse = 1.0;   // a use's damage over its own hits'
    if (p.shadowCount > 0.0 && !hasCombo(p.combo)) {
        s.shadowCount = p.shadowCount;
        s.shadowScale = p.shadowScale;
        perUse += (std::min(p.shadowCount, 1.0) + constants::kShadowLaterHit * std::max(0.0, p.shadowCount - 1.0)) * p.shadowScale;
    }
    s.unit = hitDps * kept / s.rate / s.hits / expected / perCast / perUse;
    if (hasCombo(p.combo)) {
        // The combo's own average a second, from a long walk of it (a fixed seed), sets the unit so its attacks average
        // the pass's hit DPS (the calculation blends passes, Bull's Rage on and off).
        s.combo = p.combo;
        const double critAverage = (1.0 - s.hands.front().critChance) + s.hands.front().critChance * s.critRatio;
        std::mt19937_64 walk(20261123);
        ComboCursor c;
        double dealt = 0.0, time = 0.0;
        for (int i = 0; i < 20000; ++i) {
            const ComboAttack a = nextComboAttack(s.combo, c, critAverage, static_cast<double>(walk() >> 11) * 0x1.0p-53);
            const SkillDpsResult::ComboStage& st = s.combo.stages[a.stage];
            dealt += a.hitSize * st.hits * critAverage *
                     (st.tripled * 3.0 + (1.0 - st.tripled) * (1.0 + st.doubled * (1.0 + 2.0 * st.quadShare)));
            time += a.time;
        }
        s.unit = dealt > 0.0 && time > 0.0 ? hitDps * kept / (dealt / time) : 0.0;
    }
    if (p.barrageWaves.fixed >= 1.0) {
        // A channelled Barrage's waves come on its release: one use a release, the rounds before it deal nothing.
        if (p.barrageWaves.releaseEvery > 1.0) {
            s.rate /= p.barrageWaves.releaseEvery;
            s.unit *= p.barrageWaves.releaseEvery;
        }
        s.waves = p.barrageWaves;
        s.waveFrames = std::max(0, static_cast<int>(std::lround(p.barrageWaves.gap * kFps)));
        s.waveMean = waveTotalMean(s.waves);
    }
    s.silent = hitDps <= 0.0;
    s.steady = (total - hitDps) * kept;
    for (const AilmentDps& a : p.ailments)
        if (a.rampSeconds > 0.0 && a.dps > 0.0) s.ramps.emplace_back(a.dps * kept, a.rampSeconds);
    return s;
}

// A Combo skill's attacks while the pass acts: each at its stage's time (over `scale`, the share of time it acts), with
// its stage and size; chains of Multistrike attacks walk the combo as the calculation does (comboAttack).
void comboUses(Timeline& t, HitSource& s, std::size_t source, double from, double end, double scale) {
    const double critAverage = (1.0 - s.hands.front().critChance) + s.hands.front().critChance * s.critRatio;
    double at = from + s.owed;
    while (at < end) {
        const auto f = static_cast<std::size_t>(at * kFps);
        if (f >= t.frames.size()) break;
        const ComboAttack a = nextComboAttack(s.combo, s.cursor, critAverage, t.uniform());
        Use use{at, f, t.skill, source, static_cast<std::size_t>(s.used++ % static_cast<long>(s.hands.size())), false};
        use.size = a.hitSize;
        use.stage = static_cast<int>(a.stage);
        t.uses.push_back(use);
        at += a.time / scale;
    }
    s.owed = std::max(0.0, at - end);
}

// The pass acts from `from` to `to` (s), its rates times `scale` (a share of the time folded into the rate when there
// is no cycle to place it in).
void addPass(Timeline& t, HitSource& s, double from, double to, double scale) {
    const double end = std::min(to, static_cast<double>(t.frames.size()) / kFps);
    if (end <= from || scale <= 0.0) return;
    if (s.steady > 0.0) {   // evenly, frame by frame (part frames at the ends)
        for (auto f = static_cast<std::size_t>(from * kFps); f < t.frames.size(); ++f) {
            const double a = std::max(from, f / kFps), b = std::min(end, (f + 1) / kFps);
            if (b <= a) break;
            double perSecond = s.steady;
            // Cold Start (ruling 5): an ailment's stacks build up from none over its ramp, its damage with them.
            if (t.cold)
                for (const auto& [dps, seconds] : s.ramps) perSecond -= dps * (1.0 - std::min(1.0, (a + b) / 2.0 / seconds));
            t.steady[t.skill][f] += std::max(0.0, perSecond) * scale * (b - a);
        }
    }
    const double rate = s.rate * scale;
    if (rate <= 0.0 || (s.unit <= 0.0 && !s.silent)) return;
    const std::size_t source = t.sources.size();
    t.sources.push_back(s);
    if (hasCombo(s.combo)) {
        comboUses(t, s, source, from, end, scale);
        return;
    }
    double at = from + s.owed;
    for (long i = 0;; ++i, at = from + s.owed + static_cast<double>(i) / rate) {
        if (at >= end) {
            s.owed = at - end;
            break;
        }
        const auto f = static_cast<std::size_t>(at * kFps);
        if (f >= t.frames.size()) break;
        // Spell Burst charges again after each burst, and the first cast once it is full bursts. ASSUMED: a Cold Start's
        // charge is full from town, so its first cast bursts; Pre-buffed starts at a rolled point of the cycle.
        if (s.burstEvery > 0 && s.burstPhase < 0)
            s.burstPhase = t.cold ? 0 : static_cast<long>(t.uniform() * static_cast<double>(s.burstEvery)) % s.burstEvery;
        const bool burst = s.burstEvery > 0 && (s.used + s.burstPhase) % s.burstEvery == 0;
        const auto hand = static_cast<std::size_t>(s.used++ % static_cast<long>(s.hands.size()));
        // A Spell Burst's casts, each a use of its own: the first with the cast that bursts, the rest kSpellBurstCastGap
        // apart (ASSUMED, owner 2026-12-04). Those past the run's end are lost.
        for (int c = 0; c < (burst ? s.burstCasts : 1); ++c) {
            const double when = at + c * constants::kSpellBurstCastGap;
            if (const auto wf = static_cast<std::size_t>(when * kFps); wf < t.frames.size())
                t.uses.push_back({when, wf, t.skill, source, hand, burst});
        }
    }
}

// Plays the run in time order: each use's hits roll crit, Triple / Double / Quadruple Damage and their range, scaled by the
// chance-based states then; the main skill's uses, hits and crits drive those states (owner, 2026-11-10: a crit that deals
// crit damage is the one that starts a buff on crit). The game works damage out once a frame, 1/30 s (owner,
// 2026-11-10): every hit in a frame sees the states as they are at its start, and a use's successes count from the next
// frame.
// A Barrage cast (Blizzard, owner's clips 2026-12-02): its chance waves rolled, then each wave lands waveFrames after
// the one before (together with Avalanche), the Nth x(1 + bonus x (N - 1)) (every one the last's with Avalanche; only
// the Config's count of them on the dummy) with its own damage roll, all with the cast's one crit and Double
// Damage roll (`cast`: the cast's damage, those rolls in). Waves past the run's end are lost. ASSUMED: Double and Triple
// Damage roll once a cast as crit does, and every wave sees the chance-based states as they were at the cast.
void landWaves(Timeline& t, const HitSource& s, std::size_t f, double cast, double spread) {
    double n = s.waves.fixed;
    for (const auto& [chance, waves] : s.waves.chances)
        if (t.rolls(chance)) n += waves;
    const int count = static_cast<int>(std::lround(wavesLanding(s.waves, n)));
    for (int i = 0; i < count; ++i) {
        const std::size_t at = f + static_cast<std::size_t>(i) * static_cast<std::size_t>(s.waveFrames);
        const double size = (1.0 + s.waves.bonus * (s.waves.lastWave ? n - 1.0 : i)) / s.waveMean;
        const double roll = rollFactor(t, s, spread);
        if (at < t.frames.size()) t.frames[at] += cast * size * roll;
    }
}

void play(Timeline& t, dummy::ChanceRun& chances) {
    std::ranges::stable_sort(t.uses, [](const Use& a, const Use& b) { return a.at < b.at || (a.at == b.at && a.skill < b.skill); });
    const bool rolled = !chances.empty();
    std::vector<bool> crits;
    std::size_t u = 0;
    for (std::size_t f = 0; f < t.frames.size(); ++f) {
        const double frameStart = static_cast<double>(f) / kFps, nextFrame = static_cast<double>(f + 1) / kFps;
        for (; u < t.uses.size() && t.uses[u].frame == f; ++u) {
            const Use& use = t.uses[u];
            const HitSource& s = t.sources[use.source];
            const SkillDpsResult::HandHit& hand = s.hands[use.hand];
            const double k = rolled ? chances.scale(use.skill, frameStart) : 1.0;
            // One cast; a Spell Burst's casts are uses of their own (kSpellBurstCastGap apart), each its share of the burst.
            const double size = s.burstEvery > 0 ? s.castWeight(use.burst) / (use.burst ? s.burstCasts : 1) : 1.0;
            {
                crits.clear();
                const SkillDpsResult::ComboStage* stage =
                    use.stage >= 0 ? &s.combo.stages[static_cast<std::size_t>(use.stage)] : nullptr;
                const int hits = stage ? stage->hits : s.hits;
                const double tripled = stage ? stage->tripled : s.tripled, doubled = stage ? stage->doubled : s.doubled;
                const double quadShare = stage ? stage->quadShare : s.quadShare;
                // The use's own hits, then each Shadow's. Crit rolls once a source (owner, 2026-12-04): the use (each
                // Spell Tangle group of it) and each Shadow; a combo attack's hits share theirs.
                const int shadows = static_cast<int>(std::floor(s.shadowCount)) + (t.rolls(s.shadowCount - std::floor(s.shadowCount)) ? 1 : 0);
                const int perRoll = stage ? hits : std::min(s.perRoll, hits);
                bool crit = false;
                for (int j = 0; j < hits * (1 + shadows); ++j) {
                    const int by = j / hits;   // 0: the use itself, then its Shadows
                    const double weight = by == 0 ? 1.0 : (by == 1 ? 1.0 : constants::kShadowLaterHit) * s.shadowScale;
                    double v = s.unit * size * use.size * hand.share * weight;
                    if ((j % hits) % perRoll == 0) {
                        crit = t.rolls(hand.critChance);
                        crits.push_back(crit);
                    }
                    double rolled = crit ? s.critRatio : 1.0;
                    if (t.rolls(tripled)) rolled *= 3.0;
                    else if (t.rolls(doubled)) rolled *= t.rolls(quadShare) ? 4.0 : 2.0;
                    if (s.waves.fixed >= 1.0) landWaves(t, s, f, v * rolled * k, hand.spread);
                    else t.frames[f] += v * rollFactor(t, s, hand.spread) * rolled * k;
                }
                if (rolled) chances.onUse(use.skill, nextFrame, hits * (1 + shadows), crits);
            }
        }
        for (std::size_t k = 0; k < t.steady.size(); ++k)
            if (t.steady[k][f] > 0.0)
                t.frames[f] += t.steady[k][f] * (rolled ? chances.scale(k, frameStart) : 1.0);
        if (rolled) chances.endFrame(f);
    }
}

// A hand-cast buff's animation pauses the skills you attack or cast yourself (owner, 2026-11-10; not troops' or Spirit
// Magi's): their clock stops for each cast, so every later use comes that much later and the run's last ones fall off its
// end. Their steady damage (ailments) goes on.
void pauseForCasts(Timeline& t, const std::vector<std::pair<double, double>>& windows, const std::vector<SkillDpsResult>& skills) {
    if (windows.empty()) return;
    std::vector<Use> kept;
    kept.reserve(t.uses.size());
    for (Use u : t.uses) {
        if (u.skill < skills.size() && skills[u.skill].pausesForCasts) {
            for (const auto& [start, end] : windows) {
                if (end <= 0.0) continue;
                const double from = std::max(start, 0.0);
                if (u.at < from) break;
                u.at += end - from;
            }
            u.frame = static_cast<std::size_t>(u.at * kFps);
            if (u.frame >= t.frames.size()) continue;
        }
        kept.push_back(u);
    }
    t.uses = std::move(kept);
}

// Rehan's Rage at the first hit, in both modes (owner, 2026-11-09: zoning into town leaves you at 90).
constexpr double kStartRage = 90.0;

// Rehan's Berserk (SkillDps.cpp berserkCycle): Berserk's spans over the run. The first build-up only fills Rage from 90,
// then Berserk and the build-up follow each other. Empty: never Berserk; one span over the run: Berserk all the time.
std::vector<std::pair<double, double>> berserkSpans(const BerserkParts& c, double seconds) {
    if (c.uptime <= 0.0) return {};
    if (c.uptime >= 1.0 || c.buildUpSeconds <= 0.0 || c.berserkSeconds <= 0.0) return {{0.0, seconds}};
    std::vector<std::pair<double, double>> out;
    const double first = c.buildUpSeconds * std::clamp((c.maxRage - kStartRage) / std::max(1.0, c.maxRage), 0.0, 1.0);
    for (double at = first; at < seconds; at += c.buildUpSeconds + c.berserkSeconds) out.emplace_back(at, at + c.berserkSeconds);
    return out;
}

// Where a pass acts: which part of the calculation (0 the whole of it when there is no cycle; 1 the build-up, 2 your
// Berserk, 3 the Seething Spirit, 4 Burst), from when to when, and the share of its rate (a share of the time folded
// into the rate when there is no cycle to place it in). In Berserk, Burst acts throughout, you from Disarm's end (Ritual
// of Offering) and the Spirit from its arrival (Fury's Onslaught).
struct Window {
    int part;
    double from, to, scale;
};
constexpr int kParts = 5;

const BerserkParts* cycleOf(const SkillDpsResult& r) {
    return r.berserkParts && r.berserkParts->buildUp && r.berserkParts->berserk ? r.berserkParts.get() : nullptr;
}

std::vector<Window> windowsOf(const SkillDpsResult& r, double seconds) {
    const BerserkParts* c = cycleOf(r);
    if (!c) return {{0, 0.0, seconds, 1.0}};
    if (c->uptime >= 1.0 || c->buildUpSeconds <= 0.0 || c->berserkSeconds <= 0.0) {
        if (c->uptime <= 0.0) return {{1, 0.0, seconds, 1.0}};
        std::vector<Window> out{{2, 0.0, seconds, c->armedShare}};
        if (c->spirit) out.push_back({3, 0.0, seconds, c->spiritShare});
        if (c->burst) out.push_back({4, 0.0, seconds, 1.0});
        return out;
    }
    std::vector<Window> out;
    double upFrom = 0.0;
    for (const auto& [b, e] : berserkSpans(*c, seconds)) {
        out.push_back({1, upFrom, b, 1.0});
        const double d = e - b;
        out.push_back({2, b + (1.0 - c->armedShare) * d, e, 1.0});
        if (c->spirit) out.push_back({3, b + (1.0 - c->spiritShare) * d, e, 1.0});
        if (c->burst) out.push_back({4, b, e, 1.0});
        upFrom = e;
    }
    if (upFrom < seconds) out.push_back({1, upFrom, seconds, 1.0});
    return out;
}

// The calculation a part's hits come from.
const SkillDpsResult* partOf(const SkillDpsResult& r, int part) {
    const BerserkParts* c = cycleOf(r);
    switch (part) {
    case 0: return &r;
    case 1: return c ? c->buildUp.get() : nullptr;
    case 2: return c ? c->berserk.get() : nullptr;
    case 3: return c ? c->spirit.get() : nullptr;
    default: return c ? c->burst.get() : nullptr;
    }
}

// One skill's hits over the run: its cycle from the last stage, each window's hits from the stage it falls in (or the
// last stage's, when that stage has no such part). A part's use timer runs on across the stages and the cycle.
void addSkill(Timeline& t, const DummyPlan& plan, std::size_t skill, double seconds) {
    const SkillDpsResult& last = plan.stages.back().skills[skill];
    double owed[kParts] = {};
    long used[kParts] = {};
    ComboCursor cursor[kParts] = {};
    for (const Window& w : windowsOf(last, seconds))
        for (std::size_t s = 0; s < plan.stages.size(); ++s) {
            const double lo = std::max(w.from, plan.stages[s].from);
            const double hi = std::min(w.to, s + 1 < plan.stages.size() ? plan.stages[s + 1].from : seconds);
            if (hi <= lo) continue;
            const SkillDpsResult* r = skill < plan.stages[s].skills.size() ? partOf(plan.stages[s].skills[skill], w.part) : nullptr;
            if (!r) r = partOf(last, w.part);
            if (!r) continue;
            HitSource source = sourceOf(*r, t.windowCap);
            source.owed = owed[w.part];
            source.used = used[w.part];
            source.cursor = cursor[w.part];
            addPass(t, source, lo, hi, w.scale);
            owed[w.part] = source.owed;
            used[w.part] = source.used;
            cursor[w.part] = source.cursor;
        }
}

// The timeline's rows for Rehan's cycle: Berserk, the Seething Spirit out, Disarmed.
std::vector<DummyTrack> cycleTracks(const SkillDpsResult& r, double seconds) {
    const BerserkParts* c = cycleOf(r);
    if (!c) return {};
    const auto spans = berserkSpans(*c, seconds);
    auto track = [&](const char* name, double startShare, double endShare) {
        DummyTrack t{"Berserk", name, 0.0, {{0.0, 0.0}}};
        for (const auto& [b, e] : spans) {
            const double d = e - b;
            t.steps.emplace_back(b + startShare * d, 1.0);
            t.steps.emplace_back(b + endShare * d, 0.0);
        }
        return t;
    };
    std::vector<DummyTrack> out{track("Berserk", 0.0, 1.0)};
    if (c->spirit && c->spiritShare > 0.0) out.push_back(track("Seething Spirit out", 1.0 - c->spiritShare, 1.0));
    if (c->armedShare < 1.0) out.push_back(track("Disarmed", 0.0, 1.0 - c->armedShare));
    return out;
}

// The game's damage cap (SkillDps.cpp withDamageCap): at most 3T in each block of 6 frames, the blocks fixed (owner,
// 2026-11-23: fixed for now, to be tested in game; builds at about 6 uses a second read 15T, which sliding would hold
// to 9T). A block's first hits keep what is left of its 3T. Where the blocks start is unknown, so each run starts them
// at its own rolled frame (`phase`). The meter's figures still never show over 15T (owner, 2026-11-09; readMeter).
void capWindows(std::vector<double>& frames, std::size_t phase) {
    using namespace constants;
    const auto block = static_cast<std::size_t>(kDamageCapFrames);
    double kept = 0.0;   // in this block so far
    for (std::size_t f = 0; f < frames.size(); ++f) {
        if ((f + block - phase % block) % block == 0) kept = 0.0;
        frames[f] = std::clamp(frames[f], 0.0, std::max(0.0, kDamageCapPerWindow - kept));
        kept += frames[f];
    }
}

// The meter's figures from the frames (docs/review/dummy-simulator-questions.md).
void readMeter(DummyRun& run, const std::vector<double>& frames, double seconds) {
    const auto window = static_cast<std::size_t>(std::lround(kDummyWindowSeconds * kFps));
    run.rolling5s.resize(frames.size());
    double inWindow = 0.0;
    for (std::size_t f = 0; f < frames.size(); ++f) {
        run.total += frames[f];
        inWindow += frames[f];
        if (f >= window) inWindow -= frames[f - window];
        run.rolling5s[f] = std::max(0.0, inWindow) / kDummyWindowSeconds;
        run.highest5s = std::max(run.highest5s, run.rolling5s[f]);
    }
    run.last5s = run.rolling5s.empty() ? 0.0 : run.rolling5s.back();
    run.spanDps = run.total / std::max(1.0, std::floor(seconds + 1e-9));
    if (run.capped) {
        const double cap = constants::kDamageCapPerSecond;
        run.spanDps = std::min(run.spanDps, cap);
        run.highest5s = std::min(run.highest5s, cap);
        run.last5s = std::min(run.last5s, cap);
        for (double& v : run.rolling5s) v = std::min(v, cap);
    }
    run.frames = frames;
}

DummySpread spreadOf(std::vector<double> v) {
    DummySpread s;
    if (v.empty()) return s;
    for (double x : v) s.mean += x;
    s.mean /= static_cast<double>(v.size());
    s.p5 = dummyQuantile(v, 0.05);
    s.p25 = dummyQuantile(v, 0.25);
    s.p50 = dummyQuantile(v, 0.50);
    s.p75 = dummyQuantile(v, 0.75);
    s.p95 = dummyQuantile(v, 0.95);
    return s;
}

} // namespace

// The Life swing over the run, as the Berserk cycle has it (LifeSwing.cpp lifeTimeline), in step with the hits: the
// first build-up from Rage 90, then Berserk and the build-up in turn. ASSUMED: the run starts at full Life.
std::vector<double> dummyLife(const SkillDpsResult& r, double seconds) {
    const BerserkParts* c = r.berserkParts.get();
    if (!c || !c->buildUpLife || !c->berserkLife) return {};
    double a = c->buildUpSeconds, b = c->berserkSeconds;
    if (c->uptime <= 0.0) a = seconds, b = 0.0;
    else if (c->uptime >= 1.0 || a <= 0.0 || b <= 0.0) a = 0.0, b = seconds;
    const double first = a * std::clamp((c->maxRage - kStartRage) / std::max(1.0, c->maxRage), 0.0, 1.0);
    return calc::lifeTimeline(r.defences, *c->buildUpLife, a, *c->berserkLife, b, seconds, kDummyFramesPerSecond, first);
}

// Rosa's Mana cycle over the run (Rosa.cpp mercuryCycle), in step with the Mercury Pts row (owner, 2026-12-04: a Mana
// cycle like the Life one). A cycle with no end (Realm never ends) runs once, then repeats its tail (Realm settled).
std::vector<double> dummyMana(const SkillDpsResult& r, double seconds, bool coldStart, std::optional<std::size_t> into) {
    std::vector<double> out;
    const std::vector<float>& cycle = r.manaCycle;
    if (cycle.empty()) return out;
    const std::size_t start = into ? *into : coldStart ? 0 : std::min(r.manaCycleMysticFrames, cycle.size() - 1);
    const auto frames = static_cast<std::size_t>(std::max(0L, std::lround(seconds * kDummyFramesPerSecond)));
    out.reserve(frames);
    for (std::size_t f = 0; f < frames; ++f) {
        const std::size_t at = f + start;
        const std::size_t tail = std::min(r.manaCycleTail, cycle.size());
        if (r.manaCycleRepeats) out.push_back(cycle[at % cycle.size()]);
        else if (at < cycle.size() || tail == 0) out.push_back(cycle[std::min(at, cycle.size() - 1)]);
        else out.push_back(cycle[cycle.size() - tail + (at - (cycle.size() - tail)) % tail]);
    }
    return out;
}

DummyMeter dummyMeterAt(const DummyRun& run, std::size_t frames) {
    DummyMeter m;
    const std::size_t n = std::min({frames, run.frames.size(), run.rolling5s.size()});
    if (n == 0) return m;
    m.seconds = static_cast<double>(n) / kFps;
    for (std::size_t f = 0; f < n; ++f) {
        m.total += run.frames[f];
        m.highest5s = std::max(m.highest5s, run.rolling5s[f]);
    }
    m.last5s = run.rolling5s[n - 1];
    m.spanDps = m.total / std::max(1.0, std::floor(m.seconds + 1e-9));
    if (run.capped) m.spanDps = std::min(m.spanDps, constants::kDamageCapPerSecond);
    return m;
}

double dummyQuantile(std::vector<double>& values, double q) {
    if (values.empty()) return 0.0;
    std::ranges::sort(values);
    const double at = std::clamp(q, 0.0, 1.0) * static_cast<double>(values.size() - 1);
    const auto lo = static_cast<std::size_t>(at);
    const std::size_t hi = std::min(lo + 1, values.size() - 1);
    return values[lo] + (values[hi] - values[lo]) * (at - static_cast<double>(lo));
}

double DummyTrack::uptime(double seconds) const {
    if (seconds <= 0.0 || steps.empty()) return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const double from = std::min(steps[i].first, seconds);
        const double to = i + 1 < steps.size() ? std::min(steps[i + 1].first, seconds) : seconds;
        if (to > from) sum += (to - from) * (max > 0.0 ? steps[i].second / max : steps[i].second);
    }
    return sum / seconds;
}

namespace dummy {

DummyTrack heldTrack(const ColdRamp& ramp) {
    if (ramp.max <= 0.0) return {ramp.group, ramp.label, 0.0, {{0.0, ramp.held > 0.0 ? 1.0 : 0.0}}};
    return {ramp.group, ramp.label, std::max(ramp.max, ramp.held), {{0.0, ramp.held}}};
}

std::vector<DummyTrack> ailmentTracks(const SkillDpsResult& r, bool cold) {
    std::vector<DummyTrack> out;
    for (const AilmentDps& a : r.ailments) {
        if ((a.name != "ignite" && a.name != "wilt" && a.name != "trauma") || a.stacks <= 0.0 || a.dps <= 0.0) continue;
        std::string label = a.name;
        label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
        // One refreshed stack (Ignite and Trauma by default): up from the first hit. ASSUMED: reapplied before it ends.
        if (a.rampSeconds <= 0.0) {
            out.push_back({"Enemy debuffs", label, a.stacks > 1.0 ? a.stacks : 0.0, {{0.0, a.stacks > 1.0 ? a.stacks : 1.0}}});
            continue;
        }
        DummyTrack t{"Enemy debuffs", label, a.stacks, {}};
        if (!cold) {
            t.steps.emplace_back(0.0, a.stacks);
        } else {   // from none, in tenths of its ramp
            for (int i = 0; i <= 10; ++i) t.steps.emplace_back(a.rampSeconds * i / 10.0, a.stacks * i / 10.0);
        }
        out.push_back(std::move(t));
    }
    return out;
}

} // namespace dummy

DummyPlan preBuffedPlan(std::vector<SkillDpsResult> skills) {
    DummyPlan plan;
    // Every combat state at its Pre-buffed value from the first hit: its row is full from the start.
    if (!skills.empty())
        for (const ColdRamp& ramp : skills.front().coldRamps)
            if (ramp.row) plan.tracks.push_back(dummy::heldTrack(ramp));
    if (!skills.empty())
        for (DummyTrack& track : dummy::ailmentTracks(skills.front(), false)) plan.tracks.push_back(std::move(track));
    plan.stages.push_back({0.0, std::move(skills)});
    return plan;
}

DummyRun simulateDummyRun(const DummyPlan& plan, const DummySettings& settings, int run) {
    const double seconds = std::max(0.0, settings.seconds);
    std::seed_seq seq{static_cast<std::uint32_t>(settings.seed), static_cast<std::uint32_t>(settings.seed >> 32),
                      static_cast<std::uint32_t>(run)};
    Timeline t{std::vector<double>(static_cast<std::size_t>(std::lround(seconds * kFps)), 0.0), std::mt19937_64(seq), settings.damageCap};
    t.cold = plan.coldStart;
    DummyRun out;
    if (plan.stages.empty()) return out;
    const std::vector<SkillDpsResult>& last = plan.stages.back().skills;
    t.steady.assign(last.size(), std::vector<double>(t.frames.size(), 0.0));
    for (std::size_t i = 0; i < last.size(); ++i) {
        t.skill = i;
        addSkill(t, plan, i, seconds);
    }
    dummy::ChanceRun chances(plan, t.frames.size(), t.rng);
    pauseForCasts(t, chances.castWindows(), last);
    play(t, chances);
    if (t.windowCap) capWindows(t.frames, static_cast<std::size_t>(t.uniform() * constants::kDamageCapFrames));
    out.capped = t.windowCap;
    readMeter(out, t.frames, seconds);
    for (const SkillDpsResult& r : last) {   // the Life swing and the cycle: the first skill that has one (your Life, your Rage)
        if (out.life.empty()) out.life = dummyLife(r, seconds);
        if (out.mana.empty()) out.mana = dummyMana(r, seconds, plan.coldStart, chances.mercuryInto());
        if (out.tracks.empty()) out.tracks = cycleTracks(r, seconds);
    }
    out.tracks.insert(out.tracks.end(), plan.tracks.begin(), plan.tracks.end());
    for (DummyTrack& track : chances.tracks()) out.tracks.push_back(std::move(track));
    return out;
}

DummyReport simulateDummy(const DummyPlan& plan, const DummySettings& settings) {
    DummyReport rep;
    rep.settings = settings;
    rep.settings.runs = std::max(1, settings.runs);
    if (!plan.stages.empty())
        for (const SkillDpsResult& r : plan.stages.back().skills) rep.averageDps += r.dps;
    std::vector<double> span, highest, last;
    for (int i = 0; i < rep.settings.runs; ++i) {
        DummyRun run = simulateDummyRun(plan, rep.settings, i);
        span.push_back(run.spanDps);
        highest.push_back(run.highest5s);
        last.push_back(run.last5s);
        if (i == 0) rep.first = std::move(run);
    }
    rep.span = spreadOf(std::move(span));
    rep.highest5s = spreadOf(std::move(highest));
    rep.last5s = spreadOf(std::move(last));
    return rep;
}

namespace {
DummyPlan planOf(const std::vector<const SkillDpsResult*>& skills) {
    std::vector<SkillDpsResult> copies;
    for (const SkillDpsResult* r : skills)
        if (r) copies.push_back(*r);
    return preBuffedPlan(std::move(copies));
}
} // namespace

DummyRun simulateDummyRun(const std::vector<const SkillDpsResult*>& skills, const DummySettings& settings, int run) {
    return simulateDummyRun(planOf(skills), settings, run);
}

DummyReport simulateDummy(const std::vector<const SkillDpsResult*>& skills, const DummySettings& settings) {
    return simulateDummy(planOf(skills), settings);
}

} // namespace tob
