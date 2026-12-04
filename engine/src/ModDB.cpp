#include "tob/ModDB.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace tob {

std::string_view toString(ModType t) {
    switch (t) {
        case ModType::Base:       return "Base";
        case ModType::Increased:  return "Increased";
        case ModType::Additional: return "Additional";
        case ModType::Bucket:     return "Bucket";
        case ModType::Override:   return "Override";
        case ModType::Flag:       return "Flag";
    }
    return "?";
}

namespace {
thread_local ConfigReadLog* openLog = nullptr;
} // namespace

ConfigReadLog::ConfigReadLog(std::set<std::string>& names, std::map<std::string, double>* values)
    : names_(names), values_(values), previous_(openLog) {
    openLog = this;
}
ConfigReadLog::~ConfigReadLog() { openLog = previous_; }
void ConfigReadLog::note(const std::string& name) {
    if (openLog) openLog->names_.insert(name);
}

bool Config::flag(const std::string& name) const {
    ConfigReadLog::note(name);
    auto it = flags.find(name);
    const bool on = it != flags.end() && it->second;
    ConfigReadLog::noteFlag(name, on);
    return on;
}

void ConfigReadLog::noteValue(const std::string& name, double value) {
    if (openLog && openLog->values_) openLog->values_->try_emplace(name, value);
}

void ConfigReadLog::noteFlag(const std::string& name, bool on) {
    if (openLog && openLog->values_) {
        double& seen = (*openLog->values_)[name];
        seen = std::max(seen, on ? 1.0 : 0.0);
    }
}

std::optional<double> Config::var(const std::string& name) const {
    ConfigReadLog::note(name);
    auto it = vars.find(name);
    if (it == vars.end()) return std::nullopt;
    ConfigReadLog::noteValue(name, it->second);
    return it->second;
}

double Config::varOr(const std::string& name, double fallback) const {
    if (const auto set = var(name)) return *set;
    ConfigReadLog::noteValue(name, fallback);
    return fallback;
}

void ModDB::add(Mod mod) {
    mods_.push_back(std::move(mod));
}

void ModDB::add(const std::vector<Mod>& mods) {
    mods_.insert(mods_.end(), mods.begin(), mods.end());
}

namespace {

bool statMatches(const Mod& mod, std::initializer_list<std::string_view> stats) {
    return std::any_of(stats.begin(), stats.end(), [&](std::string_view s) { return mod.stat == s; });
}

} // namespace

double ModDB::varValue(const std::string& name, const EvalContext& ctx, const PerStat* per) const {
    const double value = [&] {
        if (ctx.resolver) {
            if (auto v = (*ctx.resolver)(name, ctx)) return *v;
        }
        if (ctx.config) {
            if (auto v = ctx.config->var(name)) return *v;
        }
        if (per && per->maxStacks && (!ctx.config || ctx.config->assumeMaxStacks)) return *per->maxStacks * per->per;
        return 0.0;
    }();
    ConfigReadLog::noteValue(name, value);   // the Config tab shows what a line's value was worked out as
    return value;
}

bool ModDB::applies(const Mod& mod, const EvalContext& ctx) const {
    if (!mod.skillScope.empty() && mod.skillScope != ctx.skillName) return false;
    if ((mod.requiredTags & ctx.skillTags) != mod.requiredTags) return false;
    if (mod.anyTags != 0 && (mod.anyTags & ctx.skillTags) == 0) return false;
    if (mod.damageTypes != 0 && (mod.damageTypes & ctx.damageTypes) == 0) return false;

    for (const Condition& c : mod.conditions) {
        bool holds = c.var.empty() ? (ctx.config && ctx.config->flag(c.flag)) : varValue(c.var, ctx) >= c.atLeast;
        if (holds == c.negate) return false;
    }
    return true;
}

double ModDB::perSteps(const Mod& mod, const EvalContext& ctx) const {
    const PerStat& p = *mod.per;
    double var = varValue(p.var, ctx, &p);
    const double steps = p.per <= 0 ? 0.0 : p.exact ? var / p.per : std::floor(var / p.per + 1e-9);
    return p.maxSteps ? std::min(steps, *p.maxSteps) : steps;
}

