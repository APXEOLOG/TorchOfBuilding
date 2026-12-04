#pragma once

#include "tob/Mod.h"

#include <functional>
#include <map>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace tob {

// User-controlled situational state, like PoB's Configuration tab.
struct Config {
    std::unordered_map<std::string, bool> flags;     // "frozen" -> true
    std::unordered_map<std::string, double> vars;    // "focus blessing" -> 8
    // "Stacks up to N times" mods use N when their variable is not set (sustained DPS assumption).
    bool assumeMaxStacks = true;

    bool flag(const std::string& name) const;
    std::optional<double> var(const std::string& name) const;
    // var(name), or `fallback` when unset: the value the calculation uses, which a ConfigReadLog with values records.
    double varOr(const std::string& name, double fallback) const;
};

// Critical Strikes a second come per crit roll: a use rolls once per damage source, its projectiles, waves and repeat
// hits sharing the roll (owner, 2026-12-04). "crit rolls per second" (SkillDps.cpp's second pass), else the hit rate.
inline std::optional<double> critRolls(const Config& cfg) {
    if (auto rolls = cfg.var("crit rolls per second")) return rolls;
    return cfg.var("hits per second");
}

// While one is open (on this thread), every name Config::flag and Config::var are asked for is added to `names`: the
// app's Config tab shows only the conditions and values a calculation reads (alpha feedback 2, as Path of Building).
// With `values`, the first value each name is read with (set, or the default varOr falls back to) is kept too, and for
// a flag 1 when any read found it on (the engine switches some on during the calculation): the Config tab shows them.
class ConfigReadLog {
public:
    explicit ConfigReadLog(std::set<std::string>& names, std::map<std::string, double>* values = nullptr);
    ~ConfigReadLog();
    ConfigReadLog(const ConfigReadLog&) = delete;
    ConfigReadLog& operator=(const ConfigReadLog&) = delete;
    static void note(const std::string& name);
    static void noteValue(const std::string& name, double value);
    static void noteFlag(const std::string& name, bool on);

private:
    std::set<std::string>& names_;
    std::map<std::string, double>* values_;
    ConfigReadLog* previous_;
};

struct EvalContext;

// Supplies computed variables (e.g. "projectile speed" = total Projectile Speed bonus) that are
// not plain config values. Returns nullopt for names it does not know.
using VarResolver = std::function<std::optional<double>(const std::string&, const EvalContext&)>;

// What is being asked about when querying the database.
struct EvalContext {
    TagMask skillTags = 0;
    // Damage types this portion of damage counts as. Converted damage carries both its
    // original and final type here. 0 = not a damage-typed query (e.g. crit rating).
    DamageTypeMask damageTypes = 0;
    const Config* config = nullptr;
    std::string skillName;                  // matches Mod::skillScope
    const VarResolver* resolver = nullptr;
};

class ModDB {
public:
    void add(Mod mod);
    void add(const std::vector<Mod>& mods);
    void clear() { mods_.clear(); }

    const std::vector<Mod>& mods() const { return mods_; }
    // For changing values in place (the engine rewriting a card's own line); keeps pointers into the list valid.
    std::vector<Mod>& mutableMods() { return mods_; }

    // Sum of Base or Increased values over the listed stats.
    double sum(ModType type, std::initializer_list<std::string_view> stats, const EvalContext& ctx) const;

    // Combined multiplier from Additional and Bucket mods over the listed stats (1.0 = none). `only`, when set,
    // keeps just the mods it accepts (the character sheet's generic and per-type parts).
    double more(std::initializer_list<std::string_view> stats, const EvalContext& ctx,
                const std::function<bool(const Mod&)>& only = {}) const;

    bool flag(std::string_view stat, const EvalContext& ctx) const;

    const Mod* findOverride(std::string_view stat, const EvalContext& ctx) const;

    // Every applicable mod (with its effective value) for breakdown display.
    struct Contribution {
        const Mod* mod;
        double value;
    };
    std::vector<Contribution> contributions(ModType type, std::initializer_list<std::string_view> stats,
                                            const EvalContext& ctx) const;

    // Value after PerStat scaling and effect scaling. Assumes applies() already passed.
    double effectiveValue(const Mod& mod, const EvalContext& ctx) const;
    bool applies(const Mod& mod, const EvalContext& ctx) const;
    double varValue(const std::string& name, const EvalContext& ctx, const PerStat* per = nullptr) const;

private:
    double perSteps(const Mod& mod, const EvalContext& ctx) const;
    double effectScale(const Mod& mod, const EvalContext& ctx) const;

    std::vector<Mod> mods_;
};

} // namespace tob
