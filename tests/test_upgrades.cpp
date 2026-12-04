#include "tob/Upgrades.h"
#include "tob/GameData.h"
#include "tob/Build.h"
#include "tob/SkillDps.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

using namespace tob;
using Catch::Approx;

namespace {

const GameData& gameData() {
    static const GameData data = GameData::load(TOB_DATA_DIR);
    return data;
}

nlohmann::json myth() {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/youga_myth_test.json");
    return nlohmann::json::parse(in);
}

} // namespace

TEST_CASE("Stat weights: an additional damage line is its own multiplier") {
    const auto weights = statWeights(gameData(), myth(), {"+5% additional damage", "+10% Max Life"});
    REQUIRE(weights.size() == 2);
    CHECK(weights[0].line == "+5% additional damage");
    CHECK(weights[0].used);
    CHECK(weights[0].gain == Approx(0.05).epsilon(1e-6));
    CHECK(weights[1].used);   // Max Life is modelled (Defence.cpp), but this build has no line scaling with it
    CHECK(weights[1].gain == Approx(0.0).margin(1e-12));
}

TEST_CASE("Stat weights: every default line is understood by the parser") {
    for (const auto& w : statWeights(gameData(), myth(), defaultUpgradeLines())) {
        INFO(w.line);
        CHECK(w.used);
        CHECK(w.gain >= -1e-9);
    }
}

// buildDps, the editors' hover what-ifs, skips the sheet (DpsOnly.h, 2026-11-11): every build's DPS is still the full
// calculation's, to the last bit.
TEST_CASE("buildDps without the sheet is the full calculation's DPS") {
    for (const auto& e : std::filesystem::directory_iterator(std::string(TOB_DATA_DIR) + "/builds")) {
        if (e.path().extension() != ".json") continue;
        INFO(e.path().filename().string());
        std::ifstream in(e.path());
        const nlohmann::json build = nlohmann::json::parse(in);
        const BuildState state = loadBuild(gameData(), build);
        if (state.main.name.empty()) continue;
        const SkillDpsResult main = calculateMainSkillDps(state);
        CHECK_FALSE(main.sheet.empty());
        CHECK(buildDps(gameData(), build) == calculateFullDps(gameData(), build, &main).dps);
    }
}

// The same remove-one-piece comparisons as the Myth friend's dummy runs (tests/test_build.cpp).
TEST_CASE("Contributions match removing each part by hand") {
    const nlohmann::json build = myth();
    const double base = buildDps(gameData(), build);
    const auto parts = contributions(gameData(), build);
    auto find = [&](const std::string& group, const std::string& name) -> const Contribution* {
        for (const Contribution& c : parts)
            if (c.group == group && c.name == name) return &c;
        return nullptr;
    };
    const Contribution* witch = find("Pactspirit", "Witch of the Night");
    REQUIRE(witch);
    CHECK(witch->worth == Approx(base / 3.860e12).epsilon(0.005));
    const Contribution* magus = find("Skill", "Summon Thunder Magus");
    REQUIRE(magus);
    CHECK(magus->dpsWithout < base);
    const Contribution* follower = find("Follower", "Witch Rat");
    REQUIRE(follower);
    CHECK(follower->worth == Approx(3.158).epsilon(0.005));
    // The main skill is never removed; its supports are weighed, except trait-granted ones.
    CHECK_FALSE(find("Skill", "Homing Frost Bolt"));
    CHECK(find("Support", "Multiple Projectiles"));
    CHECK_FALSE(find("Support", "Clockwork Core"));
    // Most valuable first.
    for (std::size_t i = 1; i < parts.size(); ++i)
        if (parts[i - 1].worth > 0.0 && parts[i].worth > 0.0) CHECK(parts[i - 1].worth >= parts[i].worth);
}

// The Skills tab saves an emptied support slot, and an empty skill slot, as null (alpha feedback, 2026-11-01:
// "cannot use value() with null").
TEST_CASE("Contributions skip empty support and skill slots") {
    nlohmann::json build = myth();
    nlohmann::json* main = nullptr;
    for (auto& s : build["skills"]["active"])
        if (s.value("name", "") == build["skills"].value("main", "")) main = &s;
    REQUIRE(main);
    auto& supports = (*main)["supports"];
    std::size_t emptied = 0;
    while (emptied < supports.size() && supports[emptied].value("trait", false)) ++emptied;
    REQUIRE(emptied + 1 < supports.size());
    const std::string gone = supports[emptied].value("name", ""), kept = supports.back().value("name", "");
    supports[emptied] = nullptr;
    build["skills"]["active"].push_back(nullptr);
    build["skills"]["passive"].push_back(nullptr);
    std::vector<Contribution> parts;
    REQUIRE_NOTHROW(parts = contributions(gameData(), build));
    auto has = [&](const std::string& group, const std::string& name) {
        return std::ranges::any_of(parts, [&](const Contribution& c) { return c.group == group && c.name == name; });
    };
    CHECK_FALSE(has("Support", gone));
    CHECK(has("Support", kept));
    CHECK_FALSE(has("Support", "support"));
    CHECK_FALSE(has("Skill", "skill"));
}

