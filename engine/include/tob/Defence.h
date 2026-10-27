#pragma once

#include "tob/Build.h"

#include <string>
#include <vector>

namespace tob {

// The character's Max Life, Max Mana and Max Energy Shield, and the Mana (or Life) sealed by passive skills
// (tlidb Life, Mana, Shield, Seal and Sealed Mana Compensation; owner, 2026-10-27):
//   Max Life   = (50 + 13 x (level - 1) + flat) x (1 + increased %) x each additional
//   Max Mana   = (40 + 5 x (level - 1) + flat) x (1 + increased %) x each additional
//   Max ES     = (worn items' local Energy Shield + flat) x (1 + increased %) x each additional
//                + "Adds X% of Max Life to Energy Shield" of the final Max Life
//                + Ward's "Adds X% of Sealed Mana/Life as Energy Shield" (ASSUMED: also unscaled)
//   Each passive skill seals its card % x its supports' Mana Cost Multipliers (each fixed at 95% by Off The Beaten
//   Track) / Sealed Mana Compensation
//   (1 + increased, x each additional; the global lines and that skill's own "for the supported skill" ones).
struct Defences {
    double maxLife = 0.0;
    double maxMana = 0.0;
    double maxEnergyShield = 0.0;
    struct Seal {
        std::string skill;
        double percent = 0.0;   // of Max Mana, or of Max Life when it seals Life
        bool life = false;      // "Replaces Sealed Mana of the supported skill with Sealed Life"
    };
    std::vector<Seal> seals;
    double sealedManaPercent = 0.0;   // all seals of Mana together, at most 100
    double manaSealNeeded = 0.0;      // the same before that cap: over 100, the game would not let them all be on
    double lifeSealNeeded = 0.0;
    double sealedLifePercent = 0.0;
    double sealedMana = 0.0;
    double sealedLife = 0.0;
    double unsealedMana = 0.0;
    double unsealedLife = 0.0;
};

Defences calculateDefences(const BuildState& build);

} // namespace tob
