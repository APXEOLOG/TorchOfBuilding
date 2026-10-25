#include "tob/Upgrades.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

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
    const auto weights = statWeights(gameData(), myth(), {"+5% additional damage", "+10% Movement Speed"});
    REQUIRE(weights.size() == 2);
    CHECK(weights[0].line == "+5% additional damage");
    CHECK(weights[0].used);
    CHECK(weights[0].gain == Approx(0.05).epsilon(1e-6));
    CHECK_FALSE(weights[1].used);   // no DPS effect
    CHECK(weights[1].gain == Approx(0.0).margin(1e-12));
}

TEST_CASE("Stat weights: every default line is understood by the parser") {
    for (const auto& w : statWeights(gameData(), myth(), defaultUpgradeLines())) {
        INFO(w.line);
        CHECK(w.used);
        CHECK(w.gain >= -1e-9);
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
    CHECK(witch->worth == Approx(base / 4.638e12).epsilon(0.005));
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
