// Command's 0.1 s ticks (tlidb Synthetic Troop manual; owner, 2026-11-03/04, measured from the owner's recording), shared
// by the load's average (load/Minions.cpp) and the Dummy's tick-by-tick Command (DummyChance.cpp).
#pragma once

#include <algorithm>
#include <cmath>

namespace tob::command {

inline constexpr double kReturn = 13.0, kReturnPerTen = 7.0;   // a second: 13, +7 for every whole 10 points
inline constexpr double kTick = 0.1;
inline constexpr double kShareAfterGain = 1.0 / 3.0;   // within a tick the lower value shows two thirds of the time

// One tick: a burst lands, a tenth of the return comes off, then a tenth of the gain goes on. Returns the lower value
// (after the return); `c` is left at the higher one (after the gain).
inline double tick(double& c, double gainPerSecond, double burst, double cap) {
    c = std::min(c + burst, cap);
    const double back = c > 0.0 ? kReturn + kReturnPerTen * std::floor(c / 10.0) : 0.0;
    const double low = std::max(c - back * kTick, 0.0);
    c = std::min(low + gainPerSecond * kTick, cap);
    return low;
}

} // namespace tob::command
