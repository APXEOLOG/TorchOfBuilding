// The Dummy's chance-based buffs and debuffs (owner, 2026-11-10): what the calculation holds at its average though it
// comes by chance (SkillDpsResult::chanceStates: Cruelty's stacks, buffs on Critical Strike, Frantic Shadow,
// Deterioration and Wilt on the dummy) is rolled in each run, on the run's own uses, hits and crits (owner, 2026-11-10:
// as close to a game dummy run as possible): a crit that deals crit damage is the one that starts the buff. Each
// success adds its stacks for their duration, and each hit's damage is scaled by the build's DPS at the values then
// over its DPS at the averages. The DPS at each value comes from the build recalculated with the state's Config var set, at a few values
// (0, the average, the most), straight lines between them.
// A buff on crit reaches the whole hits that land before it ends (owner, 2026-11-10: the Dummy counts whole hits; the
// app's average keeps hits a second x its seconds).
// ASSUMED: the main skill's uses, hits and crits drive them (with Rehan's cycle, the Spirit's and Burst's too, as Cruelty's
// stacks count them); a use's successes count from its next use; Frantic Shadow's Shadow hits come evenly at their average
// rate (the run does not place Shadow hits apart); states scale the damage independently (their ratios multiply); a
// Pre-buffed run starts as if the fight had gone on before it (the usual count), a Cold Start run from none.
#include "CalcContext.h"
#include "CommandTicks.h"
#include "CommandTimeline.h"
#include "DummyInternal.h"

#include "tob/Build.h"
#include "tob/GameData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>

