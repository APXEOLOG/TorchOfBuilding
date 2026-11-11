#pragma once

// DPS-only calculations (2026-11-11: the editors' hover what-ifs took 200-300 ms): while a DpsOnly scope is open on a
// thread, the calculations on that thread skip the character sheet (fillSheet, troopSheet). Those steps only read the
// result and write its `sheet`, so the DPS is the same; buildDps (tob/Upgrades.h) opens one, as it returns a number.

namespace tob {

inline thread_local bool tDpsOnly = false;

struct DpsOnly {
    bool was = tDpsOnly;
    DpsOnly() { tDpsOnly = true; }
    ~DpsOnly() { tDpsOnly = was; }
    DpsOnly(const DpsOnly&) = delete;
    DpsOnly& operator=(const DpsOnly&) = delete;
};

} // namespace tob
