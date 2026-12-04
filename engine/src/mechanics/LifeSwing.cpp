// Life over time while Life is lost and regained (Seething Silhouette, owner 2026-11-09:
// docs/review/seething-silhouette-questions.md 9, 15-17). Most Seething Spirit builds swing from low to high Life all the
// time: self-damage and Life costs take it, Regain gives it back. The "per 1% Missing Life" lines read the average.
#include "CalcContext.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace tob::calc {

// Simulated in small steps, 10 s at a time, until one stretch's average Life matches the last one's; the averages are
// that stretch's:
// - Self-damage: a share of current Life every interval (Ritual of Offering's 1% every 0.2 s).
// - Uses of the skill, evenly spaced: a flat Life cost and a share of current Life each ("Consumes X% of current Life
//   on skill use"); "per second" shares of current Life all the time. These are Life consumed; self-damage is not
//   (owner, ruling 15). The Seething Spirit's casts cost your Life too, as consumed (owner's recordings, 2026-11-09:
//   Warrior's "Consumes 2% of current Life when you use Attack Skills" took 2% for its casts while you were Disarmed).
// - Regain (owner, ruling 16; the Defences): every Regain Interval, its % of the missing Life at once, and the share
//   turned into Restoration Over Time as that % of the missing Life over 2 s in 0.1 s ticks, the first at once (owner's
//   clips, 2026-11-08). Regain needs a hit of yours unless Split Form makes it passive (`load.regains`).
// - Restores of a share of the missing Life every interval ("When inflicting Numbed, restores 3% Missing Life", owner
//   2026-12-04), the first one interval into the part.
// - The Seething Spirit's casts begin `spiritDelay` into the part (Fury's Onslaught's Spirit arrives 0.9 s into Berserk,
//   owner 2026-12-04: its Life costs from then, as its Rage).
// - Life Regeneration (the Defences), all the time.
// Life never drops below 1 (a cost cannot kill).
// The Berserk cycle (lifeCycle) runs the build-up and Berserk one after the other, each for its length, as one swing
// (owner's recording, 2026-11-09, Ritual of Offering: Life went 1332-1439 of 1491, down in Berserk, back up in the
// build-up); each part reads its own stretch of it. Regain waits while no hit lands and comes at the first
// hit after.
namespace {
constexpr double kStep = 0.01, kChunk = 10.0, kMaxRun = 3000.0, kTick = 0.1, kSettled = 1e-4;
constexpr double kLowShare = 0.35, kFullShare = 0.95;

struct Totals {
    double missing = 0.0, life = 0.0, consumed = 0.0, selfTaken = 0.0;
    int steps = 0, low = 0, full = 0;
};

LifeSwing averages(const Totals& tot) {
    LifeSwing out;
    if (tot.steps <= 0) return out;
    const double seconds = tot.steps * kStep;
    out.missingPercent = tot.missing / tot.steps;
    out.averageLife = tot.life / tot.steps;
    out.consumedPerSecond = tot.consumed / seconds;
    out.selfDamagePerSecond = tot.selfTaken / seconds;
    out.lowShare = static_cast<double>(tot.low) / tot.steps;
    out.fullShare = static_cast<double>(tot.full) / tot.steps;
    return out;
}

// Life over time in steps of kStep, one load at a time.
class LifeSim {
public:
    explicit LifeSim(const Defences& d)
        : d_(d), maxLife_(std::max(0.0, d.maxLife)), top_(std::max(0.0, d.unsealedLife)),
          regainEvery_(std::max(kStep, d.lifeRegainInterval)),
          ticks_(std::max(1, static_cast<int>(std::lround(d.regainRestorationSeconds / kTick)))), life_(top_),
          nextRegain_(regainEvery_) {}
    bool valid() const { return maxLife_ > 0.0 && top_ > 0.0; }
    double life() const { return life_; }
    double top() const { return top_; }
    // A part begins: its first self-damage and uses come one interval in.
    void begin(const LifeLoad& load) {
        const double t = step_ * kStep;
        nextSelf_ = t + load.selfDamageInterval;
        nextCast_ = load.casts > 0.0 ? t + 1.0 / load.casts : kMaxRun * 2.0;
        nextSpirit_ = load.spiritCasts > 0.0 ? t + load.spiritDelay + 1.0 / load.spiritCasts : kMaxRun * 2.0;
        nextRestore_ = load.restoreEvery > 0.0 ? t + load.restoreEvery : kMaxRun * 2.0;
    }
    void run(const LifeLoad& load, int steps, Totals& tot) {
        for (int i = 0; i < steps; ++i) advance(load, tot);
    }

private:
    void take(double amount, bool isConsumed, Totals& tot) {
        amount = std::clamp(amount, 0.0, std::max(0.0, life_ - 1.0));
        life_ -= amount;
        (isConsumed ? tot.consumed : tot.selfTaken) += amount;
    }
    void advance(const LifeLoad& load, Totals& tot) {
        const double t = ++step_ * kStep;
        take(load.perSecondShare / 100.0 * life_ * kStep, true, tot);
        life_ = std::min(top_, life_ + d_.lifeRegenPerSecond * kStep);
        if (load.selfDamageInterval > 0.0)
            for (; nextSelf_ <= t; nextSelf_ += load.selfDamageInterval) take(load.selfDamageShare / 100.0 * life_, false, tot);
        if (load.casts > 0.0)
            for (; nextCast_ <= t; nextCast_ += 1.0 / load.casts) take(load.perCastFlat + load.perCastShare / 100.0 * life_, true, tot);
        if (load.spiritCasts > 0.0)
            for (; nextSpirit_ <= t; nextSpirit_ += 1.0 / load.spiritCasts)
                take(load.spiritPerCastFlat + load.spiritPerCastShare / 100.0 * life_, true, tot);
        if (load.regains) {
            if (nextRegain_ <= t - 1.5 * kStep) nextRegain_ = t;   // waited while no hit landed: one at the first hit
            for (; nextRegain_ <= t; nextRegain_ += regainEvery_) {
                const double missing = top_ - life_;
                life_ += d_.lifeRegain / 100.0 * missing;
                if (d_.lifeRegainAsRestoration > 0.0)
                    restoring_.push_back({d_.lifeRegainAsRestoration / 100.0 * missing / ticks_, ticks_, nextRegain_});
            }
        }
        if (load.restoreEvery > 0.0)
            for (; nextRestore_ <= t; nextRestore_ += load.restoreEvery) life_ += load.restoreShare / 100.0 * (top_ - life_);
        for (Restoration& r : restoring_)
            for (; r.left > 0 && r.next <= t; r.next += kTick, --r.left) life_ += r.perTick;
        std::erase_if(restoring_, [](const Restoration& r) { return r.left <= 0; });
        life_ = std::min(life_, top_);
        tot.missing += (maxLife_ - life_) / maxLife_ * 100.0;
        tot.life += life_;
        tot.low += life_ < kLowShare * maxLife_ ? 1 : 0;   // Low and Full Life as the Config's switches (load/Config.cpp)
        tot.full += life_ >= kFullShare * maxLife_ ? 1 : 0;
        ++tot.steps;
    }

