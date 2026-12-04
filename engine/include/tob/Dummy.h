#pragma once

#include "tob/SkillDps.h"

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <optional>
#include <utility>
#include <vector>

namespace tob {

struct GameData;

// The Dummy simulator: a training-dummy run hit by hit, read as the game's damage meter reads it
// (docs/review/dummy-simulator-questions.md). The hits are built from the calculation's own passes, so many runs
// average the app's long-run DPS.
struct DummySettings {
    double seconds = 60.0;   // the run's length from the first hit (owner, 2026-11-09: 60 s by default)
    int runs = 200;
    std::uint64_t seed = 1;
    // The game's damage cap (owner, 2026-11-09: the Dummy tab's "Dummy damage cap"): 3T per player in every 6 frames,
    // window by window on the run's own hits, the windows counted from the first hit. The build's own Config cap is then
    // left out of the hits, so it is not taken twice.
    bool damageCap = false;
};

inline constexpr int kDummyFramesPerSecond = 30;
inline constexpr double kDummyWindowSeconds = 5.0;

// One row of the Dummy tab's timeline (owner, 2026-11-09): a part of Rehan's cycle, a buff or a debuff on the dummy, and
// when it is up. `steps` are (time, value) pairs, each value held from its time until the next: 1 or 0 for an effect that
// is up or not, the stack count or rating for one with a `max`.
struct DummyTrack {
    std::string group;   // "Berserk", "Buffs", "Enemy debuffs"
    std::string name;
    double max = 0.0;    // 0: up or not; else the most it reaches (the row's scale)
    std::vector<std::pair<double, double>> steps;
    // Its share of [0, seconds) spent up (stacks: its average value over its max).
    double uptime(double seconds) const;
};

// What a run is built from: the calculation in stretches, each from its time to the next one's (owner, 2026-11-09).
// Pre-buffed: one stretch, every buff as the app averages it from the first hit. Cold Start: from town, the build
// recalculated each time a combat state moves (coldStartPlan), until each is at its Pre-buffed value.
struct DummyStage {
    double from = 0.0;
    std::vector<SkillDpsResult> skills;   // the main skill, or each Full DPS part, in the same order in every stage
};
// A chance-based buff or debuff each run rolls (SkillDpsResult::chanceStates, owner 2026-11-10): the skills' DPS at a few
// of its values, the build recalculated with its Config var set; straight lines between them.
struct DummyChance {
    ChanceState state;
    std::vector<double> at;                 // its values, rising
    std::vector<std::vector<double>> dps;   // at each value, each skill's DPS
    // Command (owner, 2026-11-10): not rolled but stepped tick by tick from its sources (SkillDpsResult::command).
    std::optional<CommandGains> command;
    // A Spirit Magus' Growth (owner, 2026-11-10): its row stepped from its cycle; the DPS by Savage Growth's extra Growth.
    std::optional<MagusGrowthCycle> growth;
    // Iris's Vigilant Breeze (owner, 2026-11-10): the Merged Magus' Breeze stacks (its DPS at each count) or, for the
    // Reconjuring row, whether it is Reconjuring, from the Life loop's timeline.
    std::optional<VigilantTimeline> vigilant;
    // Order Calling's Overload (owner, 2026-11-10): up from each cast that gives it, stepped from its skills' casts.
    std::optional<OverloadCycle> overload;
    // Command with Overload stepped too: at each Overload value (0 down, 1 up, 2 a troop's first), each Command value's
    // DPS, the two together (a speed step can need both); empty without Overload.
    std::vector<std::vector<std::vector<double>>> byOverload;
};
struct DummyPlan {
    // A recorded run's hand casts (owner, 2026-11-10: comparing with a game recording): each hand-cast buff skill's cast
    // starts, s from the first hit. When set, they replace the Dummy's own casting of those skills.
    std::map<std::string, std::vector<double>> recordedCasts;
    std::vector<DummyStage> stages;
    std::vector<DummyTrack> tracks;   // the combat states' rows (the cycle's and the rolled states' rows come with each run)
    std::vector<DummyChance> chances;
    bool coldStart = false;           // rolled states start from none (Pre-buffed: at their usual count)
};

DummyPlan preBuffedPlan(std::vector<SkillDpsResult> skills);

// Rolls the main skill's chance-based buffs and debuffs in every run of the plan (owner, 2026-11-10: Cruelty's stacks,
// buffs on Critical Strike, Frantic Shadow, Deterioration, Wilt), instead of holding them at their averages. Recalculates
// the build two or three times for each. Call it after making the plan (Pre-buffed or Cold Start).
void addChanceStates(DummyPlan& plan, const GameData& data, const nlohmann::json& build);

// Cold Start (owner's rulings, 2026-11-09, docs/review/dummy-simulator-questions.md): from town, each combat state the
// calculation averages (SkillDpsResult::coldRamps; "crit recently" lines) starts off and builds up as you hit. `build`
// is the build file, `preBuffed` its calculation (the main skill, or each Full DPS part).
DummyPlan coldStartPlan(const GameData& data, const nlohmann::json& build, std::vector<SkillDpsResult> preBuffed, double seconds);

struct DummyRun {
    double total = 0.0;       // damage dealt in the run
    double spanDps = 0.0;     // "Average DPS in a span of time": the total over the whole seconds, at least 1
    double highest5s = 0.0;   // "Highest DPS in 5s": the best sliding 5 s window, over 5
    double last5s = 0.0;      // "Average DPS in 5s": the last 5 s, over 5
    std::vector<double> rolling5s;   // "Average DPS in 5s" at the end of each frame (30 a second)
    std::vector<double> frames;      // the damage landing in each frame
    // Current Life at the end of each frame, from full at the first hit; empty when Life holds steady (the engine models
    // Life over time only for Seething Silhouette's Life swing; Energy Shield stays full).
    std::vector<double> life;
    // Current Mana at the end of each frame, along Rosa's Mystic / Realm cycle (SkillDpsResult::manaCycle); empty otherwise.
    std::vector<double> mana;
    // Run with the dummy's damage cap: the meter's figures never read over its 15T a second (owner, 2026-11-09), the
    // span row in a run's first seconds included (it divides by whole seconds, so it would read up to 30T there).
    bool capped = false;
    std::vector<DummyTrack> tracks;   // the timeline: the cycle's rows, then the plan's
};

// Current Life over a run of `seconds` from the first hit, a value a frame (empty when Life holds steady).
std::vector<double> dummyLife(const SkillDpsResult& r, double seconds);
// Current Mana over a run of `seconds` along Rosa's Mana cycle, a value a frame (empty without one). `into`: the frames
// into the cycle the run starts at (the Mercury Pts row's roll); none: a Cold Start begins a Mystic phase, a Pre-buffed run
// begins as Realm of Mercury does.
std::vector<double> dummyMana(const SkillDpsResult& r, double seconds, bool coldStart, std::optional<std::size_t> into = {});

// What the meter shows `frames` frames after the first hit (the run stopped there: "Stop recounting").
struct DummyMeter {
    double seconds = 0.0;     // time since the first hit; the meter's Duration shows its whole seconds
    double total = 0.0, spanDps = 0.0, highest5s = 0.0, last5s = 0.0;
};
DummyMeter dummyMeterAt(const DummyRun& run, std::size_t frames);

struct DummySpread {
    double mean = 0.0, p5 = 0.0, p25 = 0.0, p50 = 0.0, p75 = 0.0, p95 = 0.0;
};

struct DummyReport {
    double averageDps = 0.0;   // the app's long-run average of the skills simulated (Pre-buffed)
    DummySettings settings;
    DummyRun first;            // run 0, with its 5 s series (the tab's chart)
    DummySpread span, highest5s, last5s;   // over all the runs
};

// One run of the plan's skills together, all starting at time 0; `run` picks the run's own random stream from the seed.
DummyRun simulateDummyRun(const DummyPlan& plan, const DummySettings& settings, int run);
// settings.runs runs, and the spread of their figures.
DummyReport simulateDummy(const DummyPlan& plan, const DummySettings& settings);

// The same, Pre-buffed, from the skills' calculations.
DummyRun simulateDummyRun(const std::vector<const SkillDpsResult*>& skills, const DummySettings& settings, int run);
DummyReport simulateDummy(const std::vector<const SkillDpsResult*>& skills, const DummySettings& settings);

// The 0-1 quantile of the values (linear between neighbours); sorts them.
double dummyQuantile(std::vector<double>& values, double q);

} // namespace tob