namespace tob {

namespace dummy {

std::vector<SkillDpsResult> calculate(const GameData& data, const nlohmann::json& build, std::size_t parts) {
    if (parts > 1) {
        std::vector<SkillDpsResult> out;
        for (FullDpsPart& p : calculateFullDps(data, build).parts) out.push_back(std::move(p.result));
        return out;
    }
    return {calculateMainSkillDps(loadBuild(data, build))};
}

namespace {

constexpr double kFps = kDummyFramesPerSecond;
constexpr double kCycleSpread = 600.0;   // s: a Pre-buffed run's point in the cast cycles is rolled over this
constexpr double kSettleSeconds = 120.0;   // s of fight laid out before a Pre-buffed run's first hit

// The skill's DPS at value v: straight lines between the values calculated, carried on past the last.
double dpsAt(const std::vector<double>& values, const std::vector<std::vector<double>>& dps, std::size_t skill, double v) {
    const auto at = [&](std::size_t i) { return skill < dps[i].size() ? dps[i][skill] : 0.0; };
    if (values.size() == 1) return at(0);
    std::size_t i = 1;
    while (i + 1 < values.size() && v > values[i]) ++i;
    const double x0 = values[i - 1], x1 = values[i];
    return x1 > x0 ? at(i - 1) + (at(i) - at(i - 1)) * (v - x0) / (x1 - x0) : at(i);
}
double dpsAt(const DummyChance& d, std::size_t skill, double v) { return dpsAt(d.at, d.dps, skill, v); }

// Successes of events at `eventsPerSecond` from `from` to `to` (s from the first hit), each rolling the chance. Events
// come on a grid moved back by `shift` s (a Pre-buffed run's point in the cycles, ChanceRun's constructor).
std::vector<double> rollProcs(const ChanceState& c, double from, double to, std::mt19937_64& rng, double shift) {
    std::vector<double> out;
    const double step = 1.0 / c.eventsPerSecond;
    double last = -std::numeric_limits<double>::infinity();
    std::uniform_real_distribution<double> roll(0.0, 1.0);
    for (auto i = static_cast<long>(std::ceil((from + shift) / step - 1e-9));; ++i) {
        const double t = static_cast<double>(i) * step - shift;
        if (t >= to) break;
        if (t - last < c.interval - 1e-9) continue;
        if (c.chance >= 1.0 || roll(rng) < c.chance) {
            out.push_back(t);
            last = t;
        }
    }
    return out;
}

// The buff skills cast by hand (owner, 2026-11-10), one at a time: each is cast once it is ready and nothing else is being
// cast (the first in slot order when two are), its cast animation takes its seconds (Dark Gate none, Machine Army its
// Cast Speed), what it gives comes at the cast's end. Each skill's cast ends, from `from` to `to` s. ASSUMED: its
// cooldown starts when the cast ends, and a skill without an animation still waits for another's.
using HandTimes = std::map<std::string, std::vector<double>>;
HandTimes handSchedule(const std::vector<HandCast>& casts, double from, double to, std::vector<std::pair<double, double>>* windows) {
    HandTimes out;
    std::vector<double> ready(casts.size(), from);
    double free = from;
    for (;;) {
        std::size_t next = casts.size();
        for (std::size_t i = 0; i < casts.size(); ++i)
            if (casts[i].cooldown > 0.0 && (next == casts.size() || ready[i] < ready[next] - 1e-9)) next = i;
        if (next == casts.size()) break;
        const double start = std::max(ready[next], free), end = start + casts[next].castSeconds;
        if (start >= to) break;
        free = std::max(free, end);
        out[casts[next].name].push_back(end);
        if (windows && end > start) windows->emplace_back(start, end);
        ready[next] = end + casts[next].cooldown;
    }
    return out;
}

const std::vector<double>* handTimesOf(const HandTimes& h, const std::string& skill) {
    const auto it = skill.empty() ? h.end() : h.find(skill);
    return it == h.end() ? nullptr : &it->second;
}

// Command each frame of a run (owner, 2026-11-10), from its 0.1 s ticks (three frames each: the lower value two, the
// higher one; CommandTicks.h). Before the first hit it has settled on its always-up gains, and on its bursts too in a
// Pre-buffed run (the Summon skill already cast on its cooldown); from the first hit the gains that need the troops to
// hit come in, and in a Cold Start the bursts start then. ASSUMED: the troops' first hit is the run's, and a Cold Start's
// first burst (Dark Gate cast) comes at it.
std::vector<double> commandSeries(const CommandGains& g, std::size_t frames, bool cold, double shift, const HandTimes& hand) {
    std::vector<double> out(frames, 0.0);
    std::vector<std::size_t> nextHand(g.bursts.size(), 0);
    constexpr long kSettle = 1200;   // ticks (120 s) before the first hit
    const auto ticksPerFrame = static_cast<long>(std::lround(command::kTick * kFps));
    double c = 0.0;
    for (long k = -kSettle; k * ticksPerFrame < static_cast<long>(frames); ++k) {
        const double t = static_cast<double>(k) * command::kTick;
        const bool fight = k >= 0;
        double burst = 0.0;
        for (std::size_t b = 0; b < g.bursts.size(); ++b) {
            const auto& [amount, every] = g.bursts[b];
            // A hand-cast skill's casts (its cast ends in this tick), else its cooldown's grid.
            if (const std::vector<double>* times = handTimesOf(hand, b < g.burstSkills.size() ? g.burstSkills[b] : "")) {
                for (auto& i = nextHand[b]; i < times->size() && (*times)[i] < t + command::kTick - 1e-9; ++i)
                    if ((*times)[i] >= t - 1e-9) burst += amount;
            } else if ((fight || !cold) && every > 0.0 &&
                       std::floor((t + shift) / every + 1e-9) != std::floor((t + shift - command::kTick) / every + 1e-9)) {
                burst += amount;
            }
        }
        const double low = command::tick(c, g.idle + (fight ? g.combat : 0.0), burst, g.cap);
        for (long i = 0; i < ticksPerFrame; ++i) {
            const long f = k * ticksPerFrame + i;
            if (f >= 0 && f < static_cast<long>(frames)) out[static_cast<std::size_t>(f)] = i + 1 < ticksPerFrame ? low : c;
        }
    }
    return out;
}

// A Spirit Magus' Growth each frame of a run (owner, 2026-11-10): `extra`, Savage Growth's buff (what the DPS goes by), and
// `shown`, the whole Growth for its row. The Empower Skill is cast at the first hit and on its cooldown, as its own on/off
// state. Savage Growth's buff: in a Cold Start the Magus' first uses earn it; Pre-buffed it starts at the first hit; then
// it lasts its seconds, falling in a straight line, and the uses after it earn it again. ASSUMED: uses at their average
// rate, Reconjuring not pausing the count (as the calculation).
void growthSeries(const MagusGrowthCycle& g, std::size_t frames, bool cold, double shift, const HandTimes& hand,
                  std::vector<double>& extra, std::vector<double>& shown) {
    const std::vector<double>* casts = handTimesOf(hand, g.empowerSkill);
    extra.assign(frames, 0.0);
    shown.assign(frames, g.base);
    const double earn = g.savageUsesPerSecond > 0.0 ? g.savageUses / g.savageUsesPerSecond : 0.0;
    const double period = g.savageSeconds + earn;
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f) / kFps;
        double e = 0.0;
        if (g.savageUses > 0.0 && g.savageSeconds > 0.0 && period > 0.0) {
            const double into = std::fmod(t, period) - (cold ? earn : 0.0);
            if (into >= 0.0 && into < g.savageSeconds) e = g.savageFrom + (g.savageTo - g.savageFrom) * into / g.savageSeconds;
        }
        bool empowered = g.empower > 0.0 && g.empowerCooldown > 0.0 && std::fmod(t + shift, g.empowerCooldown) < g.empowerSeconds;
        if (casts && g.empower > 0.0)
            empowered = std::ranges::any_of(*casts, [&](double c) { return c <= t + 1e-9 && t < c + g.empowerSeconds; });
        extra[f] = e;
        shown[f] = std::clamp(g.base + e + (empowered ? g.empower : 0.0), 100.0, 1000.0);
    }
}

// The Life loop's frame for a run's frame f: from the merge in a Cold Start (ASSUMED: the Trait Skill cast at the first
// hit), Pre-buffed from a point of its settled part the run rolled (`phase`, 0-1: the fight went on before, so any point of
// its cycle); past its end it goes round its settled part again.
std::size_t vigilantFrame(const VigilantTimeline& v, std::size_t f, bool cold, double phase) {
    const std::size_t n = v.stacks.size(), settled = std::min(n - 1, static_cast<std::size_t>(std::lround(v.settledFrom * kFps)));
    const auto start = settled + static_cast<std::size_t>(phase * static_cast<double>(n - settled - 1));
    const std::size_t i = (cold ? 0 : start) + f;
    return i < n ? i : settled + (i - settled) % std::max<std::size_t>(1, n - settled);
}

// Overload each frame of a run (owner, 2026-11-10: it comes only when a skill that gives it is cast or triggered, Moto1_Test's
// Dark Gate and Machine Army): each such skill is cast at the first hit and on its cooldown, as its own on/off state; a cast
// with Order Calling ready gives Overload for its seconds and puts Order Calling on its cooldown. 1: up, 2: a troop's first
// (All In; a refresh loses it), 0: down. Pre-buffed the fight went on before: it starts `before` s earlier (the run rolls it,
// so any point of the cycle); in a Cold Start the troops' first Overload is at the first hit.
std::vector<double> overloadSeries(const OverloadCycle& o, std::size_t frames, bool cold, double before, double shift,
                                   const HandTimes& hand) {
    std::vector<double> out(frames, 0.0);
    const double end = static_cast<double>(frames) / kFps, from = cold ? 0.0 : -before;
    std::vector<double> casts;
    for (std::size_t j = 0; j < o.casts.size(); ++j)
        if (const std::vector<double>* times = handTimesOf(hand, j < o.skills.size() ? o.skills[j] : "")) {
            for (double t : *times)
                if (t >= from && t < end) casts.push_back(t);
        } else if (const double c = o.casts[j]; c > 0.0)
            for (auto k = static_cast<long>(std::ceil((from + shift) / c - 1e-9)); static_cast<double>(k) * c - shift < end; ++k)
                casts.push_back(static_cast<double>(k) * c - shift);
    std::ranges::sort(casts);
    double ready = from, upUntil = -1e300;
    bool firstGain = cold;
    for (const double t : casts) {
        if (t < ready - 1e-9) continue;
        ready = t + o.cooldown;
        const bool refresh = upUntil > t;
        const double value = firstGain && !refresh && o.firstDiffers ? 2.0 : 1.0;
        firstGain = false;
        upUntil = t + o.seconds;
        for (auto f = static_cast<long>(std::ceil(std::max(0.0, t) * kFps - 1e-6)); f < static_cast<long>(frames) && static_cast<double>(f) / kFps < upUntil; ++f)
            out[static_cast<std::size_t>(f)] = value;
    }
    return out;
}

// Blur's Rating each frame of a run (CalcContext::blur): gained at 100, it falls `decay` a second; with Valerie's refresh it
// is back at 100 every `cycle` s, otherwise it ends at 0 and is gained again `cycle` s after it was gained (at once with a
// source that keeps firing, after the gap with "Gains Blur for N s after losing Blur"). `into`: how far into its cycle the
// run starts (Pre-buffed rolls it; ASSUMED: a Cold Start gains Blur at the first hit).
std::vector<double> blurSeries(double decay, double cycle, bool refreshed, std::size_t frames, double into) {
    std::vector<double> out(frames, 0.0);
    if (decay <= 0.0 || cycle <= 0.0) return out;
    const double lasts = constants::kMaxBlurRating / decay;
    for (std::size_t f = 0; f < frames; ++f) {
        const double tau = std::fmod(static_cast<double>(f) / kFps + into, cycle);
        out[f] = refreshed || tau < lasts ? std::max(0.0, constants::kMaxBlurRating - decay * tau) : 0.0;
    }
    return out;
}

// Ice-Fire Radiance's share left (%) each frame (SkillDps.cpp frostfireBlend): full at each Frostfire Rampage's end, down to 0
// over `falloff` s. Rampage starts every `cycle` s on the grid its own on/off row uses (moved back by `shift`) and lasts
// `duration`; a Cold Start has no Rampage before its first.
std::vector<double> radianceSeries(double cycle, double duration, double falloff, std::size_t frames, double shift, bool cold) {
    std::vector<double> out(frames, 0.0);
    if (cycle <= 0.0 || falloff <= 0.0) return out;
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f) / kFps;
        double since = std::fmod(t + shift, cycle);
        if (since < 0.0) since += cycle;
        if (since < duration) {
            if (cold && t < duration) continue;
            since += cycle;   // the last Rampage's end
        }
        out[f] = std::max(0.0, 1.0 - (since - duration) / falloff) * 100.0;
    }
    return out;
}

} // namespace

