// What the Dummy's files share (Dummy.cpp, DummyColdStart.cpp, DummyChance.cpp).
#pragma once

#include "tob/Dummy.h"

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <deque>
#include <optional>
#include <random>
#include <vector>

namespace tob::dummy {

// The build's calculation: the main skill, or (parts > 1) each Full DPS part, in the plan's order.
std::vector<SkillDpsResult> calculate(const GameData& data, const nlohmann::json& build, std::size_t parts);

// A combat state's row as the plan shows it from the first hit: on/off rows (max 0) up, others at their value.
DummyTrack heldTrack(const ColdRamp& ramp);

// The damaging ailments on the dummy (Ignite, Wilt, Trauma; owner 2026-11-09, ruling 5): each one's stacks, whole from
// the first hit (Pre-buffed) or built up from none over its ramp (Cold Start).
std::vector<DummyTrack> ailmentTracks(const SkillDpsResult& r, bool cold);

// One run's chance-based states (DummyPlan::chances, DummyChance.cpp), played along with the run's hits in time order:
// the run tells it each use, hit and crit of the skill that published them, and asks what a skill's damage is scaled by
// at a moment. States with events of their own roll them ahead.
class ChanceRun {
public:
    ChanceRun(const DummyPlan& plan, std::size_t frames, std::mt19937_64& rng);
    bool empty() const { return live_.empty(); }
    // A skill's damage at time t is scaled by this (its DPS at the states' values now over at their averages).
    double scale(std::size_t skill, double t);
    // The skill's use, and its hits (each crit or not): their successes count from t (the next frame's start).
    // A use of `skill` landing at `t`: its `hits`, and its crit rolls (one a damage source: the use, each Spell Tangle
    // group, each Shadow; owner, 2026-12-04).
    void onUse(std::size_t skill, double t, int hits, const std::vector<bool>& crits);
    // Records each state's value in frame f, as its hits see it (its timeline row).
    void endFrame(std::size_t f);
    std::vector<DummyTrack> tracks() const;
    // The hand-cast buffs' cast animations in this run (start, end s from the first hit), in time order.
    const std::vector<std::pair<double, double>>& castWindows() const { return castWindows_; }
    // Where Rosa's Mercury cycle starts in this run (frames into it), when a Mercury Pts row rolled one; else none.
    std::optional<std::size_t> mercuryInto() const { return mercuryInto_; }

    // The skill whose uses, hits and crits drive the states: the main skill (the first), which published them.
    static constexpr std::size_t kSource = 0;

private:
    struct Live {
        const DummyChance* d = nullptr;
        std::vector<double> base;                    // each skill's DPS at the averages
        std::deque<std::pair<double, double>> live;  // stacks: (expires at, count), oldest first
        double count = 0.0, upUntil = -1e300, lastProc = -1e300;
        std::vector<double> ahead;                   // its own events' successes, rolled ahead
        std::size_t next = 0;
        DummyTrack track;
        double most = 0.0;
        std::vector<double> series;                  // Command: its value each frame of the run
        std::deque<double> pending;                  // successes of the run's uses, from the next frame
        std::vector<double> shown;                   // Growth: its row each frame (the series is Savage Growth's extra)
        std::vector<unsigned char> off;              // Breeze: the frames the Merged Magus is Reconjuring
        double offDps = 0.0;                         // the main skill's DPS then (the Magi not Merged)
    };
    void advance(Live& s, double t);
    double value(Live& s, double t);
    void proc(Live& s, double t);

    std::vector<Live> live_;
    std::vector<std::pair<double, double>> castWindows_;
    std::optional<std::size_t> mercuryInto_;
    std::mt19937_64& rng_;
    std::uniform_real_distribution<double> roll_{0.0, 1.0};
};

} // namespace tob::dummy
