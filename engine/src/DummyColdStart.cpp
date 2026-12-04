// The Dummy tab's Cold Start (owner's rulings, 2026-11-09, docs/review/dummy-simulator-questions.md): you walk up to
// the dummy from town, so every combat state the calculation averages starts off and builds up as you hit. The run is
// cut into stretches; each stretch's calculation has every state at its value then (set through the Config, as the
// Config tab would), until all are at their Pre-buffed values.
//
// Modelled so far:
// - Each SkillDpsResult::coldRamps entry (Fervor, the Blessings): from 0, at its gain a second, in steps, up to the value
//   the Pre-buffed calculation held. The rates come from a calculation given the first pass's hits and casts a second
//   and crit chance, as the engine's own second pass is.
// - A skill's own buff stacks (a stack a hit, a use or every N s), from their ColdRamps as Fervor's. States the Dummy
//   rolls (SkillDpsResult::chanceStates, Cruelty's stacks among them) are left to their rolls, which start from none.
// - "Recently" conditions on Critical Strikes (ruling 1): off until the first crit lands (on average), then on while
//   the last 4 s held one. Other "recently" conditions on hits and uses are on from the first hit, as Pre-buffed.
// - "Recently" amounts a line reads, from none over the first 4 s (CalcContext::recentRamps, no rows); Numbed from none
//   at a stack a hit; the damaging ailments' stacks and damage from none over their ramp (Dummy.cpp, ailmentTracks).
// Curses by Preparation and buffs timed from a use or a cooldown are rolled states (DummyChance.cpp), cast at the
// first hit in both starts.
#include "DummyInternal.h"

#include "tob/Build.h"
#include "tob/GameData.h"
#include "tob/SkillDps.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace tob {

namespace {

constexpr int kMaxStages = 40;              // recalculations at most; the rest of the climb is coarser
constexpr double kRecently = 4.0;           // "recently": the last 4 s (owner)

// A state's value over time from the first hit.
struct Climb {
    std::string var;            // a Config var, or a flag when `flag`
    bool flag = false;
    std::string label;
    double held = 0.0, max = 0.0, perSecond = 0.0, step = 1.0, from = 0.0;   // from: when it starts (s)
    bool row = true;
    std::string group = "Buffs";
    double at(double t) const {
        if (flag) return t >= from ? 1.0 : 0.0;
        if (perSecond <= 0.0) return held;
        const double v = std::min(held, perSecond * std::max(0.0, t - from));
        return v >= held - 1e-9 ? held : std::floor(v / step + 1e-9) * step;
    }
    double full() const { return flag ? from : perSecond > 0.0 ? from + held / perSecond : 0.0; }
};

// "Recently" lines on Critical Strikes the build reads and holds on: off until the first crit.
std::vector<Climb> critRecently(const BuildState& b, const SkillDpsResult& r) {
    std::set<std::string> names;
    for (const Mod& m : b.mods.mods())
        for (const Condition& c : m.conditions)
            if (!c.flag.empty() && c.flag.find("recently") != std::string::npos && c.flag.find("crit") != std::string::npos &&
                b.config.flag(c.flag))
                names.insert(c.flag);
    const double crits = r.castsPerSecond * std::max(1.0, r.hitsPerCast) * std::clamp(r.critChance, 0.0, 1.0);
    std::vector<Climb> out;
    for (const std::string& n : names) {
        Climb c{n, true, n};
        // The first crit, on average; with too few crits to land one in every 4 s, as Pre-buffed (ASSUMED).
        c.from = crits * kRecently >= 1.0 ? 1.0 / crits : 0.0;
        if (c.from > 0.0) out.push_back(c);
    }
    return out;
}

// The calculation with the first pass's rates in the Config, for the ramps' gains a second (SkillDps.cpp's second pass).
std::vector<Climb> ramps(const GameData& data, nlohmann::json build, const SkillDpsResult& r) {
    nlohmann::json& vars = build["config"]["vars"];
    if (!vars.is_object()) vars = nlohmann::json::object();
    if (!vars.contains("hits per second")) vars["hits per second"] = r.castsPerSecond * std::max(1.0, r.hitsPerCast);
    if (!vars.contains("casts per second")) vars["casts per second"] = r.castsPerSecond;
    if (!vars.contains("crit chance")) vars["crit chance"] = r.critChance;
    if (!vars.contains("crit rolls per second")) vars["crit rolls per second"] = critRollsPerSecond(r);
    const SkillDpsResult probe = calculateMainSkillDps(loadBuild(data, build));
    std::vector<Climb> out;
    for (const ColdRamp& ramp : probe.coldRamps) {
        // A state the Dummy rolls (addChanceStates) starts from none in its rolls, not here.
        if (std::ranges::any_of(r.chanceStates, [&](const ChanceState& c) { return c.var == ramp.var; })) continue;
        // The value held is the Pre-buffed calculation's (the probe's rates may move it); the gain is the probe's.
        double held = ramp.held;
        for (const ColdRamp& own : r.coldRamps)
            if (own.var == ramp.var) held = own.held;
        if (held <= 0.0 || ramp.perSecond <= 0.0) continue;   // all of it at the first hit: as Pre-buffed
        Climb c{ramp.var, false, ramp.label, held, std::max(ramp.max, held), ramp.perSecond, std::max(1e-6, ramp.step)};
        c.row = ramp.row;
        c.group = ramp.group;
        out.push_back(std::move(c));
    }
    return out;
}

// The stretches' start times: each time a state moves, at most kMaxStages of them.
std::vector<double> stageTimes(const std::vector<Climb>& climbs, double seconds) {
    std::set<double> times{0.0};
    for (const Climb& c : climbs) {
        const double end = std::min(seconds, c.full());
        if (c.flag) times.insert(c.from);
        else
            for (double v = c.step; v < c.held - 1e-9; v += c.step) times.insert(c.from + v / c.perSecond);
        times.insert(end);
    }
    std::vector<double> out;
    for (double t : times)
        if (t < seconds && (out.empty() || t - out.back() >= 0.05)) out.push_back(t);
    if (static_cast<int>(out.size()) > kMaxStages) {   // evenly thinned, the first and last kept
        std::vector<double> thin;
        for (int i = 0; i < kMaxStages; ++i) thin.push_back(out[i * (out.size() - 1) / (kMaxStages - 1)]);
        out = std::move(thin);
    }
    return out;
}

} // namespace