double ModDB::effectiveValue(const Mod& mod, const EvalContext& ctx) const {
    double v = mod.value;
    if (mod.per) {
        v *= perSteps(mod, ctx);
        if (mod.per->limit) v = mod.value >= 0 ? std::min(v, *mod.per->limit) : std::max(v, -*mod.per->limit);
    }
    if (mod.critBuffSeconds > 0.0 && mod.critBuffInterval > 0.0) {
        // Stacks with their own durations, one per crit at most every interval. Hits come evenly spaced: after a stack
        // the first hit that may add one is the k-th (k hits span the interval), then each hit crits with chance p, so a
        // stack comes every h x (k - 1 + 1/p) s and the mean count is duration / that. Without the first pass's vars
        // the stacks are at max (duration / interval).
        double stacks = mod.critBuffSeconds / mod.critBuffInterval;
        const auto chance = ctx.config ? ctx.config->var("crit chance") : std::nullopt;
        const auto hits = ctx.config ? ctx.config->var("hits per second") : std::nullopt;
        // Config "crit buff stacks <s>|<interval>" sets the count (the Dummy's rolled stacks, CalcContext::critBuffStates).
        const auto set = ctx.config ? ctx.config->var(std::format("crit buff stacks {:g}|{:g}", mod.critBuffSeconds, mod.critBuffInterval))
                                    : std::nullopt;
        if (set) {
            stacks = std::max(0.0, *set);
        } else if (chance && hits) {
            const double p = std::clamp(*chance, 0.0, 1.0);
            if (p <= 0.0 || *hits <= 0.0) stacks = 0.0;
            else {
                const double h = 1.0 / *hits;
                const double k = std::max(1.0, std::ceil(mod.critBuffInterval / h - 1e-9));
                stacks = mod.critBuffSeconds / (h * (k - 1.0 + 1.0 / p));
            }
        }
        v *= stacks;
    } else if (mod.critBuffSeconds > 0.0 && ctx.config) {
        // Up while a crit landed within the buff's duration: 1 - (1 - crit chance)^(hits in that time). The engine
        // fills both vars from a first pass; without them the buff counts as always up.
        const auto chance = ctx.config->var("crit chance"), hits = ctx.config->var("hits per second");
        // Config "crit buff up <s>" sets its uptime (the Dummy's rolled crits: 1 or 0).
        if (const auto up = ctx.config->var(std::format("crit buff up {:g}", mod.critBuffSeconds)))
            v *= std::clamp(*up, 0.0, 1.0);
        else if (chance && hits) v *= 1.0 - std::pow(1.0 - std::clamp(*chance, 0.0, 1.0), *hits * mod.critBuffSeconds);
    }
    if (mod.timedCooldown > 0.0) {
        const double scale = ctx.config ? ctx.config->varOr("skill effect duration scale", 1.0) : 1.0;
        // Config "timed effect up <s>|<cooldown>" sets its uptime (the Dummy's timeline: 1 or 0); a Miraculous Gain pick's,
        // "<its source> up" (each card rolled on its own, Buffs.cpp).
        const auto up = !ctx.config ? std::nullopt
                        : mod.source.starts_with("Miraculous Gain: ") ? ctx.config->var(mod.source + " up")
                        : ctx.config->var(std::format("timed effect up {:g}|{:g}", mod.timedSeconds, mod.timedCooldown));
        // A Miraculous Gain pick (share p of each of g Gains a second, "miraculous gains"): up 1 - (1 - p)^(g x its seconds).
        const double gains = ctx.config && mod.source.starts_with("Miraculous Gain: ") ? ctx.config->varOr("miraculous gains", 0.0) : 0.0;
        const double share = gains > 0.0 ? std::min(1.0, 1.0 / (mod.timedCooldown * gains)) : 0.0;
        v *= up      ? std::clamp(*up, 0.0, 1.0)
             : gains > 0.0 ? 1.0 - std::pow(1.0 - share, gains * mod.timedSeconds * scale)
                           : std::min(1.0, mod.timedSeconds * scale / mod.timedCooldown);
    }
    if (mod.castBuffSeconds > 0.0 && ctx.config) {
        // A buff gained when casting, for N s: up min(1, casts per second x N), from the first pass (always up before).
        // Config "cast buff up <s>" sets its uptime (the Dummy's timeline: 1 or 0).
        if (const auto up = ctx.config->var(std::format("cast buff up {:g}", mod.castBuffSeconds)))
            v *= std::clamp(*up, 0.0, 1.0);
        else if (const auto casts = ctx.config->var("casts per second"))
            v *= std::min(1.0, *casts * mod.castBuffSeconds);
    }
    return v * effectScale(mod, ctx);
}