    struct Restoration {
        double perTick;
        int left;
        double next;
    };
    const Defences& d_;
    double maxLife_, top_, regainEvery_;
    int ticks_;
    double life_;
    long long step_ = 0;
    double nextSelf_ = 0.0, nextCast_ = 0.0, nextSpirit_ = 0.0, nextRestore_ = 0.0, nextRegain_;
    std::vector<Restoration> restoring_;
};
} // namespace

// One load for ever: 10 s stretches until one's average Life matches the last one's; the averages are that stretch's.
LifeSwing lifeSwing(const Defences& d, const LifeLoad& load) {
    LifeSim sim(d);
    if (!sim.valid()) return {};
    sim.begin(load);
    constexpr int kChunkSteps = static_cast<int>(kChunk / kStep);
    Totals tot;
    double last = -1.0;
    for (int chunk = 0; chunk * kChunk < kMaxRun; ++chunk) {
        tot = {};
        sim.run(load, kChunkSteps, tot);
        const double average = tot.life / tot.steps;
        if (chunk > 0 && std::abs(average - last) <= kSettled * sim.top()) break;
        last = average;
    }
    return averages(tot);
}

// The Berserk cycle: the build-up (`a`, `secondsA` long) then Berserk (`b`, `secondsB`), over and over, as one swing.
// Stretches of whole cycles (at least 10 s) until one's average Life matches the last one's; each part's averages are
// its own share of that stretch.
std::pair<LifeSwing, LifeSwing> lifeCycle(const Defences& d, const LifeLoad& a, double secondsA, const LifeLoad& b, double secondsB) {
    LifeSim sim(d);
    if (!sim.valid()) return {};
    const int stepsA = std::max(1, static_cast<int>(std::lround(secondsA / kStep)));
    const int stepsB = std::max(1, static_cast<int>(std::lround(secondsB / kStep)));
    const int cycles = std::max(1, static_cast<int>(std::ceil(kChunk / ((stepsA + stepsB) * kStep))));
    Totals ta, tb;
    double last = -1.0, ran = 0.0;
    for (int stretch = 0; ran < kMaxRun; ++stretch) {
        ta = tb = {};
        for (int c = 0; c < cycles; ++c) {
            sim.begin(a);
            sim.run(a, stepsA, ta);
            sim.begin(b);
            sim.run(b, stepsB, tb);
        }
        ran += cycles * (stepsA + stepsB) * kStep;
        const double average = (ta.life + tb.life) / (ta.steps + tb.steps);
        if (stretch > 0 && std::abs(average - last) <= kSettled * sim.top()) break;
        last = average;
    }
    return {averages(ta), averages(tb)};
}

std::vector<double> lifeTimeline(const Defences& d, const LifeLoad& a, double secondsA, const LifeLoad& b, double secondsB,
                                 double seconds, int fps, double firstA) {
    std::vector<double> out;
    LifeSim sim(d);
    const auto frames = static_cast<std::size_t>(std::max(0L, std::lround(seconds * fps)));
    auto steps = [](double s) { return s > 0.0 ? std::max(1, static_cast<int>(std::lround(s / kStep))) : 0; };
    const std::pair<const LifeLoad*, int> parts[] = {{&a, steps(secondsA)}, {&b, steps(secondsB)}};
    if (!sim.valid() || frames == 0 || parts[0].second + parts[1].second == 0) return out;
    out.reserve(frames);
    Totals tot;
    long long step = 0;
    for (bool first = true; out.size() < frames; first = false)
        for (const auto& [load, full] : parts) {
            const int length = first && load == &a && full > 0 ? std::max(1, steps(firstA)) : full;
            if (length == 0) continue;
            sim.begin(*load);
            for (int i = 0; i < length && out.size() < frames; ++i) {
                sim.run(*load, 1, tot);
                ++step;
                while (out.size() < frames && (static_cast<double>(out.size()) + 1.0) / fps <= static_cast<double>(step) * kStep + 1e-9)
                    out.push_back(sim.life());
            }
        }
    return out;
}

} // namespace tob::calc
