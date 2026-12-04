#include "tob/Upgrades.h"
#include "tob/GameData.h"

#include "tob/Build.h"
#include "tob/ModParser.h"
#include "tob/SkillDps.h"
#include "DpsOnly.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <optional>
#include <regex>
#include <set>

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

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// "Empower, Defensive, Restoration, Curse, and Elixir" -> {"empower", ..., "elixir"}; "Attack Skills or Spell"
// -> {"attack", "spell"}. Empty when a part is not a plain skill type.
std::vector<std::string> skillTypes(std::string list) {
    list = lower(list);
    for (const char* filler : {" skills", " skill"})
        for (std::size_t at; (at = list.find(filler)) != std::string::npos;) list.erase(at, std::strlen(filler));
    for (const char* joiner : {", and ", ", or ", " and ", " or "})
        for (std::size_t at; (at = list.find(joiner)) != std::string::npos;) list.replace(at, std::strlen(joiner), ",");
    std::vector<std::string> out;
    for (std::size_t start = 0; start <= list.size();) {
        const std::size_t end = std::min(list.find(',', start), list.size());
        std::string part = list.substr(start, end - start);
        while (!part.empty() && (part.front() == ' ')) part.erase(part.begin());
        while (!part.empty() && (part.back() == ' ' || part.back() == '.')) part.pop_back();
        if (!part.empty()) out.push_back(part);
        start = end + 1;
    }
    return out;
}

// A skill type a support names: a card tag ("Spell", "Spirit Magus") or the skill's kind ("Active", "Passive").
// "Active Spell" and "Melee Attack" need both words. nullopt when the word is no known tag.
std::optional<bool> hasType(const nlohmann::json& card, const std::string& type, const std::set<std::string>& known) {
    const std::string category = lower(card.value("category", ""));
    std::set<std::string> tags;
    for (const auto& t : card.value("tags", nlohmann::json::array())) tags.insert(lower(t.get<std::string>()));
    if (tags.count(type)) return true;
    if (type == "active" || type == "passive") return category == type;
    if (known.count(type)) return false;
    // Two words, both known: "active spell", "melee attack".
    if (const auto space = type.find(' '); space != std::string::npos) {
        const auto a = hasType(card, type.substr(0, space), known), b = hasType(card, type.substr(space + 1), known);
        if (a && b) return *a && *b;
    }
    return std::nullopt;
}

// The support card's text: "Supports Spell Skills.", "Cannot support Channeled Skills."
SupportFit fitFromText(const nlohmann::json& skillData, const nlohmann::json& card, const std::string& skill,
                       const std::string& support, std::string* reason) {
    const auto& desc = skillData[support].value("description", nlohmann::json::array());
    if (desc.empty() || !desc[0].is_array() || desc[0].empty()) return SupportFit::Unknown;
    // Every tag any skill has: a word in that list is a skill type.
    static std::set<std::string> known = [&] {
        std::set<std::string> k;
        for (const auto& [name, c] : skillData.items())
            for (const auto& t : c.value("tags", nlohmann::json::array())) k.insert(lower(t.get<std::string>()));
        return k;
    }();
    std::string text = desc[0][0].get<std::string>();
    SupportFit result = SupportFit::Unknown;
    // Sentences: "Supports Empower Skills. Cannot support Summon Skills."
    for (std::size_t start = 0; start < text.size();) {
        std::size_t end = text.find(". ", start);
        std::string sentence = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        start = end == std::string::npos ? text.size() : end + 2;
        while (!sentence.empty() && (sentence.back() == '.' || sentence.back() == ' ')) sentence.pop_back();
        const std::string low = lower(sentence);
        const bool cannot = low.rfind("cannot support ", 0) == 0;
        const bool supports = low.rfind("supports ", 0) == 0 || low.rfind("support ", 0) == 0;
        if (!cannot && !supports) continue;
        const std::string what = sentence.substr(sentence.find(' ', cannot ? 7 : 0) + 1);
        // A single named skill: "Supports Focused Shot".
        if (!cannot && skillData.contains(what) && lower(what) != "passive skill") {
            if (what == skill) {
                result = SupportFit::Fits;
                continue;
            }
            if (reason) *reason = "it only supports " + what;
            return SupportFit::DoesNotFit;
        }
        const std::string lowWhat = lower(what);
        if (lowWhat.find("skill") == std::string::npos) return SupportFit::Unknown;
        const auto types = skillTypes(what);
        bool any = false, understood = !types.empty();
        for (const std::string& t : types) {
            const auto has = hasType(card, t, known);
            if (!has) understood = false;
            else any = any || *has;
        }
        if (!understood) {
            if (cannot) continue;   // an unknown exclusion does not decide
            return SupportFit::Unknown;
        }
        if (cannot && any) {
            if (reason) *reason = "it cannot support " + what;
            return SupportFit::DoesNotFit;
        }
        if (!cannot) {
            // A summon's supports apply to its minion's own skills (Target Projection, "Supports Projectile Skills",
            // works on Summon Thunder Magus), so the summon's card tags cannot rule a support out.
            // Active or Passive is the summon skill's own slot, which does decide.
            const bool kindOnly = std::any_of(types.begin(), types.end(), [](const std::string& t) {
                return t == "active" || t == "passive" || t.rfind("active ", 0) == 0 || t.rfind("passive ", 0) == 0;
            });
            if (!any && !kindOnly && hasType(card, "summon", known).value_or(false)) return SupportFit::Unknown;
            if (!any) {
                if (reason) *reason = "it supports " + what;
                return SupportFit::DoesNotFit;
            }
            result = SupportFit::Fits;
        }
    }
    return result;
}