TEST_CASE("Support fit is read from the support card's text") {
    const nlohmann::json& skills = gameData().skills;
    CHECK(supportFits(skills, "Homing Frost Bolt", "Multiple Projectiles") == SupportFit::Fits);
    std::string why;
    CHECK(supportFits(skills, "Homing Frost Bolt", "Mass Effect", &why) == SupportFit::DoesNotFit);
    CHECK(why == "it supports Empower Skills");
    CHECK(supportFits(skills, "Aim", "Mass Effect") == SupportFit::Fits);
    CHECK(supportFits(skills, "Aim", "Well-Fought Battle") == SupportFit::Fits);
    CHECK(supportFits(skills, "Biting Cold", "Preparation") == SupportFit::Fits);
    CHECK(supportFits(skills, "Summon Thunder Magus", "Preparation") == SupportFit::DoesNotFit);   // a passive skill
    CHECK(supportFits(skills, "Biting Cold", "Deepened Curse") == SupportFit::Fits);
    CHECK(supportFits(skills, "Summon Thunder Magus", "Precise: Superpower") == SupportFit::Fits);
    CHECK(supportFits(skills, "Homing Frost Bolt", "Focused Shot: Aspire (Magnificent)", &why) == SupportFit::DoesNotFit);
    CHECK(why == "it only supports Focused Shot");
    // A summon's supports act on its minion's skills: Target Projection works on Thunder Magus (confirmed in game).
    CHECK(supportFits(skills, "Summon Thunder Magus", "Target Projection") != SupportFit::DoesNotFit);
}

// The rules in support_rules.json (tli-dps-calc's tables) decide before the card's text (owner, 2026-12-03).
TEST_CASE("Support fit follows support_rules.json") {
    const nlohmann::json& skills = gameData().skills;
    REQUIRE(skills["Ailment Termination"].contains("support_rule"));
    REQUIRE(skills["Homing Frost Bolt"].contains("game_tags"));
    // "Supports skills that hit enemies": the text cannot say, the rule can.
    CHECK(supportFits(skills, "Homing Frost Bolt", "Ailment Termination") == SupportFit::Fits);
    CHECK(supportFits(skills, "Aim", "Ailment Termination") == SupportFit::DoesNotFit);
    // Stricter than the text: Control Spell's "Supports Spell Skills" needs a spell that hits or deals damage over time,
    // and Spell Tangle leaves Channeled skills out.
    std::string why;
    CHECK(supportFits(skills, "Biting Cold", "Control Spell", &why) == SupportFit::DoesNotFit);
    CHECK(why == "the game does not allow it on Biting Cold");
    CHECK(supportFits(skills, "Homing Frost Bolt", "Control Spell") == SupportFit::Fits);
    CHECK(supportFits(skills, "Thundercloud", "Spell Tangle") == SupportFit::DoesNotFit);
    // Looser than the text: Elemental Impact ("Supports Attack Skills") takes any skill that hits.
    CHECK(supportFits(skills, "Homing Frost Bolt", "Elemental Impact") == SupportFit::Fits);
    // The text's reason stays when both say no.
    CHECK(supportFits(skills, "Homing Frost Bolt", "Mass Effect", &why) == SupportFit::DoesNotFit);
    CHECK(why == "it supports Empower Skills");
    // A summon: the game's "no" leaves it to the text (Blind on a Module, used in Mia's Sage setup), and a passive
    // summon still takes no Preparation.
    CHECK(supportFits(skills, "Module: Ratlin Stormer Captain", "Blind") != SupportFit::DoesNotFit);
    CHECK(supportFits(skills, "Summon Thunder Magus", "Preparation") == SupportFit::DoesNotFit);
}

// Every support in the test builds was set up in game, so none may be refused.
TEST_CASE("No support in the Youga builds is refused") {
    for (const char* file : {"youga_ultimate_one", "youga_myth_test", "youga_lewis_test", "Mia_Sage_2"}) {
        std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/" + file + ".json");
        const nlohmann::json build = nlohmann::json::parse(in);
        for (const char* kind : {"active", "passive"})
            for (const auto& skill : build["skills"].value(kind, nlohmann::json::array()))
                for (const auto& sup : skill.value("supports", nlohmann::json::array())) {
                    if (!sup.is_object()) continue;
                    std::string why;
                    const std::string s = skill.value("name", ""), p = sup.value("name", "");
                    INFO(file << ": " << p << " on " << s);
                    CHECK(supportFits(gameData().skills, s, p, &why) != SupportFit::DoesNotFit);
                }
    }
}