std::vector<std::pair<double, double>> settledCommandOverload(const SkillDpsResult& r, double seconds) {
    if (!r.command) return {};
    const auto frames = static_cast<std::size_t>(seconds * kFps);
    const HandTimes hand = handSchedule(r.handCasts, -kSettleSeconds, seconds, nullptr);
    const std::vector<double> command = commandSeries(*r.command, frames, false, 0.0, hand);
    std::vector<double> overload(frames, 0.0);
    if (r.overload && !r.overload->casts.empty()) overload = overloadSeries(*r.overload, frames, false, kSettleSeconds, 0.0, hand);
    std::vector<std::pair<double, double>> out(frames);
    for (std::size_t f = 0; f < frames; ++f) out[f] = {command[f], overload[f]};
    return out;
}

ChanceRun::ChanceRun(const DummyPlan& plan, std::size_t frames, std::mt19937_64& rng) : rng_(rng) {
    if (plan.stages.empty() || plan.stages.back().skills.empty()) return;
    const std::size_t skills = plan.stages.back().skills.size();
    const double seconds = static_cast<double>(frames) / kFps;
    std::map<std::string, std::vector<double>> before;   // a stream's successes before the first hit, shared
    double vigilantPhase = -1.0;
    // Pre-buffed, the fight went on before the run (owner, 2026-11-10): the run starts at a point of the skills' cast cycles
    // it rolls, the same for every cycle (Empower Skills and Warcries, Preparation's curses, Command's bursts, Overload),
    // so a skill's cast still lines up with what it gives. A Cold Start's casts start at the first hit.
    const double shift = plan.coldStart ? 0.0 : roll_(rng_) * kCycleSpread;
    // The hand-cast buff skills' casts: from the first hit in a Cold Start, Pre-buffed from a rolled point before it.
    const double castsFrom = plan.coldStart ? 0.0 : -(kSettleSeconds + shift);
    HandTimes hand = handSchedule(plan.stages.back().skills.front().handCasts, castsFrom, seconds, &castWindows_);
    // A recorded run's casts (DummyPlan::recordedCasts) in place of the Dummy's own: what each gives at the cast's end.
    for (const HandCast& h : plan.stages.back().skills.front().handCasts)
        if (const auto rec = plan.recordedCasts.find(h.name); rec != plan.recordedCasts.end()) {
            std::vector<double>& ends = hand[h.name];
            ends.clear();
            std::erase_if(castWindows_, [&](const auto& w) { return std::abs(w.second - w.first - h.castSeconds) < 1e-9; });
            for (double start : rec->second) {
                ends.push_back(start + h.castSeconds);
                if (h.castSeconds > 0.0) castWindows_.emplace_back(start, start + h.castSeconds);
            }
        }
    std::ranges::sort(castWindows_);
    if (plan.chances.empty()) return;
    // Picks (Miraculous Gain, owner 2026-12-04): the stream's events are rolled once, each with one roll that picks the
    // state owning that share of it, so an event gives one pick. Pre-buffed, from kPickBefore s before the first hit.
    struct Picks {
        std::vector<std::pair<double, double>> events;   // (time, roll)
        double used = 0.0;                               // the shares the states so far own
    };
    std::map<std::string, Picks> picks;
    constexpr double kPickBefore = 60.0;
    for (const DummyChance& d : plan.chances) {
        const ChanceState& c = d.state;
        Live s;
        s.d = &d;
        for (std::size_t k = 0; k < skills; ++k) s.base.push_back(dpsAt(d, k, c.held));
        s.track = {c.group, c.label, 0.0, {}};
        if (d.vigilant && !d.vigilant->stacks.empty()) {
            s.base.clear();   // the app's DPS: the average over the loop, Reconjuring in
            for (std::size_t k = 0; k < skills; ++k) s.base.push_back(plan.stages.back().skills[k].dps);
            const bool row = c.onOff;   // the Reconjuring row; else the Breeze stacks
            if (vigilantPhase < 0.0) vigilantPhase = roll_(rng_);   // one point of the loop for both rows
            for (std::size_t f = 0; f < frames; ++f) {
                const std::size_t i = vigilantFrame(*d.vigilant, f, plan.coldStart, vigilantPhase);
                s.series.push_back(row ? d.vigilant->reconjuring[i] : d.vigilant->stacks[i]);
                if (!row) s.off.push_back(d.vigilant->reconjuring[i]);
            }
            s.offDps = d.vigilant->plainDps;
            live_.push_back(std::move(s));
            continue;
        }
        if (d.overload) {
            s.base.clear();   // the app's DPS: the average over its time up and down
            for (std::size_t k = 0; k < skills; ++k) s.base.push_back(plan.stages.back().skills[k].dps);
            s.series = overloadSeries(*d.overload, frames, plan.coldStart,
                                      120.0 + roll_(rng_) * (d.overload->cooldown + std::ranges::max(d.overload->casts)), shift, hand);
            for (double v : s.series) s.shown.push_back(std::min(1.0, v));
            live_.push_back(std::move(s));
            continue;
        }
        if (d.growth) {
            s.base.clear();   // the app's DPS: it is the average over the Growth's states
            for (std::size_t k = 0; k < skills; ++k) s.base.push_back(plan.stages.back().skills[k].dps);
            growthSeries(*d.growth, frames, plan.coldStart, shift, hand, s.series, s.shown);
            live_.push_back(std::move(s));
            continue;
        }
        if (c.event == "blur") {
            const SkillDpsResult& r = plan.stages.back().skills.front();
            s.series = blurSeries(r.blurDecay, r.blurCycle, r.blurRefreshed, frames, plan.coldStart ? 0.0 : roll_(rng_) * r.blurCycle);
            live_.push_back(std::move(s));
            continue;
        }
        if (c.event == "numbed") {   // the cycle from a use both Numbs land on (Cold Start), or from a rolled point
            const SkillDpsResult& r = plan.stages.back().skills.front();
            const auto& cycle = r.numbedCycle;
            s.base.assign(skills, 0.0);   // the average over the cycle
            for (const auto& [stacks, share] : calc::numbedShares(cycle))
                for (std::size_t k = 0; k < skills; ++k) s.base[k] += share * dpsAt(d, k, stacks);
            const double into = plan.coldStart ? 0.0 : roll_(rng_) * cycle.seconds;
            for (std::size_t f = 0; f < frames; ++f) {
                const double t = std::fmod(into + static_cast<double>(f) / kFps + 1e-6, cycle.seconds);
                double held = cycle.steps.back().second;
                for (const auto& [from, stacks] : cycle.steps)
                    if (from <= t) held = stacks;
                s.series.push_back(held);
            }
            live_.push_back(std::move(s));
            continue;
        }
        if (c.event == "mercury") {   // the cycle from a Mystic phase's start (Cold Start), or from a rolled point
            // A Realm that never ends (manaCycleRepeats false) runs once and holds its last frame; Pre-buffed starts it at
            // Realm's start, as dummyMana does.
            const SkillDpsResult& skill = plan.stages.back().skills.front();
            const std::vector<float>& cycle = skill.mercuryCycle;
            const bool repeats = skill.manaCycleRepeats || skill.manaCycle.empty();
            const std::size_t into = plan.coldStart ? std::size_t{0}
                                     : repeats      ? static_cast<std::size_t>(roll_(rng_) * static_cast<double>(cycle.size()))
                                                    : std::min(skill.manaCycleMysticFrames, cycle.size() - 1);
            mercuryInto_ = into;   // the run's Mana follows the same cycle (dummyMana)
            for (std::size_t f = 0; f < frames; ++f)
                s.series.push_back(repeats ? cycle[(f + into) % cycle.size()] : cycle[std::min(f + into, cycle.size() - 1)]);
            live_.push_back(std::move(s));
            continue;
        }
        if (c.event == "frostfire") {
            s.series = radianceSeries(1.0 / c.eventsPerSecond, c.seconds, c.interval, frames, shift, plan.coldStart);
            live_.push_back(std::move(s));
            continue;
        }
        if (d.command) {
            if (!d.byOverload.empty()) {   // with Overload: the app's DPS, the fight's average of the two together
                s.base.clear();
                for (std::size_t k = 0; k < skills; ++k) s.base.push_back(plan.stages.back().skills[k].dps);
            }
            s.series = commandSeries(*d.command, frames, plan.coldStart, shift, hand);
            live_.push_back(std::move(s));
            continue;
        }
        if (c.event == "pick") {
            auto [it, fresh] = picks.try_emplace(c.stream);
            if (fresh) {
                ChanceState every = c;
                every.chance = 1.0;
                every.interval = 0.0;
                for (double t : rollProcs(every, plan.coldStart ? 0.0 : -kPickBefore, seconds, rng, shift))
                    it->second.events.emplace_back(t, roll_(rng_));
            }
            const double from = it->second.used;
            it->second.used += c.chance;
            for (const auto& [t, u] : it->second.events)
                if (u >= from && u < from + c.chance) {
                    if (t < 0.0) proc(s, t);
                    else s.ahead.push_back(t);
                }
            live_.push_back(std::move(s));
            continue;
        }
        // A hand-cast buff skill's state: up from each of its casts.
        if (const std::vector<double>* casts = c.event.empty() && c.onOff ? handTimesOf(hand, c.label) : nullptr) {
            for (double t : *casts)
                if (t < 0.0) proc(s, t);
                else s.ahead.push_back(t);
            live_.push_back(std::move(s));
            continue;
        }
        // Pre-buffed: the fight before the first hit, at the average rate, so the run starts at the usual count.
        if (!plan.coldStart) {
            const std::string key = std::format("{}|{}|{}|{}", c.stream.empty() ? c.var : c.stream, c.eventsPerSecond, c.chance, c.interval);
            auto [it, fresh] = before.try_emplace(key);
            if (fresh) it->second = rollProcs(c, -(c.seconds + c.interval), 0.0, rng, shift);
            for (double t : it->second) proc(s, t);
        }
        if (c.event.empty()) s.ahead = rollProcs(c, 0.0, seconds, rng, shift);
        live_.push_back(std::move(s));
    }
    // Artificial Moon: the Growth row takes the Breeze stacks of the moment in place of their average.
    const auto growth = std::ranges::find_if(live_, [](const Live& s) { return s.d->growth.has_value(); });
    const auto breeze = std::ranges::find_if(live_, [](const Live& s) { return !s.off.empty(); });
    if (growth != live_.end() && breeze != live_.end() && growth->d->growth->perBreeze > 0.0)
        for (std::size_t f = 0; f < growth->shown.size() && f < breeze->series.size(); ++f)
            growth->shown[f] = std::clamp(growth->shown[f] + growth->d->growth->perBreeze * (breeze->series[f] - growth->d->growth->breezeHeld), 100.0, 1000.0);
}