// Whether a tag set holds every tag of one of the groups.
bool anyGroup(const nlohmann::json& groups, const std::set<long long>& tags) {
    if (!groups.is_array()) return false;
    return std::any_of(groups.begin(), groups.end(), [&](const nlohmann::json& group) {
        return group.is_array() && std::all_of(group.begin(), group.end(), [&](const nlohmann::json& tag) {
                   return tag.is_number_integer() && tags.count(tag.get<long long>());
               });
    });
}

// The support's rule from tli-dps-calc's tables (support_rules.json, put on the cards by GameData::load): the skill has every tag of one "needs"
// group and of no "excludes" group. Unknown when either card lacks its part.
SupportFit fitFromGameRule(const nlohmann::json& skillCard, const nlohmann::json& supportCard) {
    const auto tagsIt = skillCard.find("game_tags");
    const auto ruleIt = supportCard.find("support_rule");
    if (tagsIt == skillCard.end() || !tagsIt->is_array() || ruleIt == supportCard.end() || !ruleIt->is_object())
        return SupportFit::Unknown;
    std::set<long long> tags;
    for (const auto& t : *tagsIt)
        if (t.is_number_integer()) tags.insert(t.get<long long>());
    const bool needed = anyGroup(ruleIt->value("needs", nlohmann::json::array()), tags);
    const bool excluded = anyGroup(ruleIt->value("excludes", nlohmann::json::array()), tags);
    return needed && !excluded ? SupportFit::Fits : SupportFit::DoesNotFit;
}

} // namespace

TagChange supportTagChange(const nlohmann::json& supportCard) {
    TagChange change;
    // Thunder Spike: Rumbling Thunder says "This skill gains the Mobility tag. Charges forward ...": on a support for one
    // skill, "this skill" is the supported one.
    static const std::regex kHas(R"(^(?:the supported skill|this skill) (?:now has|has|gains) the ([a-z ,-]+?) tags?\.?$)");
    static const std::regex kBecomes(R"(^the supported skill becomes an? (empower|channeled) skill\b.*$)");
    static const std::regex kRemoves(R"(^removes the ([a-z -]+?) tag from the supported skill\b.*$)");
    auto tagsIn = [](std::string list) {
        TagMask mask = 0;
        for (const char* joiner : {", and ", " and ", ", "})
            for (std::size_t at; (at = list.find(joiner)) != std::string::npos;) list.replace(at, std::strlen(joiner), ",");
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = std::min(list.find(',', start), list.size());
            if (const auto tag = skillTagFromString(list.substr(start, end - start))) mask |= bit(*tag);
            start = end + 1;
        }
        return mask;
    };
    auto read = [&](std::string line) {
        line = lower(line);
        // Whirling Blade: "... now has the Projectile tag. Wind Blade Quantity is not affected by Projectile Quantity bonuses".
        if (const auto stop = line.find(". "); stop != std::string::npos) line.resize(stop);
        std::smatch m;
        if (std::regex_match(line, m, kHas)) change.add |= tagsIn(m[1].str());
        else if (std::regex_match(line, m, kBecomes)) change.add |= tagsIn(m[1].str());
        else if (std::regex_match(line, m, kRemoves)) change.remove |= tagsIn(m[1].str());
    };
    for (const auto& block : supportCard.value("description", nlohmann::json::array())) {
        // Blocks of lines (the card, then each rolled tier); a plain line counts as a block of one.
        const nlohmann::json lines = block.is_array() ? block : nlohmann::json::array({block});
        for (const auto& l : lines) {
            if (!l.is_string()) continue;
            const std::string text = lower(l.get<std::string>());
            if (text.find("tag") == std::string::npos && text.find("becomes a") == std::string::npos) continue;
            // A rolled tier's lines joined by a backslash and an n (tlidb writes the two characters).
            std::size_t from = 0;
            for (std::size_t at; (at = text.find("\\n", from)) != std::string::npos; from = at + 2) read(text.substr(from, at - from));
            read(text.substr(from));
        }
    }
    return change;
}

