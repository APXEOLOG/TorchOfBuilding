#pragma once

#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace tob {

// Build Loadouts (owner, 2026-11-22): variations of one build to compare, each wearing and picking its own parts while
// the inventories stay shared, so a switch never deletes anything.
//
// The build's top-level fields always hold the active loadout, so the engine and every older build read it as before.
// "loadouts": {"active": <index>, "list": [{"name": ..., "parts": {...}}]} keeps the others; the active one's entry has
// its name only (its parts are the build's own). A build without "loadouts" has one loadout, "Default".
//
// Build-wide (shared by every loadout): the gear, Hero Memory, prism and Inverse Image inventories ("inventory",
// "memory_inventory", "prism_inventory", "inverse_inventory"), the slates themselves ("slates": their mods and
// crafting), the character level, the dummy test records, "_comment" and "schema". Everything else is the loadout's:
// what is worn ("equipped" and its mirror "items", "memory_equipped" and "hero_memories"), the hero and its traits,
// talent pages (with the prisms installed on them), Pactspirits, follower, skills and Config ("config",
// "extra_lines"). A loadout's slate board is "slate_board" in its parts: [{"uid", "cell", "rotation", "flip", ...}]
// (with what the board wrote on each slate where it lay); slates not on it go back to the inventory. Slates and prisms
// carry a "uid" (given on the first switch) to be found again.
//
// Worn gear and memories are re-read from the shared inventories on a switch (an item edited in another loadout is
// worn as it is now); one deleted from the inventory is no longer worn, and a prism deleted from the inventory leaves
// its page.

std::vector<std::string> loadoutNames(const nlohmann::json& build);   // {"Default"} without "loadouts"
int activeLoadout(const nlohmann::json& build);

// The build with loadout `index` active (its "loadouts" updated): the one switch does. The build itself for the
// active one or an index out of range.
nlohmann::json switchLoadout(const nlohmann::json& build, int index);
// The build file loadout `index` stands for, without "loadouts" (for its DPS).
nlohmann::json loadoutBuild(const nlohmann::json& build, int index);

// New loadouts go at the end and become active. A copy takes the active loadout's parts; an empty one keeps only its
// hero and traits (nothing worn or picked, Config as a new build's). The name is made unique (" (2)").
nlohmann::json addLoadout(const nlohmann::json& build, const std::string& name, bool copyActive);
nlohmann::json duplicateLoadout(const nlohmann::json& build, int index);   // the copy is put after it, not activated
nlohmann::json renameLoadout(const nlohmann::json& build, int index, const std::string& name);
// Removes a loadout (the last one is kept): its gear, memories, slates and prisms stay in the inventories. Removing
// the active one makes the one before it active.
nlohmann::json removeLoadout(const nlohmann::json& build, int index);
nlohmann::json moveLoadout(const nlohmann::json& build, int from, int to);

// What loadout `b` wears or picks unlike `a`: "3 gear", "1 memory", "2 slates", "talents", "Pactspirits",
// "follower", "skills", "hero", "traits", "Config"; empty when they are the same.
std::vector<std::string> loadoutDifferences(const nlohmann::json& build, int a, int b);

} // namespace tob