void ChanceRun::advance(Live& s, double t) {
    for (;;) {   // the successes due by t, earliest first: its own events' and the run's uses'
        const double own = s.next < s.ahead.size() ? s.ahead[s.next] : std::numeric_limits<double>::infinity();
        const double used = s.pending.empty() ? std::numeric_limits<double>::infinity() : s.pending.front();
        if (std::min(own, used) > t) break;
        if (own <= used) ++s.next;
        else s.pending.pop_front();
        proc(s, std::min(own, used));
    }
    while (!s.live.empty() && s.live.front().first <= t) {
        s.count -= s.live.front().second;
        s.live.pop_front();
    }
}

double ChanceRun::value(Live& s, double t) {
    if (!s.series.empty())
        return s.series[std::min(s.series.size() - 1, static_cast<std::size_t>(std::max(0.0, t * kFps + 1e-6)))];
    advance(s, t);
    if (s.d->state.onOff) return s.upUntil > t ? 1.0 : 0.0;
    return std::max(0.0, s.count);
}

// A success at t. ASSUMED: at the most stacks, a success adds only what fits.
void ChanceRun::proc(Live& s, double t) {
    const ChanceState& c = s.d->state;
    if (t - s.lastProc < c.interval - 1e-9) return;
    s.lastProc = t;
    if (c.onOff) {
        s.upUntil = std::max(s.upUntil, t + c.seconds);
        return;
    }
    advance(s, t);
    const double n = c.max > 0.0 ? std::min(c.perProc, std::max(0.0, c.max - s.count)) : c.perProc;
    if (n <= 0.0) return;
    s.live.emplace_back(t + c.seconds, n);
    s.count += n;
}