SupportFit supportFits(const nlohmann::json& skillData, const std::string& skill, const std::string& support,
                       std::string* reason, const std::vector<std::string>& alongside) {
    if (!skillData.contains(skill) || !skillData.contains(support)) return SupportFit::Unknown;
    const nlohmann::json& original = skillData[skill];
    // Tags the skill's other supports give or take: the card as they leave it. The rules' numeric tag ids for a given tag
    // are not known, so with a change the card's text decides (its tags read by name).
    TagChange change;
    for (const std::string& other : alongside)
        if (other != support && skillData.contains(other)) {
            const TagChange c = supportTagChange(skillData[other]);
            change.add |= c.add;
            change.remove |= c.remove;
        }
    std::optional<nlohmann::json> changed;
    if (change.add || change.remove) {
        changed = original;
        nlohmann::json tags = nlohmann::json::array();
        for (const auto& t : original.value("tags", nlohmann::json::array())) {
            const auto tag = t.is_string() ? skillTagFromString(t.get<std::string>()) : std::nullopt;
            if (!tag || !(change.remove & bit(*tag))) tags.push_back(t);
        }
        for (std::size_t i = 0; i < static_cast<std::size_t>(SkillTag::Count); ++i) {
            const auto tag = static_cast<SkillTag>(i);
            if ((change.add & bit(tag)) && !(change.remove & bit(tag)) && std::ranges::find(tags, nlohmann::json(toString(tag))) == tags.end())
                tags.push_back(std::string(toString(tag)));
        }
        (*changed)["tags"] = std::move(tags);
    }
    const nlohmann::json& card = changed ? *changed : original;
    const SupportFit game = fitFromGameRule(original, skillData[support]);
    if (game == SupportFit::Fits && !change.remove) return SupportFit::Fits;
    std::string why;
    const SupportFit text = fitFromText(skillData, card, skill, support, &why);
    if (changed) {
        if (reason) *reason = why;
        return text;
    }
    if (game == SupportFit::Unknown) {
        if (reason) *reason = why;
        return text;
    }
    // A summon's supports act on its minions' skills (Target Projection on Summon Thunder Magus, Blind on a Module, both
    // used in game), whose tags the summon's own card lacks: there the game's "no" leaves it to the card's text.
    const auto& tags = card.value("tags", nlohmann::json::array());
    if (std::find(tags.begin(), tags.end(), "Summon") != tags.end()) {
        if (reason) *reason = why;
        return text;
    }
    if (reason) *reason = text == SupportFit::DoesNotFit && !why.empty() ? why : "the game does not allow it on " + skill;
    return SupportFit::DoesNotFit;
}

std::string skillFamily(const nlohmann::json& skillData, const std::string& name) {
    const std::string low = lower(name);
    if (low.starts_with("precise: ")) return looseKey(name.substr(9));
    if (low.starts_with("precise ")) {
        const std::string rest = name.substr(8);
        if (skillData.is_object() && skillData.contains(rest)) return looseKey(rest);
    }
    return looseKey(name);
}

double buildDps(const GameData& data, const nlohmann::json& build) {
    const DpsOnly dpsOnly;   // a number only: no sheet (DpsOnly.h)
    const BuildState state = loadBuild(data, build);
    if (state.main.name.empty()) return 0.0;
    const SkillDpsResult main = calculateMainSkillDps(state);
    return calculateFullDps(data, build, &main).dps;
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
        if (!active[i].is_object()) continue;   // an empty skill slot (null)
        const std::string name = nameOf(active[i], "skill");
        if (name == mainName) {
            // The main skill stays; each of its supports is weighed instead. An empty support slot is null; weighing a
            // support empties its slot, so the others keep their slots.
            const auto& supports = arrayOr(active[i], "supports");
            for (std::size_t s = 0; s < supports.size(); ++s) {
                if (!supports[s].is_object() || supports[s].value("trait", false)) continue;   // empty, or granted by a trait
                nlohmann::json copy = build;
                copy["skills"]["active"][i]["supports"][s] = nullptr;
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
        if (!passive[i].is_object()) continue;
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
