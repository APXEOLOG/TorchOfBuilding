// The follower.
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

namespace tob::load {

void LoadContext::followerLines() {
    if (build.contains("follower")) {
        const auto& f = build["follower"];
        // A line with an uptime (a follower skill's buff or debuff that is not always up, owner) counts at that
        // share of its value: the time-averaged effect of an independent multiplier.
        for (const auto& l : f.value("player_lines", nlohmann::json::array())) {
            if (l.is_string()) addLine(b, l.get<std::string>(), "Follower: " + f.value("name", ""));
            else if (l.is_object())
                addLine(b, l.value("text", ""), "Follower: " + f.value("name", ""), {.multiplier = l.value("uptime", 1.0)});
        }
        if (f.contains("projectile_amplification_stacks"))
            b.config.vars["projectile amplification"] = f["projectile_amplification_stacks"].get<double>();
        // The follower's Steep Strikes and Sweep Slashes in the last 4 s (its editor, owner 2026-11-01); Config overrides.
        if (f.contains("steep_strikes_recently"))
            b.config.vars.try_emplace("follower steep strikes recently", f["steep_strikes_recently"].get<double>());
        if (f.contains("sweep_slashes_recently"))
            b.config.vars.try_emplace("follower sweep slashes recently", f["sweep_slashes_recently"].get<double>());
        if (f.contains("max_spell_burst") && !b.config.var("follower max spell burst"))
            b.config.vars["follower max spell burst"] = f["max_spell_burst"].get<double>();
        for (const auto& a : f.value("ailments", nlohmann::json::array())) b.externalAilments.push_back(a.get<std::string>());
    }
}

} // namespace tob::load
