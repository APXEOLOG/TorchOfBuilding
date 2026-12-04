// The Config: the user's switches and values, and what the build sets in them (situation flags, "recently"
// lines, dual wielding, Life and Mana states, the Energy support slots spend).
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

namespace tob::load {

namespace {

// Low Life and Low Mana: under 35% of the max (tlidb, owner 2026-11-02). Full Life, Mana or Energy Shield: at least 95%.
constexpr double kLowPercent = 35.0;
constexpr double kFullPercent = 95.0;

} // namespace

// Config first: conditions the user sets for the scenario being calculated.
void LoadContext::readConfig() {
    cfg = build.value("config", nlohmann::json::object());
    for (const auto& f : arr(cfg, "flags")) b.config.flags[f.get<std::string>()] = true;
    const nlohmann::json vars = cfg.value("vars", nlohmann::json::object());
    for (auto it = vars.begin(); it != vars.end(); ++it) b.config.vars[it.key()] = it.value().get<double>();
}

void LoadContext::enemyConfig() {
    if (cfg.contains("enemy")) {
        b.enemy.resistance = cfg["enemy"].value("resistance", 30.0);
        b.enemy.armorPhysical = cfg["enemy"].value("armor_physical", 50.0);
        b.enemy.armorNonPhysical = cfg["enemy"].value("armor_non_physical", 30.0);
    }
}

// Lines typed in the Config tab's Extra modifiers box: anything no other editor produces yet.
void LoadContext::extraLines() {
    addLines(b, arr(build, "extra_lines"), "Extra modifiers");
}

// A line reading "you are Ignited" gets the Config switch (owner, 2026-11-05), off unless a line Ignites you.
void LoadContext::ignitedSelf() {
    for (const Mod& m : b.mods.mods())
        if (std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "you are ignited"; }))
            b.config.flags.try_emplace("you are ignited", false);
}

// Flags the user switched off, applied last so they also override flags set while loading (e.g. "cursed").
// Movement (owner, 2026-10-27): "standing still while attacking" is on by default; "moved recently" is on when the
// build has lines that read it (players with on-move effects move). The Config turns either off.
void LoadContext::situationFlags() {
    b.config.flags.try_emplace("standing still while attacking", true);
    if (b.main.tags & bit(SkillTag::Terra)) b.config.flags.try_emplace("cast terra at full charges", false);
    // Legendary Soldier Spectacles (tlidb hovers; owner, 2026-11-05): with a Mobility Skill the build is inside the Arena all the
    // time. The dummy, an Elite, has 1 stack of Notoriety, not Low-Life, so no doubling. Renown sits at its 3 stacks plus the
    // Arena's 1, Config "renown stacks" sets it. Both are Aura Statuses. ASSUMED: neither counts as an Aura affecting you.
    const auto hasStat = [&](std::string_view stat) {
        return std::ranges::any_of(b.mods.mods(), [&](const Mod& m) { return m.stat == stat; });
    };
    if (b.mobility && hasStat("ArenaSource")) {
        for (const char* line : {"+2000 Critical Strike Rating", "+100% Critical Strike Damage", "+20% Attack and Cast Speed"})
            addLine(b, line, "Notoriety", {.effectStat = "AuraEffect"});
        if (hasStat("RenownSource")) {
            b.config.vars.try_emplace("renown stacks", 4.0);
            const std::size_t first = b.mods.mods().size();
            for (const char* line : {"+20 Attack Critical Strike Rating", "+24% Critical Strike Damage", "+7% additional damage"})
                addLine(b, line, "Renown", {.effectStat = "AuraEffect"});
            for (std::size_t i = first; i < b.mods.mods().size(); ++i) {
                PerStat per;
                per.var = "renown stacks";
                b.mods.mutableMods()[i].per = per;
            }
        }
    }
    // "if you haven't used any Restoration Skills recently" holds unless the build has one (owner, 2026-11-05).
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
            return std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "used restoration skill recently"; });
        })) {
        bool restoration = false;
        for (const auto& s : skills.value("active", nlohmann::json::array()))
            if (const nlohmann::json* card = s.is_object() && s.value("enabled", true) ? data.skill(s.value("name", "")) : nullptr;
                card && (cardTags(*card) & bit(SkillTag::Restoration)))
                restoration = true;
        b.config.flags.try_emplace("used restoration skill recently", restoration);
    }
    // Sentry builds keep casting their Sentry skill (owner, 2026-10-30): on unless switched off, shown when a line reads it.
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
            return std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "sentry skill cast recently"; });
        }))
        b.config.flags.try_emplace("sentry skill cast recently", true);
    // Curses on the dummy (Clinging Curse's "for each Curse affecting them"): every Curse the build puts on it.
    b.config.vars.try_emplace("curses on enemy", static_cast<double>(b.curses.size()));
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
            return std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "weakness infiltration minion bug"; });
        }))
        b.config.flags.try_emplace("weakness infiltration minion bug", true);
    // Wind Stalker's Stalker is up at max stacks (owner, 2026-10-30): on unless switched off.
    if (std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
            return m.stat == "StalkerSource" ||
                   std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "stalker active"; });
        }))
        b.config.flags.try_emplace("stalker active", true);
    // Blitz Strike's Blinks are movement (owner, 2026-12-03: its "Multistrike will not be interrupted" is there for that):
    // one every ~3 s keeps "moved recently" and "recently moved more than N m" (Rushed) on. Rushed is otherwise off by
    // default (owner: the standing-still runs matched without it), unlike "moved recently".
    if (hasStat("BlitzInterval")) {
        b.config.flags.try_emplace("moved recently", true);
        for (const Mod& m : b.mods.mods())
            for (const Condition& c : m.conditions)
                if (c.flag.starts_with("recently moved more than")) b.config.flags.try_emplace(c.flag, true);
    }
    const bool readsMoving = std::ranges::any_of(b.mods.mods(), [](const Mod& m) {
        return (m.per && m.per->var == "metres moved recently") ||
               std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "moved recently"; });
    });
    if (readsMoving) b.config.flags.try_emplace("moved recently", true);
}

