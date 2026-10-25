#include "tob/Upgrades.h"

#include "tob/Build.h"
#include "tob/ModParser.h"
#include "tob/SkillDps.h"

#include <algorithm>

namespace tob {

namespace {

const nlohmann::json& arrayOr(const nlohmann::json& j, const char* key) {
    static const nlohmann::json empty = nlohmann::json::array();
    if (!j.is_object()) return empty;
    auto it = j.find(key);
    return it != j.end() && it->is_array() ? *it : empty;
}

std::string nameOf(const nlohmann::json& j, const std::string& fallback) {
    if (j.is_object()) {
        for (const char* key : {"name", "board", "slot"})
            if (j.contains(key) && j[key].is_string() && !j[key].get<std::string>().empty()) return j[key].get<std::string>();
    }
    return fallback;
}

// Removes element i of build[key] (or build[outer][key]).
nlohmann::json without(const nlohmann::json& build, std::initializer_list<const char*> path, std::size_t i) {
    nlohmann::json copy = build;
    nlohmann::json* node = &copy;
    for (const char* key : path) node = &(*node)[key];
    node->erase(node->begin() + static_cast<std::ptrdiff_t>(i));
    return copy;
}

} // namespace

double buildDps(const GameData& data, const nlohmann::json& build) {
    const BuildState state = loadBuild(data, build);
    if (state.main.name.empty()) return 0.0;
    return calculateMainSkillDps(state).dps;
}

std::vector<std::string> defaultUpgradeLines() {
    return {
        "+10% damage",
        "+10% Spell Damage",
        "+10% Attack Damage",
        "+5% additional damage",
        "+10% Cast Speed",
        "+10% Attack Speed",
        "+50% Critical Strike Rating",
        "+100 Critical Strike Rating",
        "+20% Critical Strike Damage",
        "+1 to All Skills' Levels",
        "+20 Intelligence",
        "+20 Dexterity",
        "+20 Strength",
        "+5% Elemental Resistance Penetration",
        "+10% Armor DMG Mitigation Penetration",
        "+10% chance to deal Double Damage",
        "+1 Projectile Quantity",
        "+10 to Max Frostbite Rating",
    };
}

std::vector<StatWeight> statWeights(const GameData& data, const nlohmann::json& build, const std::vector<std::string>& lines) {
    const double base = buildDps(data, build);
    std::vector<StatWeight> out;
    for (const std::string& line : lines) {
        StatWeight w;
        w.line = line;
        const ParseResult pr = parseModLine(line, "Upgrade");
        w.used = pr.ok && !pr.inert;
        nlohmann::json copy = build;
        if (!copy.contains("extra_lines") || !copy["extra_lines"].is_array()) copy["extra_lines"] = nlohmann::json::array();
        copy["extra_lines"].push_back(line);
        w.dps = buildDps(data, copy);
        w.gain = base > 0.0 ? w.dps / base - 1.0 : 0.0;
        out.push_back(w);
    }
    std::stable_sort(out.begin(), out.end(), [](const StatWeight& a, const StatWeight& b) { return a.gain > b.gain; });
    return out;
}

std::vector<Contribution> contributions(const GameData& data, const nlohmann::json& build) {
    const double base = buildDps(data, build);
    std::vector<Contribution> out;
    auto add = [&](std::string group, std::string name, const nlohmann::json& changed) {
        Contribution c;
        c.group = std::move(group);
        c.name = std::move(name);
        c.dpsWithout = buildDps(data, changed);
        c.worth = c.dpsWithout > 0.0 ? base / c.dpsWithout : 0.0;
        out.push_back(std::move(c));
    };

    const auto& items = arrayOr(build, "items");
    for (std::size_t i = 0; i < items.size(); ++i) {
        const std::string slot = items[i].value("slot", "");
        add("Item", (slot.empty() ? "" : slot + ": ") + nameOf(items[i], "item"), without(build, {"items"}, i));
    }

    const nlohmann::json skills = build.value("skills", nlohmann::json::object());
    const std::string mainName = skills.value("main", "");
    const auto& active = arrayOr(skills, "active");
    for (std::size_t i = 0; i < active.size(); ++i) {
        const std::string name = nameOf(active[i], "skill");
        if (name == mainName) {
            // The main skill stays; each of its supports is weighed instead.
            const auto& supports = arrayOr(active[i], "supports");
            for (std::size_t s = 0; s < supports.size(); ++s) {
                if (supports[s].value("trait", false)) continue;   // granted by a trait, not a choice
                nlohmann::json copy = build;
                auto& list = copy["skills"]["active"][i]["supports"];
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(s));
                add("Support", nameOf(supports[s], "support"), copy);
            }
            continue;
        }
        nlohmann::json copy = build;
        auto& list = copy["skills"]["active"];
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
        add("Skill", name, copy);
    }
    const auto& passive = arrayOr(skills, "passive");
    for (std::size_t i = 0; i < passive.size(); ++i) {
        nlohmann::json copy = build;
        auto& list = copy["skills"]["passive"];
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
        add("Skill", nameOf(passive[i], "skill"), copy);
    }

    const auto& pacts = arrayOr(build, "pactspirits");
    for (std::size_t i = 0; i < pacts.size(); ++i) add("Pactspirit", nameOf(pacts[i], "Pactspirit"), without(build, {"pactspirits"}, i));
    if (build.contains("follower") && !build["follower"].is_null()) {
        nlohmann::json copy = build;
        copy.erase("follower");
        add("Follower", nameOf(build["follower"], "follower"), copy);
    }
    const auto& memories = arrayOr(build, "hero_memories");
    for (std::size_t i = 0; i < memories.size(); ++i)
        add("Hero Memory", nameOf(memories[i], "Hero Memory"), without(build, {"hero_memories"}, i));
    const auto& talents = arrayOr(build, "talents");
    for (std::size_t i = 0; i < talents.size(); ++i)
        add("Talent page", nameOf(talents[i], "page"), without(build, {"talents"}, i));
    const auto& slates = arrayOr(build, "slates");
    for (std::size_t i = 0; i < slates.size(); ++i) add("Slate", nameOf(slates[i], "slate"), without(build, {"slates"}, i));

    std::stable_sort(out.begin(), out.end(), [](const Contribution& a, const Contribution& b) {
        // A part the build cannot do without (DPS 0 without it) is worth the most.
        const double wa = a.worth == 0.0 ? 1e300 : a.worth, wb = b.worth == 0.0 ? 1e300 : b.worth;
        return wa > wb;
    });
    return out;
}

} // namespace tob
