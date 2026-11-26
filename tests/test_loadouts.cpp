#include "tob/Loadouts.h"
#include "tob/GameData.h"
#include "tob/Upgrades.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <fstream>

// Build Loadouts (owner, 2026-11-22): tob/Loadouts.h.

using namespace tob;
using json = nlohmann::json;

namespace {

const GameData& gameData() {
    static const GameData data = GameData::load(TOB_DATA_DIR);
    return data;
}

json buildFile(const char* name) {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/" + name);
    return json::parse(in);
}

// A small build with each kind of part: two items worn of three, a memory worn, a slate on the board and one off it,
// a prism installed and one in the inventory, a Pactspirit and Config.
json sample() {
    return json::parse(R"({
      "schema": 1, "character_level": 95, "hero": "Scent Weaver|Sage",
      "inventory": [{"id": 1, "slot": "Helmet", "lines": ["+10% damage"]},
                    {"id": 2, "slot": "Belt", "lines": ["+5% damage"]},
                    {"id": 3, "slot": "Helmet", "lines": ["+20% damage"]}],
      "equipped": {"Helmet": 1, "Belt": 2},
      "items": [{"id": 2, "slot": "Belt", "lines": ["+5% damage"]}, {"id": 1, "slot": "Helmet", "lines": ["+10% damage"]}],
      "memory_inventory": [{"id": 1, "name": "Memory of Origin", "lines": ["+3% damage"]}],
      "memory_equipped": {"Origin": 1},
      "hero_memories": [{"slot": "Origin", "name": "Memory of Origin", "lines": ["+3% damage"]}],
      "slates": [{"kind": "custom", "name": "A", "lines": ["+1% damage"], "cell": [0, 0], "rotation": 1, "flip": true},
                 {"kind": "custom", "name": "B", "lines": ["+2% damage"], "rotation": 0}],
      "talents": [{"board": "Magister", "slot": 1, "nodes": [], "prism": {"name": "P1", "lines": []}}],
      "prism_inventory": [{"name": "P2", "lines": []}],
      "pactspirits": [{"name": "Dreamweaver", "kind": "x", "lines": []}],
      "skills": {"main": "", "active": [], "passive": []},
      "config": {"flags": ["cursed"], "vars": {}}
    })");
}

const json& slate(const json& b, const char* name) {
    for (const auto& s : b["slates"])
        if (s["name"] == name) return s;
    throw std::runtime_error("no slate");
}

} // namespace

TEST_CASE("Loadouts: a build without loadouts is one, Default, and loads as it is") {
    const json b = sample();
    CHECK(loadoutNames(b) == std::vector<std::string>{"Default"});
    CHECK(activeLoadout(b) == 0);
    CHECK(switchLoadout(b, 0) == b);
    CHECK(switchLoadout(b, 1) == b);   // out of range
    CHECK(loadoutBuild(b, 0) == b);
}

TEST_CASE("Loadouts: a copy wears what the active one wears; switching never deletes anything") {
    const json b = sample();
    json two = addLoadout(b, "Boss", true);
    CHECK(loadoutNames(two) == std::vector<std::string>{"Default", "Boss"});
    CHECK(activeLoadout(two) == 1);
    CHECK(two["equipped"] == b["equipped"]);
    CHECK(two["talents"][0]["prism"]["name"] == "P1");
    // Boss swaps its helmet, takes slate A off the board, puts B on, and drops its Pactspirit.
    two["equipped"]["Helmet"] = 3;
    json& slates = two["slates"];
    for (auto& s : slates) {
        if (s["name"] == "A") s.erase("cell");
        else s["cell"] = json::array({2, 2});
    }
    two["pactspirits"] = json::array();
    two["config"]["flags"] = json::array();

    const json back = switchLoadout(two, 0);
    CHECK(activeLoadout(back) == 0);
    CHECK(back["equipped"] == b["equipped"]);
    CHECK(back["items"].size() == 2);
    CHECK(back["inventory"] == b["inventory"]);   // the shared inventory keeps every item
    CHECK(slate(back, "A")["cell"] == json::array({0, 0}));
    CHECK(slate(back, "A")["rotation"] == 1);
    CHECK(!slate(back, "B").contains("cell"));
    CHECK(back["slates"].size() == 2);
    CHECK(back["pactspirits"] == b["pactspirits"]);
    CHECK(back["config"] == b["config"]);
    CHECK(back["character_level"] == 95);

    const json boss = switchLoadout(back, 1);
    CHECK(boss["equipped"]["Helmet"] == 3);
    CHECK(boss["items"][1]["lines"][0] == "+20% damage");   // "items" mirrors what is worn, for the engine
    CHECK(!slate(boss, "A").contains("cell"));
    CHECK(slate(boss, "B")["cell"] == json::array({2, 2}));
    CHECK(boss["pactspirits"].empty());
}

TEST_CASE("Loadouts: an empty loadout keeps the hero and wears nothing; the slates go to the inventory") {
    const json fresh = addLoadout(sample(), "Clear", false);
    CHECK(fresh["hero"] == "Scent Weaver|Sage");
    CHECK(fresh["equipped"].empty());
    CHECK(fresh["items"].empty());
    CHECK(!fresh.contains("talents"));
    CHECK(!fresh.contains("pactspirits"));
    CHECK(fresh["slates"].size() == 2);
    for (const auto& s : fresh["slates"]) CHECK(!s.contains("cell"));
    // The prism installed on Default's page went back to the prism inventory.
    CHECK(fresh["prism_inventory"].size() == 2);
    CHECK(fresh["inventory"].size() == 3);
}