double ChanceRun::scale(std::size_t skill, double t) {
    // Command stepped with Overload: its row's DPS is read at Overload's value of the moment, and Overload's own row
    // then adds nothing.
    Live* overload = nullptr;
    bool joint = false;
    for (Live& s : live_) {
        if (s.d->overload) overload = &s;
        if (!s.d->byOverload.empty()) joint = true;
    }
    if (!overload) joint = false;
    double k = 1.0;
    for (Live& s : live_) {
        if (skill >= s.base.size() || s.base[skill] <= 0.0) continue;
        if (joint && s.d->overload) continue;
        if (joint && !s.d->byOverload.empty()) {
            const auto& tables = s.d->byOverload;
            const auto o = std::min(tables.size() - 1, static_cast<std::size_t>(std::lround(std::max(0.0, value(*overload, t)))));
            k *= std::max(0.0, dpsAt(s.d->at, tables[o], skill, value(s, t))) / s.base[skill];
            continue;
        }
        // Reconjuring: the Merged Magus deals nothing; the main skill's DPS is the other Magi's.
        if (!s.off.empty() && skill == kSource &&
            s.off[std::min(s.off.size() - 1, static_cast<std::size_t>(std::max(0.0, t * kFps + 1e-6)))]) {
            k *= s.offDps / s.base[skill];
            continue;
        }
        k *= std::max(0.0, dpsAt(*s.d, skill, value(s, t))) / s.base[skill];
    }
    return k;
}

