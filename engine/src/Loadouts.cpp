#include "tob/Loadouts.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

// Build Loadouts: see tob/Loadouts.h for the file format and what each loadout keeps.

namespace tob {
namespace {

using json = nlohmann::json;

// Shared by every loadout; every other top-level field is the loadout's own.
const std::set<std::string> kShared = {"inventory",      "memory_inventory", "prism_inventory", "inverse_inventory",
                                       "slates",         "character_level",  "dummy_tests",     "_comment",
                                       "schema",         "loadouts"};
// What a slate keeps from where it lies: its place and what the board wrote on it (the Slates tab rewrites these from
// the board on loading; kept so a loadout's DPS is worked out from its own board while it is not active).
const char* kPlacement[] = {"cell", "rotation", "flip", "effective_lines", "core_talent_effect", "inactive_lines", "status"};
// Installed prisms and Inverse Images: the talent page's key and the inventory they go back to.
const std::pair<const char*, const char*> kInstalled[] = {{"prism", "prism_inventory"}, {"inverse", "inverse_inventory"}};

const json& arrayOr(const json& j, const char* key) {
    static const json empty = json::array();
    const auto it = j.find(key);
    return it != j.end() && it->is_array() ? *it : empty;
}

bool copiedFromBoard(const json& slate) {   // copying slates and the Nether King: their lines come from the board
    const std::string kind = slate.value("kind", "");
    return kind == "sparks" || kind == "netherking";
}

json defaultList() { return json::array({json{{"name", "Default"}}}); }

json& listOf(json& build) {
    json& loadouts = build["loadouts"];
    if (!loadouts.is_object()) loadouts = json::object();
    if (!loadouts["list"].is_array() || loadouts["list"].empty()) loadouts["list"] = defaultList();
    if (!loadouts["active"].is_number_integer()) loadouts["active"] = 0;
    return loadouts["list"];
}

void setActive(json& build, int index) { build["loadouts"]["active"] = index; }

// A "uid" on every slate and every prism and Inverse Image (in the inventories, on the talent pages, and in the stored
// loadouts' pages), so a loadout finds them again.
void ensureUids(json& build) {
    long long slateNext = 1;
    for (const auto& s : arrayOr(build, "slates")) slateNext = std::max(slateNext, s.value("uid", 0LL) + 1);
    if (build.contains("slates") && build["slates"].is_array())
        for (auto& s : build["slates"])
            if (!s.contains("uid")) s["uid"] = slateNext++;

    std::vector<json*> prisms;
    auto pages = [&prisms](json& talents) {
        if (!talents.is_array()) return;
        for (auto& page : talents)
            for (const auto& [key, inv] : kInstalled)
                if (page.is_object() && page.contains(key) && page[key].is_object()) prisms.push_back(&page[key]);
    };
    for (const auto& [key, inv] : kInstalled)
        if (build.contains(inv) && build[inv].is_array())
            for (auto& p : build[inv])
                if (p.is_object()) prisms.push_back(&p);
    if (build.contains("talents")) pages(build["talents"]);
    if (build.contains("loadouts") && build["loadouts"].contains("list"))
        for (auto& l : build["loadouts"]["list"])
            if (l.contains("parts") && l["parts"].contains("talents")) pages(l["parts"]["talents"]);
    long long prismNext = 1;
    for (const json* p : prisms) prismNext = std::max(prismNext, p->value("uid", 0LL) + 1);
    for (json* p : prisms)
        if (!p->contains("uid")) (*p)["uid"] = prismNext++;
}

// The active loadout's parts, read from the build's top level.
json partsOf(const json& build) {
    json parts = json::object();
    for (auto it = build.begin(); it != build.end(); ++it)
        if (!kShared.contains(it.key())) parts[it.key()] = it.value();
    json board = json::array();
    for (const auto& s : arrayOr(build, "slates")) {
        if (!s.contains("cell")) continue;
        json at = {{"uid", s.value("uid", 0LL)}};
        for (const char* key : kPlacement)
            if (s.contains(key)) at[key] = s[key];
        if (copiedFromBoard(s) && s.contains("lines")) at["lines"] = s["lines"];
        board.push_back(at);
    }
    parts["slate_board"] = board;
    return parts;
}

// An empty loadout: the active one's hero and traits, nothing worn or picked.
json freshParts(const json& build) {
    json parts = {{"skills", {{"main", ""}, {"active", json::array()}, {"passive", json::array()}}},
                  {"items", json::array()},
                  {"equipped", json::object()},
                  {"memory_equipped", json::object()},
                  {"config", {{"flags", json::array()}, {"vars", json::object()}}},
                  {"slate_board", json::array()}};
    for (const char* key : {"hero", "traits"})
        if (build.contains(key)) parts[key] = build[key];
    return parts;
}

// The slates where the loadout's board has them; the rest off the board, in the inventory.
void placeSlates(json& build, const json& board) {
    if (!build.contains("slates") || !build["slates"].is_array()) return;
    for (auto& s : build["slates"]) {
        const long long uid = s.value("uid", 0LL);
        const auto at = std::find_if(board.begin(), board.end(), [uid](const json& b) { return b.value("uid", -1LL) == uid; });
        for (const char* key : kPlacement)
            if (std::string(key) != "rotation" && std::string(key) != "flip") s.erase(key);
        if (at == board.end()) continue;
        for (auto it = at->begin(); it != at->end(); ++it)
            if (it.key() != "uid" && (it.key() != "lines" || copiedFromBoard(s))) s[it.key()] = it.value();
    }
}

// Worn items as the shared inventory has them now ("items" is what the engine reads); one no longer in the inventory
// is no longer worn.
void wearGear(json& build) {
    if (!build.contains("inventory") || !build["inventory"].is_array()) return;
    json& equipped = build["equipped"];
    if (!equipped.is_object()) equipped = json::object();
    json items = json::array();
    std::set<long long> worn;
    for (auto it = equipped.begin(); it != equipped.end();) {
        const long long id = it.value().is_number_integer() ? it.value().get<long long>() : 0;
        const auto& inv = build["inventory"];
        const auto item = std::find_if(inv.begin(), inv.end(), [id](const json& i) { return i.value("id", 0LL) == id; });
        if (item == inv.end() || !worn.insert(id).second) {
            it = equipped.erase(it);
            continue;
        }
        json copy = *item;
        copy["slot"] = it.key();
        items.push_back(copy);
        ++it;
    }
    build["items"] = items;
}

// Worn memories as the shared memory inventory has them now; one no longer in it leaves its slot empty.
void wearMemories(json& build) {
    if (!build.contains("memory_inventory") || !build["memory_inventory"].is_array() || !build.contains("hero_memories") ||
        !build["hero_memories"].is_array() || !build.contains("memory_equipped") || !build["memory_equipped"].is_object())
        return;
    json& equipped = build["memory_equipped"];
    const json& inv = build["memory_inventory"];
    for (auto& entry : build["hero_memories"]) {
        const std::string slot = entry.value("slot", "");
        if (slot.empty() || !equipped.contains(slot)) continue;
        const long long id = equipped[slot].is_number_integer() ? equipped[slot].get<long long>() : 0;
        const auto item = std::find_if(inv.begin(), inv.end(), [id](const json& i) { return i.value("id", 0LL) == id; });
        if (item == inv.end()) {
            equipped.erase(slot);
            entry = {{"slot", slot}, {"name", entry.value("name", "")}, {"lines", json::array()}, {"trait_level_bonus", 1}};
            continue;
        }
        json copy = *item;
        copy.erase("id");
        copy["slot"] = slot;
        entry = copy;
    }
}

// The leaving loadout's prisms and Inverse Images go back to their inventories.
void returnInstalled(json& build) {
    if (!build.contains("talents") || !build["talents"].is_array()) return;
    for (const auto& page : build["talents"])
        for (const auto& [key, inv] : kInstalled)
            if (page.is_object() && page.contains(key) && page[key].is_object()) {
                if (!build[inv].is_array()) build[inv] = json::array();
                build[inv].push_back(page[key]);
            }
}

// The coming loadout's prisms and Inverse Images are taken from their inventories (as they are there now); one no
// longer there leaves its page.
void takeInstalled(json& build) {
    if (!build.contains("talents") || !build["talents"].is_array()) return;
    for (auto& page : build["talents"])
        for (const auto& [key, inv] : kInstalled) {
            if (!page.is_object() || !page.contains(key)) continue;
            const long long uid = page[key].value("uid", 0LL);
            json& from = build[inv];
            if (!from.is_array()) from = json::array();
            const auto it = std::find_if(from.begin(), from.end(), [&](const json& p) {
                return uid ? p.value("uid", 0LL) == uid : p == page[key];
            });
            if (it == from.end()) {
                page.erase(key);
                continue;
            }
            page[key] = *it;
            from.erase(it);
        }
}

void applyParts(json& build, const json& parts) {
    for (auto it = build.begin(); it != build.end();)
        it = kShared.contains(it.key()) ? std::next(it) : build.erase(it);
    for (auto it = parts.begin(); it != parts.end(); ++it)
        if (it.key() != "slate_board" && !kShared.contains(it.key())) build[it.key()] = it.value();
    placeSlates(build, parts.value("slate_board", json::array()));
    wearGear(build);
    wearMemories(build);
    takeInstalled(build);
}

std::string uniqueName(const json& list, std::string name, int skip = -1) {
    if (name.empty()) name = "Loadout";
    auto taken = [&](const std::string& n) {
        for (int i = 0; i < static_cast<int>(list.size()); ++i)
            if (i != skip && list[i].value("name", "") == n) return true;
        return false;
    };
    if (!taken(name)) return name;
    for (int k = 2;; ++k)
        if (const std::string n = name + " (" + std::to_string(k) + ")"; !taken(n)) return n;
}

int count(const json& build) {
    const auto it = build.find("loadouts");
    if (it == build.end() || !it->is_object()) return 1;
    return std::max<int>(1, static_cast<int>(arrayOr(*it, "list").size()));
}

// One loadout named Default is a build without loadouts.
void tidy(json& build) {
    if (!build.contains("loadouts")) return;
    const json& list = build["loadouts"]["list"];
    if (list.size() == 1 && list[0].value("name", "") == "Default") build.erase("loadouts");
}

std::string counted(int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

} // namespace

std::vector<std::string> loadoutNames(const json& build) {
    std::vector<std::string> out;
    if (build.contains("loadouts") && build["loadouts"].is_object())
        for (const auto& l : arrayOr(build["loadouts"], "list")) out.push_back(l.value("name", "Loadout"));
    if (out.empty()) out.push_back("Default");
    return out;
}

int activeLoadout(const json& build) {
    const auto it = build.find("loadouts");
    if (it == build.end() || !it->is_object()) return 0;
    return std::clamp(it->value("active", 0), 0, count(build) - 1);
}

json switchLoadout(const json& build, int index) {
    const int active = activeLoadout(build);
    if (index == active || index < 0 || index >= count(build)) return build;
    json b = build;
    ensureUids(b);
    json& list = listOf(b);
    list[active]["parts"] = partsOf(b);
    returnInstalled(b);
    const json parts = list[index].value("parts", json::object());
    list[index].erase("parts");
    applyParts(b, parts);
    setActive(b, index);
    return b;
}

json loadoutBuild(const json& build, int index) {
    json b = switchLoadout(build, index);
    b.erase("loadouts");
    return b;
}

json addLoadout(const json& build, const std::string& name, bool copyActive) {
    json b = build;
    ensureUids(b);
    json& list = listOf(b);
    list.push_back({{"name", uniqueName(list, name)}, {"parts", copyActive ? partsOf(b) : freshParts(b)}});
    return switchLoadout(b, static_cast<int>(list.size()) - 1);
}

json duplicateLoadout(const json& build, int index) {
    if (index < 0 || index >= count(build)) return build;
    json b = build;
    ensureUids(b);
    const int active = activeLoadout(b);
    json& list = listOf(b);
    json parts = index == active ? partsOf(b) : list[index].value("parts", json::object());
    list.insert(list.begin() + index + 1, json{{"name", uniqueName(list, list[index].value("name", "Loadout") + " copy")},
                                               {"parts", std::move(parts)}});
    if (active > index) setActive(b, active + 1);
    return b;
}

json renameLoadout(const json& build, int index, const std::string& name) {
    if (index < 0 || index >= count(build) || name.empty()) return build;
    json b = build;
    json& list = listOf(b);
    list[index]["name"] = uniqueName(list, name, index);
    tidy(b);
    return b;
}

json removeLoadout(const json& build, int index) {
    if (count(build) <= 1 || index < 0 || index >= count(build)) return build;
    json b = index == activeLoadout(build) ? switchLoadout(build, index > 0 ? index - 1 : 1) : build;
    // Nothing it holds is lost: a stored loadout's gear, memories, slates and prisms are in the shared inventories (its
    // prisms went back to theirs when it was left) or worn by the active one.
    json& list = listOf(b);
    const int active = activeLoadout(b);
    list.erase(list.begin() + index);
    setActive(b, active > index ? active - 1 : active);
    tidy(b);
    return b;
}

json moveLoadout(const json& build, int from, int to) {
    const int n = count(build);
    if (from < 0 || from >= n || to < 0 || to >= n || from == to) return build;
    json b = build;
    const int active = activeLoadout(b);
    json& list = listOf(b);
    json moved = list[from];
    list.erase(list.begin() + from);
    list.insert(list.begin() + to, moved);
    int a = active;
    if (active == from) a = to;
    else if (from < active && to >= active) a = active - 1;
    else if (from > active && to <= active) a = active + 1;
    setActive(b, a);
    return b;
}

std::vector<std::string> loadoutDifferences(const json& build, int a, int b) {
    std::vector<std::string> out;
    if (a == b) return out;
    const json A = loadoutBuild(build, a), B = loadoutBuild(build, b);
    auto field = [](const json& j, const char* key) { return j.contains(key) ? j[key] : json(); };
    auto slotsDiffer = [&](const char* key) {
        const json ea = field(A, key).is_object() ? A[key] : json::object();
        const json eb = field(B, key).is_object() ? B[key] : json::object();
        std::set<std::string> slots;
        for (auto it = ea.begin(); it != ea.end(); ++it) slots.insert(it.key());
        for (auto it = eb.begin(); it != eb.end(); ++it) slots.insert(it.key());
        return static_cast<int>(std::count_if(slots.begin(), slots.end(), [&](const std::string& s) {
            return field(ea, s.c_str()) != field(eb, s.c_str());
        }));
    };
    if (A.contains("inventory")) {
        if (const int n = slotsDiffer("equipped")) out.push_back(counted(n, "gear", "gear"));
    } else if (field(A, "items") != field(B, "items")) {
        out.push_back("gear");
    }
    if (const int n = slotsDiffer("memory_equipped")) out.push_back(counted(n, "memory", "memories"));
    else if (!A.contains("memory_inventory") && field(A, "hero_memories") != field(B, "hero_memories")) out.push_back("memories");
    const json& sa = arrayOr(A, "slates");
    const json& sb = arrayOr(B, "slates");
    int slates = 0;
    for (std::size_t i = 0; i < std::min(sa.size(), sb.size()); ++i) {
        const bool onA = sa[i].contains("cell"), onB = sb[i].contains("cell");
        if (onA != onB || (onA && (sa[i]["cell"] != sb[i]["cell"] || field(sa[i], "rotation") != field(sb[i], "rotation") ||
                                   field(sa[i], "flip") != field(sb[i], "flip"))))
            ++slates;
    }
    if (slates) out.push_back(counted(slates, "slate", "slates"));
    const std::pair<const char*, const char*> picks[] = {{"hero", "hero"},     {"traits", "traits"},
                                                         {"talents", "talents"}, {"pactspirits", "Pactspirits"},
                                                         {"follower", "follower"}, {"skills", "skills"}};
    for (const auto& [key, label] : picks)
        if (field(A, key) != field(B, key)) out.push_back(label);
    if (field(A, "config") != field(B, "config") || field(A, "extra_lines") != field(B, "extra_lines")) out.push_back("Config");
    return out;
}

} // namespace tob
