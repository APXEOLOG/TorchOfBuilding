// The build tests' shared helpers: the scraped game data, the sample builds, and a tiny data set with attack skills
// (defined in build_fixtures.cpp). The tests themselves are in test_build.cpp and test_build_*.cpp, by area.
#pragma once

#include "tob/Build.h"
#include "tob/GameData.h"
#include "tob/ModParser.h"
#include "tob/SkillDps.h"
#include "tob/Talents.h"
#include "tob/Upgrades.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <map>

namespace buildtest {

// data/ as scraped, loaded once.
const tob::GameData& gameData();
// The owner's Youga build (data/builds/youga_ultimate_one.json).
nlohmann::json youga();
// A friend's Youga 3 ("Myth"), transcribed from screenshots of the exact setup used in its dummy runs.
nlohmann::json youga3();
// Lewis's Youga, transcribed from screenshots and the owner's answers for the setup used in its dummy run.
nlohmann::json youga3Lewis();
// Puts the result's factors and rates in the test's failure message.
void describe(const tob::SkillDpsResult& r);

// A tiny game data set with one attack skill, so weapon tests do not depend on scraped data.
tob::GameData attackData();
// attackData() with the Seething Silhouette trait tree (Berserker Rehan).
tob::GameData seethingSilhouetteData();
// attackData()'s Test Strike with a Test Axe in the main hand; offHand adds a Test Dagger, conspire gloves with Conspire.
nlohmann::json attackBuild(bool offHand, bool conspire);
// attackBuild(false, false) with these lines on its gloves.
tob::SkillDpsResult withLines(std::initializer_list<const char*> lines);
// The DPS of the named ailment in the result, 0 without it.
double ailmentDps(const tob::SkillDpsResult& r, const std::string& name);
// The given main skill with extra ring lines and config vars.
tob::SkillDpsResult skillWith(const std::string& skill, std::initializer_list<const char*> lines,
                              const nlohmann::json& vars = nlohmann::json::object());
// Test Bolt with Test Elixir in the second slot (the Scent Bottle with the Test_Sage trait) and Timid in the third.
tob::SkillDpsResult elixirWith(std::initializer_list<const char*> lines, const nlohmann::json& ingredients,
                               bool sage = true, bool curse = false);
// The result's Sheet row of that name, null when the Sheet leaves it out.
inline const tob::SheetStat* sheetRow(const tob::SkillDpsResult& r, std::string_view name) {
    const auto it = std::ranges::find_if(r.sheet, [&](const tob::SheetStat& s) { return s.name == name; });
    return it == r.sheet.end() ? nullptr : &*it;
}

} // namespace buildtest