void ChanceRun::onUse(std::size_t skill, double t, int hits, const std::vector<bool>& crits) {
    if (skill != kSource) return;
    for (Live& s : live_) {
        const ChanceState& c = s.d->state;
        if (c.event == "use") {
            if (c.chance >= 1.0 || roll_(rng_) < c.chance) s.pending.push_back(t);
        } else if (c.event == "hit") {
            for (int i = 0; i < hits; ++i)
                if (c.chance >= 1.0 || roll_(rng_) < c.chance) s.pending.push_back(t);
        } else if (c.event == "crit") {   // each crit roll that crits (the engine's crit rolls x crit chance)
            for (const bool crit : crits)
                if (crit) s.pending.push_back(t);
        }
    }
}

void ChanceRun::endFrame(std::size_t f) {
    const double t = static_cast<double>(f) / kFps;
    for (Live& s : live_) {
        double v = s.shown.empty() ? value(s, t) : s.shown[std::min(f, s.shown.size() - 1)];
        if (!s.d->state.onOff && s.d->state.max > 0.0) v = std::min(v, s.d->state.max);
        if (s.track.steps.empty() || s.track.steps.back().second != v) s.track.steps.emplace_back(static_cast<double>(f) / kFps, v);
        s.most = std::max(s.most, v);
    }
}