// Lines that say "recently" (owner, 2026-11-06) are on by themselves when an active skill does what they name. Only the ones a line
// reads are set, so Config lists no others; Config can still switch them off.
void LoadContext::recentlyLines() {
    {
        std::set<std::string> done;
        for (const auto& s : skills.value("active", nlohmann::json::array())) {
            const nlohmann::json* card = s.is_object() && s.value("enabled", true) ? data.skill(s.value("name", "")) : nullptr;
            if (!card) continue;
            for (const auto& tag : card->value("tags", nlohmann::json::array())) {
                const std::string kind = normalizeText(tag.get<std::string>());
                if (kind == "fire" || kind == "cold" || kind == "lightning" || kind == "physical" || kind == "erosion") {
                    done.insert("used a " + kind + " skill recently");
                    done.insert("dealt " + kind + " damage recently");
                } else if (kind == "terra" || kind == "combo") done.insert("used " + kind + " skill recently");
                else if (kind == "channeled") done.insert("used a channeled skill recently");
            }
        }
        for (const Mod& m : b.mods.mods())
            for (const Condition& k : m.conditions)
                if (!k.flag.empty() && done.contains(k.flag)) b.config.flags.try_emplace(k.flag, true);
    }
    for (const auto& f : arr(cfg, "flags_off")) b.config.flags[f.get<std::string>()] = false;
    b.config.flags["moving while attacking"] = !b.config.flag("standing still while attacking");
    if (!aurasSet)
        for (const Mod& m : b.mods.mods())
            if (m.stat == "ExtraAura" &&
                std::ranges::all_of(m.conditions, [&](const Condition& c) { return b.config.flag(c.flag) != c.negate; }))
                b.config.vars["auras"] += 1.0;
}

// Two weapons held: dual wielding, whatever the Config says (as SkillDps), so its block and "while Dual Wielding"
// lines reach the defences too.
void LoadContext::dualWielding() {
    if (b.weapons.size() >= 2) b.config.flags["dual wielding"] = true;
}

