// Command and Overload through a settled fight (owner, 2026-11-10), shared by the app's DPS (SkillDps.cpp) and the Dummy.
#pragma once

#include "tob/SkillDps.h"

#include <utility>
#include <vector>

namespace tob::dummy {

// Pre-buffed, settled: each frame's Command and Overload (0 down, 1 up, 2 a troop's first) over `seconds` from the
// first hit, from the same casts as a Dummy run (the Summon skills on their cooldowns, hand casts one at a time). Empty
// without Command. Command's hit-dependent gains start at the first hit, so a caller skips the run's first seconds.
std::vector<std::pair<double, double>> settledCommandOverload(const SkillDpsResult& r, double seconds);

} // namespace tob::dummy