std::vector<DummyTrack> ChanceRun::tracks() const {
    std::vector<DummyTrack> out;
    for (const Live& s : live_) {
        DummyTrack t = s.track;
        if (!s.d->state.onOff) t.max = s.d->state.max > 0.0 ? s.d->state.max : std::max(1.0, s.most);
        out.push_back(std::move(t));
    }
    return out;
}

} // namespace dummy

void addChanceStates(DummyPlan& plan, const GameData& data, const nlohmann::json& build) {
    if (plan.stages.empty() || plan.stages.back().skills.empty()) return;
    const std::vector<SkillDpsResult>& last = plan.stages.back().skills;
    std::vector<ChanceState> states = last.front().chanceStates;
    // Command (owner, 2026-11-10): its row, stepped from its sources; recalculated at its steps.
    const std::optional<CommandGains> command = last.front().command;
    const std::optional<MagusGrowthCycle> growth = last.front().magusGrowth;
    if (growth) states.push_back({"savage growth extra", "Growth", "Buffs", "", 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 0.0, false, "growth"});
    const std::optional<VigilantTimeline> vigilant = last.front().vigilant;
    double mostBreeze = 0.0;
    if (vigilant) {
        for (float v : vigilant->stacks) mostBreeze = std::max(mostBreeze, static_cast<double>(v));
        states.push_back({"breeze stacks", "Breeze", "Buffs", "", vigilant->held, std::ceil(mostBreeze), 1.0, 1.0, 1.0, 1.0, 0.0, false, "breeze"});
        states.push_back({"reconjuring", "Reconjuring", "Buffs", "", 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 0.0, true, "reconjuring"});
    }
    const std::optional<OverloadCycle> overload = last.front().overload;
    if (overload && !overload->casts.empty())
        states.push_back({"overload up", "Overload", "Buffs", "", 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 0.0, true, "overload"});
    if (command) states.push_back({"command", "Command", "Buffs", "", command->average, command->cap, 1.0, 1.0, 1.0, 1.0, 0.0, false, "command"});
    // Blur (owner, 2026-11-10): its Rating stepped along its cycle; the DPS at a few Ratings ("while Blur is active" from
    // the least).
    if (last.front().blurDecay > 0.0)
        states.push_back({"blur rating", "Blur", "Buffs", "", last.front().blurRating, constants::kMaxBlurRating, 1.0, 1.0, 1.0, 1.0, 0.0, false, "blur"});
    // Rosa's Mercury Pts (owner, 2026-11-11): stepped along the Mystic / Realm cycle for "for every Mercury Pt you have"
    // (one additional multiplier: the DPS is a straight line in the Pts). Realm's own effects stay averaged.
    if (!last.front().mercuryCycle.empty())
        states.push_back({"mercury pts", "Mercury Pts", "Buffs", "", last.front().mercuryPtsHeld, last.front().mercuryPtsMax, 1.0, 1.0, 1.0, 1.0,
                          0.0, false, "mercury"});
    // Numbed on a trigger's beat (owner, 2026-11-25): its count stepped along its cycle.
    const BuildState::NumbedCycle& numbed = last.front().numbedCycle;
    if (!numbed.steps.empty())
        states.push_back({"numbed stacks", "Numbed", "Enemy debuffs", "", numbed.steps.front().second, 10.0, 1.0, 1.0, 1.0, 1.0, 0.0, false, "numbed"});
    const bool windowCap = std::ranges::any_of(last, [](const SkillDpsResult& r) { return r.cappedWindows > 0.0; });
    for (const ChanceState& c : states) {
        if (c.eventsPerSecond <= 0.0 || c.chance <= 0.0 || c.seconds <= 0.0 || c.var.empty()) continue;
        std::vector<double> values{0.0};
        if (c.event == "overload") {
            values = {0.0, 1.0};
            if (overload->firstDiffers) values.push_back(2.0);
        } else if (c.event == "reconjuring") {
            values.clear();
        } else if (c.event == "breeze") {
            for (int n = 1; n <= static_cast<int>(std::ceil(mostBreeze)); ++n) values.push_back(n);
        } else if (c.event == "blur") {
            values = {0.0, 0.001, 25.0, 50.0, 75.0, constants::kMaxBlurRating};
        } else if (c.event == "numbed") {
            values.clear();
            for (const auto& [stacks, share] : calc::numbedShares(numbed)) values.insert(values.begin(), stacks);
        } else if (c.event == "mercury") {
            values = {0.0, c.max};
        } else if (c.event == "frostfire") {
            values = {0.0, 100.0};   // Radiance is one additional multiplier: the DPS is a straight line in it
        } else if (c.event == "growth") {
            values = growth->steps;
        } else if (c.event == "command") {
            values.push_back(c.held);
            for (double step : command->steps) values.insert(values.end(), {step - 0.01, step});
            values.push_back(c.max);
            std::ranges::sort(values);
            values.erase(std::unique(values.begin(), values.end(), [](double a, double b) { return std::abs(a - b) < 1e-6; }), values.end());
            std::erase_if(values, [&](double v) { return v < 0.0 || v > c.max + 1e-9; });
        } else if (c.onOff) {
            values.push_back(1.0);
        } else {
            const double top = c.max > 0.0 ? c.max : std::max(c.perProc, std::ceil(c.held * 3.0));
            if (c.held > 0.0 && c.held < top) values.push_back(c.held);
            values.push_back(top);
        }
        DummyChance d{c, {}, {}, c.event == "command" ? command : std::nullopt, c.event == "growth" ? growth : std::nullopt,
                      c.event == "breeze" || c.event == "reconjuring" ? vigilant : std::nullopt,
                      c.event == "overload" ? overload : std::nullopt};
        for (double v : values) {
            nlohmann::json at = build;
            nlohmann::json& config = at["config"];
            if (!config.is_object()) config = nlohmann::json::object();
            if (!config["vars"].is_object()) config["vars"] = nlohmann::json::object();
            config["vars"][c.var] = v;
            std::vector<double> dps;
            // The run caps its own windows: the hits' sizes before the cap (Numbed's dips are shorter than most windows).
            for (const SkillDpsResult& r : dummy::calculate(data, at, last.size())) dps.push_back(c.event == "numbed" && windowCap ? r.uncappedDps : r.dps);
            d.at.push_back(v);
            d.dps.push_back(std::move(dps));
        }
        // Command with Overload: each Command value again at each Overload value, the two set together.
        if (c.event == "command" && overload && !overload->casts.empty()) {
            const int overloadValues = overload->firstDiffers ? 3 : 2;
            d.byOverload.assign(overloadValues, {});
            for (int o = 0; o < overloadValues; ++o)
                for (double v : d.at) {
                    nlohmann::json at = build;
                    nlohmann::json& config = at["config"];
                    if (!config.is_object()) config = nlohmann::json::object();
                    if (!config["vars"].is_object()) config["vars"] = nlohmann::json::object();
                    config["vars"][c.var] = v;
                    config["vars"]["overload up"] = o;
                    std::vector<double> dps;
                    for (const SkillDpsResult& r : dummy::calculate(data, at, last.size())) dps.push_back(r.dps);
                    d.byOverload[o].push_back(std::move(dps));
                }
        }
        if (d.at.empty()) {   // a row alone (an Empower Skill's Growth: its own state scales the damage)
            d.at.push_back(0.0);
            d.dps.emplace_back();
            for (const SkillDpsResult& r : last) d.dps.back().push_back(r.dps);
        }
        // Its row comes from the rolls now, not the plan.
        std::erase_if(plan.tracks, [&](const DummyTrack& t) { return t.name == c.label; });
        plan.chances.push_back(std::move(d));
    }
}

} // namespace tob