namespace {
DummyPlan coldPlan(const GameData& data, const nlohmann::json& build, std::vector<SkillDpsResult> preBuffed, double seconds) {
    if (preBuffed.empty() || seconds <= 0.0) return preBuffedPlan(std::move(preBuffed));
    const SkillDpsResult& main = preBuffed.front();
    std::vector<Climb> climbs = ramps(data, build, main);
    for (Climb& c : critRecently(loadBuild(data, build), main)) climbs.push_back(std::move(c));
    if (climbs.empty()) return preBuffedPlan(std::move(preBuffed));   // nothing to build up
    // States that come whole at the first hit keep their full rows, as Pre-buffed.
    std::vector<DummyTrack> instant;
    for (const ColdRamp& ramp : main.coldRamps)
        if (std::ranges::none_of(climbs, [&](const Climb& c) { return c.var == ramp.var; }))
            if (ramp.row) instant.push_back(dummy::heldTrack(ramp));
    DummyPlan plan;
    const std::vector<double> times = stageTimes(climbs, seconds);
    double done = 0.0;   // when every state is at its Pre-buffed value
    for (const Climb& c : climbs) done = std::max(done, c.full());
    for (double t : times) {
        if (t >= done && !plan.stages.empty()) break;
        nlohmann::json at = build;
        nlohmann::json& config = at["config"];
        if (!config.is_object()) config = nlohmann::json::object();
        if (!config["vars"].is_object()) config["vars"] = nlohmann::json::object();
        if (!config["flags_off"].is_array()) config["flags_off"] = nlohmann::json::array();
        for (const Climb& c : climbs) {
            if (c.flag) {
                if (c.at(t) < 0.5) config["flags_off"].push_back(c.var);
            } else {
                config["vars"][c.var] = c.at(t);
            }
        }
        plan.stages.push_back({t, dummy::calculate(data, at, preBuffed.size())});
    }
    if (done < seconds) plan.stages.push_back({done, std::move(preBuffed)});
    else if (plan.stages.empty()) plan.stages.push_back({0.0, std::move(preBuffed)});
    // The timeline's rows: each state's value at each stretch.
    for (const Climb& c : climbs) {
        if (c.flag || !c.row) continue;   // "recently" lines stay modelled but get no row (owner, 2026-11-10)
        DummyTrack track{c.group, c.label, c.max, {}};
        for (const DummyStage& s : plan.stages) {
            const double v = c.at(s.from);
            if (track.steps.empty() || track.steps.back().second != v) track.steps.emplace_back(s.from, v);
        }
        plan.tracks.push_back(std::move(track));
    }
    plan.tracks.insert(plan.tracks.end(), instant.begin(), instant.end());
    return plan;
}
} // namespace

DummyPlan coldStartPlan(const GameData& data, const nlohmann::json& build, std::vector<SkillDpsResult> preBuffed, double seconds) {
    DummyPlan plan = coldPlan(data, build, std::move(preBuffed), seconds);
    plan.coldStart = true;
    // The damaging ailments build up from none (ruling 5).
    if (!plan.stages.empty() && !plan.stages.back().skills.empty()) {
        const std::vector<DummyTrack> ailments = dummy::ailmentTracks(plan.stages.back().skills.front(), true);
        std::erase_if(plan.tracks, [&](const DummyTrack& t) {
            return std::ranges::any_of(ailments, [&](const DummyTrack& a) { return a.name == t.name && a.group == t.group; });
        });
        plan.tracks.insert(plan.tracks.end(), ailments.begin(), ailments.end());
    }
    return plan;
}

} // namespace tob