double ModDB::effectScale(const Mod& mod, const EvalContext& ctx) const {
    // A line of the effect stat itself (an aura's own "additional Aura Effect") is not scaled by it.
    if (mod.effectStat.empty() || mod.stat == mod.effectStat) return 1.0;
    EvalContext ectx = ctx;
    if (!mod.effectScope.empty()) ectx.skillName = mod.effectScope;
    ectx.damageTypes = 0;
    // A crowd control effect is also scaled by Crowd Control Effects (owner: Paralysis).
    const double crowdControl = mod.effectStat == "ParalysisEffect" ? sum(ModType::Increased, {"CrowdControlEffect"}, ectx) : 0.0;
    // Fervor's basic effect takes only Fervor Effect; its additional effects also take "Fervor's effect additionally
    // +X%" (Long Shot), which does not reach the basic effect.
    if (mod.effectStat == "FervorBaseEffect") return 1.0 + sum(ModType::Increased, {"FervorEffect"}, ectx) / 100.0;
    // Warcry Effect (tlidb Warcry manual): x (1 + non-additional bonuses) x (1 + each additional bonus); Empower Effect
    // the same (Harmonious Field's "+33% additional Empower Effect for every 1 channeled stack"), and Aura Effect.
    // "+150% Erosion Amplification Aura Effect": that aura only, and its Precise version (owner, 2026-11-01).
    double named = 0.0, namedMore = 1.0;
    if (mod.effectStat == "AuraEffect" && !ectx.skillName.empty()) {
        std::string lower = ectx.skillName;
        std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lower.starts_with("precise: ")) lower.erase(0, 9);
        const std::string stat = "AuraEffectFor:" + lower;
        named = sum(ModType::Increased, {stat}, ectx);
        namedMore = more({stat}, ectx);
    }
    const double extra = mod.effectStat == "FervorEffect"    ? more({"FervorExtraEffect"}, ectx)
                         : mod.effectStat == "WarcryEffect"  ? more({"WarcryEffect"}, ectx)
                         : mod.effectStat == "EmpowerEffect" ? more({"EmpowerEffect"}, ectx)
                         : mod.effectStat == "FocusEffect"   ? more({"FocusEffect"}, ectx)
                         : mod.effectStat == "AuraEffect"    ? more({"AuraEffect"}, ectx)
                         : mod.effectStat == "CurseEffect"   ? more({"CurseEffect"}, ectx)
                         : mod.effectStat == "HeatUpEffect"  ? more({"HeatUpEffect"}, ectx)
                         : mod.effectStat == "TideEffect"    ? more({"TideEffect"}, ectx)
                         : mod.effectStat == "NoGuardEffect" ? more({"NoGuardEffect"}, ectx)
                         : mod.effectStat == "NoGuardEffectSelf" ? more({"NoGuardEffectSelf"}, ectx)
                                                             : 1.0;
    return (1.0 + (sum(ModType::Increased, {mod.effectStat}, ectx) + crowdControl + named) / 100.0) * extra * namedMore;
}

double ModDB::sum(ModType type, std::initializer_list<std::string_view> stats, const EvalContext& ctx) const {
    double total = 0.0;
    for (const Mod& m : mods_) {
        if (m.type == type && statMatches(m, stats) && applies(m, ctx)) total += effectiveValue(m, ctx);
    }
    return total;
}

double ModDB::more(std::initializer_list<std::string_view> stats, const EvalContext& ctx,
                   const std::function<bool(const Mod&)>& only) const {
    double product = 1.0;
    std::map<std::string, double> additionalGroups;
    std::map<std::string, double> buckets;

    for (const Mod& m : mods_) {
        if ((m.type != ModType::Additional && m.type != ModType::Bucket) || !statMatches(m, stats) ||
            !applies(m, ctx) || (only && !only(m)))
            continue;

        if (m.type == ModType::Additional && m.per && m.per->multiplies) {
            double step = 1.0 + m.value * effectScale(m, ctx) / 100.0;
            product *= std::pow(step, perSteps(m, ctx));
            continue;
        }

        double v = effectiveValue(m, ctx);
        if (m.type == ModType::Bucket) {
            buckets[m.group] += v;
        } else if (!m.group.empty()) {
            additionalGroups[m.group] += v;
        } else {
            product *= 1.0 + v / 100.0;
        }
    }
    for (const auto& [_, v] : additionalGroups) product *= 1.0 + v / 100.0;
    for (const auto& [_, v] : buckets) product *= 1.0 + v / 100.0;
    return product;
}

bool ModDB::flag(std::string_view stat, const EvalContext& ctx) const {
    return std::any_of(mods_.begin(), mods_.end(), [&](const Mod& m) {
        return m.type == ModType::Flag && m.stat == stat && m.value != 0.0 && applies(m, ctx);
    });
}

const Mod* ModDB::findOverride(std::string_view stat, const EvalContext& ctx) const {
    for (const Mod& m : mods_) {
        if (m.type == ModType::Override && m.stat == stat && applies(m, ctx)) return &m;
    }
    return nullptr;
}

std::vector<ModDB::Contribution> ModDB::contributions(ModType type, std::initializer_list<std::string_view> stats,
                                                      const EvalContext& ctx) const {
    std::vector<Contribution> out;
    for (const Mod& m : mods_) {
        if (m.type != type || !statMatches(m, stats) || !applies(m, ctx)) continue;
        // "(multiplies)" compounds per step (as in more()): list its compounded total, not value x steps.
        if (m.type == ModType::Additional && m.per && m.per->multiplies)
            out.push_back({&m, (std::pow(1.0 + m.value * effectScale(m, ctx) / 100.0, perSteps(m, ctx)) - 1.0) * 100.0});
        else
            out.push_back({&m, effectiveValue(m, ctx)});
    }
    return out;
}

} // namespace tob