// Life and Mana states (owner, 2026-11-02): from what the seals leave, as Config switches a build can set (some
// consume Life or Mana to hold one). Sealed Life counts as lost (Config "life lost", %, sets it). Low is under 35%
// of the max (tlidb Low Life / Low Mana); Full is at least 95% left (owner). Energy Shield is full and never low on
// the dummy unless the Config says so. Helmets' "Non-Full Life state will be considered as Low Life" makes any loss Low Life.
void LoadContext::lifeAndManaStates() {
    {
        const EvalContext character{0, 0, &b.config, "", nullptr};
        const Defences d = calculateDefences(b);
        const double lifeLost = b.config.varOr("life lost", d.sealedLifePercent);
        auto named = [&](const char* flag) {   // in the Config's flags or flags_off
            for (const char* list : {"flags", "flags_off"})
                for (const auto& f : arr(cfg, list))
                    if (f.is_string() && f.get<std::string>() == flag) return true;
            return false;
        };
        b.lowLifeSet = named("low life") || b.config.var("life lost").has_value();
        b.fullLifeSet = named("full life") || b.config.var("life lost").has_value();
        b.config.flags.try_emplace("full life", 100.0 - lifeLost >= kFullPercent);
        b.config.flags.try_emplace("low life", 100.0 - lifeLost < kLowPercent ||
                                                   (lifeLost > 0.0 && b.mods.flag("NonFullLifeIsLow", character)));
        b.config.flags.try_emplace("full mana", 100.0 - d.sealedManaPercent >= kFullPercent);
        b.config.flags.try_emplace("full energy shield", true);
        b.config.flags.try_emplace("low mana", 100.0 - d.sealedManaPercent < kLowPercent);
        b.config.flags.try_emplace("low energy shield", false);
        // With no Max Energy Shield at all (No Loose Ends), "while you have no Energy Shield" holds.
        if (d.maxEnergyShield <= 0.0) b.config.flags.try_emplace("no energy shield", true);
        // The enemy: at Low Life only with a line that deems it so (a trait's "deem this enemy to be at Low Life");
        // ASSUMED: the dummy is never at Full Life. "Low Life or Full Life" is either one.
        b.config.flags.try_emplace("enemy at low life", b.mods.flag("DeemEnemyLowLife", character) ||
                                                             b.mods.sum(ModType::Base, {"IncarnationLowLife"}, character) > 0.0);
        b.config.flags.try_emplace("enemy at full life", false);
        b.config.flags["enemy at low life or full life"] = b.config.flag("enemy at low life") || b.config.flag("enemy at full life");
    }
}

// Energy unlocks support slots (owner's screenshot: 185 spent of 188). Each slot costs its column's Energy.
// Slots fill in order with no gaps (owner), so a skill pays for every slot up to its last one with a support.
void LoadContext::supportSlotEnergy() {
    auto slotEnergy = [](const nlohmann::json& skill, const double* cost) {
        if (!skill.is_object() || skill.value("name", "").empty()) return 0.0;
        const auto supports = skill.value("supports", nlohmann::json::array());
        int last = -1;
        for (int i = 0; i < static_cast<int>(supports.size()) && i < 5; ++i)
            if (supports[i].is_object() && !supports[i].value("name", "").empty()) last = i;
        double spent = 0.0;
        for (int i = 0; i <= last; ++i) spent += cost[i];
        return spent;
    };
    double spent = 0.0;
    for (const auto& s : skills.value("active", nlohmann::json::array())) spent += slotEnergy(s, kActiveSupportSlotEnergy);
    for (const auto& s : skills.value("passive", nlohmann::json::array())) spent += slotEnergy(s, kPassiveSupportSlotEnergy);
    energy += b.mods.sum(ModType::Base, {"MaxEnergy"}, EvalContext{b.main.tags, 0, &b.config});
    b.config.vars["energy"] = energy;
    b.config.vars["energy spent"] = spent;
    if (!b.config.var("remaining energy")) b.config.vars["remaining energy"] = energy - spent;
}

} // namespace tob::load