TEST_CASE("Loadouts: prisms move between their inventory and the pages") {
    json two = addLoadout(sample(), "Boss", true);
    CHECK(two["prism_inventory"].size() == 1);   // P1 is installed again, P2 stays in the inventory
    two["prism_inventory"].push_back(two["talents"][0]["prism"]);   // Boss takes P1 off its page
    two["talents"][0].erase("prism");
    const json back = switchLoadout(two, 0);
    CHECK(back["talents"][0]["prism"]["name"] == "P1");
    CHECK(back["prism_inventory"].size() == 1);
    // A prism deleted from the inventory while another loadout is active leaves its page.
    json gone = switchLoadout(back, 1);
    auto& inv = gone["prism_inventory"];
    inv.erase(std::remove_if(inv.begin(), inv.end(), [](const json& p) { return p["name"] == "P1"; }), inv.end());
    const json without = switchLoadout(gone, 0);
    CHECK(!without["talents"][0].contains("prism"));
}

TEST_CASE("Loadouts: worn gear and memories are read from the shared inventories") {
    json two = addLoadout(sample(), "Boss", true);
    // Edited in Boss: the helmet both wear, and the memory.
    two["inventory"][0]["lines"] = json::array({"+30% damage"});
    two["memory_inventory"][0]["lines"] = json::array({"+9% damage"});
    two["hero_memories"][0]["lines"] = json::array({"+9% damage"});
    json back = switchLoadout(two, 0);
    CHECK(back["items"][1]["lines"][0] == "+30% damage");
    CHECK(back["hero_memories"][0]["lines"][0] == "+9% damage");
    // Deleted from the inventories: no longer worn.
    back["inventory"].erase(0);
    back["memory_inventory"] = json::array();
    const json boss = switchLoadout(back, 1);
    CHECK(!boss["equipped"].contains("Helmet"));
    CHECK(boss["items"].size() == 1);
    CHECK(!boss["memory_equipped"].contains("Origin"));
    CHECK(boss["hero_memories"][0]["lines"].empty());
}

TEST_CASE("Loadouts: rename, duplicate, move and remove keep the active loadout") {
    json b = addLoadout(sample(), "Boss", true);   // Default, Boss*
    b = renameLoadout(b, 0, "Boss");               // taken: made unique
    CHECK(loadoutNames(b)[0] == "Boss (2)");
    b = renameLoadout(b, 0, "Map");
    b = duplicateLoadout(b, 0);   // Map, Map copy, Boss*
    CHECK(loadoutNames(b) == std::vector<std::string>{"Map", "Map copy", "Boss"});
    CHECK(activeLoadout(b) == 2);
    b = moveLoadout(b, 2, 0);   // Boss*, Map, Map copy
    CHECK(loadoutNames(b) == std::vector<std::string>{"Boss", "Map", "Map copy"});
    CHECK(activeLoadout(b) == 0);
    b = removeLoadout(b, 0);   // the active one: the next becomes active
    CHECK(loadoutNames(b) == std::vector<std::string>{"Map", "Map copy"});
    CHECK(activeLoadout(b) == 0);
    CHECK(b["inventory"].size() == 3);
    CHECK(b["slates"].size() == 2);
    CHECK(b["prism_inventory"].size() + (b["talents"][0].contains("prism") ? 1 : 0) == 2);
    b = removeLoadout(b, 1);
    b = removeLoadout(b, 0);   // the last one stays
    CHECK(loadoutNames(b) == std::vector<std::string>{"Map"});
    b = renameLoadout(b, 0, "Default");
    CHECK(!b.contains("loadouts"));   // one loadout named Default is a build without loadouts
}

TEST_CASE("Loadouts: what one loadout wears and picks unlike another") {
    json two = addLoadout(sample(), "Boss", true);
    CHECK(loadoutDifferences(two, 0, 1).empty());
    two["equipped"]["Helmet"] = 3;
    two["equipped"].erase("Belt");
    for (auto& s : two["slates"]) s.erase("cell");
    two["pactspirits"] = json::array();
    two["config"]["flags"] = json::array();
    CHECK(loadoutDifferences(two, 0, 1) == std::vector<std::string>{"2 gear", "1 slate", "Pactspirits", "Config"});
}

TEST_CASE("Loadouts: each loadout's DPS is its own build's") {
    const json mia = buildFile("Mia_Sage_2.json");
    const double dps = buildDps(gameData(), mia);
    const json two = addLoadout(mia, "Bare", false);
    CHECK(buildDps(gameData(), loadoutBuild(two, 0)) == Catch::Approx(dps).epsilon(1e-12));
    const json back = switchLoadout(two, 0);
    CHECK(buildDps(gameData(), back) == Catch::Approx(dps).epsilon(1e-12));
    CHECK(buildDps(gameData(), loadoutBuild(back, 1)) == 0.0);   // no main skill
    // Its own copy: the same DPS.
    const json copy = addLoadout(mia, "Copy", true);
    CHECK(buildDps(gameData(), loadoutBuild(copy, 0)) == Catch::Approx(dps).epsilon(1e-12));
    CHECK(buildDps(gameData(), copy) == Catch::Approx(dps).epsilon(1e-12));
}
