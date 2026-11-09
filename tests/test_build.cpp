#include "tob/Build.h"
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

using namespace tob;
using Catch::Approx;

namespace {

const GameData& gameData() {
    static const GameData data = GameData::load(TOB_DATA_DIR);
    return data;
}

nlohmann::json youga() {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/youga_ultimate_one.json");
    return nlohmann::json::parse(in);
}

// A friend's Youga 3 ("Myth"), transcribed from screenshots of the exact setup used in its dummy runs.
nlohmann::json youga3() {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/youga_myth_test.json");
    return nlohmann::json::parse(in);
}

// Lewis's Youga, transcribed from screenshots and the owner's answers for the setup used in its dummy run.
nlohmann::json youga3Lewis() {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/youga_lewis_test.json");
    return nlohmann::json::parse(in);
}

void describe(const SkillDpsResult& r) {
    for (const DpsFactor& f : r.factors) UNSCOPED_INFO(f.name << ": x" << f.value);
    UNSCOPED_INFO("casts/s " << r.castsPerSecond << ", hits/cast " << r.hitsPerCast << ", tangles " << r.tangles
                             << ", unfired " << r.unfiredBolts << ", DPS " << r.dps);
}

} // namespace

TEST_CASE("Youga build: every line parses") {
    BuildState b = loadBuild(gameData(), youga());
    int failures = 0;
    for (const LineReport& l : b.lines) {
        if (l.ok) continue;
        UNSCOPED_INFO(l.source << ": \"" << l.line << "\" -> " << l.error);
        ++failures;
    }
    CHECK(failures == 0);
}

TEST_CASE("Prism areas are centred on the prism; even sizes extend right and down") {
    CHECK(prismAreaCells({5, 2}, "3x3").size() == 9);
    const auto two = prismAreaCells({0, 0}, "2x2");
    CHECK(two == std::vector<Cell>{{0, 0}, {0, 1}, {1, 0}, {1, 1}});
    const auto wide = prismAreaCells({3, 2}, "4x2");   // columns 2-5, rows 2-3
    CHECK(wide.front() == Cell{2, 2});
    CHECK(wide.back() == Cell{5, 3});
    CHECK(prismAreaCells({3, 2}, "7x1").size() == 7);
}

TEST_CASE("Inverse Image mirrors its 3x3 left-right and top-bottom") {
    const nlohmann::json page = {{"inverse", {{"slot", {6, 0}}}}};   // top-right corner
    CHECK(inverseSource(page, {0, 4}) == Cell{6, 0});
    CHECK(inverseSource(page, {1, 4}) == Cell{5, 0});
    CHECK(inverseSource(page, {0, 3}) == Cell{6, 1});
    CHECK_FALSE(inverseSource(page, {2, 4}).has_value());   // mirrors (4, 0), outside the 3x3
    CHECK(inverseEffect(page, 1) == Approx(0.0));            // untempered: nothing
    const nlohmann::json tempered = {{"inverse", {{"slot", {6, 0}}, {"micro", 200}}}};
    CHECK(inverseEffect(tempered, 1) == Approx(3.0));
}

TEST_CASE("Crafted prisms: per-point area effects, amplify, core replacement; Inverse Image copies") {
    const GameData& data = gameData();
    const nlohmann::json* lich = data.board("Lich");
    REQUIRE(lich != nullptr);
    auto lichPage = [](nlohmann::json& build) -> nlohmann::json& {
        for (auto& p : build["talents"])
            if (p["board"] == "Lich") return p;
        throw std::runtime_error("no Lich page");
    };
    auto prismDamage = [](const BuildState& b) {
        double total = 0;
        for (const Mod& m : b.mods.mods())
            if (m.source == "Prism: Test" && m.stat == "Damage") total += m.value;
        return total;
    };
    // Micro points around (5, 2) on the Youga Lich page, excluding the prism's own slot.
    nlohmann::json build = youga();
    int microPoints = 0;
    for (const auto& n : lichPage(build)["nodes"]) {
        const Cell cell{n[0].get<int>(), n[1].get<int>()};
        if (cell == Cell{5, 2} || std::abs(cell.first - 5) > 1 || std::abs(cell.second - 2) > 1) continue;
        for (const auto& node : (*lich)["nodes"])
            if (node["col"] == cell.first && node["row"] == cell.second && talentType(node) == 1) microPoints += n[2].get<int>();
    }
    REQUIRE(microPoints > 0);
    lichPage(build)["prism"] = {{"name", "Test"}, {"slot", {5, 2}}, {"area", "3x3"},
                                {"slot2", "All Micro Talent within the area also gain: +6% damage"}};
    CHECK(prismDamage(loadBuild(data, build)) == Approx(6.0 * microPoints));
    // "+75% to the effects of Random Affixes" is cosmetic: such a prism rolls its values already boosted (owner,
    // 2026-10-29: 10.5% Sealed Mana Compensation is the boosted 6%), so its lines count as written.
    lichPage(build)["prism"]["amplify"] = true;
    CHECK(prismDamage(loadBuild(data, build)) == Approx(6.0 * microPoints));

    // A replacement core talent removes the page's own core talent.
    auto coreLines = [](const BuildState& b) {
        int n = 0;
        for (const LineReport& l : b.lines) n += l.source == "Core talent: Off The Beaten Track";
        return n;
    };
    CHECK(coreLines(loadBuild(data, build)) > 0);
    lichPage(build)["prism"]["core_replace"] = {"+1000 Max Energy"};
    CHECK(coreLines(loadBuild(data, build)) == 0);
    // The replacement (or a mutation's addition) applies only while the page has its core talent selected.
    auto prismLines = [](const BuildState& b) {
        int n = 0;
        for (const LineReport& l : b.lines) n += l.source == "Prism: Test";
        return n;
    };
    const int withCore = prismLines(loadBuild(data, build));
    lichPage(build)["core"] = nlohmann::json::array();
    CHECK(prismLines(loadBuild(data, build)) == withCore - 1);

    // An untempered Inverse Image: talents in its mirrored area add nothing.
    nlohmann::json mirrored = youga();
    auto talentLines = [](const BuildState& b) {
        int n = 0;
        for (const LineReport& l : b.lines) n += l.source == "Talents: Lich";
        return n;
    };
    const int before = talentLines(loadBuild(data, mirrored));
    lichPage(mirrored)["inverse"] = {{"slot", {0, 2}}};   // mirrors into columns 5-6, rows 1-3
    CHECK(talentLines(loadBuild(data, mirrored)) < before);
}

TEST_CASE("A Max Active Divinity 1 slate talent counts once across the board") {
    nlohmann::json build = youga();
    build["slates"] = nlohmann::json::array();
    auto spellDamage = [&](int copies) {
        build["slates"] = nlohmann::json::array();
        for (int i = 0; i < copies; ++i)
            build["slates"].push_back({{"name", "Test " + std::to_string(i)}, {"cell", {2, i}},
                                       {"lines", {"+8% additional Spell Damage(Max Active Divinity: 1)", "+9% damage"}}});
        const BuildState b = loadBuild(gameData(), build);
        double additional = 0, increased = 0;
        for (const Mod& m : b.mods.mods())
            if (m.source.rfind("Slate: Test", 0) == 0) (m.type == ModType::Additional ? additional : increased) += m.value;
        return std::pair{additional, increased};
    };
    CHECK(spellDamage(1) == std::pair{8.0, 9.0});
    CHECK(spellDamage(2) == std::pair{8.0, 18.0});   // the marked line once, the plain one twice
    // A copy Judgment boosted is still the same talent: only one applies, the strongest (owner).
    build["slates"][1]["effective_lines"] = {"+11.2% additional Spell Damage(Max Active Divinity: 1)", "+12.6% damage"};
    const BuildState b = loadBuild(gameData(), build);
    double additional = 0;
    int inactive = 0;
    for (const Mod& m : b.mods.mods())
        if (m.source.rfind("Slate: Test", 0) == 0 && m.type == ModType::Additional) additional += m.value;
    for (const auto& l : b.lines)
        if (l.line.find("Max Active Divinity") != std::string::npos && l.error.find("already applies") != std::string::npos) ++inactive;
    CHECK(additional == Approx(11.2));
    CHECK(inactive == 1);
}

TEST_CASE("A slate the editor marks unsettled is left out") {
    nlohmann::json build = youga();
    build["slates"] = nlohmann::json::array();
    build["slates"].push_back({{"name", "Test"}, {"cell", {2, 2}}, {"lines", {"+9% damage"}}});
    auto increased = [&] {
        const BuildState b = loadBuild(gameData(), build);
        double sum = 0;
        for (const Mod& m : b.mods.mods())
            if (m.source.rfind("Slate: Test", 0) == 0) sum += m.value;
        return sum;
    };
    CHECK(increased() == 9.0);
    build["slates"][0]["unsettled"] = "it overlaps another slate";   // dropped where it does not fit (owner)
    CHECK(increased() == 0.0);
}

TEST_CASE("Activation Mediums use the chosen tier, bonus and rolls") {
    nlohmann::json build = youga();
    for (auto& skill : build["skills"]["active"])
        if (skill["name"] == "Selves of All Realms")
            skill["supports"][0] = {{"name", "Activation Medium: Preparation"}, {"tier", "1"}, {"bonus", "duration"},
                                    {"values", {5, 15}}};
    BuildState b = loadBuild(gameData(), build);
    std::vector<std::string> lines;
    for (const LineReport& l : b.lines)
        if (l.source == "Support: Activation Medium: Preparation (Selves of All Realms)") lines.push_back(l.line);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "Prepares the supported skill every 5 s");
    CHECK(lines[1] == "+15% additional Duration for the supported skill");   // the Cooldown bonus is left out

    // Defaults: the best tier with the Cooldown bonus at the top of its range.
    lines.clear();
    for (const LineReport& l : loadBuild(gameData(), youga()).lines)
        if (l.source == "Support: Activation Medium: Preparation (Biting Cold)") lines.push_back(l.line);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "The supported skill +25% additional Cooldown Recovery Speed");
}

// Each line of a medium rolls its own tier (owner, 2026-10-26): the owner's Preparation has its trigger at T2 (6 s)
// and its bonus at T0 (25%), which no single tier has.
TEST_CASE("Activation Medium lines take their own tiers") {
    const nlohmann::json& card = gameData().skills["Activation Medium: Preparation"];
    const std::vector<MediumGroup> groups = mediumGroups(card);
    REQUIRE(groups.size() == 2);   // the trigger, and the Cooldown/Duration bonus
    CHECK(groups[0].tiers == std::vector<std::string>{"3", "2", "1"});
    CHECK(groups[1].key == "bonus");
    nlohmann::json build = youga();
    for (auto& skill : build["skills"]["active"])
        if (skill["name"] == "Selves of All Realms")
            skill["supports"][0] = {{"name", "Activation Medium: Preparation"}, {"line_tiers", {"2", "0"}},
                                    {"bonus", "cooldown"}, {"values", {6, 25}}};
    std::vector<std::string> lines;
    for (const LineReport& l : loadBuild(gameData(), build).lines)
        if (l.source == "Support: Activation Medium: Preparation (Selves of All Realms)") lines.push_back(l.line);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "Prepares the supported skill every 6 s");
    CHECK(lines[1] == "The supported skill +25% additional Cooldown Recovery Speed");
}

// Regression check. tools/verify/youga_handcalc.py (no blinking) gave 7.941T without Deep Chill's nova, which was in
// the four 60 s dummy runs (7.64-8.37T, 2026-10-22). With the nova firing only on a Frost-Sealed target the engine
// gives 8.36T, inside that range (8.31T until per-% steps counted their fractions, 2026-10-31: the boots' Aura
// Effect). 7.66T since Ailment Termination stopped counting Freeze (owner's dummy runs, 2026-11-08), still inside the
// runs. That setup no longer exists; the dummy-verified build is Lewis's below.
TEST_CASE("Youga build reproduces the verified hand calculation") {
    BuildState b = loadBuild(gameData(), youga());
    SkillDpsResult r = calculateMainSkillDps(b);
    describe(r);

    CHECK(b.main.level == 36);
    CHECK(r.castsPerSecond == Approx(5.515).epsilon(0.005));
    CHECK(r.unfiredBolts == 10);   // 3 bolts x 4 Tangles x (2 later casts + its own) = 36, held at 10; the +24% cap is at 6
    CHECK(r.hitsPerCast == Approx(1.8));
    CHECK(r.tangles == 4);
    CHECK(r.frostbiteRating == 115);
    CHECK(r.critChance == Approx(0.7641).epsilon(0.002));
    CHECK(r.dps == Approx(7.659e12).epsilon(0.005));

    // The 4 Tangles' bolts count too (owner, 2026-10-30): without Multiple Projectiles, 2 x 4 x 3 = 24, held at 10
    // (counting one cast's own bolts only would give 2 x 3 = 6).
    nlohmann::json single = youga();
    for (auto& skill : single["skills"]["active"])
        if (skill["name"] == "Homing Frost Bolt")
            for (auto& sup : skill["supports"])
                if (sup.is_object() && sup.value("name", "") == "Multiple Projectiles") sup = nullptr;
    const SkillDpsResult one = calculateMainSkillDps(loadBuild(gameData(), single));
    CHECK(one.projectiles == 2);
    CHECK(one.unfiredBolts == 10);
}

TEST_CASE("Youga 3 build: every line parses") {
    BuildState b = loadBuild(gameData(), youga3());
    int failures = 0;
    for (const LineReport& l : b.lines) {
        if (l.ok) continue;
        UNSCOPED_INFO(l.source << ": \"" << l.line << "\" -> " << l.error);
        ++failures;
    }
    CHECK(failures == 0);
}

// Two 60 s runs before Deepened Curse replaced Increased Area on Biting Cold read 6.91T and 7.10T (owner, 2026-10-25),
// and the character sheet matched crit, Frostbite Effect, cast speed and penetration. With Deepened Curse the run reads
// 7.16T, 7.46T and 7.36T (mean 7.32T), 6.83T without Precise: Superpower on Thunder Magus (x1.048; engine x1.072) and 4.60T with Thunder Magus off
// (x1.557; engine x1.556, counting Enhanced Mark), 4.78T without Aim (up 100% of the time, owner; engine x1.555) and
// 4.48T without Witch of the Night (x1.596; engine x1.635) and 2.32T with the follower dismissed (x3.08; engine x3.16).
// Against each run the engine reads 3.5-7.5% high (7.70T, 7.18T, 4.95T, 4.95T, 4.64T, 2.44T), about 5% on average with
// no one piece standing out (every shared piece is confirmed). Since curse uptime (2026-10-30): its Preparation (every
// 8 s) keeps Biting Cold up 80% of the time, so the engine reads 6.89T, about 6% under the mean;
// 6.31T (14% under) since Ailment Termination stopped counting Freeze (2026-11-08). A regression check.
TEST_CASE("Youga 3 build matches its dummy runs") {
    SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), youga3()));
    describe(r);
    CHECK(r.castsPerSecond == Approx(4.790).epsilon(0.005));
    CHECK(r.hitsPerCast == Approx(1.8));
    CHECK(r.tangles == 4);
    CHECK(r.frostbiteRating == 120);
    CHECK(r.critChance == Approx(1.0));
    CHECK(r.dps == Approx(6.311e12).epsilon(0.005));
}

TEST_CASE("A curse cast by Preparation is up for its duration out of each renewal") {
    // Owner's runs (2026-10-30): with less Skill Effect Duration, Biting Cold dropped off between Preparation's casts.
    // The Myth build's Biting Cold lasts 5 s x 1.28 = 6.4 s and is renewed every 8 s (Preparation; its cooldown after
    // Cooldown Reduction is shorter), so it is up 80% of the time. ASSUMED: Preparation waits for the cooldown.
    BuildState b = loadBuild(gameData(), youga3());
    const double blended = calculateMainSkillDps(b).dps;
    BuildState always = b;
    always.config.flags["curse uptime: Biting Cold"] = true;   // skips the uptime: cursed all the time
    nlohmann::json noCurse = youga3();
    for (auto& s : noCurse["skills"]["active"])
        if (s.is_object() && s.value("name", "") == "Biting Cold") s = nullptr;
    const double up = calculateMainSkillDps(always).dps, down = calculateMainSkillDps(loadBuild(gameData(), noCurse)).dps;
    REQUIRE(down < up);
    CHECK(blended == Approx(0.8 * up + 0.2 * down).epsilon(0.002));
}

TEST_CASE("Character sheet totals match the DPS calculation and list their sources") {
    SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), youga3()));
    auto row = [&r](const std::string& name) -> const SheetStat& {
        for (const SheetStat& s : r.sheet)
            if (s.name == name) return s;
        FAIL("no sheet row " << name);
        return r.sheet.front();
    };
    // The same numbers as the Hit breakdown: the generic and Cold Damage Bonus make its +695%, x6.82 crit, and a
    // Frostbite total above the 120 cap.
    CHECK(std::stod(row("Damage Bonus").value) + std::stod(row("Cold Damage Bonus").value) == Approx(695.0).epsilon(0.001));
    CHECK(row("Spell Critical Strike Damage").value == "682%");
    CHECK(row("Spells cast per second").value == "4.79 /s");
    CHECK(std::stod(row("Max Frostbite Rating").value) >= 120);
    // A bonus is the sum of its sources; the additional bonuses' product is the Hit's Additional damage factor.
    double sum = 0.0;
    for (const SheetSource& src : row("Damage Bonus").sources) sum += std::stod(src.value);
    CHECK(sum == Approx(std::stod(row("Damage Bonus").value)).epsilon(0.001));
    const double additional = (1.0 + std::stod(row("Additional Damage Bonus").value) / 100.0) *
                              (1.0 + std::stod(row("Additional Cold Damage").value) / 100.0);
    for (const DpsFactor& f : r.factors)
        if (f.name == "Additional damage") CHECK(additional == Approx(f.value).epsilon(0.001));
    CHECK_FALSE(row("Intelligence").sources.empty());
    // Sources in a special bucket name it and add up before multiplying, as the calculation does (the Sheet's
    // per-kind subtotals rely on it: two wands' Tangle Damage Enhancement is x1.94, not x1.5 x 1.44).
    double product = 1.0;
    std::map<std::string, double> buckets;
    bool tangle = false;
    for (const SheetSource& src : row("Additional Damage Bonus").sources) {
        const auto open = src.value.rfind(" (");
        if (open != std::string::npos) {
            buckets[src.value.substr(open)] += std::stod(src.value);
            tangle = tangle || src.value.ends_with("(tangle damage enhancement)");
        } else {
            product *= 1.0 + std::stod(src.value) / 100.0;
        }
    }
    for (const auto& [name, bucketSum] : buckets) product *= 1.0 + bucketSum / 100.0;
    CHECK(tangle);
    CHECK(product == Approx(1.0 + std::stod(row("Additional Damage Bonus").value) / 100.0).epsilon(0.001));
    // Every damage type's rows are listed when they are not 0 (owner, 2026-10-31), not only the skill's own type.
    for (const SheetStat& s : r.sheet) CHECK(s.value != "0%");
}

TEST_CASE("Lewis's Youga build: every line parses") {
    BuildState b = loadBuild(gameData(), youga3Lewis());
    int failures = 0;
    for (const LineReport& l : b.lines) {
        if (l.ok) continue;
        UNSCOPED_INFO(l.source << ": \"" << l.line << "\" -> " << l.error);
        ++failures;
    }
    CHECK(failures == 0);
}

// One 63 s run of this setup read 3.47T (owner, 2026-10-25). It matched (3.49T) until Enhanced Mark from Thunder Magus'
// Target Projection reached the main skill; the engine now gives 4.06T (Biting Cold up 99%; 4.00T until Selves effect counted 6.25 steps of
// +2% Cooldown Recovery Speed, 2026-10-31), an open 17% overestimate.
TEST_CASE("Lewis's Youga build against its dummy run") {
    SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), youga3Lewis()));
    describe(r);
    CHECK(r.frostbiteRating == 100);   // exactly 100 is Frozen
    CHECK(r.tangles == 4);
    CHECK(r.hitsPerCast == Approx(1.8));
    CHECK(r.dps == Approx(3.722e12).epsilon(0.005));   // 4.06T until Ailment Termination stopped counting Freeze (2026-11-08)
}

// Mia's Sage, second setup (True Flame Immolation with no supports, Secret Origin Unleash, Ishtar): her sheet matches
// row for row and her dummy read 3.86T; the engine gives 3.92T (35% Aura Effect, as her sheet) at 15 casts a second with the Module's Weakness
// Infiltration minion bug. Her hits were 61.3-67.2B and 594.1-648.2B. It read 3.87T until her wand's Lv. 25 Control
// Spell took level bonuses (Lv. 34; owner, 2026-11-03: gear-granted supports gain them, tested in game).
// A regression check: the DPS should not change unasked. (Her first setup, Mia_Sage.json, is no longer pinned.)
TEST_CASE("Mia's second Sage setup against its dummy run") {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
    const BuildState b = loadBuild(gameData(), nlohmann::json::parse(in));
    int failures = 0;
    for (const LineReport& l : b.lines) {
        if (l.ok) continue;
        UNSCOPED_INFO(l.source << ": \"" << l.line << "\" -> " << l.error);
        ++failures;
    }
    CHECK(failures == 0);
    const SkillDpsResult r = calculateMainSkillDps(b);
    describe(r);
    CHECK(r.dps == Approx(3.920e12).epsilon(0.005));
}

// True Flame Immolation cannot be cast as a Tangle (owner, 2026-11-08): Spell Tangle adds only its "+27.9% additional
// damage" (Lv. 20 with Mia's level bonuses), so her Acquaintance's Dormant Entanglement has no inactivated Tangle to
// count (it read 7.02T, x1.40 more, when the skill was tangled).
TEST_CASE("Spell Tangle on True Flame Immolation adds only its additional damage") {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
    nlohmann::json build = nlohmann::json::parse(in);
    build["skills"]["active"][0]["supports"][0] = {{"name", "Spell Tangle"}, {"level", 20}};
    const BuildState b = loadBuild(gameData(), build);
    CHECK_FALSE(b.main.spellTangle);
    CHECK_FALSE((b.main.tags & bit(SkillTag::Tangle)) != 0);
    const SkillDpsResult r = calculateMainSkillDps(b);
    CHECK(r.tangles == Approx(1.0));
    CHECK(r.dps == Approx(3.920e12 * 1.279).epsilon(0.005));
}

// Core talents do not stack (owner, 2026-10-31): Mia's Magister page already has Bunch, so a belt reblended to Bunch
// adds nothing (it read 7.29T before the rule) and its two lines are listed as inactive. Her Affliction blend only
// reaches her Ignite, so the DPS stays at the pinned 3.920T.
TEST_CASE("A belt's Blending Ritual does not stack with the same core talent") {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
    nlohmann::json build = nlohmann::json::parse(in);
    const std::string bunch =
        "[Bunch] +1 to Max Focus Blessing Stacks | +3% additional Spell Damage per stack of Focus Blessing owned";
    for (auto& item : build["items"]) {
        if (item["slot"] != "Belt") continue;
        item["craft"]["blending"]["text"] = bunch;
        auto& lines = item["lines"];
        lines[lines.size() - 2] = "[Bunch] +1 to Max Focus Blessing Stacks";
        lines[lines.size() - 1] = "+3% additional Spell Damage per stack of Focus Blessing owned";
    }
    const BuildState b = loadBuild(gameData(), build);
    int inactive = 0;
    for (const LineReport& l : b.lines)
        if (l.source.starts_with("Gear: Belt") && l.error.find("core talents do not stack") != std::string::npos) ++inactive;
    CHECK(inactive == 2);
    CHECK(calculateMainSkillDps(b).dps == Approx(3.920e12).epsilon(0.005));
}

// The wand's Spell Amp Advanced Sequence (alpha feedback 5, Mia): "+120% Spell Amplification Aura" reaches her boots'
// Precise Spell Amplification, so its +40% additional Spell Damage goes from x1.35 Aura Effect (+54%) to x2.55 (+102%).
// The Config tab lists what Mia's calculation reads (alpha feedback 2): her build asks for the damage cap, not for
// other skills' values.
TEST_CASE("Mia's calculation reads only her own Config names") {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
    const nlohmann::json build = nlohmann::json::parse(in);
    std::set<std::string> read;
    {
        const ConfigReadLog log(read);
        calculateMainSkillDps(loadBuild(gameData(), build));
    }
    CHECK(read.contains("damage cap"));
    for (const char* other : {"ring of blades hits per blade", "terra recast interval", "icy blades hitting the dummy",
                              "beam reaps per second", "exclude Lightning"})
        CHECK_FALSE(read.contains(other));
}

// Its "-20% additional ... Sealed Mana Compensation" changes nothing here: the boots' aura seals no Mana.
TEST_CASE("The Spell Amp Sequence scales a Precise Spell Amplification") {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
    nlohmann::json build = nlohmann::json::parse(in);
    const double plain = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    for (auto& item : build["items"]) {
        if (item["slot"] != "Off Hand") continue;
        item["lines"].push_back("+120% Spell Amplification Aura");
        item["lines"].push_back("-20% additional Spell Amplification Sealed Mana Compensation");
    }
    const BuildState b = loadBuild(gameData(), build);
    for (const LineReport& l : b.lines)
        if (l.source.starts_with("Gear: Off Hand")) CHECK(l.ok);
    CHECK(calculateMainSkillDps(b).dps == Approx(plain * 2.02 / 1.54).epsilon(0.002));
}

// A Vorax limb's grafted legendary affixes are inactive while that legendary is worn (owner, 2026-11-01; the game's card
// shows "Howling Wind:Gale(Inactive)"). Girth's Vorax ring has two Dawn Break grafts; with Dawn Break worn as his other
// ring they add nothing, and the DPS is the same as the limb without them.
TEST_CASE("Vorax grafts are inactive while their legendary is worn") {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Girth_Rosa.json");
    nlohmann::json build = nlohmann::json::parse(in);
    build["skills"]["main"] = "Berserking Blade";
    for (auto& item : build["items"])
        if (item["slot"] == "Ring 1")
            item = {{"slot", "Ring 1"},
                    {"name", "Dawn Break"},
                    {"craft", {{"kind", "legendary"}, {"legendary", {{"name", "Dawn Break"}}}}},
                    {"lines", {"+35 Max Life", "+750 Armor and Evasion", "+50 Strength", "Have Fervor",
                               "Has 65 point(s) of fixed Fervor Rating", "+1% additional damage per 2 Fervor Rating"}}};
    const BuildState worn = loadBuild(gameData(), build);
    int inactive = 0;
    for (const LineReport& l : worn.lines)
        if (l.source.starts_with("Gear: Ring 2") && l.error == "inactive: grafted from Dawn Break, which is worn") ++inactive;
    CHECK(inactive == 2);
    nlohmann::json without = build;
    for (auto& item : without["items"])
        if (item["slot"] == "Ring 2") {
            item["craft"].erase("organ");
            auto& lines = item["lines"];
            lines.erase(std::remove_if(lines.begin(), lines.end(), [](const nlohmann::json& l) {
                            return l == "Have Fervor" || l == "+1% additional damage per 2 Fervor Rating";
                        }), lines.end());
        }
    CHECK(calculateMainSkillDps(worn).dps == Approx(calculateMainSkillDps(loadBuild(gameData(), without)).dps));
    // Without Dawn Break worn, the grafts work.
    std::ifstream again(std::string(TOB_DATA_DIR) + "/builds/Girth_Rosa.json");
    const BuildState own = loadBuild(gameData(), nlohmann::json::parse(again));
    CHECK(std::none_of(own.lines.begin(), own.lines.end(),
                       [](const LineReport& l) { return l.error.starts_with("inactive: grafted from"); }));
}

// Pantheon's Elegy is the exception (owner, 2026-11-01): a grafted Dirge works beside a worn Pantheon's Elegy with
// another god's Dirge; its own god's Dirge does not. ASSUMED (owner unsure: let them work for now): its other grafted
// lines work. A saved graft's "resolved" lines are the item lines it placed.
TEST_CASE("A grafted Pantheon's Elegy Dirge works beside another god's Pantheon's Elegy") {
    auto build = [](const std::string& wornDirge, const std::string& graftDirge) {
        nlohmann::json limb = {{"slot", "Helmet"},
                               {"name", "Vorax Limb: Head"},
                               {"craft", {{"kind", "vorax"},
                                          {"organ", {{"legendary", "Pantheon's Elegy"},
                                                     {"lines", {{{"text", graftDirge}, {"resolved", {graftDirge}}},
                                                                {{"text", "+6% Movement Speed"}, {"resolved", {"+6% Movement Speed"}}}}}}}}},
                               {"lines", {"+20 Max Life", graftDirge, "+6% Movement Speed"}}};
        nlohmann::json elegy = {{"slot", "Chest"},
                                {"name", "Pantheon's Elegy"},
                                {"craft", {{"kind", "legendary"}, {"legendary", {{"name", "Pantheon's Elegy"}}}}},
                                {"lines", {"+110 Max Life", "+6% Movement Speed", wornDirge}}};
        nlohmann::json b = {{"items", {limb, elegy}}};
        std::vector<std::string> dead;
        for (const LineReport& l : loadBuild(gameData(), b).lines)
            if (l.error.starts_with("inactive: grafted from")) dead.push_back(l.line);
        return dead;
    };
    CHECK(build("God of Might's Dirge", "God of War's Dirge").empty());
    CHECK(build("God of War's Dirge", "God of War's Dirge") == std::vector<std::string>{"God of War's Dirge"});
}

// A legendary keeps its base's own line (tlidb shows it above the affixes): gear stats, and a jewellery or belt base's
// line, which tlidb keeps in another block ("+24 Intelligence" on Immolating World). Phantom's page also shows other
// items (Frantic Shadow), whose weapon stats are not Phantom's.
TEST_CASE("Legendaries keep their base's own line") {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/json/legendaries.json");
    const nlohmann::json legendaries = nlohmann::json::parse(in);
    auto implicit = [&](const char* name) { return legendaries.at(name).at("implicit").get<std::vector<std::string>>(); };
    CHECK(implicit("Immolating World") == std::vector<std::string>{"+24 Intelligence"});
    CHECK(implicit("Omni-Elixir Notes") == std::vector<std::string>{"+110 Max Life"});
    CHECK(implicit("Israfel's Laws") == std::vector<std::string>{"+120 gear Energy Shield"});
    CHECK(implicit("Scorching Tempo") ==
          std::vector<std::string>{"500 Critical Strike Rating", "1.2 Attack Speed", "Adds 32 - 32 Fire Damage to Spells"});
    CHECK(implicit("Phantom") == std::vector<std::string>{"+3 Intelligence"});
}

// Enhanced Mark is a debuff on the target: Target Projection on Thunder Magus raises the main skill's Projectile Damage
// taken by 15%. Confirmed: turning Thunder Magus off cost the Myth build x1.557 (engine x1.556 with the Mark).
TEST_CASE("Enhanced Mark from a Spirit Magus' support reaches the main skill") {
    nlohmann::json build = youga3();
    const double with = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    for (auto& skill : build["skills"]["passive"]) {
        if (skill["name"] != "Summon Thunder Magus") continue;
        auto& sup = skill["supports"];
        for (auto it = sup.begin(); it != sup.end(); ++it)
            if ((*it)["name"] == "Target Projection") { sup.erase(it); break; }
    }
    const double without = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    CHECK(with / without == Approx(1.15).epsilon(0.001));
}

TEST_CASE("Lucky Critical Strike rolls crit twice") {
    nlohmann::json build = youga();
    const double base = calculateMainSkillDps(loadBuild(gameData(), build)).critChance;
    build["items"][0]["lines"].push_back("Lucky Critical Strike");
    const double lucky = calculateMainSkillDps(loadBuild(gameData(), build)).critChance;
    CHECK(lucky == Approx(1.0 - (1.0 - base) * (1.0 - base)));
}

TEST_CASE("Main Skill Level only raises the main skill") {
    nlohmann::json build = youga();
    build["items"][0]["lines"].push_back("+4 Main Skill Level");
    CHECK(loadBuild(gameData(), build).main.level == 40);
}

namespace {

// A tiny game data set with one attack skill, so weapon tests do not depend on scraped data.
GameData attackData() {
    GameData d;
    d.boards = nlohmann::json::array();
    d.traits = nlohmann::json::array();
    d.alternateYouga = nlohmann::json::object();
    nlohmann::json levels = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        levels.push_back({{"level", i}, {"text", {"Deals 200% Weapon Attack Damage."}}});
    d.skills = {{"Test Strike", {{"name", "Test Strike"}, {"tags", {"Attack", "Melee", "Physical"}},
                                 {"stats", nlohmann::json::object()}, {"levels", levels}}}};
    // Shadow Strike skills: a plain one, and one with Wilt Spike's buff (+3% per stack, +1 Shadow at max).
    d.skills["Test Spike"] = {{"name", "Test Spike"}, {"tags", {"Attack", "Melee", "Physical", "Shadow Strike"}},
                              {"stats", nlohmann::json::object()}, {"levels", levels}};
    nlohmann::json buffed = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        buffed.push_back({{"level", i},
                          {"text", {"Deals 200% Weapon Attack Damage.",
                                    "Gains 1 stack of buff when this skill hits. Lasts 4 s. Stacks up to 5 times",
                                    "+3% additional Physical Damage (multiplies) for every stack of buffs",
                                    "Shadow Quantity +1 when buff reaches max stacks"}}});
    d.skills["Test Buff Spike"] = {{"name", "Test Buff Spike"}, {"tags", {"Attack", "Melee", "Physical", "Shadow Strike"}},
                                   {"stats", nlohmann::json::object()}, {"levels", buffed}};
    // Frost Spike's card (Physical here): a thrust, and 2 Icy Blades that bonuses do not add to.
    nlohmann::json blades = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        blades.push_back({{"level", i},
                          {"text", {"Thrust:", "Deals 200% Weapon Attack Damage.", "Icy Blade:", "Deals 200% Weapon Attack Damage.",
                                    "Fires 2 Projectiles in its base state",
                                    "+1 Projectile Quantity when this skill hits an enemy with at least 60 Frostbite Rating",
                                    "+10% additional damage when this skill hits an enemy with at least 30 Frostbite Rating",
                                    "This skill's Projectile Quantity is not affected by bonuses",
                                    "+8% additional Damage for every +1 Projectile Quantity of this skill"}}});
    d.skills["Test Frost Spike"] = {{"name", "Test Frost Spike"},
                                    {"tags", {"Attack", "Melee", "Projectile", "Physical", "Shadow Strike"}},
                                    {"stats", nlohmann::json::object()}, {"levels", blades}};
    // Rain of Arrows' card: a share of Projectile Speed bonuses as additional damage.
    nlohmann::json arrows = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        arrows.push_back({{"level", i},
                          {"text", {"Deals 200% Weapon Attack Damage.",
                                    "25% of bonuses to Projectile Speed for this skill (up to 200% ) also apply to this skill's "
                                    "additional damage"}}});
    d.skills["Test Arrows"] = {{"name", "Test Arrows"}, {"tags", {"Attack", "Projectile", "Physical"}},
                               {"stats", nlohmann::json::object()}, {"levels", arrows}};
    // An Attack Mobility Skill to weave in.
    d.skills["Test Leap"] = {{"name", "Test Leap"}, {"tags", {"Attack", "Mobility", "Melee", "Physical"}},
                             {"stats", nlohmann::json::object()}, {"levels", levels}};
    // Double Thrusts: "thrusts forward twice" in its description.
    nlohmann::json thrust = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        thrust.push_back({{"level", i}, {"text", {"Thrust:", "Deals 100% Weapon Attack Damage"}}});
    d.skills["Test Thrusts"] = {{"name", "Test Thrusts"}, {"tags", {"Attack", "Melee", "Physical", "Shadow Strike"}},
                                {"stats", nlohmann::json::object()}, {"levels", thrust},
                                {"description", {{"Casts the skill and thrusts forward twice, dealing 100% Weapon Attack Damage."},
                                                 {"Thrust:", "Deals 100% Weapon Attack Damage"}}}};
    nlohmann::json twoPart = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        twoPart.push_back({{"level", i},
                           {"text", {"Lance:", "Deals 300% Weapon Attack Damage.", "Blast:", "Deals 100% Weapon Attack Damage."}}});
    d.skills["Test Shot"] = {{"name", "Test Shot"}, {"tags", {"Attack", "Projectile"}},
                             {"stats", nlohmann::json::object()}, {"levels", twoPart}};
    nlohmann::json spell = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) spell.push_back({{"level", i}, {"text", {"Deals 100-100 Spell Cold Damage"}}});
    nlohmann::json erosion = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) erosion.push_back({{"level", i}, {"text", {"Deals 100-100 Spell Erosion Damage"}}});
    d.skills["Test Rot"] = {{"name", "Test Rot"}, {"tags", {"Spell", "Erosion"}},
                            {"stats", {{"Cast Speed", "2"}}}, {"levels", erosion}};
    nlohmann::json ranged = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) ranged.push_back({{"level", i}, {"text", {"Deals 0-300 Spell Lightning Damage"}}});
    d.skills["Test Spark"] = {{"name", "Test Spark"}, {"tags", {"Spell", "Lightning"}},
                              {"stats", {{"Cast Speed", "1"}}}, {"levels", ranged}};
    // True Flame Immolation (in-game tooltip, owner): no level table below 20.
    d.skills["True Flame Immolation"] = {
        {"name", "True Flame Immolation"}, {"tags", {"Spell", "Cold"}}, {"stats", nlohmann::json::object()},
        {"granted_by", "Immolating World"},
        {"levels", {{{"level", 20},
                     {"text", {"Deals 233-233 Spell Cold Damage for each stack of Focus Blessing or Tenacity Blessing consumed",
                               "For every 1% Cooldown Recovery Speed, grants Focus Blessing and Tenacity Blessing with 2.5% "
                               "Max Stacks after this skill is cast",
                               "Converts 100% of this skill's Cold Damage to Fire Damage"}}}}}};
    // Cold Pulse (Gemma's Frostbitten Heart; owner's dummy tests): as in skills_owner.json.
    d.skills["Cold Pulse"] = {{"name", "Cold Pulse"}, {"tags", {"Spell", "Cold", "Area", "Elemental"}},
                              {"stats", nlohmann::json::object()}, {"granted_by", "Frostbitten Heart"},
                              {"levels", {{{"level", 20}, {"text", {"Deals 200-200 Spell Cold Damage"}}}}}};
    nlohmann::json timid = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) timid.push_back({{"level", i}, {"text", {"+39% additional Hit Damage taken by Cursed enemies"}}});
    d.skills["Timid"] = {{"name", "Timid"}, {"tags", {"Spell", "Curse"}}, {"stats", nlohmann::json::object()}, {"levels", timid}};
    nlohmann::json hex = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) hex.push_back({{"level", i}, {"text", {"+20% additional Hit Damage taken by Cursed enemies"}}});
    // A Synthetic Troop Module and three of its affixes (tlidb hover text).
    d.skills["Module: Test Captain"] = {{"name", "Module: Test Captain"}, {"tags", {"Spell", "Summon", "Synthetic Troop"}},
                                        {"stats", nlohmann::json::object()}, {"levels", nlohmann::json::array()}};
    d.skills["Module: Test Squad"] = {{"name", "Module: Test Squad"}, {"tags", {"Spell", "Summon", "Synthetic Troop"}},
                                      {"stats", nlohmann::json::object()}, {"levels", nlohmann::json::array()},
                                      {"description", {{"Summons 1 Test Squad", "This skill summons up to 4 Minions"}}}};
    d.moduleAffixes = {
        {"Agile Protocol", {{"id", 772000026}, {"ultimate_only", false},
                            {"lines", {"Minions summoned by this skill grant +30% Attack and Cast Speed to you and allies"}}}},
        {"Cold Protocol", {{"id", 772000011}, {"ultimate_only", false},
                           {"lines", {"Inflicts Cold Infiltration when Minions summoned by this skill deal Cold Damage"}}}},
        {"Critical Strike Program", {{"id", 772000006}, {"ultimate_only", false},
                                     {"lines", {"+100% Critical Strike Rating and +50% Critical Strike Damage for Minions "
                                                "summoned by this skill"}}}}};
    d.skills["Test Hex"] = {{"name", "Test Hex"}, {"tags", {"Spell", "Curse"}}, {"stats", nlohmann::json::object()}, {"levels", hex}};
    // An Elixir skill and a Sage-like trait tree: a Basic Scent Bottle in the second slot and two Ingredients.
    nlohmann::json elixir = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        elixir.push_back({{"level", i},
                          {"text", {"Casts this skill and gains an Elixir Effect:", "+10% additional damage", "Lasts for 3s",
                                    "Defeating enemies can increase the Charging Progress of this skill. At 15 Charging "
                                    "Progress, gains 1 Charge."}}});
    d.skills["Test Elixir"] = {{"name", "Test Elixir"}, {"tags", {"Persistent", "Elixir"}},
                               {"stats", {{"Cooldown", "0.5 s"}}}, {"levels", elixir}};
    d.traits.push_back(
        {{"slug", "Test_Sage"},
         {"nodes",
          {{{"name", "Test Note"},
            {"levels",
             {{{"level", 1},
               {"affix", {"Obtain a Basic Scent Bottle, which can be used to concoct Elixir Skills. The second Active Skill "
                          "slot is treated as the Basic Scent Bottle"}},
               {"server_affix", nlohmann::json::array()},
               {"ingredients",
                {{{"kind", "Damage Ingredient"}, {"name", "Scattered Spore"},
                  {"text", "This skill gains an additional base effect: +5% additional damage taken by enemies within 15m "
                           "when casting this skill. Stacks up to 2 times. Lasts for 8s"}},
                 {{"kind", "Functional Ingredient"}, {"name", "Husk"},
                  {"text", "This skill gains 5 Charging Progress on Critical Strike. Interval: 0.5 s (not affected by the "
                           "effects of Elixir Skills)"}}}}}}}}}}});
    d.skills["Test Bolt"] = {{"name", "Test Bolt"}, {"tags", {"Spell", "Cold"}},
                             {"stats", {{"Cast Speed", "2"}, {"Main Stat", "Intelligence"}}}, {"levels", spell}};
    // A canvas support whose tag grant is on its card only (Chromatic Shot: Condensed Cold and its forms).
    d.skills["Test Condensed Fire (Noble)"] = {
        {"name", "Test Condensed Fire (Noble)"}, {"tags", {"Support", "Fire"}},
        {"description", {{"Supports Test Bolt", "The supported skill gains the Fire Tag"},
                         {"Converts 100% of the supported skill's Physical Damage to Fire Damage"}}},
        {"levels", nlohmann::json::array()}};
    // Terra skills: a ground one (Frost Terra) and an eruption one (Fallen Star).
    nlohmann::json ground = nlohmann::json::array(), star = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) {
        ground.push_back({{"level", i},
                          {"text", {"Test Terra:", "Test Terra lasts for 6s", "Deals 100 Persistent Cold damage every second for 2s.",
                                    "+26% additional damage for the skill for every Terra Charge consumed",
                                    "The maximum stacks of Terra Charge are 1", "Gain 1 stack of Terra Charge per 0.5s",
                                    "This skill's max base Terra quantity is 1."}}});
        star.push_back({{"level", i},
                        {"text", {"Comet:", "Deals 100-100 Spell Physical Damage",
                                  "80% of the damage increase per Barrage Wave of this skill is also applied to Comet's Hit Damage",
                                  "+26% additional damage for the skill for every Terra Charge consumed",
                                  "Rains down a wave of Comets every 0.8s. This interval is affected by Cast Speed",
                                  "Each wave rains down 3 Comet(s)", "This skill's Shotgun Effect falloff coefficient is 70%",
                                  "The maximum stacks of Terra Charge are 1", "Gain 1 stack of Terra Charge per 0.5s",
                                  "This skill's max base Terra quantity is 1."}}});
    }
    d.skills["Test Terra"] = {{"name", "Test Terra"}, {"tags", {"Spell", "Cold", "Area", "Persistent", "Terra"}},
                              {"stats", nlohmann::json::object()}, {"levels", ground}};
    d.skills["Test Star"] = {{"name", "Test Star"}, {"tags", {"Spell", "Physical", "Area", "Persistent", "Terra", "Barrage"}},
                             {"stats", nlohmann::json::object()}, {"levels", star}};
    // Flame Jet, Storm Field, Nether Grasp and Voltaic Ripple shapes.
    nlohmann::json jet = nlohmann::json::array(), field = nlohmann::json::array(), grasp = nlohmann::json::array(),
                   ripple = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) {
        jet.push_back({{"level", i},
                       {"text", {"Fire Terra Eruption:", "Deals 10-10 Spell Fire Damage.", "Fire Bomb:",
                                 "Deals 100-100 Spell Fire Damage.",
                                 "Erupts 2 Fire Bomb(s) every 0.5s. This interval is affected by Cast Speed"}}});
        field.push_back({{"level", i},
                         {"text", {"Currents Generation Interval: 1s (affected by Cast Speed)", "Currents:",
                                   "Deals 100-100 Spell Lightning Damage", "Thunderstrike:", "Deals 200-200 Spell Lightning Damage",
                                   "Additional Hit Damage Boost per Target Hit by Currents: 3%. Stacks up to 8 time(s)"}}});
        grasp.push_back({{"level", i},
                         {"text", {"Deals 100 Persistent Erosion Damage every second for 2s",
                                   "Creates a Nether Grasp to hit enemies every 0.5s, dealing 37-37 Spell Erosion Damage and "
                                   "Reverse Knocking Back enemies toward the central area of Nether Terra"}}});
        ripple.push_back({{"level", i},
                          {"text", {"Deals 100 Persistent Lightning Damage per second for 2s. This damage changes randomly "
                                    "between 50% and 150%."}}});
    }
    for (const auto& [name, tags, rows] :
         {std::tuple{"Test Jet", nlohmann::json{"Spell", "Fire", "Area", "Persistent", "Terra"}, jet},
          std::tuple{"Test Field", nlohmann::json{"Spell", "Lightning", "Area", "Persistent", "Terra"}, field},
          std::tuple{"Test Grasp", nlohmann::json{"Spell", "Erosion", "Area", "Persistent", "Terra"}, grasp},
          std::tuple{"Test Ripple", nlohmann::json{"Spell", "Lightning", "Area", "Persistent", "Terra"}, ripple}})
        d.skills[name] = {{"name", name}, {"tags", tags}, {"stats", nlohmann::json::object()}, {"levels", rows}};
    // Channelled skills: one keeps its stacks, a Beam spends them at max.
    nlohmann::json channel = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        channel.push_back({{"level", i}, {"text", {"Deals 100-100 Spell Cold Damage", "Channels up to 5 stacks.",
                                                   "+10% additional damage per channeled stack"}}});
    d.skills["Test Channel"] = {{"name", "Test Channel"}, {"tags", {"Spell", "Cold", "Channeled"}},
                                {"stats", {{"Cast Speed", "2"}}}, {"levels", channel}};
    d.skills["Test Beam"] = {{"name", "Test Beam"}, {"tags", {"Spell", "Cold", "Channeled", "Beam"}},
                             {"stats", {{"Cast Speed", "2"}}}, {"levels", channel}};
    // Slash-Strike (tlidb manual): Sweep Slash, or Steep Strike at the Steep Strike chance.
    nlohmann::json slash = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        slash.push_back({{"level", i}, {"text", {"Sweep Slash:", "Deals 100% Weapon Attack Damage.", "Steep Strike:",
                                                 "Deals 300% Weapon Attack Damage.", "This skill +20% Steep Strike chance."}}});
    d.skills["Test Slash"] = {{"name", "Test Slash"}, {"tags", {"Attack", "Melee", "Area", "Physical", "Slash-Strike"}},
                              {"stats", nlohmann::json::object()}, {"levels", slash}};
    // Whirlwind (owner): sweeps every round; at max it spends its stacks with the Steep Strike chance.
    nlohmann::json whirl = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        whirl.push_back({{"level", i}, {"text", {"Sweep Slash:", "Deals 100% Weapon Attack Damage.", "Steep Strike:",
                                                 "Deals 400% Weapon Attack Damage.", "This skill +20% Steep Strike chance.",
                                                 "Max channeled stacks: 5", "+10% additional damage per channeled stack"}}});
    // Released channels (owner): rounds, then a release; Demolisher Charge every 3 s.
    auto card = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    d.skills["Savage Charge"] = {{"name", "Savage Charge"}, {"tags", {"Attack", "Melee", "Physical", "Demolisher", "Channeled"}},
                                 {"stats", nlohmann::json::object()},
                                 {"levels", card({"Charge:", "Deals 100% Weapon Attack Damage.", "Savage Strike:",
                                                  "Deals 600% Weapon Attack Damage.",
                                                  "When consuming Demolisher Charge, this skill deals +90% additional Hit Damage.",
                                                  "The skill gains Demolisher Charge once every 3s.", "Max channeled stacks: 5."})}};
    d.skills["Charged Pummel"] = {{"name", "Charged Pummel"}, {"tags", {"Attack", "Melee", "Physical", "Demolisher", "Channeled"}},
                                  {"stats", nlohmann::json::object()},
                                  {"levels", card({"Pummel:", "Deals 400% Weapon Attack Damage.",
                                                   "When consuming Demolisher Charge, 70% additional Hit Damage for the Pummel per channeled stacks.",
                                                   "Electric Field:", "Deals 30% Weapon Attack Damage.",
                                                   "The skill gains Demolisher Charge once every 3s.", "Max channeled stacks: 5"})}};
    d.skills["Inexhaustible Barrage"] = {{"name", "Inexhaustible Barrage"}, {"tags", {"Attack", "Projectile", "Physical", "Channeled", "Barrage"}},
                                         {"stats", nlohmann::json::object()},
                                         {"levels", card({"Inexhaustible Barrage:", "Deals 100% Weapon Attack Damage.",
                                                          "Projectile Quantity of this skill +5", "Channels up to 5 stacks."})}};
    // Projectile counts (owner, 2026-10-27).
    auto shot = [&](const char* name, std::vector<std::string> text) {
        d.skills[name] = {{"name", name}, {"tags", {"Attack", "Projectile", "Horizontal", "Physical"}},
                          {"stats", nlohmann::json::object()}, {"levels", card(text)}};
    };
    shot("Test Arrow", {"Deals 100% Weapon Attack Damage.", "The skill fires 1 Projectile in its base state."});
    shot("Test Volley", {"Deals 100% Weapon Attack Damage.", "The skill fires 1 Projectile in its base state.",
                         "This skill's Shotgun Effect falloff coefficient is 70%"});
    shot("Test Spikes", {"Deals 100% Weapon Attack Damage.", "Fires 2 Projectiles in its base state",
                         "This skill's Projectile Quantity is not affected by bonuses",
                         "The Shotgun Effect falloff coefficient of this skill is 50%"});
    // Channelled spells with their own hit rates or at-max parts (owner, 2026-10-27).
    auto spellCard = [&](const char* name, std::vector<std::string> tags, std::vector<std::string> text) {
        d.skills[name] = {{"name", name}, {"tags", tags}, {"stats", {{"Cast Speed", "2"}, {"Main Stat", "Intelligence"}}},
                          {"levels", card(text)}};
    };
    spellCard("Thundercloud", {"Spell", "Lightning", "Channeled"}, {"Thundercloud:", "Deals 100-100 Spell Lightning Damage.",
                                                                    "Channels up to 5 stacks."});
    spellCard("Ring of Blades", {"Spell", "Cold", "Channeled", "Projectile"},
              {"Ring of Blades:", "Deals 100-100 Spell Cold Damage", "Max channeled stacks: 5"});
    spellCard("Howling Gale", {"Spell", "Cold", "Channeled"},
              {"Howling Gale:", "Deals 100-100 Spell Cold Damage.", "Max Channeled Stacks: 5"});
    spellCard("Scorching Beam", {"Spell", "Fire", "Channeled", "Beam"},
              {"Fire Beam:", "Deals 100-100 Spell Fire Damage.", "Fire Explosion:", "Deals 300-300 Spell Fire Damage.",
               "Channels up to 5 stacks."});
    spellCard("Icebound Beam", {"Spell", "Cold", "Channeled", "Projectile", "Beam"},
              {"Cold Beam:", "Deals 100-100 Spell Cold Damage.", "Icy Blade:", "Deals 300-300 Spell Cold Damage.",
               "Projectile Quantity of this skill +1", "Channels up to 5 stacks.",
               "The skill's Shotgun Effect falloff coefficient is 65%."});
    // Damage over time skills (owner, 2026-10-27): one refreshed instance, constant on the dummy.
    spellCard("Test Drain", {"Spell", "Erosion", "Channeled", "Persistent"},
              {"Link:", "Deals 100 Persistent Erosion Damage every second", "Channels up to 5 stacks."});
    spellCard("Test Wither Beam", {"Spell", "Erosion", "Channeled", "Persistent", "Beam"},
              {"Test Wither Beam:", "Deals 100 Spell Erosion Damage every second", "Lasts for 2s", "Reaping:",
               "Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time.", "Channels up to 5 stacks."});
    spellCard("Test Slow Wither Beam", {"Spell", "Erosion", "Channeled", "Persistent", "Beam"},
              {"Test Slow Wither Beam:", "Deals 100 Spell Erosion Damage every second", "Reaping:",
               "Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time.", "Cooldown: 5s.",
               "Channels up to 5 stacks."});
    d.skills["Whirlwind"] = {{"name", "Whirlwind"},
                             {"tags", {"Attack", "Melee", "Area", "Channeled", "Physical", "Slash-Strike"}},
                             {"stats", nlohmann::json::object()}, {"levels", whirl}};
    nlohmann::json combo = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        combo.push_back({{"level", i},
                         {"text", {"Combo Starter 1:", "Deals 200% Weapon Attack Damage",
                                   "Combo Starter 2:", "Deals 50% Weapon Attack Damage", "Deals 4 hit(s) of damage in total",
                                   "-50% additional Attack Speed for the Combo Starter 2 of this skill",
                                   "Combo Finisher:", "Deals 100% Weapon Attack Damage.",
                                   "Deals an additional hit of damage for every Combo Point consumed, up to 4 additional hit(s)",
                                   "+30% Combo Finisher Amplification for this skill",
                                   "-25% additional damage when this skill is triggered"}}});
    d.skills["Test Combo"] = {{"name", "Test Combo"}, {"tags", {"Attack", "Melee", "Physical", "Combo"}},
                              {"stats", nlohmann::json::object()}, {"levels", combo}};
    nlohmann::json clones = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        clones.push_back({{"level", i},
                          {"text", {"Combo Starter 1:", "Deals 100% Weapon Attack Damage", "On hit, inflicts Mark to the enemy",
                                    "Combo Starter 2:", "Deals 100% Weapon Attack Damage",
                                    "Combo Finisher:", "Deals 100% Weapon Attack Damage",
                                    "Generates 1 additional Clone for every Combo Point consumed, up to 4 Clone(s)",
                                    "The falloff coefficient of the Clones' Shotgun Effect is 70%"}}});
    d.skills["Test Clones"] = {{"name", "Test Clones"}, {"tags", {"Attack", "Melee", "Physical", "Combo"}},
                               {"stats", nlohmann::json::object()}, {"levels", clones}};
    // Aim's card (tlidb): an Empower Skill whose Euphoria buffs the caster.
    auto table = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    d.skills["Test Aim"] = {{"name", "Test Aim"}, {"tags", {"Spell", "Persistent", "Empower"}},
                            {"stats", {{"Cooldown", "10 s"}}},
                            {"levels", table({"Casts the skill and gains Euphoria:",
                                              "+35% additional damage for Projectile and Beam Skills",
                                              "+35% additional Ailment Damage for Projectile and Beam Skills",
                                              "-16% Attack and Cast Speed while this skill lasts. This effect is not affected by the effects of Empower Skills",
                                              "Lasts 6s."})}};
    d.skills["Test Mass Effect"] = {{"name", "Test Mass Effect"}, {"tags", {"Support", "Empower"}},
                                    {"levels", table({"Supports Empower Skills.", "+1 Max Charges for the supported skill",
                                                      "+20% effect for the supported skill for every +1 Charge, up to +60%"})}};
    d.skills["Test Battle"] = {{"name", "Test Battle"}, {"tags", {"Support", "Empower"}},
                               {"levels", table({"The supported skill +10% Effect every time it is cast, stacking up to 3 time(s)"})}};
    // Summon Thunder Magus' Origin, and Precise: Superpower.
    d.skills["Test Magus"] = {{"name", "Test Magus"}, {"tags", {"Spell", "Summon", "Lightning"}},
                              {"levels", table({"Summons 1 Thunder Magus.", "Origin of Spirit Magus:",
                                                "Gains Origin of Thunder: +6% additional Attack and Cast Speed and 8.25% additional damage to the summoner"})}};
    d.skills["Test Troop"] = {{"name", "Test Troop"}, {"tags", {"Spell", "Summon", "Physical", "Synthetic Troop"}},
                              {"levels", table({"Summons 1 Synthetic Troop."})}};
    d.skills["Test Periodic Burst"] = {{"name", "Test Periodic Burst"}, {"tags", {"Support", "Mobility"}},
                                       {"levels", table({"Support Mobility Skills.",
                                                         "Gains a stack of buff when using the supported skill every 6s: +30 % "
                                                         "Attack and Cast Speed after using a Mobility Skill",
                                                         "The buff lasts 2s"})}};
    d.skills["Test Superpower"] = {{"name", "Test Superpower"}, {"tags", {"Summon", "Support"}},
                                   {"levels", table({"+52% Origin of Spirit Magus effect for the supported skill"})}};
    return d;
}

nlohmann::json attackBuild(bool offHand, bool conspire) {
    nlohmann::json skill = nlohmann::json::object();
    skill["name"] = "Test Strike";
    nlohmann::json b = nlohmann::json::object();
    b["skills"]["main"] = "Test Strike";
    b["skills"]["active"] = nlohmann::json::array({skill});
    b["items"] = {{{"slot", "Main Hand"}, {"name", "Test Axe"},
                   {"lines", {"100 - 100 Physical Damage", "500 Critical Strike Rating", "1.5 Attack Speed",
                              "Adds 20 - 20 Physical Damage to the gear", "+100% Gear Physical Damage",
                              "+20% gear Attack Speed", "+50% Critical Strike Rating for this gear"}}}};
    if (offHand)
        b["items"].push_back({{"slot", "Off Hand"}, {"name", "Test Dagger"},
                              {"lines", {"50 - 50 Physical Damage", "500 Critical Strike Rating", "1.0 Attack Speed"}}});
    if (conspire) b["items"].push_back({{"slot", "Gloves"}, {"name", "Demons' Touch"}, {"lines", {"Conspire"}}});
    return b;
}

} // namespace

TEST_CASE("Weapons are built from base plus local gear modifiers") {
    BuildState b = loadBuild(attackData(), attackBuild(false, false));
    REQUIRE(b.weapons.size() == 1);
    CHECK(b.weapons[0].damage[index(DamageType::Physical)].avg() == Approx(240));   // (100 + 20) x 2
    CHECK(b.weapons[0].attackSpeed == Approx(1.8));                                  // 1.5 x 1.2
    CHECK(b.weapons[0].critRating == Approx(750));                                   // 500 x 1.5
}

TEST_CASE("Attack DPS uses the weapon, skill weapon %, and enemy mitigation") {
    SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), attackBuild(false, false)));
    // 240 x 200% = 480 physical, x0.5 armor = 240; crit 7.5% at 150% -> x1.0375; 1.8 attacks/s
    CHECK(r.averageHit == Approx(240 * 1.0375));
    CHECK(r.castsPerSecond == Approx(1.8));
    CHECK(r.dps == Approx(240 * 1.0375 * 1.8));
}

TEST_CASE("Dual wielding alternates weapons; Conspire merges the off-hand into the main hand") {
    // Both hands attack at the average weapon speed, (1.8 + 1.0) / 2, and dual wielding gives +10% additional
    // Attack Speed (owner's sheet).
    SkillDpsResult dual = calculateMainSkillDps(loadBuild(attackData(), attackBuild(true, false)));
    const double mainHit = 240 * 1.0375, offHit = 50 * 1.025;   // off hand: 50 x 200% x 0.5 armor, 5% crit
    CHECK(dual.castsPerSecond == Approx(1.4 * 1.1));
    CHECK(dual.dps == Approx((mainHit + offHit) / 2 * 1.4 * 1.1));

    SkillDpsResult merged = calculateMainSkillDps(loadBuild(attackData(), attackBuild(true, true)));
    CHECK(merged.dps == Approx(290 * 1.0375 * 1.8 * 1.1));   // (240 + 50) x 200% x 0.5, main-hand crit and speed
}

TEST_CASE("Main-hand and off-hand lines count only on that hand's swings") {
    // Owner: the sheet shows main-hand and off-hand crit separately.
    nlohmann::json build = attackBuild(true, false);
    build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"},
                              {"lines", {"+50% additional damage for Main-Hand Weapons",
                                         "+100% Critical Strike Rating for the Main-Hand Weapon"}}});
    SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    const double mainHit = 240 * 1.5 * (1 + 0.15 * 0.5), offHit = 50 * 1.025;   // main: 750 x 2 = 15% crit
    CHECK(r.dps == Approx((mainHit + offHit) / 2 * 1.4 * 1.1));

    // Main-hand Attack Speed raises the main-hand weapon's own speed, then both hands attack at the average (owner's
    // sheet: a 1.5 Severed Wrist with +15% and a 1.5 off hand show 1.77 on both hands).
    nlohmann::json wrist = attackBuild(true, false);
    wrist["items"][0]["lines"] = {"100 - 100 Physical Damage", "1.5 Attack Speed", "+15% Main-Hand Weapon Attack Speed"};
    wrist["items"][1]["lines"] = {"100 - 100 Physical Damage", "1.5 Attack Speed"};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), wrist)).castsPerSecond == Approx((1.5 * 1.15 + 1.5) / 2 * 1.1));
    // From gloves it adds to the weapon's gear Attack Speed (owner's sheet: +9% gear and Death's Touch +16% gave
    // 1.5 x 1.25 = 1.88): with the axe's +20%, 1.5 x 1.7 = 2.55 main hand.
    build["items"].back()["lines"] = {"+50% Main-Hand Weapon Attack Speed"};
    r = calculateMainSkillDps(loadBuild(attackData(), build));
    CHECK(r.castsPerSecond == Approx((2.55 + 1.0) / 2 * 1.1));

    // Main-hand added damage (Death's Touch) joins the weapon's base flat, so the axe's +100% Gear Physical Damage
    // doubles it (owner): (100 + 20 + 20) x 2 = 280.
    build["items"].back()["lines"] = {"Adds 20 - 20 Physical Damage to the Main-Hand Weapon"};
    r = calculateMainSkillDps(loadBuild(attackData(), build));
    CHECK(r.dps == Approx((280 * 1.0375 + offHit) / 2 * 1.4 * 1.1));

    // Off-hand base damage scales the off-hand weapon before Conspire adds it to the main hand.
    build = attackBuild(true, true);
    build["items"].push_back({{"slot", "Belt"}, {"name", "Test Belt"},
                              {"lines", {"+40% additional Base Damage for Off-Hand Weapons"}}});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx((240 + 50 * 1.4) * 1.0375 * 1.8 * 1.1));
}

TEST_CASE("Dual-wield speed matches the owner's character sheet") {
    // 1.35 and 1.46 swords with +38% Attack Speed and +6% additional: 1.405 x 1.38 x 1.06 x 1.10 = 2.26 per hand.
    nlohmann::json build = attackBuild(true, false);
    build["items"][0]["lines"] = {"100 - 100 Physical Damage", "1.35 Attack Speed"};
    build["items"][1]["lines"] = {"100 - 100 Physical Damage", "1.46 Attack Speed"};
    build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"},
                              {"lines", {"+38% Attack Speed", "+6% additional Attack Speed"}}});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).castsPerSecond == Approx(1.405 * 1.38 * 1.06 * 1.1));
}

TEST_CASE("Joined Forces adds 60% of the off-hand to the main hand") {
    nlohmann::json build = attackBuild(true, false);
    build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", {"Joined Forces"}}});
    SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    CHECK(r.dps == Approx((240 + 0.6 * 50) * 1.0375 * 1.8 * 1.1));   // (240 + 30) x 200% x 0.5 armor; still dual wielding
    // Joined Force (core talent / blend) writes the share out.
    build["items"].back()["lines"] = {"Off-Hand Weapons do not participate in Attacks while Dual Wielding",
                                      "Adds 60% of the damage of the Off-Hand Weapon to the final damage of the Main-Hand Weapon"};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx((240 + 0.6 * 50) * 1.0375 * 1.8 * 1.1));
}

TEST_CASE("Multi-part attacks report each part and can leave parts out of the total") {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Shot";
    build["skills"]["active"][0]["name"] = "Test Shot";
    const double per100 = 120 * 1.0375 * 1.8;   // 240 at 100% weapon damage x 0.5 armor, crit, speed

    SkillDpsResult all = calculateMainSkillDps(loadBuild(attackData(), build));
    REQUIRE(all.components.size() == 2);
    CHECK(all.components[0].name == "lance");
    CHECK(all.components[0].dps == Approx(per100 * 3));
    CHECK(all.components[1].name == "blast");
    CHECK(all.components[1].dps == Approx(per100));
    CHECK(all.dps == Approx(per100 * 4));

    build["config"]["flags"] = {"exclude blast"};
    SkillDpsResult lanceOnly = calculateMainSkillDps(loadBuild(attackData(), build));
    CHECK_FALSE(lanceOnly.components[1].included);
    CHECK(lanceOnly.dps == Approx(per100 * 3));
}

namespace {

SkillDpsResult withLines(std::initializer_list<const char*> lines) {
    nlohmann::json build = attackBuild(false, false);
    nlohmann::json gloves = {{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) gloves["lines"].push_back(l);
    build["items"].push_back(gloves);
    return calculateMainSkillDps(loadBuild(attackData(), build));
}

double ailmentDps(const SkillDpsResult& r, const std::string& name) {
    for (const AilmentDps& a : r.ailments)
        if (a.name == name) return a.dps;
    return 0.0;
}

} // namespace

TEST_CASE("Wilt stacks are limited by hit rate and scale with damage over time") {
    // 1.8 hits/s x 100% chance x 1.5 s = 2.7 stacks of 20 erosion per second, x0.7 for 30% resistance.
    SkillDpsResult r = withLines({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"});
    CHECK(ailmentDps(r, "wilt") == Approx(20 * 2.7 * 0.7));
    CHECK(r.dps == Approx(r.hitDps + 20 * 2.7 * 0.7));

    // Chance above 100% does nothing; "+50% Damage Over Time" is increased damage for the ailment only.
    SkillDpsResult more = withLines({"Adds 10 - 30 Base Wilt Damage", "+150% Wilt chance", "+50% Damage Over Time"});
    CHECK(ailmentDps(more, "wilt") == Approx(20 * 2.7 * 0.7 * 1.5));
    CHECK(more.hitDps == Approx(r.hitDps));

    // Wilt Duration adds to Ailment Duration for Wilt only (owner): +50% + 50% doubles the stacks.
    CHECK(ailmentDps(withLines({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", "+50% Wilt Duration",
                                "+50% Ailment Duration"}), "wilt") == Approx(20 * 5.4 * 0.7));
    CHECK(ailmentDps(withLines({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", "+100% Ignite Duration"}),
                     "wilt") == Approx(20 * 2.7 * 0.7));
}

TEST_CASE("Ailments the main skill inflicts count for every type of Ailment the enemy has (Dirty Tricks)") {
    // Girth, 2026-11-01: his own Wilt and Trauma were left out; only follower and Config ailments counted.
    const char* dirty = "Upon inflicting damage, +12% additional Hit Damage (multiplies) for every type of Ailment the enemy has";
    const double plain = withLines({}).hitDps;
    CHECK(withLines({dirty}).hitDps == Approx(plain));
    CHECK(withLines({dirty, "Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"}).hitDps == Approx(plain * 1.12));
    CHECK(withLines({dirty, "Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", "Adds 10 - 30 Base Trauma Damage",
                     "+100% Trauma chance"}).hitDps == Approx(plain * 1.12 * 1.12));
    // A chance with no base damage inflicts nothing.
    CHECK(withLines({dirty, "+100% Wilt chance"}).hitDps == Approx(plain));
}

TEST_CASE("Ailment Termination counts every ailment type but Freeze; Dirty Tricks counts Freeze") {
    // Owner's dummy runs, 2026-11-08 (asdasd): Ailment Termination x1.09 with Frostbite alone and x1.094 with
    // Frostbite + Freeze; Dirty Tricks x1.246 with both (two of its 12.72% steps).
    const char* termination = "+10% additional damage for every type of Ailment on enemy (multiplies)";
    const char* dirty = "Upon inflicting damage, +12% additional Hit Damage (multiplies) for every type of Ailment the enemy has";
    CHECK(parseModLine(termination).mods.at(0).per->var == "ailment types without freeze");
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json gloves = {{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) gloves["lines"].push_back(l);
        build["items"].push_back(gloves);
        build["config"]["flags"] = nlohmann::json::array({"frostbitten", "frozen"});
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const double plain = run({});
    CHECK(run({termination}) == Approx(plain * 1.10));
    CHECK(run({dirty}) == Approx(plain * 1.12 * 1.12));
}

TEST_CASE("Ignite keeps one refreshed stack; Affliction sits at max and scales with its effect") {
    SkillDpsResult r = withLines({"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance"});
    CHECK(ailmentDps(r, "ignite") == Approx(100 * 0.7));   // 1.8 x 0.5 x 4 s >= 1 -> always up

    SkillDpsResult a = withLines({"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance",
                                  "+30 Affliction inflicted per second", "+50% Affliction Effect"});
    CHECK(ailmentDps(a, "ignite") == Approx(100 * 0.7 * (1 + 1.0 * 1.5)));
}

TEST_CASE("Ailments do not crit, ignore armor, and need base damage") {
    // Trauma is physical: no resistance and no armor; crit and Double Damage do not apply.
    SkillDpsResult r = withLines({"Adds 50 - 50 Base Trauma Damage", "+100% chance to inflict Trauma",
                                  "+100% chance to deal Double Damage", "+5000 Critical Strike Rating"});
    CHECK(ailmentDps(r, "trauma") == Approx(50));
    CHECK(ailmentDps(withLines({"+100% Wilt chance"}), "wilt") == 0.0);
}

TEST_CASE("Reaping deals seconds of final DoT, limited by each source's cooldown") {
    const double wilt = 20 * 2.7 * 0.7;   // final Wilt DPS from the earlier test setup
    const char* wiltLines[] = {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"};

    // DoT-triggered, 2 s cooldown: 0.5 reaps/s x 0.5 s of DoT.
    SkillDpsResult r = withLines({wiltLines[0], wiltLines[1],
                                  "Reaps 0.5 s of Damage Over Time when dealing Damage Over Time. The effect has a 2 s Recovery Time against the same target"});
    CHECK(r.reapingDps == Approx(0.5 * wilt * 0.5));
    CHECK(r.dps == Approx(r.hitDps + wilt + 0.5 * wilt * 0.5));

    // Reaping Duration lengthens the seconds reaped; Reaping Recovery Speed shortens the cooldown.
    SkillDpsResult scaled = withLines({wiltLines[0], wiltLines[1],
                                       "Reaps 0.5 s of Damage Over Time when dealing Damage Over Time. The effect has a 2 s Recovery Time against the same target",
                                       "+100% Reaping Duration", "+100% Reaping Recovery Speed"});
    CHECK(scaled.reapingDps == Approx(1.0 * wilt * 1.0));

    // Hit-triggered: limited by the hit rate (1.8/s) or the cooldown (1 s), whichever is slower.
    SkillDpsResult onHit = withLines({wiltLines[0], wiltLines[1],
                                      "Reaps 0.2 s of Damage Over Time when the skill hits. The effect has a 1 s Recovery Time against the same target"});
    CHECK(onHit.reapingDps == Approx(0.2 * wilt * 1.0));

    // Beam reaps happen once per channel cycle: none unless the rate is configured.
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"},
                              {"lines", {wiltLines[0], wiltLines[1], "Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time."}}});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).reapingDps == 0.0);
    build["config"]["vars"]["beam reaps per second"] = 0.4;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).reapingDps == Approx(0.5 * wilt * 0.4));

    // No DoT, nothing to reap.
    CHECK(withLines({"Reaps 0.2 s of Damage Over Time when the skill hits"}).reapingDps == 0.0);
}

TEST_CASE("Reaping when inflicting an ailment, typed reaps and Trauma Reaping Duration (owner, 2026-10-29)") {
    const char* wiltLines[] = {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"};
    const char* traumaLines[] = {"Adds 50 - 50 Base Trauma Damage", "+100% chance to inflict Trauma"};
    const SkillDpsResult base = withLines({wiltLines[0], wiltLines[1], traumaLines[0], traumaLines[1]});
    const double w = ailmentDps(base, "wilt"), t = ailmentDps(base, "trauma");
    REQUIRE(w > 0.0);
    REQUIRE(t > 0.0);
    auto reap = [&](std::initializer_list<const char*> extra) {
        std::vector<std::string> lines = {wiltLines[0], wiltLines[1], traumaLines[0], traumaLines[1]};
        for (const char* l : extra) lines.push_back(l);
        nlohmann::json b = attackBuild(false, false);
        b["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", lines}});
        return calculateMainSkillDps(loadBuild(attackData(), b)).reapingDps;
    };
    // "when inflicting Wilt" reaps every DoT on the target (Wilt and Trauma here), once a second: the hits inflict
    // Wilt 1.8 times a second, the 1 s Recovery Time allows one.
    const char* onWilt = "Reaps 0.2 s of Damage Over Time when inflicting Wilt. The effect has a 1 s Recovery Time against the same target";
    CHECK(reap({onWilt}) == Approx(0.2 * (w + t)));
    CHECK(reap({"Reaps 0.2 s of Damage Over Time when inflicting an Ailment. The effect has a 1 s Recovery Time against "
                "the same target"}) == Approx(0.2 * (w + t)));
    // No Ignite inflicted, so it never triggers.
    CHECK(reap({"Reaps 0.2 s of Damage Over Time when inflicting Ignite. The effect has a 1 s Recovery Time against the "
                "same target"}) == 0.0);
    // "Reaps 0.16 s of Trauma Damage when dealing Damage Over Time": only the Trauma part, once a second.
    const char* typed = "Reaps 0.16 s of Trauma Damage when dealing Damage Over Time. The effect has a 1 s Recovery Time "
                        "against the same target";
    CHECK(reap({typed}) == Approx(0.16 * t));
    // Each line keeps its own Recovery Time: both reap.
    CHECK(reap({onWilt, typed}) == Approx(0.2 * (w + t) + 0.16 * t));
    // "+16% Trauma Reaping Duration" lengthens the Trauma part of every reap, adding to the generic Reaping Duration.
    CHECK(reap({onWilt, "+16% Trauma Reaping Duration", "+50% Reaping Duration"}) == Approx(0.2 * (w * 1.5 + t * 1.66)));
    CHECK(reap({typed, "+16% Trauma Reaping Duration"}) == Approx(0.16 * t * 1.16));
    // +10% additional Reaping Duration for each Damaging Ailment type on the enemy: Wilt and Trauma, x1.2.
    CHECK(reap({onWilt, "When Reaping, +10% additional Reaping Duration for each type of Damaging Ailment the enemy has"}) ==
          Approx(0.2 * (w + t) * 1.2));
    // A fixed Reaping Recovery Speed replaces the bonuses: 3.75 reaps a second.
    CHECK(reap({typed, "+100% Reaping Recovery Speed", "Reaping Recovery Speed is fixed at 375% of the default value"}) ==
          Approx(0.16 * t * 3.75));
    CHECK(reap({onWilt, typed, "Cannot inflict Reap"}) == 0.0);
}

TEST_CASE("Channelling: held stacks at max, Beams spend them and start again from 1 + Min") {
    auto channel = [](const std::string& skill, std::initializer_list<const char*> lines,
                      const nlohmann::json& vars = nlohmann::json::object()) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (!vars.empty()) build["config"]["vars"] = vars;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    auto bolt = [&](std::initializer_list<const char*> lines) { return channel("Test Bolt", lines); };
    const double base = bolt({}).hitDps;

    // Kept stacks sit at max (5): +50%.
    CHECK(channel("Test Channel", {}).hitDps == Approx(base * 1.5));
    // +2 Max: 7 stacks, and the per-additional-max line counts the 2.
    CHECK(channel("Test Channel", {"+2 Max Channeled Stacks"}).hitDps == Approx(base * 1.7));
    CHECK(channel("Test Channel", {"+2 Max Channeled Stacks",
                                   "+10% additional damage for every +1 additional Max Channeled Stack(s)"}).hitDps ==
          Approx(base * 1.7 * 1.2));
    // Min does nothing for kept stacks.
    CHECK(channel("Test Channel", {"+2 to the Min Channeled Stacks"}).hitDps == Approx(base * 1.5));
    // Config sets the current stacks.
    CHECK(channel("Test Channel", {}, {{"channeled stacks", 2}}).hitDps == Approx(base * 1.2));
    // Time spent channelling is unlimited on the dummy.
    CHECK(channel("Test Channel", {"+9% additional damage for every 1 s spent channeling, up to 3 time(s)"}).hitDps ==
          Approx(base * 1.5 * 1.27));

    // A Beam rises from 1 to 5 and spends them: 3 on average. +2 Min: rounds start at 3, so 4 on average.
    CHECK(channel("Test Beam", {}).hitDps == Approx(base * 1.3));
    CHECK(channel("Test Beam", {"+2 to the Min Channeled Stacks"}).hitDps == Approx(base * 1.4));
    // Spells hitting at their own rate (2 casts/s here; base is one 100-damage hit per cast).
    const double perHit = base / 2.0;
    CHECK(channel("Thundercloud", {}).hitDps == Approx(perHit * 5.0));                              // 1 hit/s per stack
    CHECK(channel("Thundercloud", {"+6 Max Channeled Stacks"}).hitDps == Approx(perHit * 9.0));     // max at 9
    CHECK(channel("Thundercloud", {"+100% Cast Speed"}).hitDps == Approx(perHit * 5.0));            // not cast speed
    CHECK(channel("Ring of Blades", {}).hitDps == Approx(perHit * 5.0));                            // 5 blades, 1 hit/s each
    CHECK(channel("Ring of Blades", {}, {{"ring of blades hits per blade", 2.0}}).hitDps == Approx(perHit * 10.0));
    CHECK(channel("Howling Gale", {}).hitDps == Approx(perHit * 1.5));
    CHECK(channel("Howling Gale", {"+100% Cast Speed"}).hitDps == Approx(perHit * 3.0));
    // Beams: the beam every round, the at-max part once per 5 rounds; Icebound's Icy Blades are 2 projectiles, the
    // second at 35%.
    CHECK(channel("Scorching Beam", {}).hitDps == Approx(perHit * (2.0 + 2.0 / 5.0 * 3.0)));
    CHECK(channel("Icebound Beam", {}).hitDps == Approx(perHit * (2.0 + 2.0 / 5.0 * 3.0 * 1.35)));

    // Min caps at Max - 1 and the rest is excess (owner): +5 Min with Max 5 is 1 excess, and a Beam is at max every round.
    const char* perExcess = "+26% additional Channeled Skill Damage for every 1 excess stack of Min Channeled Stacks";
    const char* atLeast2 = "+50% additional Channeled Skill Damage when there are at least 2 excess stack(s) of Min Channeled Stacks";
    CHECK(channel("Test Channel", {"+5 to the Min Channeled Stacks", perExcess, atLeast2}).hitDps ==
          Approx(base * 1.5 * 1.26));
    CHECK(channel("Test Channel", {"+6 to the Min Channeled Stacks", perExcess, atLeast2}).hitDps ==
          Approx(base * 1.5 * 1.52 * 1.5));
    CHECK(channel("Test Channel", {"+4 to the Min Channeled Stacks", perExcess}).hitDps == Approx(base * 1.5));
    CHECK(channel("Test Beam", {"+5 to the Min Channeled Stacks"}).hitDps == Approx(base * 1.5));
    // Min caps at Max - 1: +4 Min already starts a Beam at max, so it is at max (and spends) every round.
    CHECK(channel("Test Beam", {"+4 to the Min Channeled Stacks"}).hitDps == Approx(base * 1.5));

    // Whirlwind spends its stacks too, though it is not a Beam (owner): every round sweeps (100%), and the round at
    // max (one in 5) also has the 20% chance of a 400% Steep Strike; its stacks average 3 (+30%).
    const double strike = channel("Test Strike", {}).hitDps;   // 200% weapon damage, same attack speed
    CHECK(channel("Whirlwind", {}).hitDps == Approx(strike / 2.0 * (1.0 + 0.04 * 4.0) * 1.3));
    CHECK(channel("Whirlwind", {"+4 to the Min Channeled Stacks"}).hitDps ==
          Approx(strike / 2.0 * (1.0 + 0.2 * 4.0) * 1.5));

    // Beam reaps once per trip to max: 2 rounds/s over 5 rounds, or 3 rounds with +2 Min.
    const double wilt = 20 * 3 * 0.7;
    const char* reap = "Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time.";
    CHECK(channel("Test Beam", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", reap}).reapingDps ==
          Approx(0.5 * wilt * 1.3 * 0.4));
    CHECK(channel("Test Beam", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", reap,
                                "+2 to the Min Channeled Stacks"}).reapingDps == Approx(0.5 * wilt * 1.4 * 2.0 / 3.0));
    CHECK(channel("Test Channel", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", reap}).reapingDps == 0.0);
    // +4 Min: at max every round, so a reap every cast.
    CHECK(channel("Test Beam", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", reap,
                                "+4 to the Min Channeled Stacks"}).reapingDps == Approx(0.5 * wilt * 1.5 * 2.0));
}

TEST_CASE("A skill's own damage over time: constant, scaled like a hit but no Hit-only or Ailment-only bonuses") {
    auto run = [](const std::string& skill, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = run("Test Drain", {});
    REQUIRE(plain.dps > 0.0);
    CHECK(plain.hitDps == 0.0);
    // No crit: Critical Strike Rating changes nothing.
    CHECK(run("Test Drain", {"+1000 Critical Strike Rating"}).dps == Approx(plain.dps));
    // Spell, type, generic and Damage Over Time bonuses apply.
    CHECK(run("Test Drain", {"+50% Spell Damage"}).dps == Approx(plain.dps * 1.5));
    CHECK(run("Test Drain", {"+50% Erosion Damage"}).dps == Approx(plain.dps * 1.5));
    CHECK(run("Test Drain", {"+50% additional Damage Over Time"}).dps == Approx(plain.dps * 1.5));
    CHECK(run("Test Drain", {"+50% additional damage"}).dps == Approx(plain.dps * 1.5));
    // Hit-only and Ailment-only ones do not.
    CHECK(run("Test Drain", {"+50% additional Hit Damage"}).dps == Approx(plain.dps));
    CHECK(run("Test Drain", {"+50% Ailment Damage"}).dps == Approx(plain.dps));
    // Main stats scale it like a hit.
    CHECK(run("Test Drain", {"+100 Intelligence"}).dps > plain.dps);
    // Wilting-Beam style: the beam's damage over time is constant and reaped once per trip to max (2 rounds/s over
    // 5 rounds), 0.5 s of it each time.
    const SkillDpsResult beam = run("Test Wither Beam", {});
    CHECK(beam.reapingDps == Approx(beam.dps / 1.2 * 0.5 * 0.4));
    // The card's "Cooldown: 5s." under the reap line limits it to 0.2 reaps/s.
    const SkillDpsResult slow = run("Test Slow Wither Beam", {});
    CHECK(slow.reapingDps == Approx(slow.dps / 1.1 * 0.5 * 0.2));
}

TEST_CASE("Projectiles: +1 per Projectile Quantity; all hit the dummy only with a Shotgun Effect") {
    auto run = [](const std::string& skill, std::initializer_list<const char*> lines,
                  const nlohmann::json& vars = nlohmann::json::object()) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (!vars.empty()) build["config"]["vars"] = vars;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Without a Shotgun Effect only one of the 3 projectiles hits the dummy.
    const double arrow = run("Test Arrow", {}).hitDps;
    CHECK(run("Test Arrow", {"+2 Projectile Quantity"}).hitDps == Approx(arrow));
    CHECK(run("Test Arrow", {"+2 Projectile Quantity"}).projectiles == 1.0);
    // With one (70% falloff) all 3 hit, later ones at 30%; Config caps how many land.
    CHECK(run("Test Volley", {"+2 Projectile Quantity"}).hitDps == Approx(arrow * 1.6));
    CHECK(run("Test Volley", {"+2 Projectile Quantity"}, {{"projectiles hitting the dummy", 2}}).hitDps == Approx(arrow * 1.3));
    // A support can grant the Shotgun Effect.
    CHECK(run("Test Arrow", {"+2 Projectile Quantity", "The supported skill has Shotgun Effect. The Shotgun Effect falloff "
                                                      "coefficient is 70%, but it has a shorter range"}).hitDps ==
          Approx(arrow * 1.6));
    // The falloff applies to ailment damage too (in-game tooltip), which matters for Wilt's independent stacks: three
    // projectiles apply three stacks, worth 1.6 / 3 each. Ignite keeps its strongest, full-damage instance (owner).
    const char* wilt[] = {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"};
    CHECK(ailmentDps(run("Test Volley", {wilt[0], wilt[1], "+2 Projectile Quantity"}), "wilt") ==
          Approx(ailmentDps(run("Test Volley", {wilt[0], wilt[1]}), "wilt") * 1.6));
    const char* ignite[] = {"Adds 10 - 30 Base Ignite Damage", "+100% Ignite chance"};
    CHECK(ailmentDps(run("Test Volley", {ignite[0], ignite[1], "+2 Projectile Quantity"}), "ignite") ==
          Approx(ailmentDps(run("Test Volley", {ignite[0], ignite[1]}), "ignite")));
    // A support without a number: later hits at 36% (in-game tooltip); "-20% base damage coefficient for subsequent
    // effects" multiplies it (owner's reading): 36% x 0.8.
    CHECK(run("Test Arrow", {"+2 Projectile Quantity", "The supported skill has Shotgun Effect"}).hitDps ==
          Approx(arrow * (1.0 + 2.0 * 0.36)));
    CHECK(run("Test Arrow", {"+2 Projectile Quantity", "The supported skill has Shotgun Effect",
                             "-20% base damage coefficient for subsequent effects of Shotgun Effect for the supported skill"})
              .hitDps == Approx(arrow * (1.0 + 2.0 * 0.288)));
    // A fixed count from the card ignores Projectile Quantity: 2 projectiles, the second at 50%.
    CHECK(run("Test Spikes", {}).hitDps == Approx(arrow * 1.5));
    CHECK(run("Test Spikes", {"+2 Projectile Quantity"}).hitDps == Approx(arrow * 1.5));
}

TEST_CASE("Released channels and Demolisher Charge") {
    auto run = [](const std::string& skill, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const double per100 = run("Test Strike", {}).hitDps / 2.0;   // 1.8 attacks/s, Test Strike deals 200%
    // A cycle is 5 rounds + the release: 6 attacks, 3.33 s at 1.8/s. A charge restores in 3 s, counted only while the
    // skill has none: consumed at a channel's start every cycle.
    // Savage Charge: 5 Charges (100%) and a Savage Strike (600%, x1.9 with the charge) per 6 attacks.
    CHECK(run("Savage Charge", {}).hitDps == Approx(per100 * (5.0 * 1.0 + 6.0 * 1.9) / 6.0));
    // +100% Restoration Speed: still one charge per cycle.
    CHECK(run("Savage Charge", {"+100% Demolisher Charge Restoration Speed"}).hitDps ==
          Approx(per100 * (5.0 + 6.0 * 1.9) / 6.0));
    // +100% Attack Speed: cycles of 1.67 s; a charge used at a start is back by the release but kept for the next
    // start (owner), so every other cycle.
    const SkillDpsResult fast = run("Savage Charge", {"+100% Attack Speed"});
    CHECK(fast.hitDps == Approx(per100 * 2.0 * (5.0 + 6.0 * 1.45) / 6.0));
    // Charged Pummel: nothing while channelling; the Pummel (400%) gets +70% per stack (x4.5 at 5) with a charge, and
    // the charge brings an Electric Field: 30% every 0.3 s for 2 s + 0.2 s per stack = 10 ticks.
    CHECK(run("Charged Pummel", {}).hitDps == Approx(per100 * (4.0 * 4.5 + 0.3 * 10.0) / 6.0));
    // Inexhaustible Barrage: 1 + 5 waves of 1 + 5 projectiles (100%) on release.
    CHECK(run("Inexhaustible Barrage", {}).hitDps == Approx(per100 * 36.0 / 6.0));
    CHECK(run("Inexhaustible Barrage", {"+1 to the Min Channeled Stacks"}).hitDps == Approx(per100 * 36.0 / 5.0));
    // Barrage waves (owner, 2026-11-01): "+1 to Barrage Skill Total Waves" at its chance (ASSUMED: no more past 100%);
    // "+60% damage increase per wave" averages +150% increased over 6 waves.
    CHECK(run("Inexhaustible Barrage", {"+125% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill"}).hitDps ==
          Approx(per100 * 42.0 / 6.0));
    CHECK(run("Inexhaustible Barrage", {"+50% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill"}).hitDps ==
          Approx(per100 * 39.0 / 6.0));
    CHECK(run("Inexhaustible Barrage", {"Barrage Skills +60% damage increase per wave"}).hitDps ==
          Approx(run("Inexhaustible Barrage", {"+150% damage"}).hitDps));
    CHECK(run("Test Strike", {"Barrage Skills +60% damage increase per wave"}).hitDps == Approx(per100 * 2.0));
    // Other Demolisher skills consume a charge on a cast when they have one: casts 0.556 s apart and a 4 s restore
    // put a charge on every 8th cast.
    CHECK(run("Test Strike", {"This skill gains Demolisher Charge once every 4s.",
                              "+100% additional Hit Damage when the skill consumes Demolisher Charge"}).hitDps ==
          Approx(per100 * 2.0 * (1.0 + 1.0 / 8.0)));
}

TEST_CASE("Slash-Strike: a cast is a Sweep Slash, or a Steep Strike at the Steep Strike chance") {
    auto slash = [](const std::string& skill, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const double per100 = slash("Test Strike", {}).hitDps / 2.0;   // Test Strike deals 200%
    // 20% from the card: 0.8 x 100% + 0.2 x 300%.
    CHECK(slash("Test Slash", {}).hitDps == Approx(per100 * 1.4));
    CHECK(slash("Test Slash", {"+30% Steep Strike chance."}).hitDps == Approx(per100 * 2.0));
    // The chance stops at 100%.
    CHECK(slash("Test Slash", {"+150% Steep Strike chance"}).hitDps == Approx(per100 * 3.0));

    // Each form's own additional damage, every line its own multiplier (owner, 2026-10-29).
    CHECK(slash("Test Slash", {"+25% additional Steep Strike Damage"}).hitDps == Approx(per100 * (0.8 + 0.6 * 1.25)));
    CHECK(slash("Test Slash", {"+25% additional Steep Strike Damage", "+7% additional Steep Strike Damage"}).hitDps ==
          Approx(per100 * (0.8 + 0.6 * 1.25 * 1.07)));
    // Highest Glance: both forms in one line.
    CHECK(slash("Test Slash", {"-90% additional Sweep Slash Damage; +160% additional Steep Strike Damage"}).hitDps ==
          Approx(per100 * (0.8 * 0.1 + 0.6 * 2.6)));
    // Behead: always a Steep Strike; Wind Barrier: never.
    CHECK(slash("Test Slash", {"This skill is guaranteed to land a Steep Strike"}).hitDps == Approx(per100 * 3.0));
    CHECK(slash("Test Slash", {"This skill no longer launches Steep Strike"}).hitDps == Approx(per100 * 1.0));
    // Hidden Edge: +1.2% additional Hit Damage on the Steep Strike per 1% chance, counting chance above 100%; and no
    // Steep Strikes from the chance itself (only from attempts).
    const char* hidden = "For every +1% Steep Strike chance, +1.2% additional Hit Damage for this skill's Steep Strike form";
    CHECK(slash("Test Slash", {hidden}).hitDps == Approx(per100 * (0.8 + 0.6 * 1.24)));
    CHECK(slash("Test Slash", {hidden, "+130% Steep Strike chance"}).hitDps == Approx(per100 * 3.0 * 2.8));
    CHECK(slash("Test Slash", {"The supported skill cannot obtain Steep Strike attempts with Steep Strike Chance"}).hitDps ==
          Approx(per100 * 1.0));
    // Blazing Sun (Dual Kismet: Sun Slash): at 60% chance, +10% additional Steep Strike Damage and +10% Slash-Strike Skill
    // Area, which Rampage's 29% turns into x1.029 more (owner, 2026-11-01: the area reaches Berserking Blade).
    const char* rampage = "29% of the bonuses and additional bonuses to Skill Area is also applied to the skill's additional Steep Strike Damage";
    CHECK(slash("Test Slash", {"Gains Blazing Sun", "+40% Steep Strike chance"}).hitDps == Approx(per100 * (0.4 + 0.6 * 3 * 1.1)));
    CHECK(slash("Test Slash", {"Gains Blazing Sun", "+40% Steep Strike chance", rampage}).hitDps ==
          Approx(per100 * (0.4 + 0.6 * 3 * 1.1 * 1.029)));
    // Mammoth follower's Origin Thunder Slash (owner, 2026-11-01): +7% additional Steep Strike Damage (multiplies) per
    // Steep Strike the follower cast in the last 4 s, up to 8; its editor counts them (Icy Blade at 5 attacks a second
    // and 50% chance: 10).
    auto withFollower = [&](double steeps) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Slash";
        build["skills"]["active"][0]["name"] = "Test Slash";
        build["follower"] = {{"name", "Mammoth Follower"},
                             {"steep_strikes_recently", steeps},
                             {"player_lines", {"+7% additional Steep Strike Damage (multiplies) for the Follower and nearby "
                                               "allies for each Steep Strike cast recently. Stacks up to 8 time(s)"}}};
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    CHECK(withFollower(10) == Approx(per100 * (0.8 + 0.6 * std::pow(1.07, 8))));
    CHECK(withFollower(3) == Approx(per100 * (0.8 + 0.6 * std::pow(1.07, 3))));
    // Moon Strike: Rainbow: the chance per 100 Max Mana.
    const ParseResult rainbow = parseModLine("+1% Steep Strike chance for the supported skill for every 100 Max Mana, up to +44%", "test");
    REQUIRE(rainbow.ok);
    CHECK(rainbow.mods.at(0).stat == "SteepStrikeChance");
    REQUIRE(rainbow.mods.at(0).per.has_value());
    CHECK(rainbow.mods.at(0).per->limit == Approx(44.0));
}

TEST_CASE("Deterioration: 60% of erosion hit damage per stack, only Deterioration mods scale it") {
    auto rot = [](const std::string& skill, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Base chance is 0%.
    CHECK(rot("Test Rot", {}).deteriorationDps == 0.0);

    SkillDpsResult r = rot("Test Rot", {"+50% Deterioration Chance"});
    CHECK(r.deteriorationDps == Approx(r.hitDps * 0.5 * 0.6));
    CHECK(r.dps == Approx(r.hitDps + r.deteriorationDps));

    // Deterioration Damage mods scale it; generic damage only changes it through the hit.
    SkillDpsResult scaled = rot("Test Rot", {"+50% Deterioration Chance", "+100% additional Deterioration Damage"});
    CHECK(scaled.deteriorationDps == Approx(r.deteriorationDps * 2));

    // Extra stacks: 50% chance for 2 more -> 1 expected stack per hit at 50% chance.
    SkillDpsResult extra = rot("Test Rot", {"+50% Deterioration Chance",
                                            "There is a 50% chance for the supported skill to inflict 2 additional stack(s) of Deterioration"});
    CHECK(extra.deteriorationDps == Approx(r.hitDps * 1.0 * 0.6));

    // 99-stack cap: 2 hits/s x 0.5 x 101 s = 101 stacks -> only 99 apply.
    SkillDpsResult capped = rot("Test Rot", {"+50% Deterioration Chance", "+10000% Deterioration Duration"});
    CHECK(capped.deteriorationDps == Approx(r.deteriorationDps * 99.0 / 101.0));

    // Only erosion hits inflict it.
    CHECK(rot("Test Bolt", {"+50% Deterioration Chance"}).deteriorationDps == 0.0);
}

TEST_CASE("Fight duration averages ramp-up effects; unset means steady state") {
    auto timed = [](std::initializer_list<const char*> lines, double fight, const std::string& skill = "Test Strike") {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json gloves = {{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) gloves["lines"].push_back(l);
        build["items"].push_back(gloves);
        if (fight > 0) build["config"]["vars"]["fight duration"] = fight;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Wilt: 2.7 steady stacks reached after 1.5 s; over 60 s that averages 1 - 1.5 / 120.
    const double wilt = 20 * 2.7 * 0.7;
    CHECK(ailmentDps(timed({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"}, 0), "wilt") == Approx(wilt));
    CHECK(ailmentDps(timed({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"}, 60), "wilt") ==
          Approx(wilt * (1 - 1.5 / 120)));

    // Affliction builds at 30/s: 100 points after 3.33 s, averaging 1 - 3.33 / 120 of max over 60 s.
    const double afflictionAvg = 1 - (100.0 / 30) / 120;
    CHECK(ailmentDps(timed({"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance",
                            "+30 Affliction inflicted per second", "+50% Affliction Effect"}, 60), "ignite") ==
          Approx(100 * 0.7 * (1 + afflictionAvg * 1.5)));

    // Deterioration pays out only after 1 s, so a 60 s fight keeps 59/60 of it.
    SkillDpsResult steady = timed({"+50% Deterioration Chance"}, 0, "Test Rot");
    SkillDpsResult fight = timed({"+50% Deterioration Chance"}, 60, "Test Rot");
    CHECK(fight.deteriorationDps == Approx(steady.deteriorationDps * 59.0 / 60.0));
    CHECK(fight.hitDps == Approx(steady.hitDps));
}

TEST_CASE("Spell damage mods do not apply to ailments from spells") {
    auto spellBuild = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    SkillDpsResult plain = spellBuild({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"});
    SkillDpsResult spelly = spellBuild({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", "+100% Spell Damage",
                                        "+50% additional Spell Damage"});
    // 2 casts/s x 1.5 s = 3 stacks of 20 erosion, x0.7 resistance; spell mods change the hit only.
    CHECK(ailmentDps(plain, "wilt") == Approx(20 * 3 * 0.7));
    CHECK(ailmentDps(spelly, "wilt") == Approx(ailmentDps(plain, "wilt")));
    CHECK(spelly.hitDps == Approx(plain.hitDps * 2 * 1.5));

    // Skill level and main stats scale ailments like hits (confirmed).
    SkillDpsResult scaled = spellBuild({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", "+100 Intelligence",
                                        "+5 Main Skill Level"});
    CHECK(ailmentDps(scaled, "wilt") == Approx(20 * 3 * 0.7 * 1.5 * std::pow(1.1, 5)));

    // "-50% additional Intelligence" (Fool's Crown) multiplies the attribute total: 100 -> 50.
    SkillDpsResult halved = spellBuild({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", "+100 Intelligence",
                                        "-50% additional Intelligence"});
    CHECK(ailmentDps(halved, "wilt") == Approx(20 * 3 * 0.7 * 1.25));
}

TEST_CASE("Escapist: Whimsy Signal, Mind Domain and Ingenuity Overload (owner, 2026-11-07)") {
    auto bing = [](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object()) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (!vars.empty()) build["config"]["vars"] = vars;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const char* essence = "Gains 2 Inspiration Machines that can be powered by Whimsy Essence and Ingenuity Essence respectively. Starts "
                          "with 0 Whimsy Essence and Ingenuity Essence with an upper limit of 100. Restores 20 Whimsy Essence per second";
    const char* signal = "When Whimsy Essence reaches 100, dealing Spell Damage to an enemy causes Inspiration Machines to use a Whimsy "
                         "Explosion, inflicting Whimsy Signal on affected enemies";
    const char* overload = "When Ingenuity Essence reaches 100, clicking the Trait Skill causes Inspiration Machines to use Ingenuity Overload";
    const double plain = bing({}).hitDps;

    // Whimsy Signal: its own +20% on Spell damage, up all the time; Trouble Maker's value replaces it.
    CHECK(bing({essence, signal}).hitDps == Approx(plain * 1.2));
    CHECK(bing({essence, signal, "Effect of Whimsy Signal enhanced to: +85% additional Spell Damage taken"}).hitDps == Approx(plain * 1.85));
    // Mind Domain: +5% (multiplies) per Whimsy stack, at max unless the Config says otherwise.
    const char* mind = "Whimsy Explosion spawns an energy field. Gains 1 stack of Whimsy for every 0.5s staying in the energy field. "
                       "Stacks up to 8 time(s)";
    CHECK(bing({mind}).hitDps == Approx(plain * std::pow(1.05, 8)));
    CHECK(bing({mind}, {{"whimsy stacks", 4}}).hitDps == Approx(plain * std::pow(1.05, 4)));
    // Genius Idea Generator (Memory Revival): +100% Whimsy Effect makes each stack +10%; +40% Whimsy Signal Effect makes the
    // Signal +28% (Trouble Maker's +85%: +119%). Its Whimsy Explosion Projectile Quantity does nothing.
    const char* genius = "[Genius Idea Generator] +2 to Whimsy Explosion Projectile Quantity, +100% Whimsy Effect, +40% Whimsy Signal Effect";
    CHECK(bing({mind, genius}).hitDps == Approx(plain * std::pow(1.10, 8)));
    CHECK(bing({essence, signal, genius}).hitDps == Approx(plain * 1.28));
    CHECK(bing({essence, signal, genius, "Effect of Whimsy Signal enhanced to: +85% additional Spell Damage taken"}).hitDps ==
          Approx(plain * 2.19));

    // 2 casts a second; +3 Max Spell Burst: 1.5 normal + 1.5 burst casts. A Whimsy Explosion every 5 s gives 25
    // Ingenuity: an Overload every 20 s, 9 casts by Spell Burst each (3x Max Spell Burst).
    const SkillDpsResult base = bing({essence, signal, overload, "+3 Max Spell Burst"});
    CHECK(base.hitDps == Approx(plain * 1.2 * (3.0 + 0.05 * 9) / 2));
    // Without the Trait Skill's Overload, only the bursts.
    CHECK(bing({essence, signal, "+3 Max Spell Burst"}).hitDps == Approx(plain * 1.2 * 3.0 / 2));
    // Ingenious Chaos Principle: +20% per Max Spell Burst (+60%); Law of Ingenuity: 45% to keep it (cost 55).
    CHECK(bing({essence, signal, overload, "+3 Max Spell Burst", "+20% Ingenuity Essence restoration per Max Spell Burst"}).hitDps ==
          Approx(plain * 1.2 * (3.0 + 0.08 * 9) / 2));
    CHECK(bing({essence, signal, overload, "+3 Max Spell Burst", "Ingenuity Overload has a 45% chance to not consume Ingenuity Essence"}).hitDps ==
          Approx(plain * 1.2 * (3.0 + 5.0 / 55.0 * 9) / 2));
    // Auto-Ingenuity Program's Whimsy Essence Recovery Speed: 23 a second.
    CHECK(bing({essence, signal, overload, "+3 Max Spell Burst", "+15% Whimsy Essence Recovery Speed"}).hitDps ==
          Approx(plain * 1.2 * (3.0 + 0.23 / 4 * 9) / 2));
    // Flash of Brilliance: after 2.5 s, a 40% roll on each of 2 casts a second: one more Explosion every 3.75 s.
    CHECK(bing({essence, signal, overload, "+3 Max Spell Burst",
                "Casting a Main Skill has a 40% chance to trigger Whimsy Explosion without consuming Whimsy Essence. Interval: 2.5 s"})
              .hitDps == Approx(plain * 1.2 * (3.0 + (0.2 + 1.0 / 3.75) / 4 * 9) / 2));
    // Inspiration Overflow: 5 + 6 per 2 charges on each activation (11 a burst, 29 an Overload), at most once a second:
    // Overloads O = (20 + 0.5 x 11 + 29 O) / 400.
    const double o = 25.5 / 371.0;
    CHECK(bing({essence, signal, overload, "+3 Max Spell Burst",
                "Instantly restores 5 Whimsy Essence when activating Spell Burst, and restores 6 additional Whimsy Essence for every 2 "
                "stacks of Spell Burst Charge consumed. Interval: 1s"})
              .hitDps == Approx(plain * 1.2 * (3.0 + o * 9) / 2));
    // Hyper-Resonance: +35% for 10 s after each Overload. With +60% restoration and Law of Ingenuity, an Overload every
    // 6.9 s keeps it up: recharge 2 / 1.35 = 1.48 s, a burst every 3rd cast.
    CHECK(bing({essence, signal, overload, "+3 Max Spell Burst", "+20% Ingenuity Essence restoration per Max Spell Burst",
                "Ingenuity Overload has a 45% chance to not consume Ingenuity Essence",
                "When casting Ingenuity Overload, gains Buff Effect: +35% additional Spell Burst Charge Speed for 10s"})
              .spellBurstsPerSecond == Approx(2.0 / 3.0));
    // Contingency Inspiration Machines: 3 for 5 s after each Overload (up 25%), each casting once per the level's Skill
    // Interval whatever the skill's own rate (2 a second here), plain casts.
    CHECK(bing({essence, signal, overload, "+3 Max Spell Burst",
                "Summons 3 Contingency Inspiration Machines when casting Ingenuity Overload. Their Skill Interval: 0.4 s"})
              .hitDps == Approx(plain * 1.2 * (3.0 + 0.45 + 3 / 0.4 * 0.25) / 2));
    CHECK(bing({essence, signal, overload, "+3 Max Spell Burst",
                "Summons 3 Contingency Inspiration Machines when casting Ingenuity Overload. Their Skill Interval: 0.9 s"})
              .hitDps == Approx(plain * 1.2 * (3.0 + 0.45 + 3 / 0.9 * 0.25) / 2));
    // Multi-Coupling Equation: +1 Max Spell Burst for every 2 Empower or Defensive skills, up to 3.
    const char* coupling = "For every 2 Empower or Defensive Skill(s) affecting you, +1 Max Spell Burst. Stacks up to 3 time(s)";
    CHECK(bing({"+3 Max Spell Burst", coupling}, {{"empower or defensive skills affecting you", 5}}).spellBurstCasts == 5.0);
    CHECK(bing({"+3 Max Spell Burst", coupling}, {{"empower or defensive skills affecting you", 9}}).spellBurstCasts == 6.0);
    // Counted from the skill slots (an Empower skill there affects you); a switched-off skill does not count.
    nlohmann::json withAim = attackBuild(false, false);
    withAim["skills"]["active"].push_back({{"name", "Test Aim"}});
    CHECK(loadBuild(attackData(), withAim).config.var("empower or defensive skills affecting you") == 1.0);
    withAim["skills"]["active"].back()["enabled"] = false;
    CHECK(loadBuild(attackData(), withAim).config.var("empower or defensive skills affecting you") == 0.0);
}

TEST_CASE("Divineshot: the magazine is emptied, then reloaded (owner, 2026-11-08)") {
    auto fire = [](std::initializer_list<const char*> lines, const std::string& skill = "Test Arrows") {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Test Arrows attacks 1.8 times a second (the axe's local +20%; no other Attack Speed).
    const SkillDpsResult plain = fire({});
    CHECK(plain.castsPerSecond == Approx(1.8));
    // Ranger of Glory: 6 ammo, 0.6 s reload, sped up by 150% of the increased Attack Speed only (owner's clips).
    const std::initializer_list<const char*> ranger = {
        "Projectile Skills consume ammo", "+6 initial magazine capacity",
        "Click the Trait Skill to reload the magazine. Base reloading time is 0.6 s",
        "Projectile Skills are unavailable while reloading",
        "150% of the max bonus to Attack Speed or Cast Speed is also applied to Reload Speed",
        "Always auto-reloading ammo; Reloading can be interrupted."};
    auto with = [](std::initializer_list<const char*> a, std::initializer_list<const char*> b) {
        std::vector<const char*> v(a);
        v.insert(v.end(), b);
        return v;
    };
    auto fireAll = [&](const std::vector<const char*>& lines, const std::string& skill = "Test Arrows") {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // 6 ammo at 1.8 a second, then 0.6 s: fires 6 / (6 + 1.8 x 0.6) of the time; every DPS figure takes that share.
    const SkillDpsResult r = fireAll(ranger);
    const double share = 6.0 / (6.0 + 1.8 * 0.6);
    CHECK(r.castsPerSecond == Approx(1.8 * share));
    CHECK(r.hitDps == Approx(plain.hitDps * share));
    CHECK(r.dps == Approx(plain.dps * share));
    // +40% Attack Speed: 2.52 a second, the reload 0.6 / (1 + 1.5 x 0.4).
    CHECK(fireAll(with(ranger, {"+40% Attack Speed"})).castsPerSecond == Approx(2.52 * 6.0 / (6.0 + 2.52 * 0.6 / 1.6)));
    // Additional Attack Speed fires faster but does not speed up the reload.
    CHECK(fireAll(with(ranger, {"+20% additional Attack Speed"})).castsPerSecond == Approx(2.16 * 6.0 / (6.0 + 2.16 * 0.6)));
    // Lethal Flash: 12 ammo, 2 a step of 0.6 s, so 3.6 s to refill.
    const std::initializer_list<const char*> lethal = {
        "Projectile Skills consume ammo", "+12 initial magazine capacity",
        "Always auto-reload ammo, reloading 2 ammo each time. Reload Time: 0.6 s",
        "Projectile Skills can be cast while reloading, but will interrupt the reloading process"};
    CHECK(fireAll(lethal).castsPerSecond == Approx(1.8 * 12.0 / (12.0 + 1.8 * 3.6)));
    // Shadow Magazine at +70% Projectile Speed: each step 0.6 / (1 + 2 x 0.7) = 0.25 s, 8 frames, inside the 16.7 frames
    // between shots: a step finishes between shots and the magazine never runs dry.
    CHECK(fireAll(with(lethal, {"+2% Reload Speed for every 1% Projectile Speed", "+1 to Reload Quantity for every 70% Projectile Speed",
                                "+70% Projectile Speed"}))
              .castsPerSecond == Approx(1.8));
    // The owner's clips (2026-11-08): +63% Attack Speed, a 0.6 / 1.945 = 0.309 s reload, 10 frames. 2.93 shots a second
    // (10.2 frames apart) never ran dry; with +8% additional, 3.17 a second (9.5 frames apart), it emptied and reloaded.
    CHECK(fireAll(with(ranger, {"+63% Attack Speed"})).castsPerSecond == Approx(1.8 * 1.63));
    const double clipRate = 1.8 * 1.63 * 1.08, clipReload = 0.6 / (1.0 + 1.5 * 0.63);
    CHECK(fireAll(with(ranger, {"+63% Attack Speed", "+8% additional Attack Speed"})).castsPerSecond ==
          Approx(clipRate * 6.0 / (6.0 + clipRate * clipReload)));
    // Zealot of War: 6 ammo, +3 for each Projectile Quantity from outside the skill (its own +2): 12; 0.8 s.
    CHECK(fireAll({"Projectile Skills consume ammo", "+6 initial Magazine Capacity", "Base reloading time is 0.8 s", "Projectile Quantity +2",
                   "For every +1 Projectile Quantity or +1 Split Quantity, +3 Magazine Capacity (excludes the Projectile Quantity and "
                   "Split Quantity provided by the skill itself and linked Support Skills)"})
              .castsPerSecond == Approx(1.8 * 12.0 / (12.0 + 1.8 * 0.8)));
    // A melee attack fires no ammo.
    CHECK(fireAll(ranger, "Test Strike").dps == Approx(fire({}, "Test Strike").dps));
}

TEST_CASE("Divineshot: Heat Up, Blank Firing, Ceasefire and Burning Red (owner, 2026-11-08)") {
    auto fire = [](std::vector<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Arrows";
        build["skills"]["active"][0]["name"] = "Test Arrows";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = fire({});
    // Zealot of War: 6 ammo, 0.8 s reload, +50% Heat Up Effect; +50% additional damage when consuming ammo.
    const std::vector<const char*> zealot = {"Projectile Skills consume ammo", "+6 initial Magazine Capacity", "Base reloading time is 0.8 s",
                                             "+50% Heat Up Effect", "+50% additional damage when consuming ammo"};
    const std::vector<const char*> glory = {
        "Allows Blank Firing", "While having ammo, for every ammo consumed, gains 1 stack of Heat Up",
        "During Blank Firing, gains Overheated when casting a Projectile Skill",
        "Heat Up: For every stack of Heat Up, +3% additional Projectile Skill Damage and 0.1 Projectile Max Deviation Angle",
        "Forced to reload once Overheated has been active for 10 s", "After reloading, loses all stacks of Heat Up and Overheated"};
    auto with = [](std::vector<const char*> a, std::initializer_list<const char*> b) {
        a.insert(a.end(), b);
        return a;
    };
    std::vector<const char*> incinerated = zealot;
    incinerated.insert(incinerated.end(), glory.begin(), glory.end());
    // Max stacks = the magazine (6), each 3% x 1.5. The 6 build-up shots have 0 to 5 stacks (3.5 shots' weight on the 0
    // pass, 2.5 on the 6 pass) with the ammo bonus; then 10 s of Blank Firing at 6 stacks without it; then the reload.
    const double top = 1.0 + 0.045 * 6, rate = 1.8, cycle = 6.0 / rate + 10.0 + 0.8;
    const SkillDpsResult glow = fire(incinerated);
    CHECK(glow.hitDps == Approx(plain.hitDps * (3.5 / rate * 1.5 + 2.5 / rate * 1.5 * top + 10.0 * top) / cycle));
    CHECK(glow.castsPerSecond == Approx(rate * (6.0 / rate + 10.0) / cycle));
    // Ceasefire: max stacks, Blank Firing all the time, no ammo bonus, no reload.
    const std::vector<const char*> ceasefire = with(incinerated, {"Starts with max stacks of Heat Up but does not reload ammo at the beginning",
                                                                  "While active, Overheated can last without forcing reload"});
    CHECK(fire(ceasefire).hitDps == Approx(plain.hitDps * top));
    CHECK(fire(ceasefire).castsPerSecond == Approx(rate));
    // Eternal Flames: +0.4% additional Attack and Cast Speed a stack, x 1.5.
    CHECK(fire(with(ceasefire, {"Heat Up gains an additional effect: For every stack of Heat Up, 0.4% additional Attack and Cast Speed"}))
              .castsPerSecond == Approx(rate * (1.0 + 0.006 * 6)));
    // Extreme Heat: Burning Red in place of Overheated, 10 s at +100% more Heat Up Effect (2.5 in all), then the reload.
    const double red = 1.0 + 0.075 * 6;
    CHECK(fire(with(incinerated, {"At Max Heat Up Stacks, enter Burning Red instead of Overheated", "Reload immediately when Burning Red ends",
                                  "Extends the duration of Burning Red by 5 s and restores 3% Max Life and Energy Shield when defeating an Elite"}))
              .hitDps == Approx(plain.hitDps * (3.5 / rate * 1.5 + 2.5 / rate * 1.5 * top + 10.0 * red) / cycle));
    // Self-Imposed Shackles: +30% additional Heat Up Effect while Config "stopped movement recently" is ticked.
    nlohmann::json still = attackBuild(false, false);
    still["skills"]["main"] = "Test Arrows";
    still["skills"]["active"][0]["name"] = "Test Arrows";
    nlohmann::json shackles = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
    for (const char* l : ceasefire) shackles["lines"].push_back(l);
    shackles["lines"].push_back("+30% additional Heat Up Effect after stopping movement. Lasts 8s");
    still["items"].push_back(shackles);
    CHECK(calculateMainSkillDps(loadBuild(attackData(), still)).hitDps == Approx(plain.hitDps * top));
    still["config"]["flags"] = {"stopped movement recently"};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), still)).hitDps == Approx(plain.hitDps * (1.0 + 0.045 * 1.3 * 6)));
    // Without Incinerated Glory there is no Heat Up: the plain magazine cycle.
    CHECK(fire(zealot).hitDps == Approx(plain.hitDps * 1.5 * 6.0 / (6.0 + rate * 0.8)));
}

TEST_CASE("Vendetta's Sting: Vendetta triggers the main skill, Incisive (owner, 2026-11-08)") {
    GameData data = attackData();
    data.skills["Vendetta"] = {{"name", "Vendetta"}, {"tags", {"Attack", "Melee", "Area"}}, {"stats", {{"Cast Speed", "1"}, {"Cooldown", "3 s"}}},
                               {"description", {{"Teleports to a random enemy within 9m, then triggers the Main Skill 1 time and +30% additional "
                                                 "Attack Damage for the triggered skill."}}},
                               {"levels", nlohmann::json::array()}};
    auto node = [](const char* name, std::vector<std::string> affix) {
        return nlohmann::json{{"name", name}, {"levels", {{{"level", 1}, {"affix", affix}, {"server_affix", nlohmann::json::array()}}}}};
    };
    data.traits.push_back({{"slug", "Vendettas_Sting"},
                           {"nodes",
                            {node("Vendetta's Sting", {"Gains Incisive after casting Vendetta",
                                                       "100% of the bonuses to Skill Area is also applied to Vendetta, up to 200%",
                                                       "+5% additional Attack Damage for skills triggered by Vendetta"}),
                             node("Swift Stalk", {"+333% additional Incisive Duration. +99% Incisive Effect"}),
                             node("Mortal Gambit", {"Incisive gains an additional base effect: Within 5 m, damage taken increases the closer you "
                                                    "are to the enemy, up to +5% additional damage taken at 2 m"})}}});
    auto erika = [&](std::vector<std::string> nodes, std::vector<const char*> lines = {}, const std::string& skill = "Test Strike") {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        nlohmann::json picked = nlohmann::json::array();
        for (const std::string& n : nodes) picked.push_back({{"name", n}, {"level", 1}});
        if (!nodes.empty()) build["traits"] = {{"tree", "Vendettas_Sting"}, {"nodes", picked}};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const SkillDpsResult plain = erika({});
    REQUIRE(plain.castsPerSecond == Approx(1.8));
    const double hit = plain.hitDps / 1.8;   // one cast
    // Vendetta: 3 s cooldown, 1 s a cast (no Attack Speed outside the axe), so 1 in 3 s; your own casts fill 2/3 of the
    // time. Incisive (+20%, 3 s) is always up and reaches every attack; triggered casts also get +30% and the trait's +5%.
    const SkillDpsResult base = erika({"Vendetta's Sting"});
    CHECK(base.castsPerSecond == Approx(1.8 * 2.0 / 3.0 + 1.0 / 3.0));
    CHECK(base.hitDps == Approx(hit * (1.2 * 1.8 * 2.0 / 3.0 + 1.2 * 1.3 * 1.05 / 3.0)));
    // "for Triggered Skills" lines reach only Vendetta's casts (owner, ruling 2).
    CHECK(erika({"Vendetta's Sting"}, {"+10% additional damage for Triggered Skills"}).hitDps ==
          Approx(hit * (1.2 * 1.8 * 2.0 / 3.0 + 1.2 * 1.3 * 1.05 * 1.1 / 3.0)));
    // Skill Effect Duration scales Incisive (owner, ruling 4): at -50% it lasts 1.5 s of the 3 s, up half the time.
    CHECK(erika({"Vendetta's Sting"}, {"-50% Skill Effect Duration"}).hitDps ==
          Approx(hit * (1.1 * 1.8 * 2.0 / 3.0 + 1.1 * 1.3 * 1.05 / 3.0)));
    // Cooldown Recovery Speed: +50% makes the cooldown 2 s; a cast still takes 1 s, half the time.
    CHECK(erika({"Vendetta's Sting"}, {"+50% Cooldown Recovery Speed"}).castsPerSecond == Approx(1.8 * 0.5 + 0.5));
    // Attack Speed speeds up Vendetta's own cast: +100% takes 0.5 s.
    CHECK(erika({"Vendetta's Sting"}, {"+100% Attack Speed"}).castsPerSecond == Approx(3.6 * (1.0 - 0.5 / 3.0) + 1.0 / 3.0));
    // Swift Stalk: +99% Incisive Effect (+39.8%); Mortal Gambit's +5% damage taken, scaled by it (owner, ruling 5).
    const double incisive = 1.0 + 0.2 * 1.99, taken = 1.0 + 0.05 * 1.99;
    CHECK(erika({"Vendetta's Sting", "Swift Stalk", "Mortal Gambit"}).hitDps ==
          Approx(hit * taken * (incisive * 1.8 * 2.0 / 3.0 + incisive * 1.3 * 1.05 / 3.0)));
    // Vendetta's Skill Area on the sheet: 100% of the +30% Skill Area, plus its own +20%.
    const SkillDpsResult area = erika({"Vendetta's Sting"}, {"+30% Skill Area", "+20% Vendetta Skill Area"});
    const auto row = std::ranges::find_if(area.sheet, [](const SheetStat& s) { return s.name == "Vendetta Skill Area"; });
    REQUIRE(row != area.sheet.end());
    CHECK(row->value == "50%");
    // Its radius: the card's 9 m x 1.5; Skill Area scales the radius directly (owner, 2026-11-08).
    const auto radius = std::ranges::find_if(area.sheet, [](const SheetStat& s) { return s.name == "Vendetta Radius"; });
    REQUIRE(radius != area.sheet.end());
    CHECK(radius->value == "13.50 m");
    // Vendetta triggers only a Main Melee Attack skill.
    CHECK(erika({"Vendetta's Sting"}, {}, "Test Arrows").castsPerSecond == Approx(erika({}, {}, "Test Arrows").castsPerSecond));
}

TEST_CASE("Vendetta's Sting: Twinblade Onslaught and Feline Fury (owner, 2026-11-08)") {
    GameData data = attackData();
    data.skills["Vendetta"] = {{"name", "Vendetta"}, {"tags", {"Attack", "Melee", "Area"}}, {"stats", {{"Cast Speed", "1"}, {"Cooldown", "3 s"}}},
                               {"description", {{"Teleports to a random enemy within 9m, then triggers the Main Skill 1 time and +30% additional "
                                                 "Attack Damage for the triggered skill."}}},
                               {"levels", nlohmann::json::array()}};
    auto node = [](const char* name, std::vector<std::string> affix) {
        return nlohmann::json{{"name", name}, {"levels", {{{"level", 1}, {"affix", affix}, {"server_affix", nlohmann::json::array()}}}}};
    };
    data.traits.push_back(
        {{"slug", "Vendettas_Sting"},
         {"nodes",
          {node("Vendetta's Sting", {"+5% additional Attack Damage for skills triggered by Vendetta"}),
           node("Twinblade Onslaught", {"No additional Attack Speed bonus is granted while Dual Wielding. Instead, +30% additional Attack Damage",
                                        "No Attack Block Chance bonus is granted while Dual Wielding. Instead, converts 50% of Life Regain and "
                                        "Shield Regain to Restoration Over Time"}),
           node("Feline Fury", {"+150 Attack Critical Strike Rating when Dual Wielding the same type of weapons",
                                "+20% additional attack damage for Critical Strikes when Dual Wielding different types of weapons",
                                "For every 2% Effective Critical Strike Chance, Vendetta has a 1% chance to trigger Main Melee Attack Skill 1 additional time",
                                "For every 0.6% Excess Critical Strike Chance, 1% chance to +100% additional Attack Damage for skills triggered by Vendetta"})}}});
    auto erika = [&](std::vector<std::string> nodes, std::vector<const char*> lines, bool offHand, const char* mainType = nullptr,
                     const char* offType = nullptr) {
        nlohmann::json build = attackBuild(offHand, false);
        if (mainType) build["items"][0]["type"] = mainType;
        if (offType && offHand) build["items"][1]["type"] = offType;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        nlohmann::json picked = nlohmann::json::array();
        for (const std::string& n : nodes) picked.push_back({{"name", n}, {"level", 1}});
        build["traits"] = {{"tree", "Vendettas_Sting"}, {"nodes", picked}};
        return loadBuild(data, build);
    };
    // Twinblade Onslaught: dual wielding's +10% additional Attack Speed becomes +30% additional Attack Damage (Vendetta casts
    // slower), and its +30% Attack Block becomes 50% of Regain as Restoration Over Time.
    const SkillDpsResult dual = calculateMainSkillDps(erika({"Vendetta's Sting"}, {}, true));
    const SkillDpsResult twin = calculateMainSkillDps(erika({"Vendetta's Sting", "Twinblade Onslaught"}, {}, true));
    CHECK(twin.vendettaCastTime == Approx(dual.vendettaCastTime * 1.1));
    const Defences plainDef = calculateDefences(erika({"Vendetta's Sting"}, {"+20% Life Regain", "+40% Life Regain"}, true));
    const Defences twinDef = calculateDefences(erika({"Vendetta's Sting", "Twinblade Onslaught"}, {"+20% Life Regain"}, true));
    CHECK(plainDef.attackBlock == Approx(30.0));
    CHECK(plainDef.lifeRegain == Approx(30.0));   // capped
    CHECK(twinDef.attackBlock == Approx(0.0));
    CHECK(twinDef.lifeRegain == Approx(10.0));
    CHECK(twinDef.lifeRegainAsRestoration == Approx(10.0));
    CHECK(calculateDefences(erika({"Vendetta's Sting"}, {"+10% additional Regain Interval"}, false)).lifeRegainInterval == Approx(0.55));
    // Rebirth's 50% adds to Twinblade's: 100%, no Regain on hit left (owner's clip, 2026-11-08).
    const Defences both = calculateDefences(erika({"Vendetta's Sting", "Twinblade Onslaught"},
                                                  {"+15% Life Regain", "Converts 50% of Life Regain and Energy Shield Regain to Restoration Over Time"}, true));
    CHECK(both.lifeRegain == Approx(0.0));
    CHECK(both.lifeRegainAsRestoration == Approx(15.0));
    CHECK(both.regainRestorationSeconds == Approx(2.0));   // given over 2 s (owner's clips)
    // The two weapons' types: two Claws are the same type, a Claw and a Dagger different ones.
    CHECK(erika({"Feline Fury"}, {}, true, "Claw", "Claw").config.flag("dual wielding the same type of weapons"));
    CHECK(erika({"Feline Fury"}, {}, true, "Claw", "Dagger").config.flag("dual wielding different types of weapons"));
    // Feline Fury reads Vendetta's own crit chance: the axe's 750 rating with +x% Critical Strike Rating.
    //   +900%: 75% effective, a 37.5% extra trigger chance, no excess.
    //   +1500%: 120%: 100% effective (50% extra) and 20% excess, a 33.3% chance of +100%.
    const SkillDpsResult some = calculateMainSkillDps(erika({"Vendetta's Sting", "Feline Fury"}, {"+900% Critical Strike Rating"}, false));
    CHECK(some.vendettaCrit == Approx(0.75));
    CHECK(some.vendettaTriggers == Approx(1.375));
    CHECK(some.vendettaExcessFactor == Approx(1.0));
    const SkillDpsResult lots = calculateMainSkillDps(erika({"Vendetta's Sting", "Feline Fury"}, {"+1500% Critical Strike Rating"}, false));
    CHECK(lots.vendettaCrit == Approx(1.2));
    CHECK(lots.vendettaTriggers == Approx(1.5));
    CHECK(lots.vendettaExcessFactor == Approx(1.0 + 20.0 / 0.6 / 100.0));
    const auto crit = std::ranges::find_if(lots.sheet, [](const SheetStat& s) { return s.group == "Vendetta" && s.name == "Critical Strike Chance"; });
    REQUIRE(crit != lots.sheet.end());
    CHECK(crit->value == "100% (120%)");
    // The extra casts are Vendetta's: 1.5 a Vendetta, one every 3 s.
    const SkillDpsResult without = calculateMainSkillDps(erika({"Vendetta's Sting"}, {"+1500% Critical Strike Rating"}, false));
    CHECK(lots.castsPerSecond - without.castsPerSecond == Approx(0.5 / 3.0));
}

TEST_CASE("Anger: Rage, Berserk and Burst (owner, 2026-11-09)") {
    GameData data = attackData();
    data.skills["Burst"] = {{"name", "Burst"}, {"tags", {"Attack", "Melee", "Physical", "Triggered", "Area", "Strength", "Dexterity"}},
                            {"stats", {{"Main Stat", "Strength, Dexterity"}}}, {"level_damage_step", 10},
                            {"levels", {{{"level", 20}, {"text", {"Burst:", "Deals 340% Weapon Attack Damage"}}}}}};
    auto node = [](const char* name, std::vector<std::string> affix) {
        return nlohmann::json{{"name", name}, {"levels", {{{"level", 1}, {"affix", affix}, {"server_affix", nlohmann::json::array()}}}}};
    };
    data.traits.push_back(
        {{"slug", "Anger"},
         {"nodes",
          {node("Anger", {"When not in the Berserk state, each Melee Attack Skill generates 10 Rage",
                          "0.22% additional damage and 0.1% Movement Speed for every 1 Rage you have", "Enter Berserk automatically at Max Rage",
                          "While Berserk is active, 15 Rage is consumed per second",
                          "Attacks trigger Burst once on hit while Berserk is active. Cooldown: 0.3 s"}),
           node("Moon", {"1.5% Burst Cooldown Recovery Speed for every 10 Rage"}),
           node("Righteous Fury", {"Generates 40 Rage per second instead of consuming Rage while Berserk is active",
                                   "When triggering Burst, consumes 4 Rage"}),
           node("Frenzy Furious", {"When Burst lands a Critical Strike, generates 3 Rage. Interval: 0.03 s"}),
           node("Tunnel Vision", {"-80% additional damage for non-Burst skills", "+110% additional Burst Damage"}),
           node("Rampaging", {"110% of the bonus and additional bonus to Attack Speed is also applied to Burst's Cooldown Recovery Speed"}),
           node("Uncontrolled Anger", {"+200% additional Burst Area", "For every +2% Skill Area, +1% additional Burst Damage, up to +90%"}),
           node("Levels", {"3.7% additional Burst Damage per 1 levels"})}}});
    auto rehan = [&](std::vector<std::string> nodes, std::vector<const char*> lines = {}, bool always = false) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        nlohmann::json picked = nlohmann::json::array();
        for (const std::string& n : nodes) picked.push_back({{"name", n}, {"level", 1}});
        build["traits"] = {{"tree", "Anger"}, {"nodes", picked}};
        if (always) build["config"]["flags"] = {"always berserk"};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const double hit = 240 * 1.0375;    // Test Strike's cast (attackBuild), 1.8 a second
    const double burstHit = hit * 1.7;  // 340% of the weapon against its 200%
    // The cycle: 100 Rage at 10 a cast (1.8 a second) is 5.56 s at 50 Rage (x1.11); Berserk lasts 100 / 15 = 6.67 s at
    // twice Max Rage (x1.44), and Burst follows every hit (1.8 a second, under its 0.3 s cooldown).
    {
        const SkillDpsResult r = rehan({"Anger"});
        const double buildUp = 100.0 / 18.0, lasts = 100.0 / 15.0, up = lasts / (lasts + buildUp);
        CHECK(r.rageBuildUp == Approx(buildUp));
        CHECK(r.berserkDuration == Approx(lasts));
        CHECK(r.berserkUptime == Approx(up));
        CHECK(r.burstsPerSecond == Approx(1.8));
        CHECK(r.burstDps == Approx(up * 1.8 * burstHit * 1.44));
        CHECK(r.dps == Approx((1.0 - up) * 1.8 * hit * 1.11 + up * 1.8 * (hit + burstHit) * 1.44));
        // Burst is shown as a skill of its own, so the Sheet has no split rows (owner, 2026-11-09).
        CHECK(std::ranges::none_of(r.sheet, [](const SheetStat& s) { return s.name == "Burst DPS" || s.name == "Skill DPS"; }));
        // Burst's own calculation, over the whole time, for the app's skill list (owner, 2026-11-09).
        REQUIRE(r.burst);
        CHECK(r.burst->dps == Approx(r.burstDps));
        CHECK(r.burst->castsPerSecond == Approx(up * 1.8));
        CHECK(r.burst->averageHit == Approx(burstHit * 1.44));
    }
    // Config "always berserk": Berserk alone. Righteous Fury: 40 a second against 4 x 1.8 for the Bursts, so it never ends.
    // Tunnel Vision: -80% on the main skill, +110% on Burst.
    const double berserk = 1.8 * (hit + burstHit) * 1.44;
    CHECK(rehan({"Anger"}, {}, true).dps == Approx(berserk));
    {
        const SkillDpsResult r = rehan({"Anger", "Righteous Fury", "Tunnel Vision"});
        CHECK(r.berserkUptime == Approx(1.0));
        CHECK(r.berserkDuration == Approx(0.0));
        CHECK(r.dps == Approx(1.8 * (hit * 0.2 + burstHit * 2.1) * 1.44));
    }
    // Frenzy Furious: 3 Rage for each Burst crit (7.5%), so Berserk drains 15 - 3 x 1.8 x 0.075 a second.
    CHECK(rehan({"Anger", "Frenzy Furious"}).berserkDuration == Approx(100.0 / (15.0 - 3.0 * 1.8 * 0.075)));
    // The cooldown: +100% Attack Speed gives 3.6 hits a second; Burst comes every 0.3 s at most, and Artificial Moon's +30% at
    // 200 Rage or Rampaging's 110% of the +100% shortens it.
    CHECK(rehan({"Anger"}, {"+100% Attack Speed"}, true).burstsPerSecond == Approx(1.0 / 0.3));
    CHECK(rehan({"Anger", "Moon"}, {"+100% Attack Speed"}, true).burstCooldown == Approx(0.3 / 1.3));
    CHECK(rehan({"Anger", "Rampaging"}, {"+100% Attack Speed"}, true).burstCooldown == Approx(0.3 / 2.1));
    CHECK(rehan({"Anger", "Rampaging"}, {"+100% Attack Speed"}, true).burstsPerSecond == Approx(3.6));
    // Burst's damage: x1.1 for each level past 20 (here +12, where other skills take x1.1 to 30 and x1.08 past it), 3.7% for
    // each character level (100), whole 2% steps of Skill Area (+75%: +37%).
    const double plain = rehan({"Anger"}, {}, true).burstDps;
    CHECK(rehan({"Anger"}, {"+12 Melee Skill Level"}, true).burstDps == Approx(plain * std::pow(1.1, 12)));
    CHECK(rehan({"Anger", "Levels"}, {}, true).burstDps == Approx(plain * 4.7));
    CHECK(rehan({"Anger", "Uncontrolled Anger"}, {"+75% Skill Area"}, true).burstDps == Approx(plain * 1.37));
    // The trigger (owner, 2026-11-09): the Attack you use with the most hits a second, the main skill or one ticked for Full
    // DPS. A Spell main skill triggers nothing, so a ticked Test Strike (1.8 hits a second) does.
    data.skills["Test Bolt"] = {{"name", "Test Bolt"}, {"tags", {"Spell", "Fire"}}, {"stats", {{"Cast Speed", "1"}}},
                                {"levels", {{{"level", 20}, {"text", {"Deals 10-10 Spell Fire Damage"}}}}}};
    auto spellMain = [&](bool ticked) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Strike"}, {"full_dps", ticked}}};
        build["traits"] = {{"tree", "Anger"}, {"nodes", {{{"name", "Anger"}, {"level", 1}}}}};
        build["config"]["flags"] = {"always berserk"};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    CHECK(spellMain(false).burstsPerSecond == Approx(0.0));
    CHECK(spellMain(true).burstsPerSecond == Approx(1.8));
    // Rage too comes from the Melee Attack that gains the most, here the ticked Test Strike: 10 x 1.8 a second.
    {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Strike"}, {"full_dps", true}}};
        build["traits"] = {{"tree", "Anger"}, {"nodes", {{{"name", "Anger"}, {"level", 1}}}}};
        CHECK(calculateMainSkillDps(loadBuild(data, build)).rageBuildUp == Approx(100.0 / 18.0));
    }
}

TEST_CASE("Vendetta's Sting: Leisurely Stroll, Endless Vendetta and the Phantom (owner, 2026-11-08)") {
    GameData data = attackData();
    data.skills["Vendetta"] = {{"name", "Vendetta"}, {"tags", {"Attack", "Melee", "Area"}}, {"stats", {{"Cast Speed", "1"}, {"Cooldown", "3 s"}}},
                               {"description", {{"Teleports to a random enemy within 9m, then triggers the Main Skill 1 time and +30% additional "
                                                 "Attack Damage for the triggered skill."}}},
                               {"levels", nlohmann::json::array()}};
    data.skills["Endless Vendetta"] = {{"name", "Endless Vendetta"}, {"tags", {"Attack", "Melee", "Area"}},
                                       {"stats", {{"Cast Speed", "1"}, {"Cooldown", "10 s"}}},
                                       {"description", {{"Repeatedly casts Vendetta, targeting a random enemy within a 12m radius each time. Starts "
                                                         "with -30% additional Attack Speed, +5% additional Attack Speed per repeat cast. Repeat "
                                                         "limit: 30 times."}}},
                                       {"levels", nlohmann::json::array()}};
    auto node = [](const char* name, std::vector<std::string> affix) {
        return nlohmann::json{{"name", name}, {"levels", {{{"level", 1}, {"affix", affix}, {"server_affix", nlohmann::json::array()}}}}};
    };
    data.traits.push_back(
        {{"slug", "Vendettas_Sting"},
         {"nodes",
          {node("Vendetta's Sting", {"Gains Incisive after casting Vendetta", "+5% additional Attack Damage for skills triggered by Vendetta"}),
           node("Leisurely Stroll", {"When having Hasten, Vendetta has no Cooldown and Vendetta gains +20% additional Attack Speed",
                                     "-80% additional damage for manually used Main Skills while Incisive is active"}),
           node("Swift Stalk", {"Skills triggered by Vendetta deal +90% additional damage to Elites while Endless Vendetta is active",
                                "+333% additional Incisive Duration. +99% Incisive Effect"})}}});
    auto erika = [&](std::vector<std::string> nodes, std::vector<const char*> lines = {}, bool hasten = false) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        nlohmann::json picked = nlohmann::json::array();
        for (const std::string& n : nodes) picked.push_back({{"name", n}, {"level", 1}});
        if (!nodes.empty()) build["traits"] = {{"tree", "Vendettas_Sting"}, {"nodes", picked}};
        if (hasten) build["config"]["flags"] = {"hasten"};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const double hit = erika({}).hitDps / 1.8;   // one cast
    const double trig = 1.2 * 1.3 * 1.05;       // Incisive, Vendetta's +30%, the trait's +5%
    // Leisurely Stroll without Hasten: the usual 3 s cooldown; your own casts deal -80% while Incisive is up (always).
    CHECK(erika({"Vendetta's Sting", "Leisurely Stroll"}).hitDps == Approx(hit * (1.2 * 0.2 * 1.8 * 2.0 / 3.0 + trig / 3.0)));
    // With Hasten (owner: only when something grants it; here the Config): no cooldown, Vendetta back to back at 1 a second
    // x Hasten's +8% x its own +20% (other additional Attack Speed counts too); no casts of your own.
    const SkillDpsResult stroll = erika({"Vendetta's Sting", "Leisurely Stroll"}, {}, true);
    CHECK(stroll.castsPerSecond == Approx(1.08 * 1.2));
    CHECK(stroll.hitDps == Approx(hit * trig * 1.08 * 1.2));
    CHECK(erika({"Vendetta's Sting", "Leisurely Stroll"}, {"+10% additional Attack Speed"}, true).castsPerSecond == Approx(1.08 * 1.2 * 1.1));
    // Swift Stalk: Endless Vendetta, 30 casts in all, cast k at 70% + 5% k of the speed, then its 10 s cooldown (owner: it
    // starts after the last cast). Its +90% on every triggered cast; Incisive (12.99 s, +99% effect) is always up.
    double burst = 0.0;
    for (int k = 0; k < 30; ++k) burst += 1.0 / (0.7 + 0.05 * k);
    const double cycle = burst + 10.0, incisive = 1.0 + 0.2 * 1.99;
    const SkillDpsResult endless = erika({"Vendetta's Sting", "Swift Stalk"});
    CHECK(endless.castsPerSecond == Approx(1.8 * 10.0 / cycle + 30.0 / cycle));
    CHECK(endless.hitDps == Approx(hit * incisive * (1.8 * 10.0 / cycle + 1.3 * 1.05 * 1.9 * 30.0 / cycle)));
    // Vengeful Night Wraith: a Phantom Vendetta for every 3, its triggered casts x 1.3 (owner).
    const SkillDpsResult wraith = erika({"Vendetta's Sting"}, {"For every 3 casts of Vendetta, generates 1 Phantom that casts Vendetta 1 "
                                                               "additional time on a random target within 9m",
                                                               "+30% additional Phantom Damage"});
    CHECK(wraith.hitDps == Approx(hit * (1.2 * 1.8 * 2.0 / 3.0 + trig / 3.0 * (1.0 + 1.3 / 3.0))));
}

TEST_CASE("Divineshot: Special Ammo and Magic Shot (owner, 2026-11-08)") {
    GameData data = attackData();
    auto support = [](const char* name, const char* line) {
        nlohmann::json levels = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) levels.push_back({{"level", i}, {"text", {line}}});
        return nlohmann::json{{"name", name}, {"tags", {"Support"}}, {"levels", levels}};
    };
    data.skills["Test Power"] = support("Test Power", "+50% additional damage for the supported skill");
    data.skills["Test Edge"] = support("Test Edge", "+20% additional damage for the supported skill");
    // Ranger of Glory on Test Arrows: 1.8 shots a second, 6 ammo, a 0.6 s reload (it runs dry: 16.7 frames < 18).
    const std::vector<std::string> ranger = {
        "Projectile Skills consume ammo", "+6 initial magazine capacity",
        "Click the Trait Skill to reload the magazine. Base reloading time is 0.6 s",
        "150% of the max bonus to Attack Speed or Cast Speed is also applied to Reload Speed",
        "Always auto-reloading ammo; Reloading can be interrupted."};
    auto fire = [&](const std::vector<std::string>& more, const nlohmann::json& ammo, bool linkPower = false,
                    const std::vector<std::string>& traits = {"Ranger of Glory", "Ammo Expert", "Well Prepared"}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Arrows";
        build["skills"]["active"][0]["name"] = "Test Arrows";
        build["skills"]["active"][0]["supports"] = nlohmann::json::array();
        if (linkPower) build["skills"]["active"][0]["supports"].push_back({{"name", "Test Power"}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const std::string& l : ranger) ring["lines"].push_back(l);
        for (const std::string& l : more) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        nlohmann::json nodes = nlohmann::json::array();
        for (const std::string& n : traits) nodes.push_back({{"name", n}, {"level", 1}});
        build["traits"] = {{"tree", "Ranger_of_Glory"}, {"nodes", nodes}, {"special_ammo", ammo}};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const double base = fire({}, nlohmann::json::array()).dps;   // magazine cycle only
    const double share = 6.0 / (6.0 + 1.8 * 0.6);
    const char* reload30 = "+30% chance to reload special ammo";
    const char* consumed = "+47% additional damage dealt by this Projectile Skill if a Special Ammo is consumed";
    // Normal shots: 30% of ammo special, carrying Test Power, with "if a Special Ammo is consumed".
    CHECK(fire({reload30, consumed}, {"Test Power"}).dps == Approx(base * (0.7 + 0.3 * 1.5 * 1.47)));
    // Two slots at equal chance.
    CHECK(fire({reload30}, {"Test Power", "Test Edge"}).dps == Approx(base * (0.7 + 0.15 * 1.5 + 0.15 * 1.2)));
    // A support already linked adds nothing.
    CHECK(fire({reload30}, {"Test Power"}, true).dps == Approx(fire({}, nlohmann::json::array(), true).dps));
    // No slots picked: no special ammo.
    CHECK(fire({reload30, consumed}, nlohmann::json::array()).dps == Approx(base));
    // Slot 3 emptied, or filled with Well Prepared unpicked: it stops reaching the build (owner, 2026-11-08).
    const double slotsOneTwo = fire({reload30}, {"Test Power", "Test Edge"}).dps;
    CHECK(fire({reload30}, nlohmann::json::array({"Test Power", "Test Edge", nullptr})).dps == Approx(slotsOneTwo));
    CHECK(fire({reload30}, nlohmann::json::array({nullptr, nullptr, "Test Power"}), false, {"Ranger of Glory", "Ammo Expert"}).dps ==
          Approx(base));
    CHECK(fire({reload30}, nlohmann::json::array({nullptr, nullptr, "Test Power"})).dps == Approx(base * (0.7 + 0.3 * 1.5)));
    // Ammo Expert unpicked: slots 1-2 give nothing.
    CHECK(fire({reload30}, {"Test Power", "Test Edge"}, false, {"Ranger of Glory", "Well Prepared"}).dps == Approx(base));
    // Crushing Gale: 15% of +40% Attack Speed adds 6% (the shots and reload speed up too; the ratio is the ammo's).
    CHECK(fire({reload30, "+40% Attack Speed", "15% of the increase/decrease on Attack and Cast Speed is also applied to reload chance of special ammo"},
               {"Test Power"})
              .dps == Approx(fire({"+40% Attack Speed"}, nlohmann::json::array()).dps * (0.64 + 0.36 * 1.5)));

    // Magic Shot: on a special ammo, 50% for 4 s, an 8 s interval; 3 ammo a shot, each special at 30%; no reloading.
    const char* magic = "50% chance to gain Magic Shot for 4 s when consuming a Special Ammo. Interval: 8 s.";
    auto binom = [](int n, int k, double p) {
        return std::exp(std::lgamma(n + 1.0) - std::lgamma(k + 1.0) - std::lgamma(n - k + 1.0)) * std::pow(p, k) * std::pow(1.0 - p, n - k);
    };
    const double full = base / share;   // firing all the time, no special ammo
    auto magicDps = [&](double normalFactor, double magicFactor, double lasts) {
        const double wait = 1.0 / (0.5 * 1.8 * share * 0.3);
        const double up = lasts / (std::max(lasts, 8.0) + wait);
        return (1.0 - up) * base * normalFactor + up * full * magicFactor;
    };
    const double oneSlot = binom(3, 0, 0.3) + (1.0 - binom(3, 0, 0.3)) * 1.5;
    CHECK(fire({reload30, magic}, {"Test Power"}).dps == Approx(magicDps(0.7 + 0.3 * 1.5, oneSlot, 4.0)));
    // Skill Duration and Magic Shot Duration add up: 4 x 1.4.
    CHECK(fire({reload30, magic, "+20% Skill Duration", "+20% Magic Shot Duration"}, {"Test Power"}).dps ==
          Approx(magicDps(0.7 + 0.3 * 1.5, oneSlot, 5.6)));
    // Never Stopping: +0.1 s for each special ammo consumed in it (1.8 x 3 x 0.3 a second).
    CHECK(fire({reload30, magic, "While Magic Shot is active, for every Special Ammo consumed, extends Magic Shot's Duration by 0.1 s"},
               {"Test Power"})
              .dps == Approx(magicDps(0.7 + 0.3 * 1.5, oneSlot, 4.0 / (1.0 - 0.1 * 1.8 * 3 * 0.3))));
    // Two slots: two special ammo in one shot carry both supports half the time at equal chance, always in order.
    auto twoSlots = [&](bool inOrder) {
        double f = binom(3, 0, 0.3);
        f += binom(3, 1, 0.3) * (0.5 * 1.5 + 0.5 * 1.2);
        f += binom(3, 2, 0.3) * (inOrder ? 1.8 : 0.5 * 1.8 + 0.25 * 1.5 + 0.25 * 1.2);
        f += binom(3, 3, 0.3) * (inOrder ? 1.8 : (1.0 - 2.0 * 0.125) * 1.8 + 0.125 * 1.5 + 0.125 * 1.2);
        return magicDps(0.7 + 0.15 * 1.5 + 0.15 * 1.2, f, 4.0);
    };
    CHECK(fire({reload30, magic}, {"Test Power", "Test Edge"}).dps == Approx(twoSlots(false)));
    CHECK(fire({reload30, magic, "Reload Special Ammo slots in order"}, {"Test Power", "Test Edge"}).dps == Approx(twoSlots(true)));
    // Landslide: the whole magazine (6) a shot, +5% for each special ammo consumed.
    double landslide = binom(6, 0, 0.3);
    for (int j = 1; j <= 6; ++j) landslide += binom(6, j, 0.3) * 1.5 * (1.0 + 0.05 * j);
    CHECK(fire({reload30, magic, "While Magic Shot is active, using or triggering Projectile Skills consume all ammo in the magazine",
                "+5% additional damage for every Special Ammo consumed"},
               {"Test Power"})
              .dps == Approx(magicDps(0.7 + 0.3 * 1.5 * 1.05, landslide, 4.0)));
}

TEST_CASE("Escapist: Blast Nova's bombs (owner, 2026-11-07)") {
    const std::initializer_list<const char*> nova = {
        "When using a Non-channeling or Non-Sentry Main Attack Projectile Skill, throw 2 bombs instead",
        "The bomb automatically detonates 1s after landing, firing Projectiles in all directions",
        "There can be up to 10 undetonated bombs at the same time. Exceeding the limit will detonate the bomb that landed first",
        "Base Bomb Throwing Speed is 1 time per second.",
        "100% of the bonus and additional bonus to Attack Speed is also applied to Bomb Throwing Speed"};
    auto bombs = [&](std::initializer_list<const char*> more, const nlohmann::json& vars = nlohmann::json::object(),
                     const std::string& skill = "Test Arrows", bool moving = false) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : nova) ring["lines"].push_back(l);
        for (const char* l : more) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (!vars.empty()) build["config"]["vars"] = vars;
        if (moving) build["config"]["flags_off"] = nlohmann::json::array({"standing still while attacking"});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // The skill alone attacks 1.8 times a second (the axe's 1.5 +20%); each bomb is one use of it.
    auto alone = [](const std::string& skill) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult arrows = alone("Test Arrows");
    const double perUse = arrows.hitDps / arrows.castsPerSecond;
    // Throws replace the attack rate: 1 a second x 2 bombs.
    const SkillDpsResult plain = bombs({});
    CHECK(plain.castsPerSecond == Approx(2.0));
    CHECK(plain.hitDps == Approx(perUse * 2.0));
    // All Attack Speed bonuses raise the throws (the hit is unchanged); Radiation Effect and Firepower Coverage multiply.
    CHECK(bombs({"+50% Attack Speed"}).castsPerSecond == Approx(3.0));
    CHECK(bombs({"+50% Attack Speed", "+20% additional Attack Speed"}).castsPerSecond == Approx(3.6));
    CHECK(bombs({"+40% additional Bomb Throwing Speed"}).castsPerSecond == Approx(2.8));
    // Firepower Coverage's penalty only while moving (Config "standing still while attacking").
    CHECK(bombs({"-27% additional Bomb Throwing Speed while moving"}).castsPerSecond == Approx(2.0));
    CHECK(bombs({"-27% additional Bomb Throwing Speed while moving"}, {}, "Test Arrows", true).castsPerSecond == Approx(2.0 * 0.73));
    // Blast Barrage: 40% of throws carry 2 more bombs.
    CHECK(bombs({"40% chance to +2 Bomb Quantity when throwing Bombs"}).castsPerSecond == Approx(2.8));
    // Bomb Damage lines: each its own multiplier.
    CHECK(bombs({"+20% additional Bomb Damage"}).hitDps == Approx(plain.hitDps * 1.2));
    CHECK(bombs({"+20% additional Bomb Damage", "+55% additional damage to enemies within 10 m around a bomb when it detonates"}).hitDps ==
          Approx(plain.hitDps * 1.2 * 1.55));
    // Dangerous Runaway: 2 bombs a second, 8 in the last 4 s: +24%; 12 at 3 a second, capped at +27%.
    const char* runaway = "+3% additional Bomb Damage for each bomb recently thrown, up to 27%";
    CHECK(bombs({runaway}).hitDps == Approx(plain.hitDps * 1.24));
    CHECK(bombs({runaway, "+50% Attack Speed"}).hitDps == Approx(bombs({"+50% Attack Speed"}).hitDps * 1.27));
    // Phantom Delivery: +6% for each bomb on the ground when they go off, the 10-bomb limit by default (+60%), or Config.
    const char* phantom = "+6% additional damage for every bomb on the battlefield when the bombs detonate, up to +60% additional damage.";
    CHECK(bombs({phantom}).hitDps == Approx(plain.hitDps * 1.6));
    CHECK(bombs({phantom}, {{"bombs before detonating", 5}}).hitDps == Approx(plain.hitDps * 1.3));
    // Artificial Moon: the dummy is always near a bomb, so Paralyzed (+15% damage taken).
    CHECK(bombs({"Continuously inflicts enemies within 10 m of the bomb with Paralysis and Slow"}).hitDps == Approx(plain.hitDps * 1.15));
    // A bomb fires its projectiles in all directions: the user sets how many reach the dummy (owner), 1 by default;
    // Radiation Effect fires them all at it (later ones at 36%). The Shotgun Effect caps it.
    CHECK(bombs({"+2 Projectile Quantity", "Has Shotgun Effect"}).hitDps == Approx(plain.hitDps));
    CHECK(bombs({"+2 Projectile Quantity", "Has Shotgun Effect"}, {{"bomb projectiles hitting the dummy", 2}}).hitDps ==
          Approx(plain.hitDps * 1.36));
    CHECK(bombs({"+2 Projectile Quantity", "Has Shotgun Effect"}, {{"bomb projectiles hitting the dummy", 9}}).hitDps ==
          Approx(plain.hitDps * 1.72));
    CHECK(bombs({"+2 Projectile Quantity", "Has Shotgun Effect", "The projectiles of bombs upon detonation will not be fired in all directions."},
                {{"bomb projectiles hitting the dummy", 1}}).hitDps == Approx(plain.hitDps));
    CHECK(bombs({"+2 Projectile Quantity", "Has Shotgun Effect",
                 "The projectiles of bombs upon detonation will not be fired in all directions."}).hitDps == Approx(plain.hitDps * 1.72));
    // Without a Shotgun Effect one projectile a bomb hits, aimed or not.
    CHECK(bombs({"+2 Projectile Quantity", "The projectiles of bombs upon detonation will not be fired in all directions."}).hitDps ==
          Approx(plain.hitDps));
    // Multistrike repeats the throw (owner), and the repeat's bombs take the damage increment (owner's dummy test):
    // 100% chance throws twice per chain, the second at +20%, so 2.2 uses' damage for 2 throws.
    const SkillDpsResult twice = bombs({"+100% Multistrike Chance", "Multistrikes deal 20% increasing damage"});
    CHECK(twice.multistrikeAttacks == 2.0);
    CHECK(twice.hitDps == Approx(twice.castsPerSecond * perUse * 1.1));
    CHECK(twice.castsPerSecond > 2.0 * 2.0 / 2.0);
    CHECK(twice.castsPerSecond < 2.0 * 2.0);
    // Bing's Big Bang Pack: each bomb rolls once at 35% of its crit chance for 3 Spare Bombs at -60% (owner). With
    // guaranteed crits, 1.05 Spare Bombs a bomb, each 0.4 of a use: 2 x 1.42 uses' worth a second.
    const char* pack = "[Bing's Big Bang Pack] When bombs deal damage, they can generate 3 additional Spare Bomb(s), with a chance equal "
                       "to 35% of the bomb's Critical Strike Chance. -60% additional Spare Bomb Damage";
    const char* crits = "This skill is guaranteed to land Critical Strikes";
    const SkillDpsResult critting = bombs({crits});
    CHECK(bombs({crits, pack}).castsPerSecond == Approx(2.0 * 1.42));
    CHECK(bombs({crits, pack}).hitDps == Approx(critting.hitDps * 1.42));
    // They count as bombs thrown for Dangerous Runaway: 2 x 2.05 x 4 = 16.4 bombs, capped at +27% (8 without: +24%).
    CHECK(bombs({crits, pack, runaway}).hitDps == Approx(critting.hitDps * 1.42 * 1.27));
    // No crits, no Spare Bombs.
    CHECK(bombs({pack, "Cannot inflict Critical Strike"}).castsPerSecond == Approx(2.0));
    // A melee attack throws no bombs: the bomb lines do nothing.
    const SkillDpsResult strike = alone("Test Strike");
    CHECK(bombs({"+20% additional Bomb Damage", "Continuously inflicts enemies within 10 m of the bomb with Paralysis and Slow"}, {}, "Test Strike")
              .hitDps == Approx(strike.hitDps));
}

TEST_CASE("Spell Burst: full recharge in 2 s, fires on the next cast, casts Max Spell Burst times") {
    auto burst = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = burst({});
    CHECK(plain.spellBurstsPerSecond == 0.0);

    // 2 casts/s, 2 s recharge: every 4th cast bursts 3 times -> 1.5 normal + 1.5 burst casts/s.
    const SkillDpsResult three = burst({"+3 Max Spell Burst"});
    CHECK(three.spellBurstsPerSecond == Approx(0.5));
    CHECK(three.hitDps == Approx(plain.hitDps * 1.5));

    // Recharge 1 s: every 2nd cast bursts.
    CHECK(burst({"+3 Max Spell Burst", "+100% Spell Burst Charge Speed"}).hitDps == Approx(plain.hitDps * 2.0));
    // Recharge 1.33 s is not a whole number of casts: the burst waits for the 3rd cast.
    CHECK(burst({"+3 Max Spell Burst", "+50% Spell Burst Charge Speed"}).spellBurstsPerSecond == Approx(2.0 / 3.0));
    // Casting slower than the recharge bursts on every cast.
    CHECK(burst({"+3 Max Spell Burst", "-75% Cast Speed"}).hitDps == Approx(plain.hitDps * 0.25 * 3));

    // Burst-only hit damage scales the burst casts alone: 1.5 + 1.5 x 1.5 = 3.75 of 2 casts.
    CHECK(burst({"+3 Max Spell Burst", "+50% additional Hit Damage for skills cast by Spell Burst"}).hitDps ==
          Approx(plain.hitDps * 3.75 / 2));

    // Burst casts roll ailments too: 3 casts/s x 1.5 s Wilt = 4.5 stacks.
    CHECK(ailmentDps(burst({"+3 Max Spell Burst", "Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"}), "wilt") ==
          Approx(20 * 4.5 * 0.7));

    // Owner, 2026-10-30. Lucky for casts by Spell Burst once a burst consumes at least 4 charges (the game's Chinese
    // text): with 0-300 added, a roll averages 250, Lucky 300. At +4: 1.5 normal + 2 burst casts a second.
    const char* lucky = "Damage becomes Lucky and at least 4 stack(s) of Spell Burst Charge is consumed when Spell Burst is activated";
    const double four = burst({"+4 Max Spell Burst", "Adds 0 - 300 Cold Damage"}).hitDps;
    CHECK(burst({"+4 Max Spell Burst", "Adds 0 - 300 Cold Damage", lucky}).hitDps == Approx(four * (1.5 + 2 * 1.2) / 3.5));
    CHECK(burst({"+3 Max Spell Burst", "Adds 0 - 300 Cold Damage", lucky}).hitDps ==
          Approx(burst({"+3 Max Spell Burst", "Adds 0 - 300 Cold Damage"}).hitDps));
    // Charge on each cast adds to the recharge: 3 / (3 / 2 s + 0.5 x 2 casts/s) = 1.2 s, so every 3rd cast bursts.
    CHECK(burst({"+3 Max Spell Burst", "+50% chance to immediately gain 1 stack(s) of Spell Burst Charge when using a skill. Interval: 0.03s"})
              .spellBurstsPerSecond == Approx(2.0 / 3.0));
    // Halves the upper limit (ASSUMED: rounding down): 5 -> 2 casts a burst.
    CHECK(burst({"+5 Max Spell Burst", "Halves Spell Burst Upper Limit"}).hitDps == Approx(plain.hitDps * 2.5 / 2));
    // One crit stack per charge consumed, for 10 s, up to 10: 0.5 bursts/s x 3 charges x 10 s = 15 -> 10 (+400%);
    // 1 charge a burst: 5 stacks (+200%). Spells start at 5%.
    const char* crit = "When activating Spell Burst, +40% Spell Critical Strike Rating for every 1 Spell Burst Charge stack "
                       "consumed. Lasts 10s. Stacks up to 10 times";
    CHECK(burst({"+3 Max Spell Burst", crit}).critChance == Approx(0.05 * 5));
    CHECK(burst({"+1 Max Spell Burst", crit}).critChance == Approx(0.05 * 3));
    // "For every stack of Max Spell Burst" and "For every +40% Spell Burst Charge Speed" in front of the bonus.
    CHECK(burst({"+3 Max Spell Burst", "For every stack of Max Spell Burst, +4% additional Spell Damage, up to +16% additional Spell Damage"})
              .hitDps == Approx(three.hitDps * 1.12));

    // tlidb's Chinese manual: skills with a cooldown, triggered skills and Combo skills cannot activate Spell Burst,
    // unless a line lets them.
    auto blocked = [](std::initializer_list<const char*> lines, void (*change)(BuildState&)) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        BuildState st = loadBuild(attackData(), build);
        change(st);
        return calculateMainSkillDps(st);
    };
    for (auto change : {+[](BuildState& st) { st.main.tags |= bit(SkillTag::Combo); },
                        +[](BuildState& st) { st.main.autoCast = true; },
                        +[](BuildState& st) { st.main.cardCooldown = 4.0; }}) {
        CHECK(blocked({"+3 Max Spell Burst"}, change).spellBurstsPerSecond == 0.0);
        CHECK(blocked({"+3 Max Spell Burst", "The supported skill can activate Spell Burst"}, change).spellBurstsPerSecond > 0.0);
    }
    // Triggered by Activation Medium: Burst Activation, it still bursts; Activation Medium: Spell Burst only triggers
    // the skill when Spell Burst activates (owner).
    // Burst Activation casts only when Spell Burst is full, and every cast bursts: 3 casts per 2 s recharge = 1.5 burst
    // casts a second against 2 hand casts; Cast Speed does not count, Spell Burst Charge Speed does.
    auto medium = +[](BuildState& st) { st.main.autoCast = st.main.triggerCanBurst = true; };
    const SkillDpsResult triggered = blocked({"+3 Max Spell Burst"}, medium);
    CHECK(triggered.spellBurstsPerSecond == Approx(0.5));
    CHECK(triggered.castsPerSecond == Approx(0.5));
    CHECK(triggered.hitDps == Approx(plain.hitDps * 0.75));
    CHECK(blocked({"+3 Max Spell Burst", "+100% Cast Speed"}, medium).hitDps == Approx(triggered.hitDps));
    CHECK(blocked({"+3 Max Spell Burst", "+100% Spell Burst Charge Speed"}, medium).hitDps == Approx(triggered.hitDps * 2));
    CHECK(blocked({"+3 Max Spell Burst", "+50% additional Hit Damage for skills cast by Spell Burst"}, medium).hitDps ==
          Approx(triggered.hitDps * 1.5));
    // Charge on cast, once per trigger (ASSUMED): 3 x t = 3 / 2 s + 0.5 x t -> t = 0.6 triggers a second.
    CHECK(blocked({"+3 Max Spell Burst", "+50% chance to immediately gain 1 stack(s) of Spell Burst Charge when using a skill. Interval: 0.03s"},
                  medium).spellBurstsPerSecond == Approx(0.6));
    for (const char* mediumName : {"Activation Medium: Burst Activation", "Activation Medium: Spell Burst"}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["active"][0]["supports"] = {{{"name", mediumName}}};
        const BuildState st = loadBuild(attackData(), build);
        CHECK(st.main.autoCast);
        CHECK(st.main.triggerCanBurst == (std::string_view(mediumName) == "Activation Medium: Burst Activation"));
    }
}

TEST_CASE("Sentries: every one up, each casting at Cast Frequency, at most 4") {
    // Frost Core (tlidb): one hit every 1 s, base 1 Sentry. Cast Speed only places it.
    auto core = [](std::initializer_list<const char*> lines, nlohmann::json supports = nlohmann::json::array()) {
        nlohmann::json build = nlohmann::json::object();
        build["skills"]["main"] = "Frost Core";
        nlohmann::json skill = nlohmann::json::object();
        skill["name"] = "Frost Core";
        skill["supports"] = supports;
        build["skills"]["active"] = nlohmann::json::array({skill});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"] = nlohmann::json::array({ring});
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    const SkillDpsResult one = core({});
    CHECK(one.castsPerSecond == Approx(1.0));
    CHECK(core({"Max Sentry Quantity +1"}).castsPerSecond == Approx(2.0));
    CHECK(core({"Max Sentry Quantity +1"}).hitDps == Approx(one.hitDps * 2.0));
    CHECK(core({"Max Sentry Quantity +5"}).castsPerSecond == Approx(4.0));   // the map's cap
    CHECK(core({"+50% Sentry Skill cast frequency"}).castsPerSecond == Approx(1.5));
    CHECK(core({"+50% additional Sentry Skill Cast Frequency"}).castsPerSecond == Approx(1.5));
    CHECK(core({"+100% Cast Speed"}).castsPerSecond == Approx(1.0));
    // Co-resonance: all of the increased Cast Speed and half of the additional.
    const char* coResonance = "Cast Speed bonus and 50% of additional bonus are also applied to Spell Sentries' Cast Frequency";
    CHECK(core({"+100% Cast Speed", coResonance}).castsPerSecond == Approx(2.0));
    CHECK(core({"+100% additional Cast Speed", coResonance}).castsPerSecond == Approx(1.5));
    // Multifaceted Guard: +1 Sentry up at once (the Chinese: 数量上限) and +20% additional damage.
    const SkillDpsResult guard = core({}, nlohmann::json::array({nlohmann::json{{"name", "Multifaceted Guard"}}}));
    CHECK(guard.castsPerSecond == Approx(2.0));
    CHECK(guard.hitDps == Approx(one.hitDps * 2.0 * 1.2));
    // Sentry Modification: one more placed per cast does nothing once they are all up; +25% additional Cast Frequency.
    CHECK(core({}, nlohmann::json::array({nlohmann::json{{"name", "Sentry Modification"}}})).castsPerSecond == Approx(1.25));
    // "If Sentry Skill has been cast recently" is on by default, "not used in the last 1 s" off (Config, owner).
    CHECK(core({"+30% additional Sentry Damage if Sentry Skill has been cast recently"}).hitDps == Approx(one.hitDps * 1.3));
    CHECK(core({"+10% additional Sentry Damage if Sentry Skill is not used in the last 1 s"}).hitDps == Approx(one.hitDps));
    {
        nlohmann::json build = nlohmann::json::object();
        build["skills"]["main"] = "Frost Core";
        nlohmann::json skill = nlohmann::json::object();
        skill["name"] = "Frost Core";
        build["skills"]["active"] = nlohmann::json::array({skill});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"},
                               {"lines", {"+30% additional Sentry Damage if Sentry Skill has been cast recently",
                                          "+10% additional Sentry Damage if Sentry Skill is not used in the last 1 s"}}};
        build["items"] = nlohmann::json::array({ring});
        CHECK(calculateMainSkillDps(loadBuild(gameData(), build)).hitDps == Approx(one.hitDps * 1.3));
        build["config"]["flags_off"] = nlohmann::json::array({"sentry skill cast recently"});
        CHECK(calculateMainSkillDps(loadBuild(gameData(), build)).hitDps == Approx(one.hitDps * 1.1));
    }
    // No Spell Burst unless "Sentries can activate Spell Burst".
    CHECK(core({"+3 Max Spell Burst"}).spellBurstsPerSecond == 0.0);
    CHECK(core({"+3 Max Spell Burst", "Sentries can activate Spell Burst"}).spellBurstsPerSecond > 0.0);

    // Attack Sentries (Ghost Blade Einherjar): the weapon's attack speed (1.5 x 1.2 gear = 1.8) is the base, Attack
    // Speed does not count, Cast Frequency does. Its card lets it Multistrike (+100% chance: 2 attacks per chain).
    auto blade = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Ghost Blade Einherjar";
        build["skills"]["active"][0]["name"] = "Ghost Blade Einherjar";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    const SkillDpsResult ghost = blade({});
    CHECK(ghost.multistrikeAttacks == Approx(2.0));
    // A chain's damage: the blade (93%) on each attack, with its multiplier, and the Explosion (185%) once, on the last
    // attack (owner, 2026-10-30: the max Multistrike Count is wherever the chain ends).
    auto chain = [](double all, double last) { return 93.0 * all + 185.0 * last; };
    CHECK(blade({"+100% Attack Speed"}).hitDps == Approx(ghost.hitDps));
    // 1.8 a second, 2 attacks a chain, the follow-up at +20% speed: 3.6 / (1 + 1 / 1.2); with +50% Cast Frequency
    // 2.7, the follow-up at 1.7 / 1.5 of it: 5.4 / (1 + 1.5 / 1.7).
    CHECK(ghost.castsPerSecond == Approx(3.6 / (1.0 + 1.0 / 1.2)));
    CHECK(blade({"+50% Sentry Skill cast frequency"}).castsPerSecond == Approx(5.4 / (1.0 + 1.5 / 1.7)));
    // Its card: "Multistrikes deal 15% increasing damage for every 1 Sentry(ies) deployed": a chain deals 1 + 1.15 with
    // one Sentry, 1 + 1.30 with two.
    CHECK(blade({"Max Sentry Quantity +1"}).hitDps == Approx(ghost.hitDps * 2.0 * chain(2.30, 1.30) / chain(2.15, 1.15)));
    // "Can only attack again 1 s after launching a Multistrike": a chain sped up to 0.88 s (follow-up at +70%) still
    // waits 1 s, so 2 attacks a second.
    CHECK(blade({"+50% Attack Speed when performing Multistrikes"}).castsPerSecond == Approx(2.0));
    // "+60% additional damage for deployed Sentries when they Multistrike": the extra attack only (tlidb manual).
    CHECK(blade({"+60% additional damage for deployed Sentries when they Multistrike"}).hitDps ==
          Approx(ghost.hitDps * chain(1.0 + 1.15 * 1.6, 1.15 * 1.6) / chain(2.15, 1.15)));
    // The Explosion's share: 185 x 1.15 of the chain.
    const auto explosion = std::find_if(ghost.components.begin(), ghost.components.end(),
                                        [](const auto& c) { return c.name == "explosion"; });
    REQUIRE(explosion != ghost.components.end());
    CHECK(explosion->dps == Approx(ghost.hitDps * 185.0 * 1.15 / chain(2.15, 1.15)));
}

TEST_CASE("Sentry supports: Lone Vanguard, Ghost Blade's Heroes, Arrow Einherjar's Advancement and Arrowstorm") {
    auto with = [](const char* skillName, bool attack, std::initializer_list<const char*> lines) {
        nlohmann::json build = attack ? attackBuild(false, false) : nlohmann::json::object();
        build["skills"]["main"] = skillName;
        nlohmann::json skill = nlohmann::json::object();
        skill["name"] = skillName;
        build["skills"]["active"] = nlohmann::json::array({skill});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        if (!build.contains("items")) build["items"] = nlohmann::json::array();
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    // Harmonious Field (owner, 2026-10-30): channelled to max (5 stacks) and recast before its 9 s end: Euphoria's +12%
    // additional Sentry damage, x(1 + 5 x 33%) Empower Effect, up all the time; Haze's +30% Empower Skill Effect on top.
    auto field = [](const char* mainSkill, std::initializer_list<const char*> lines) {
        nlohmann::json build = nlohmann::json::object();
        build["skills"]["main"] = mainSkill;
        build["skills"]["active"] = nlohmann::json::array({nlohmann::json{{"name", mainSkill}}, nlohmann::json{{"name", "Harmonious Field"}}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"] = nlohmann::json::array({ring});
        return calculateMainSkillDps(loadBuild(gameData(), build)).hitDps;
    };
    const double frost = with("Frost Core", false, {}).hitDps;
    CHECK(field("Frost Core", {}) == Approx(frost * (1.0 + 0.12 * 2.65)));
    CHECK(field("Frost Core", {"+30% Empower Skill Effect for Harmonious Field"}) == Approx(frost * (1.0 + 0.12 * 1.3 * 2.65)));
    CHECK(field("Frost Core", {"+1 Max Channeled Stacks"}) == Approx(frost * (1.0 + 0.12 * 2.98)));
    // Only Sentries take it.
    CHECK(field("Split Firebolt", {}) == Approx(with("Split Firebolt", false, {}).hitDps));

    // Lone Vanguard: one Sentry whatever the Max Sentry Quantity; +75% additional hit damage for each Max Sentry Quantity
    // (the card's 1 and the bonuses), and its distance bonus in full (ASSUMED: the Sentry is placed at the dummy).
    constexpr const char* kOnlyOne = "The supported skill can only deploy 1 Sentry(ies)";
    constexpr const char* kPerQuantity = "For every +1 Max Sentry Quantity, +75% additional Hit Damage for the supported "
                                         "skill (Sentry Skills have +1 Max Sentry Quantity by default)";
    const SkillDpsResult core = with("Frost Core", false, {});
    CHECK(with("Frost Core", false, {"Max Sentry Quantity +2", kOnlyOne}).castsPerSecond == Approx(1.0));
    CHECK(with("Frost Core", false, {kPerQuantity}).hitDps == Approx(core.hitDps * 1.75));
    CHECK(with("Frost Core", false, {"Max Sentry Quantity +2", kOnlyOne, kPerQuantity}).hitDps == Approx(core.hitDps * 3.25));
    CHECK(with("Frost Core", false, {"Damage dealt by Sentries deployed by the supported skill is additionally increased "
                                     "based on the distance between them and the enemy, up to +38% additional damage to "
                                     "enemies in proximity"})
              .hitDps == Approx(core.hitDps * 1.38));

    // Ghost Blade Einherjar's Heroes: the card's 15% increment per Sentry, x1.12 per Sentry: one chain 1 + 1.168.
    const SkillDpsResult ghost = with("Ghost Blade Einherjar", true, {});
    CHECK(with("Ghost Blade Einherjar", true,
               {"+12% additional Multistrike Damage Increment for every 1 Sentry(ies) deployed by the supported skill"})
              .hitDps == Approx(ghost.hitDps * (93.0 * 2.168 + 185.0 * 1.168) / (93.0 * 2.15 + 185.0 * 1.15)));
    // With Erika's Stalker at 6 stacks (+78% on Multistrike attacks) and Cat's Punches' +2 initial count, the card's 2
    // attacks are both at the max count (1): both deal x1.15 x 1.78 and both explode (owner, 2026-10-30, ASSUMED until
    // tested), where without the initial count only the second does.
    constexpr const char* kStalker = "Gains 1 stack of Stalker for every 1 m of movement";
    constexpr const char* kVision = "At Max Multistrike Count, +1 to Max Stalker Stacks, up to +3 , until Stalker ends";
    const double stalkerOnly = with("Ghost Blade Einherjar", true, {kStalker, kVision}).hitDps;
    const double atMax = 1.15 * 1.78;
    CHECK(with("Ghost Blade Einherjar", true,
               {kStalker, kVision, "+1 to the initial Multistrike Count for every 3 stack(s) of Stalker"})
              .hitDps == Approx(stalkerOnly * (93.0 + 185.0) * 2.0 * atMax / (93.0 * (1.0 + atMax) + 185.0 * atMax)));
    // Unbroken: no Explosion (and no wait after a chain, which this one does not reach: 1.02 s a chain).
    const double ghostChain = 93.0 * 2.15 + 185.0 * 1.15;
    CHECK(with("Ghost Blade Einherjar", true,
               {"Sentries deployed by the supported skill no longer stop after performing a Multistrike and no longer "
                "cause explosions"})
              .hitDps == Approx(ghost.hitDps * 93.0 * 2.15 / ghostChain));
    // Prestige: +0.3% additional Explosion damage per 1% of the Sentry's chance (the card's 100%): x1.3.
    CHECK(with("Ghost Blade Einherjar", true,
               {"0.3% additional Detonation Hit Damage for every 1% Multistrike chance of the Sentry deployed by the "
                "supported skill. Stacks up to 200 time(s)"})
              .hitDps == Approx(ghost.hitDps * (93.0 * 2.15 + 185.0 * 1.15 * 1.3) / ghostChain));
    // Its card converts the Physical Damage to Erosion: Erosion bonuses count.
    CHECK(with("Ghost Blade Einherjar", true, {"+50% Erosion Damage"}).hitDps == Approx(ghost.hitDps * 1.5));

    // Arrow Einherjar: its buff (+8% additional Sentry Damage, multiplying, per stack) at max, 5 stacks, 10 with
    // Advancement; Arrowstorm's +1 Base Projectile Quantity counts though Projectile Quantity bonuses do not: 4 arrows
    // instead of 3 at the card's 70% Shotgun falloff, 1 + 3 x 0.3 hits instead of 1 + 2 x 0.3.
    const SkillDpsResult arrow = with("Arrow Einherjar", true, {});
    CHECK(with("Arrow Einherjar", true, {"+5 buff stack upper limit for Sentries deployed by the supported skill"}).hitDps ==
          Approx(arrow.hitDps * std::pow(1.08, 5)));
    CHECK(with("Arrow Einherjar", true, {"+1 Projectile Quantity"}).hitDps == Approx(arrow.hitDps));
    CHECK(with("Arrow Einherjar", true,
               {"+1 Base Projectile Quantity when the Sentries deployed by the supported skill reach max buffs"})
              .hitDps == Approx(arrow.hitDps * 1.9 / 1.6));
}

TEST_CASE("Forking Thunder: forked projectiles miss the dummy but feed the lines that count them") {
    auto thunder = [](std::initializer_list<const char*> lines, nlohmann::json traits = nullptr) {
        nlohmann::json build = nlohmann::json::object();
        build["skills"]["main"] = "Forking Thunder";
        nlohmann::json skill = nlohmann::json::object();
        skill["name"] = "Forking Thunder";
        build["skills"]["active"] = nlohmann::json::array({skill});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"] = nlohmann::json::array({ring});
        if (!traits.is_null()) build["traits"] = traits;
        return loadBuild(gameData(), build);
    };
    const SkillDpsResult plain = calculateMainSkillDps(thunder({}));
    // The spear hits with both forks left (owner): Disintegration's bonus twice.
    CHECK(calculateMainSkillDps(thunder({"+20% additional Hit Damage for each remaining fork"})).hitDps ==
          Approx(plain.hitDps * 1.4));
    // 2 + 4 forked projectiles a cast (the spear not counted, owner), 1.25 casts a second, 4 s: 30 -> +90%.
    const char* generated = "+3% additional Projectile Damage for each Projectile generated by this skill recently, up to +120%";
    CHECK(calculateMainSkillDps(thunder({generated})).hitDps == Approx(plain.hitDps * 1.9));
    // +1 Projectile Quantity: 3 + 9 a cast, 60 -> capped at +120%. The spear itself stays one.
    const SkillDpsResult more = calculateMainSkillDps(thunder({generated, "+1 Projectile Quantity"}));
    CHECK(more.hitDps == Approx(plain.hitDps * 2.2));
    CHECK(more.hitsPerCast == Approx(plain.hitsPerCast));
    // Alternate Spacetime Youga's entry, two sentences run together in tlidb's data, reads as two lines.
    const BuildState youga = thunder({}, {{"tree", "The_Ultimate_One"}});
    int selvesLines = 0;
    for (const LineReport& l : youga.lines)
        if (l.source == "Alternate Spacetime Youga") {
            ++selvesLines;
            CHECK(l.ok);
        }
    CHECK(selvesLines == 2);
    // Its "+50% additional Projectile Speed" is an additional bonus that Selves effect does not scale.
    bool speed = false;
    for (const Mod& m : youga.mods.mods())
        if (m.source == "Alternate Spacetime Youga" && m.stat == "ProjectileSpeed") {
            speed = true;
            CHECK(m.type == ModType::Additional);
            CHECK(m.value == Approx(50));
            CHECK(m.effectStat.empty());
        }
    CHECK(speed);
}

TEST_CASE("Ill Omen: True Damage from the Damage Over Time an Ominous-cursed Elite takes") {
    auto omen = [](std::initializer_list<const char*> lines, bool elite = true) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"},
                               {"lines", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["flags"] = elite ? nlohmann::json::array({"ill omen"})
                                         : nlohmann::json::array({"ill omen", "not fighting an elite"});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = omen({});
    CHECK(plain.illOmenDps == 0.0);
    const double wilt = ailmentDps(plain, "wilt");
    REQUIRE(wilt > 0.0);
    const char* cursed = "Cursed enemies can gain Ill Omen";
    // A stack per 5% of Max Life in DoT, 20% of Max Life at 10 stacks: 0.4 x the DoT.
    const SkillDpsResult one = omen({cursed});
    CHECK(one.illOmenDps == Approx(wilt * 0.4));
    CHECK(one.dps == Approx(plain.dps + wilt * 0.4));
    // Cumulative Efficiency scales the damage counted (ASSUMED).
    CHECK(omen({cursed, "+50% Ill Omen Cumulative Efficiency"}).illOmenDps == Approx(wilt * 0.6));
    // At least 4 stacks: 6 stacks a round.
    CHECK(omen({cursed, "Elite enemies within 15m have at least 4 stack(s) of Ill Omen"}).illOmenDps == Approx(wilt * 20.0 / 30.0));
    // Reap Purification: 2.5% of Max Life per stack, with its -50% efficiency.
    CHECK(omen({cursed, "-50% Ill Omen Cumulative Efficiency",
                "Ill Omen Effect is converted to: Enemies take True Damage equal to 2.5% of Max Life when gaining 1 stack of Ill Omen"})
              .illOmenDps == Approx(wilt * 0.25));
    // Efficiency stops at 100% (the game's Help).
    CHECK(omen({cursed, "+150% Ill Omen Cumulative Efficiency"}).illOmenDps == Approx(wilt * 0.8));
    // Its extra damage taken is per stack: 0-9 stacks a round, 4.5 on average -> +9% (ASSUMED: they add up). It raises
    // the DoT, and Ill Omen with it. With at least 4 stacks: 4-9, 6.5 on average.
    const SkillDpsResult taken = omen({cursed, "Ill Omen gains an additional effect: +2% additional damage taken"});
    CHECK(ailmentDps(taken, "wilt") == Approx(wilt * 1.09));
    CHECK(taken.illOmenDps == Approx(wilt * 1.09 * 0.4));
    CHECK(ailmentDps(omen({cursed, "Ill Omen gains an additional effect: +2% additional damage taken",
                           "Elite enemies within 15m have at least 4 stack(s) of Ill Omen"}), "wilt") == Approx(wilt * 1.13));
    CHECK(omen({"Ill Omen gains an additional effect: +2% additional damage taken"}).dps == Approx(plain.dps));
    // Black Hole's Endless Malice: the stack after 8 comes free, so 9 DoT stacks a round (20 / 45); with at least 4,
    // 5 (20 / 25). Stacks held: 0-7 and 9, 37 / 9 on average.
    const char* blackHole = "Within Black Hole, inflicts 1 stack of Ill Omen when an enemy has 8 stacks of Ill Omen";
    CHECK(omen({cursed, blackHole}).illOmenDps == Approx(wilt * 20.0 / 45.0));
    CHECK(omen({cursed, blackHole, "Elite enemies within 15m have at least 4 stack(s) of Ill Omen"}).illOmenDps ==
          Approx(wilt * 20.0 / 25.0));
    CHECK(ailmentDps(omen({cursed, blackHole, "Ill Omen gains an additional effect: +9% additional damage taken"}), "wilt") ==
          Approx(wilt * (1.0 + 0.09 * 37.0 / 9.0)).epsilon(1e-4));
    // Reaping counts too (tlidb's hover).
    const SkillDpsResult reap = omen({cursed, "Reaps 0.5 s of Damage Over Time when dealing Damage Over Time. The effect "
                                              "has a 2 s Recovery Time against the same target"});
    REQUIRE(reap.reapingDps > 0.0);
    CHECK(reap.illOmenDps == Approx((wilt + reap.reapingDps) * 0.4));
    // Dual Kismet: Banshee's buff after a trigger needs the enemy's Max Life: unsupported with a reason (owner).
    {
        const ParseResult banshee = parseModLine("+15% additional Reaping Duration after triggering Ill Omen, Lasts 2s");
        CHECK_FALSE(banshee.ok);
        CHECK(banshee.error.find("Max Life") != std::string::npos);
    }
    // Non-Elites are eliminated at max stacks: nothing for a sustained DPS.
    CHECK(omen({cursed}, false).illOmenDps == 0.0);
    // The damage cap leaves Ill Omen's True Damage alone (owner): 30T with 10T of it Ill Omen -> 15T + 10T.
    {
        SkillDpsResult big;
        big.dps = 30e12;
        big.illOmenDps = 10e12;
        Config cfg;
        cfg.flags["damage cap"] = true;
        CHECK(withDamageCap(big, cfg).dps == Approx(15e12));   // not counted: the 30T has no Ill Omen in it
        cfg.flags["ill omen"] = true;
        CHECK(withDamageCap(big, cfg).dps == Approx(25e12));
        CHECK(withDamageCap(big, cfg).uncappedDps == Approx(30e12));
    }
    // Not counted by default: the dummy's life is infinite, so it never gains a stack (owner).
    {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", cursed,
                                             "Ill Omen gains an additional effect: +2% additional damage taken"}}});
        const SkillDpsResult dummy = calculateMainSkillDps(loadBuild(attackData(), build));
        const double dummyWilt = ailmentDps(dummy, "wilt");
        // Shown as a prediction, left out of the DPS, and no stacks for the per-stack damage taken.
        CHECK(dummy.illOmenDps == Approx(dummyWilt * 0.4));
        CHECK(dummy.dps == Approx(dummy.hitDps + dummyWilt));
        CHECK(ailmentDps(dummy, "wilt") == Approx(ailmentDps(withLines({"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"}), "wilt")));
    }
}

TEST_CASE("Multistrike: extra attacks with compounding increment and faster follow-ups") {
    const SkillDpsResult plain = withLines({});
    CHECK(plain.multistrikeAttacks == 1.0);

    // 100%: one guaranteed extra attack at +20% increased attack speed (no global attack speed here).
    const SkillDpsResult one = withLines({"+100% Multistrike Chance for this skill"});
    CHECK(one.multistrikeAttacks == Approx(2.0));
    CHECK(one.hitDps == Approx(plain.hitDps * 2.0 / (1.0 + 1.0 / 1.2)));
    // Moving interrupts Multistrike: none with Config "standing still while attacking" off (owner).
    {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"},
                                  {"lines", {"+100% Multistrike Chance for this skill"}}});
        build["config"]["flags_off"] = nlohmann::json::array({"standing still while attacking"});
        const SkillDpsResult moving = calculateMainSkillDps(loadBuild(attackData(), build));
        CHECK(moving.multistrikeAttacks == 1.0);
        CHECK(moving.hitDps == Approx(plain.hitDps));
    }

    // 150% with 10% increment: attacks deal 1, 1.1 and (half the time) 1.1^2.
    const double time = 1.0 + 1.5 / 1.2;
    CHECK(withLines({"+150% chance to Multistrike", "Multistrikes deal 10% increasing damage"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 1.1 + 0.5 * 1.21) / time));
    // Additional increment multiplies the increment: 10% x 1.5 = 15%.
    CHECK(withLines({"+150% chance to Multistrike", "Multistrikes deal 10% increasing damage",
                     "+50% additional Multistrike damage increment"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 1.15 + 0.5 * 1.15 * 1.15) / time));
    // Increments from several sources add (owner's sheet: talent +16 and slate +32 = 48%): 10% + 10% = 20%.
    CHECK(withLines({"+150% chance to Multistrike", "Multistrikes deal 10% increasing damage",
                     "Multistrikes deal 10% increasing damage"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 1.2 + 0.5 * 1.2 * 1.2) / time));
    // Extra speed during Multistrike is one flat bonus, not growing per strike (confirmed).
    CHECK(withLines({"+200% Multistrike Chance", "+10% Attack Speed for this skill for every attack made during Multistrike"}).hitDps ==
          Approx(plain.hitDps * 3.0 / (1.0 + 2.0 / 1.3)));

    // The increment does not raise ailment damage (one refreshed Ignite stack either way).
    const double ignite = ailmentDps(withLines({"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance"}), "ignite");
    CHECK(ailmentDps(withLines({"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance", "+100% Multistrike Chance",
                                "Multistrikes deal 50% increasing damage"}), "ignite") == Approx(ignite));

    // Spells do not Multistrike in this model's attack branch.
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", {"+100% Multistrike Chance"}}});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).multistrikeAttacks == 1.0);
}

namespace {

// The given main skill with extra ring lines and config vars.
SkillDpsResult skillWith(const std::string& skill, std::initializer_list<const char*> lines,
                         const nlohmann::json& vars = nlohmann::json::object()) {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = skill;
    build["skills"]["active"][0]["name"] = skill;
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) ring["lines"].push_back(l);
    build["items"].push_back(ring);
    if (!vars.empty()) build["config"]["vars"] = vars;
    return calculateMainSkillDps(loadBuild(attackData(), build));
}

} // namespace

TEST_CASE("Terra: a cast consumes the charges restored during one Terra, +26% each, added together") {
    // tlidb manual + owner: charges add up, the bonus lasts the whole Terra, a recast replaces the Terra.
    const SkillDpsResult plain = skillWith("Test Terra", {});
    REQUIRE(plain.dps > 0.0);
    const double perCharge = plain.dps / 1.26;   // 1 charge by default; 3 charges add up to +78%
    CHECK(skillWith("Test Terra", {"Max Terra Charge Stacks +2"}).dps == Approx(perCharge * 1.78));
    // 21 max, but a 6 s Terra restores only 12 at 0.5 s each.
    CHECK(skillWith("Test Terra", {"Max Terra Charge Stacks +20"}).dps == Approx(perCharge * (1 + 0.26 * 12)));
    // Faster restoring: 0.25 s, 24 restored, capped at 21. Longer Terra: 9 s, 18 restored.
    CHECK(skillWith("Test Terra", {"Max Terra Charge Stacks +20", "+100% Terra Charge Recovery Speed"}).dps ==
          Approx(perCharge * (1 + 0.26 * 21)));
    CHECK(skillWith("Test Terra", {"Max Terra Charge Stacks +20", "+50% Terra Skill Duration"}).dps ==
          Approx(perCharge * (1 + 0.26 * 18)));
    // Kingly Armor sets the speed instead: 50% of default is a 1 s restore, 6 per Terra.
    CHECK(skillWith("Test Terra", {"Max Terra Charge Stacks +20", "+100% Terra Charge Recovery Speed",
                                   "Terra Charge's Restoration Speed is set to 50% of the default value"}).dps ==
          Approx(perCharge * (1 + 0.26 * 6)));
    // The Config sets the count.
    CHECK(skillWith("Test Terra", {}, {{"terra charges consumed", 0}}).dps == Approx(perCharge));
}

TEST_CASE("Selena: Artificial Moon, Activation Medium: Terra, Crimson Tide, Ominous, Layered Hem, Crimson Shades") {
    // Owner, 2026-10-28.
    const double perCharge = skillWith("Test Terra", {}).dps / 1.26;
    // Artificial Moon: 32% per charge instead of the card's 26%, still added up.
    const char* moon = "Each Terra Charge consumed by Terra skills now grants 32% Damage Bonus to that Terra skill";
    CHECK(skillWith("Test Terra", {moon}).dps == Approx(perCharge * 1.32));
    CHECK(skillWith("Test Terra", {moon, "Max Terra Charge Stacks +2"}).dps == Approx(perCharge * 1.96));
    // Activation Medium: Terra recasts at full charges (no waiting out the Terra) and adds +30% additional damage:
    // 21 charges at 0.5 s each, all consumed, where the 6 s Terra alone restores 12.
    const char* medium = "The Main Terra Skill is supported by Activation Medium: Terra";
    CHECK(skillWith("Test Terra", {medium, "Max Terra Charge Stacks +20"}).dps == Approx(perCharge * (1 + 0.26 * 21) * 1.3));
    // Crimson Tide is always up (the Terra follows you), so its damage taken applies; not without the Tide.
    const char* tide = "+75% additional damage taken by enemies affected by Crimson Tide";
    CHECK(skillWith("Test Terra", {tide}).dps == Approx(perCharge * 1.26));
    CHECK(skillWith("Test Terra", {"Creates a Crimson Tide while the Main Terra Skill lasts", tide}).dps ==
          Approx(perCharge * 1.26 * 1.75));
    // The Paradise I Curse curses the dummy.
    const char* cursed = "+30% additional damage against Cursed enemies";
    CHECK(skillWith("Test Terra", {cursed}).dps == Approx(perCharge * 1.26));
    CHECK(skillWith("Test Terra", {"Enemies within the Main Terra Skill's area are cursed with Lv. 1 Ominous", cursed}).dps ==
          Approx(perCharge * 1.26 * 1.3));
    // Layered Hem: Max Spell Burst (no base) adds to Max Terra Charge, up to +3: 1 + 3 charges.
    const char* hem = "Any increase/decrease on Max Spell Burst Stacks is also applied to Max Terra Charge Stacks, up to +3";
    CHECK(skillWith("Test Terra", {hem, "+2 Max Spell Burst"}).dps == Approx(perCharge * (1 + 0.26 * 3)));
    CHECK(skillWith("Test Terra", {hem, "+5 Max Spell Burst"}).dps == Approx(perCharge * (1 + 0.26 * 4)));
    // Lonely Ensemble (ASSUMED, needs a dummy test): 2 Max Spell Burst, 2 Shades, each a copy at -40%.
    const char* shades[] = {"When casting a Main Terra Skill, summons 1 Crimson Shade inside the Terra Skill's Area for every "
                            "1 stack(s) of Max Spell Burst. Interval: 1s",
                            "Max Crimson Shade Quantity is 3 . -40% additional damage for the Terra cast by Crimson Shade"};
    CHECK(skillWith("Test Terra", {shades[0], shades[1], "+2 Max Spell Burst"}).dps == Approx(perCharge * 1.26 * 2.2));
    CHECK(skillWith("Test Terra", {shades[0], shades[1], "+5 Max Spell Burst"}).dps == Approx(perCharge * 1.26 * 2.8));
}

TEST_CASE("Selena: The Cycle I Resist reaps on each recast; Drenched Hem; Eternal Sleep") {
    const SkillDpsResult plain = skillWith("Test Terra", {});
    // Cast as soon as the charge is back (0.5 s): each recast reaps 10% of the 5.5 s left, 2 casts a second.
    const char* reap = "When casting a Terra Skill, if the previous Main Terra Skill hasn't ended, Reaps Damage Over Time "
                       "equal to 10% of the previous skill's remaining duration from enemies within this skill's Area";
    const SkillDpsResult reaped = skillWith("Test Terra", {reap});
    CHECK(reaped.reapingDps == Approx(plain.dps * 0.55 * 2));
    // The Config sets the recast interval: every 2 s, 10% of 4 s.
    CHECK(skillWith("Test Terra", {reap}, {{"terra recast interval", 2}}).reapingDps == Approx(plain.dps * 0.4 * 0.5));
    // 25% of Crit Rating bonuses also lengthen the Terra: +100% -> 7.5 s, 15 charges restored.
    const double perCharge = plain.dps / 1.26;
    CHECK(skillWith("Test Terra", {"25% of the increase/decrease on Critical Strike Rating is also applied to Terra Skill Duration",
                                   "+100% Critical Strike Rating", "Max Terra Charge Stacks +20"})
              .dps == Approx(perCharge * (1 + 0.26 * 15)));

    // Drenched Hem: the medium seals 20% Life instead of Mana; 1.8% per 3% Life sealed.
    const char* medium = "The Main Terra Skill is supported by Activation Medium: Terra";
    const char* perSealed = "1.8% additional damage for every 3% Life sealed";
    const double withMedium = skillWith("Test Terra", {medium, perSealed}).dps;
    CHECK(withMedium == Approx(plain.dps * 1.3));
    CHECK(skillWith("Test Terra", {medium, perSealed, "Activation Medium: Terra seals Life instead"}).dps ==
          Approx(withMedium * 1.12));   // 20 / 3 = 6.67 steps: % steps count their fractions

    // Eternal Sleep: a Config toggle, off by default.
    const char* dance = "Enters a random Dance Step state when casting a Main Terra Skill. Interval: 4 s";
    CHECK(skillWith("Test Terra", {dance}).dps == Approx(plain.dps));
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Terra";
    build["skills"]["active"][0]["name"] = "Test Terra";
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {dance}}});
    build["config"]["flags"] = {"eternal sleep"};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(plain.dps * 1.66));
}

TEST_CASE("Flame Jet's Fire Bombs, Storm Field's Currents targets, Nether Grasp, Voltaic Ripple, Tidewell's Slow") {
    // Flame Jet (owner): 2 Fire Bombs land with each eruption (the eruption's own hit too, ASSUMED): 10 + 2 x 100,
    // twice a second. Storm Field: the dummy and you are 2 Currents targets (+6%), no Thunderstrike.
    const SkillDpsResult jet = skillWith("Test Jet", {});
    const SkillDpsResult field = skillWith("Test Field", {});
    CHECK(jet.castsPerSecond == Approx(2.0));
    CHECK(field.castsPerSecond == Approx(1.0));
    CHECK(jet.hitDps / field.hitDps == Approx(210.0 * 2 / (100.0 * 1.06)));
    // 3 targets: the Thunderstrike joins (100 + 200) and +9%; the boost stops at 8 targets.
    CHECK(skillWith("Test Field", {}, {{"currents targets", 3}}).hitDps == Approx(field.hitDps * 3 * 1.09 / 1.06));
    CHECK(skillWith("Test Field", {}, {{"currents targets", 12}}).hitDps == Approx(field.hitDps * 3 * 1.24 / 1.06));
    // Nether Grasp hits every 0.5 s whatever the Cast Speed (owner).
    CHECK(skillWith("Test Grasp", {}).castsPerSecond == Approx(2.0));
    CHECK(skillWith("Test Grasp", {"+50% Cast Speed"}).castsPerSecond == Approx(2.0));
    // Voltaic Ripple rolls 50%-150%: 100% on average, 116.7% with Lucky Damage (owner).
    const double ripple = skillWith("Test Ripple", {}).dps;
    CHECK(skillWith("Test Ripple", {"Lucky Damage"}).dps == Approx(ripple * 7 / 6));
    // Tidewell: +5% additional Hit Damage per Slow stack, the dummy at 5 (owner).
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    const char* slow = "This skill deals +5% additional Hit Damage to an enemy for every stack of Slow that enemy has";
    CHECK(skillWith("Test Bolt", {slow}).hitDps == Approx(bolt * 1.25));
    CHECK(skillWith("Test Bolt", {slow}, {{"slow stacks", 2}}).hitDps == Approx(bolt * 1.10));
    // Barrage Wave Interval shortens a Barrage Terra's waves (owner).
    CHECK(skillWith("Test Star", {"-50% Barrage Wave Interval"}).castsPerSecond == Approx(2.5));
}

TEST_CASE("Shadows: Shadow Quantity Shadows attack with each cast, the first at full damage, the rest at 30%") {
    // tlidb Shadow Strike manual + owner, 2026-10-28.
    const double plain = skillWith("Test Strike", {}).hitDps;
    CHECK(skillWith("Test Spike", {}).hitDps == Approx(plain));   // no Shadows by default
    // 2 Shadows: you, the first Shadow, and the second at 30%.
    CHECK(skillWith("Test Spike", {"+2 Shadow Quantity"}).hitDps == Approx(plain * 2.3));
    // Shadow Quantity does nothing for other skills.
    CHECK(skillWith("Test Strike", {"+2 Shadow Quantity"}).hitDps == Approx(plain));
    // Shadow Damage reaches only the Shadows: 1 + (1 + 0.3 + 0.3) x 1.5.
    CHECK(skillWith("Test Spike", {"+3 Shadow Quantity", "+50% additional Shadow Damage"}).hitDps == Approx(plain * 3.4));
    // Shadow Strike Damage reaches the whole skill, and only Shadow Strike skills.
    CHECK(skillWith("Test Spike", {"+2 Shadow Quantity", "+10% additional Shadow Strike Damage"}).hitDps ==
          Approx(plain * 2.3 * 1.1));
    CHECK(skillWith("Test Strike", {"+10% additional Shadow Strike Damage"}).hitDps == Approx(plain));
    // Despised Shadow's chance counts as its average: 0.99 Shadows, all of the first one's share.
    CHECK(skillWith("Test Spike", {"33% chance to gain +3 Shadows when using the Shadow Strike skill"}).hitDps ==
          Approx(plain * 1.99));
    // Wilt Spike's buff at max (owner): 5 stacks of +3% (multiplies) and its +1 Shadow.
    CHECK(skillWith("Test Buff Spike", {}).hitDps == Approx(plain * std::pow(1.03, 5) * 2.0));
    CHECK(skillWith("Test Buff Spike", {}, {{"skill buff stacks", 2}}).hitDps == Approx(plain * std::pow(1.03, 2) * 2.0));
}

TEST_CASE("Shadow skills: Icy Blades, Double Thrusts, Recourse, Mirage, the follower's Shadow Damage, Ferocity") {
    // Owner, 2026-10-28.
    const SkillDpsResult strike = skillWith("Test Strike", {});
    const double plain = strike.hitDps;
    // Frost Spike: the thrust and both Icy Blades hit. 30 Frostbite Rating: +10%; 60: a third blade, and +8% for it.
    CHECK(skillWith("Test Frost Spike", {}).hitDps == Approx(plain * 3.0));
    CHECK(skillWith("Test Frost Spike", {"+2 Projectile Quantity"}).hitDps == Approx(plain * 3.0));
    CHECK(skillWith("Test Frost Spike", {}, {{"frostbite rating", 30}}).hitDps == Approx(plain * 3.0 * 1.1));
    CHECK(skillWith("Test Frost Spike", {}, {{"frostbite rating", 60}}).hitDps == Approx(plain * 4.0 * 1.1 * 1.08));
    CHECK(skillWith("Test Frost Spike", {}, {{"icy blades hitting the dummy", 1}}).hitDps == Approx(plain * 2.0));
    // Glaciate's Shotgun Effect: the second blade at 70%.
    CHECK(skillWith("Test Frost Spike", {"Icy Blades launched by the supported skill also deal damage to enemies hit by "
                                         "Thrust, and the Icy Blades have a 30% Shotgun Effect"}).hitDps ==
          Approx(plain * 2.7));
    // Shadows repeat the whole cast, blades included.
    CHECK(skillWith("Test Frost Spike", {"+1 Shadow Quantity"}).hitDps == Approx(plain * 6.0));
    // Double Thrusts: two thrusts of 100% = one 200% strike.
    CHECK(skillWith("Test Thrusts", {}).hitDps == Approx(plain));
    // Recourse with 2 Shadows: 3 hits a cast, so every 11 casts one Shadow hit (average 1.3 / 2) deals +640%.
    CHECK(skillWith("Test Spike", {"+2 Shadow Quantity",
                                   "Inflicts 1 stack of debuff when the supported skill hits. +640% additional hit damage "
                                   "for this hit and removes all debuff stacks when the supported skill's Shadows hit an "
                                   "enemy with 33 or more stacks of debuffs"}).hitDps ==
          Approx(plain * (2.3 + 6.4 * 3.0 / 33.0 * 1.3 / 2.0)));
    // Mirage: the Shadow alone attacks every 2 s besides each cast.
    CHECK(skillWith("Test Spike", {"+1 Shadow Quantity",
                                   "Triggers the supported skill every 2s. Skills triggered by this effect can only generate "
                                   "Shadows that attack enemies. The number of Shadows generated is equal to the Shadow "
                                   "Quantity of this skill."}).hitDps ==
          Approx(plain * 2.0 * (1.0 + 0.5 / strike.castsPerSecond * 0.5)));
    // The Origin follower's Frost Spike: +0.9% Shadow Damage (multiplies) per hit recently, full 60 stacks by default.
    const char* origin = "0.9% additional Shadow Damage (multiplies) for the Follower and nearby allies for each hit "
                         "recently. Stacks up to 60 time(s)";
    CHECK(skillWith("Test Spike", {"+1 Shadow Quantity", origin}).hitDps == Approx(plain * (1.0 + std::pow(1.009, 60))));
    CHECK(skillWith("Test Spike", {"+1 Shadow Quantity", origin}, {{"follower hits recently", 10}}).hitDps ==
          Approx(plain * (1.0 + std::pow(1.009, 10))));
    CHECK(skillWith("Test Spike", {"+1 Shadow Quantity", "+12% additional Shadow Damage for nearby allies for 4 s when "
                                                         "this skill hits"}).hitDps == Approx(plain * 2.12));
    // Ferocity: +10% additional Physical Damage.
    CHECK(skillWith("Test Strike", {"Gains Ferocity when dealing Physical Damage"}).hitDps == Approx(plain * 1.1));
}

TEST_CASE("Wilt Spike supports and Frantic Shadow: Languish, Evanescence, Shadow-hit Attack Speed") {
    // Owner, 2026-10-28.
    const double plain = skillWith("Test Strike", {}).hitDps;
    // Languish: the buff's +3% (multiplies) per stack is gone; the +1 Shadow at max stays.
    const char* languish = "Changes the buff effect of the supported skill to: +6% additional Deterioration Damage";
    CHECK(skillWith("Test Buff Spike", {languish}).hitDps == Approx(plain * 2.0));
    // Its +6% per stack adds up: 5 stacks, +30% Deterioration Damage.
    const SkillDpsResult rot = skillWith("Test Rot", {"+50% Deterioration Chance"}, {{"skill buff stacks", 5}});
    CHECK(skillWith("Test Rot", {"+50% Deterioration Chance", languish}, {{"skill buff stacks", 5}}).deteriorationDps ==
          Approx(rot.deteriorationDps * 1.3));
    // Evanescence: +0.8% per Wilt stack inflicted in the last 4 s, added up, at most 80.
    const char* evanescence = "For every stack of Wilt inflicted by the supported skill recently, 0.8% additional "
                              "Deterioration Damage and -0.2% additional Deterioration Duration for the supported skill. "
                              "Stacks up to 80 time(s)";
    const SkillDpsResult wilt = skillWith("Test Rot", {"+50% Deterioration Chance", "+100% Wilt chance"});
    CHECK(skillWith("Test Rot", {"+50% Deterioration Chance", "+100% Wilt chance", evanescence}).deteriorationDps ==
          Approx(wilt.deteriorationDps * (1.0 + 0.008 * std::min(80.0, wilt.castsPerSecond * 4.0))));
    CHECK(skillWith("Test Rot", {"+50% Deterioration Chance", "+100% Wilt chance", evanescence},
                    {{"wilt stacks recently", 200}}).deteriorationDps == Approx(wilt.deteriorationDps * 1.64));
    // Frantic Shadow: each proc is its own buff, up 1 - e^(-chance x Shadow hits/s x seconds) of the time.
    const SkillDpsResult one = skillWith("Test Spike", {"+1 Shadow Quantity"});
    const char* frantic = "100% chance to gain +10% Attack Speed for 3 s when Shadows hit enemies";
    const SkillDpsResult fast = skillWith("Test Spike", {"+1 Shadow Quantity", frantic});
    CHECK(fast.castsPerSecond > one.castsPerSecond);
    CHECK(fast.castsPerSecond <= one.castsPerSecond * 1.1 + 1e-9);
    CHECK(skillWith("Test Spike", {frantic}).castsPerSecond == Approx(skillWith("Test Spike", {}).castsPerSecond));
    const SkillDpsResult rare = skillWith("Test Spike", {"+1 Shadow Quantity",
                                                         "1% chance to gain +10% Attack Speed for 3 s when Shadows hit enemies"});
    CHECK(rare.castsPerSecond > one.castsPerSecond);
    CHECK(rare.castsPerSecond < fast.castsPerSecond);
}

TEST_CASE("Thunder Core's Jumps, Formation Breaker and Origin Tartarus's Sentry lines") {
    // Owner, 2026-10-30.
    auto run = [](const char* skill, std::initializer_list<const char*> lines, nlohmann::json config = nlohmann::json::object()) {
        nlohmann::json build = nlohmann::json::object();
        build["skills"]["main"] = skill;
        build["skills"]["active"] = nlohmann::json::array({nlohmann::json{{"name", skill}}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"] = nlohmann::json::array({ring});
        if (!config.empty()) build["config"] = config;
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    const nlohmann::json numbed = {{"flags", {"numbed"}}};
    // Thunder Core: no Jumps of its own; each one hits the dummy again at its card's 70% falloff (the player by the Sentry).
    const SkillDpsResult thunder = run("Thunder Core", {});
    CHECK(thunder.hitsPerCast == Approx(1.0));
    CHECK(run("Thunder Core", {"+4 Jumps for the supported skill"}).hitDps == Approx(thunder.hitDps * 2.2));
    // Augmentation: x1.08 for every Jump, multiplying.
    CHECK(run("Thunder Core", {"+4 Jumps for the supported skill",
                               "+8% additional Hit Damage (multiplies) for the supported skill for every Jump"})
              .hitDps == Approx(thunder.hitDps * 2.2 * std::pow(1.08, 4)));
    // Lightning Lasso: no Jumps; 2 bolts, 3 at a Numbed dummy, the later ones at 30%.
    constexpr const char* kLasso = "The supported skill cannot Jump, launches 2 bolt(s) of lightning in its base state, and "
                                   "launches 1 additional bolt of lightning at Numbed enemies within 10m nearby, up to "
                                   "4 bolts of lightning";
    CHECK(run("Thunder Core", {kLasso, "+4 Jumps for the supported skill"}).hitsPerCast == Approx(1.3));
    CHECK(run("Thunder Core", {kLasso}, numbed).hitsPerCast == Approx(1.6));
    // Electric Field: the Numbed dummy, +6% additional Cast Frequency.
    constexpr const char* kField = "For each Numbed enemy within 10m of a Sentry generated by this skill, +6% additional "
                                   "Sentry Cast Frequency. Stacks up to 8 time(s)";
    CHECK(run("Thunder Core", {kField}).castsPerSecond == Approx(thunder.castsPerSecond));
    CHECK(run("Thunder Core", {kField}, numbed).castsPerSecond == Approx(thunder.castsPerSecond * 1.06));

    // Formation Breaker: the dummy by the Sentries takes +30%; no Sentries, nothing.
    const SkillDpsResult frost = run("Frost Core", {});
    CHECK(run("Frost Core", {"+30% additional damage taken by enemies in proximity to Sentries"}).hitDps == Approx(frost.hitDps * 1.3));
    const double bolt = run("Split Firebolt", {}).hitDps;
    CHECK(run("Split Firebolt", {"+30% additional damage taken by enemies in proximity to Sentries"}).hitDps == Approx(bolt));
    // Its Demolisher Charge every 0.25 s of Sentry casts: at 1 cast a second every cast consumes one; at 6 a second
    // (4 Sentries, +50% Cast Frequency) 4 of every 6.
    constexpr const char* kCharge = "Gains Demolisher Charge when using Sentry Skills. Interval: 0.25s";
    constexpr const char* kConsumed = "+40% additional skill damage when Demolisher Charge is consumed";
    CHECK(run("Frost Core", {kCharge, kConsumed}).hitDps == Approx(frost.hitDps * 1.4));
    const SkillDpsResult fast = run("Frost Core", {"Max Sentry Quantity +3", "+50% Sentry Skill cast frequency"});
    CHECK(fast.castsPerSecond == Approx(6.0));
    CHECK(run("Frost Core", {"Max Sentry Quantity +3", "+50% Sentry Skill cast frequency", kCharge, kConsumed}).hitDps ==
          Approx(fast.hitDps * (1.0 + 0.4 * 4.0 / 6.0)));

    // Origin Tartarus (follower lines): Bond of Archery's +1 Max Sentry Quantity and its penalty to non-Sentry skills,
    // Sentry Array Deployment's Multifaceted Guard, Clinging Curse per Curse on the dummy; its own skill's lines nothing.
    CHECK(run("Frost Core", {"+1 to Max Sentry Quantity for the caster and you if there is a Sentry placed by this skill"})
              .castsPerSecond == Approx(2.0));
    CHECK(run("Split Firebolt", {"-50% additional Non-Sentry Skill Damage for you"}).hitDps == Approx(bolt * 0.5));
    CHECK(run("Frost Core", {"-50% additional Non-Sentry Skill Damage for you"}).hitDps == Approx(frost.hitDps));
    CHECK(run("Frost Core", {"Sentry Array Deployment : Your Main Skill is supported by Lv. 20 Multifaceted Guard"})
              .castsPerSecond == Approx(2.0));
    CHECK(run("Frost Core", {"Clinging Curse : +3% additional damage taken by enemies within the area of Sentries summoned "
                             "by this skill for each Curse affecting them"},
              {{"vars", {{"curses on enemy", 2}}}})
              .hitDps == Approx(frost.hitDps * 1.06));
    CHECK(run("Frost Core", {"Close Guard Sentry : +200% additional Cooldown Recovery Speed for this skill"}).hitDps ==
          Approx(frost.hitDps));
}

TEST_CASE("Wind Stalker: Stalker at max, Cat's Vision, Scratch, Punches and Dive, Interest") {
    // Owner, 2026-10-30: Stalker sits at max stacks; the max Multistrike Count is wherever a chain ends.
    const SkillDpsResult plain = withLines({});
    constexpr const char* kStalker = "Gains 1 stack of Stalker for every 1 m of movement";
    const double two = 1.0 + 1.0 / 1.2;   // a 2-attack chain's time
    const double three = 1.0 + 2.0 / 1.2;
    auto chain = [&](std::initializer_list<const char*> lines) { return withLines(lines).hitDps / plain.hitDps; };
    // 100%, 50% increment: 1 + 1.5. Stalker's 3 stacks: +39% additional damage on the Multistrike attack.
    CHECK(chain({"+100% Multistrike Chance", "Multistrikes deal 50% increasing damage"}) == Approx(2.5 / two));
    CHECK(chain({"+100% Multistrike Chance", "Multistrikes deal 50% increasing damage", kStalker}) ==
          Approx((1.0 + 1.5 * 1.39) / two));
    CHECK(chain({"+100% Multistrike Chance", "Multistrikes deal 50% increasing damage", kStalker,
                 "Your Multistrike Count will not be interrupted during Stalker"}) == Approx((1.0 + 1.5 * 1.39) / two));
    // Cat's Vision: +3 max stacks, 6 in all (+78%).
    CHECK(chain({"+100% Multistrike Chance", "Multistrikes deal 50% increasing damage", kStalker,
                 "At Max Multistrike Count, +1 to Max Stalker Stacks, up to +3 , until Stalker ends"}) ==
          Approx((1.0 + 1.5 * 1.78) / two));
    // Cat's Scratch: +55% additional increment, always (a chain ends every few seconds).
    CHECK(chain({"+100% Multistrike Chance", "Multistrikes deal 50% increasing damage",
                 "+55% additional Multistrike damage increment for 4 s when the Max Multistrike Count is reached"}) ==
          Approx((1.0 + 1.775) / two));
    // Cat's Punches at 3 stacks: +1 initial count; at 200% the counts go 1, 2, 2 (owner) instead of 0, 1, 2, every one a
    // Multistrike attack.
    CHECK(chain({"+200% Multistrike Chance", "Multistrikes deal 50% increasing damage", kStalker}) ==
          Approx((1.0 + 1.39 * (1.5 + 2.25)) / three));
    CHECK(chain({"+200% Multistrike Chance", "Multistrikes deal 50% increasing damage", kStalker,
                 "+1 to the initial Multistrike Count for every 3 stack(s) of Stalker"}) ==
          Approx(1.39 * (1.5 + 2.25 + 2.25) / three));
    // Bladerunner's Preemptive Strike: "+1 initial Multistrike Count" works the same way (counts 1, 2, 2).
    CHECK(chain({"+200% Multistrike Chance", "Multistrikes deal 50% increasing damage", "+1 initial Multistrike Count"}) ==
          Approx((1.5 + 2.25 + 2.25) / three));
    // "+10% additional Attack Speed when performing Multistrikes" multiplies the extra attacks' speed.
    CHECK(chain({"+200% Multistrike Chance", "+10% additional Attack Speed when performing Multistrikes"}) ==
          Approx(3.0 / (1.0 + 2.0 / (1.2 * 1.1))));
    // Cat Dive with +100% Movement Speed: a 36% chance for a Multistrike attack below the max to deal the max count's.
    CHECK(chain({"+200% Multistrike Chance", "Multistrikes deal 50% increasing damage", "+100% Movement Speed",
                 "During Multistrike, there is a 0.36% chance for this attack to deal damage equal to the Max Multistrike "
                 "Count for every +1% Movement Speed you have"}) ==
          Approx((1.0 + 0.64 * 1.5 + 0.36 * 2.25 + 2.25) / three));
    // Interest: 36% of the sheet's Movement Speed as additional Attack Damage, up to +54%.
    constexpr const char* kInterest = "36% of the increase/decrease on Movement Speed is also applied to additional Attack "
                                      "Damage, up to +54% additional Attack Damage";
    CHECK(chain({kInterest, "+100% Movement Speed"}) == Approx(1.36));
    CHECK(chain({kInterest, "+100% Movement Speed", "+50% additional Movement Speed"}) == Approx(1.54));
    CHECK(chain({kInterest, "+50% Movement Speed", "+20% additional Movement Speed"}) == Approx(1.0 + 0.36 * 0.8));
}

TEST_CASE("Projectile Speed bonuses as additional damage: increased bonuses only, up to the cap") {
    // Owner, 2026-10-28: additional Projectile Speed is not a bonus for this. ASSUMED: the cap is on the speed bonus.
    const double plain = skillWith("Test Arrows", {}).hitDps;
    CHECK(skillWith("Test Arrows", {"+100% Projectile Speed"}).hitDps == Approx(plain * 1.25));
    CHECK(skillWith("Test Arrows", {"+100% Projectile Speed", "-20% additional Projectile Speed"}).hitDps == Approx(plain * 1.25));
    CHECK(skillWith("Test Arrows", {"+300% Projectile Speed"}).hitDps == Approx(plain * 1.5));
    CHECK(skillWith("Test Arrows", {"+100% Projectile Speed", "Increases the Projectile Speed additional damage bonus for "
                                                              "the supported skill to 30%"}).hitDps == Approx(plain * 1.3));
    CHECK(skillWith("Test Strike", {"+100% Projectile Speed"}).hitDps == Approx(skillWith("Test Strike", {}).hitDps));
}

TEST_CASE("Gale: a share of the increased Projectile Speed bonus as additional Projectile Damage") {
    // Owner, 2026-10-30: additional Projectile Speed (Forking Thunder's Selves +50%) does not count, as for Rain of Arrows.
    constexpr const char* kGale = "60% of the Projectile Speed bonus is also applied to the additional bonus for Projectile Damage";
    const double plain = skillWith("Test Arrow", {"+100% Projectile Speed"}).hitDps;
    CHECK(skillWith("Test Arrow", {kGale, "+100% Projectile Speed"}).hitDps == Approx(plain * 1.6));
    CHECK(skillWith("Test Arrow", {kGale, "+100% Projectile Speed", "+50% additional Projectile Speed"}).hitDps ==
          Approx(plain * 1.6));
    CHECK(skillWith("Test Strike", {kGale, "+100% Projectile Speed"}).hitDps ==
          Approx(skillWith("Test Strike", {"+100% Projectile Speed"}).hitDps));
}

TEST_CASE("Periodic Burst's buff is up for its 2 s of every 6 s") {
    // Owner, 2026-11-02: not always up. ASSUMED: duration / interval, 1/3 of its +30% Attack and Cast Speed.
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["active"].push_back({{"name", "Test Leap"}, {"supports", {{{"name", "Test Periodic Burst"}}}}});
    build["config"]["flags"].push_back("used mobility skill recently");
    const BuildState state = loadBuild(attackData(), build);
    int found = 0;
    for (const Mod& m : state.mods.mods())
        if (m.source.find("Test Periodic Burst") != std::string::npos) {
            CHECK(m.value == Approx(10.0));
            CHECK(m.skillScope.empty());   // a buff for every skill, not only the Mobility Skill
            ++found;
        }
    CHECK(found > 0);
}

TEST_CASE("Mobility Skills: cast every 4 s for their effects, the cast time taken from the main skill") {
    // Owner, 2026-10-28.
    auto run = [](const std::string& skill, std::initializer_list<const char*> lines, bool leap, bool used) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        if (leap) build["skills"]["active"].push_back({{"name", "Test Leap"}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (used) build["config"]["flags"].push_back("used mobility skill recently");
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = run("Test Strike", {}, false, false);
    const double aps = plain.castsPerSecond;
    const double share = 1.0 - 1.0 / aps / 4.0;   // one Leap (at the same speed) every 4 s
    // Nothing happens without the switch; with it the Leap costs its cast time.
    CHECK(run("Test Strike", {}, true, false).hitDps == Approx(plain.hitDps));
    CHECK(run("Test Strike", {}, true, true).hitDps == Approx(plain.hitDps * share));
    // "+10% additional damage for 4s after using Mobility Skills" stays up.
    const char* after = "+10% additional damage for 4s after using Mobility Skills";
    CHECK(run("Test Strike", {after}, true, true).hitDps == Approx(plain.hitDps * share * 1.1));
    CHECK(run("Test Strike", {after}, false, false).hitDps == Approx(plain.hitDps));
    // Nether King's Shadow Strike effect: 2 full casts per Leap and +5% Shadow Strike damage.
    const double spike = run("Test Spike", {}, false, false).hitDps;
    const SkillDpsResult king = run("Test Spike", {"+5% additional Shadow Strike Skill Damage for 4s after casting an Attack "
                                                   "Mobility Skill",
                                                   "Triggers the Main Shadow Strike Skill 2 time(s) when casting an Attack "
                                                   "Mobility Skill"},
                                    true, true);
    CHECK(king.hitDps == Approx(spike * share * 1.05 * (1.0 + 0.5 / (aps * share))));
    // No time cost when the main skill is not cast by hand (owner): an Activation Medium casts it here.
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Strike";
    build["skills"]["active"][0]["name"] = "Test Strike";
    build["skills"]["active"][0]["supports"] = {{{"name", "Activation Medium: Start"}}};
    build["skills"]["active"].push_back({{"name", "Test Leap"}});
    build["config"]["flags"].push_back("used mobility skill recently");
    const BuildState state = loadBuild(attackData(), build);
    CHECK(state.main.autoCast);
    nlohmann::json alone = attackBuild(false, false);
    alone["skills"]["main"] = "Test Strike";
    alone["skills"]["active"][0]["name"] = "Test Strike";
    alone["skills"]["active"][0]["supports"] = {{{"name", "Activation Medium: Start"}}};
    CHECK(calculateMainSkillDps(state).hitDps == Approx(calculateMainSkillDps(loadBuild(attackData(), alone)).hitDps));
}

TEST_CASE("Mark: +10% additional Critical Strike Damage taken, scaled by Mark Effect, always up with a source") {
    // Owner, 2026-10-28. Test Bolt crits 5% of the time for x1.5: 0.95 + 0.05 x 1.5 = 1.025 without Mark.
    const double plain = skillWith("Test Bolt", {}).hitDps / 1.025;
    const double marked = plain * (0.95 + 0.05 * 1.5 * 1.1);
    CHECK(skillWith("Test Bolt", {"+18% chance to Mark the target on hit"}).hitDps == Approx(marked));
    CHECK(skillWith("Test Bolt", {"+25% chance to Mark the enemy on Critical Strike"}).hitDps == Approx(marked));
    // Mark Effect scales it: +100% -> +20%.
    CHECK(skillWith("Test Bolt", {"+18% chance to Mark the target on hit", "+100% Mark effect"}).hitDps ==
          Approx(plain * (0.95 + 0.05 * 1.5 * 1.2)));
    // Lines reading Mark switch on with it.
    CHECK(skillWith("Test Bolt", {"+20% additional damage against Marked enemies"}).hitDps == Approx(plain * 1.025));
    CHECK(skillWith("Test Bolt", {"+18% chance to Mark the target on hit", "+20% additional damage against Marked enemies"})
              .hitDps == Approx(marked * 1.2));
    // Enhanced Mark replaces it: no crit bonus (and Test Bolt is no Projectile, so no Enhanced Mark bonus either).
    CHECK(skillWith("Test Bolt", {"+18% chance to Mark the target on hit", "Inflicts Enhanced Mark when the supported skill hits"})
              .hitDps == Approx(plain * 1.025));
    // Kismet: Fisherman: the dummy is the Elite in proximity unless the Config says otherwise.
    const char* fisherman = "+100% Mark Effect when an Elite is in proximity";
    CHECK(skillWith("Test Bolt", {"+18% chance to Mark the target on hit", fisherman}).hitDps ==
          Approx(plain * (0.95 + 0.05 * 1.5 * 1.2)));
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+18% chance to Mark the target on hit", fisherman}}});
    build["config"]["flags"] = {"not fighting an elite"};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps == Approx(marked));
    // Wind Stalker marks while Stalker is active: Config "stalker active", on by default (owner, 2026-10-30).
    const char* stalker = "While Stalker is active, marks all enemies within +8 m. +30% Mark Effect";
    CHECK(skillWith("Test Bolt", {stalker}).hitDps == Approx(plain * (0.95 + 0.05 * 1.5 * 1.13)));
    build["items"].back()["lines"] = {stalker};
    build["config"].erase("flags");
    build["config"]["flags_off"] = {"stalker active"};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps == Approx(plain * 1.025));
}

TEST_CASE("Terra eruptions hit every interval, shortened by plain Cast Speed") {
    const SkillDpsResult star = skillWith("Test Star", {});
    CHECK(star.castsPerSecond == Approx(1 / 0.8));
    CHECK(star.hitsPerCast == Approx(1 + 2 * 0.3));   // 3 Comets, the later two at 30% (Shotgun Effect)
    CHECK(skillWith("Test Star", {"+25% Cast Speed"}).castsPerSecond == Approx(1.25 / 0.8));
    CHECK(skillWith("Test Star", {"+25% additional Cast Speed"}).castsPerSecond == Approx(1 / 0.8));
    // Fewer Comets landing on the dummy (they fall anywhere in the Terra).
    CHECK(skillWith("Test Star", {}, {{"projectiles hitting the dummy", 2}}).hitsPerCast == Approx(1.3));
    // Owner, 2026-11-01: each Comet wave is a fresh wave; the Comets take 80% of "damage increase per wave" as
    // increased Hit Damage, the same on every wave (+60% per wave -> +48%).
    const double plain = star.hitDps;
    CHECK(skillWith("Test Star", {"Barrage Skills +60% damage increase per wave"}).hitDps ==
          Approx(skillWith("Test Star", {"+48% Hit Damage"}).hitDps));
    CHECK(skillWith("Test Star", {"Barrage Skills +60% damage increase per wave"}).hitDps > plain);
}

TEST_CASE("Fervor: +2% crit rating per point at 100; Fervor Effect scales its base effects only") {
    // Spells start at 500 crit rating (5%).
    CHECK(skillWith("Test Bolt", {}).critChance == Approx(0.05));
    CHECK(skillWith("Test Bolt", {"Have Fervor"}).critChance == Approx(0.15));
    CHECK(skillWith("Test Bolt", {"Have Fervor", "+50% Fervor effect"}).critChance == Approx(0.20));
    CHECK(skillWith("Test Bolt", {"Have Fervor"}, {{"fervor rating", 50}}).critChance == Approx(0.10));

    const double plain = skillWith("Test Bolt", {"Have Fervor"}).hitDps;
    // "Fervor gains an additional base effect" is scaled: 25% x 2. Fervor Effect also lifts crit from
    // 15% to 25% (crit factor 1.075 -> 1.125 at 150% crit damage).
    CHECK(skillWith("Test Bolt", {"Have Fervor", "+100% Fervor effect",
                                  "Fervor gains an additional base effect: +1% additional damage for every 4 Fervor Rating"})
              .hitDps == Approx(plain * 1.5 * 1.125 / 1.075));
    // Lines that only count Fervor Rating are not scaled.
    const SkillDpsResult counted = skillWith("Test Bolt", {"Have Fervor", "+1% additional damage for every 4 Fervor Rating"});
    CHECK(counted.hitDps == Approx(plain * 1.25));
    // Without Fervor the buff line does nothing.
    CHECK(skillWith("Test Bolt", {"Fervor gains an additional base effect: +1% additional damage for every 4 Fervor Rating"})
              .hitDps == Approx(skillWith("Test Bolt", {}).hitDps));
    // Fixed Fervor Rating holds the rating at its value whatever the Config says, but only with a Fervor source (owner).
    CHECK(skillWith("Test Bolt", {"Has 80 point(s) of fixed Fervor Rating"}).critChance == Approx(0.05));
    CHECK(skillWith("Test Bolt", {"Have Fervor", "Has 80 point(s) of fixed Fervor Rating"}).critChance == Approx(0.13));
    CHECK(skillWith("Test Bolt", {"Have Fervor", "Has 80 point(s) of fixed Fervor Rating"}, {{"fervor rating", 50}}).critChance ==
          Approx(0.13));
    // Past the usual max of 100 (owner, 2026-10-31: Unmatched Valor's 130), still whatever the Config says.
    const double at130 = skillWith("Test Bolt", {"Have Fervor", "Has 130 point(s) of fixed Fervor Rating"}).hitDps;
    CHECK(at130 > skillWith("Test Bolt", {"Have Fervor", "Has 100 point(s) of fixed Fervor Rating"}).hitDps);   // crit
    for (double configured : {50.0, 100.0})
        CHECK(skillWith("Test Bolt", {"Have Fervor", "Has 130 point(s) of fixed Fervor Rating",
                                      "+1% additional damage for every 4 Fervor Rating"},
                        {{"fervor rating", configured}})
                  .hitDps == Approx(at130 * 1.32));   // 32 whole steps of 4
}

TEST_CASE("Focused Slash with Behead gains Fervor from its card; a fixed Fervor Rating then holds it there (owner)") {
    auto slash = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Focused Slash";
        // A Noble support keeps its stars and lines in the build, as the Skills tab writes them.
        build["skills"]["active"] = {{{"name", "Focused Slash"},
                                      {"supports", {{{"name", "Focused Slash: Behead (Noble)"}, {"stars", 1},
                                                     {"lines", {"The supported skill is guaranteed to perform a Steep Strike",
                                                                "The supported skill can now only hit 1 enemy"}}}}}}};
        for (const char* l : lines) build["items"][0]["lines"].push_back(l);
        const BuildState b = loadBuild(gameData(), build);
        const SkillDpsResult r = calculateMainSkillDps(b);
        return std::pair{r, b.config};
    };
    // The Test Axe's 750 Critical Strike Rating, +2% per Fervor Rating point.
    const auto [full, fullCfg] = slash({});
    REQUIRE(full.dps > 0);
    CHECK(full.critChance == Approx(0.075 * 3.0));
    const auto [fixed, fixedCfg] = slash({"Has 80 point(s) of fixed Fervor Rating"});
    CHECK(fixed.critChance == Approx(0.075 * 2.6));
    // Card lines ending "when this skill hits" are read whole (a follower rule had cut that ending off).
    CHECK(parseModLine("Gains Fervor when this skill hits").mods.at(0).stat == "FervorSource");
    CHECK(parseModLine("Gains 5 Fervor Rating when this skill hits").mods.at(0).stat == "FervorSource");
    CHECK(parseModLine("Inflicts Fire Infiltration when this skill hits").mods.at(0).stat == "InflictFireInfiltration");
    CHECK(parseModLine("Reaps 1 s of all Damage Over Time when this skill hits").mods.at(0).stat == "ReapSource");
    const ParseResult target = parseModLine("The target takes +12% additional Spell Damage when this skill hits");
    REQUIRE(target.ok);
    CHECK(target.mods.at(0).stat == "DamageTaken");
}

TEST_CASE("A slotted Warcry's buff: its stacks count the dummy's 5 plus the minimum, up for duration / cooldown") {
    auto slash = [](bool warcry, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Focused Slash";
        build["skills"]["active"] = {{{"name", "Focused Slash"}}};
        if (warcry) build["skills"]["active"].push_back({{"name", "Fearless Warcry"}});
        for (const char* l : lines) build["items"][0]["lines"].push_back(l);
        return calculateMainSkillDps(loadBuild(gameData(), build)).hitDps;
    };
    const double plain = slash(false, {});
    // Fearless Warcry: 5.9% additional Slash-Strike damage per enemy affected (up to 8), Lasts 3s, Cooldown 8 s.
    CHECK(slash(true, {}) == Approx(plain * (1.0 + 0.059 * 5 * 3.0 / 8.0)));
    CHECK(slash(true, {"+3 to the minimum number of enemies affected by Warcry"}) == Approx(plain * (1.0 + 0.059 * 8 * 3.0 / 8.0)));
    // Cooldown Recovery Speed and Warcry Cooldown Recovery Speed shorten the cooldown (ASSUMED: one sum).
    CHECK(slash(true, {"+30% Cooldown Recovery Speed", "+30% Warcry Cooldown Recovery Speed"}) ==
          Approx(plain * (1.0 + 0.059 * 5 * 3.0 / (8.0 / 1.6))));
    // Warcry Effect scales the buff (tlidb Warcry manual); Empower Effect does not.
    CHECK(slash(true, {"+50% Warcry Effect", "+10% additional Warcry Effect"}) ==
          Approx(plain * (1.0 + 0.059 * 5 * 1.5 * 1.1 * 3.0 / 8.0)));
    CHECK(slash(true, {"+50% Empower Effect"}) == Approx(slash(true, {})));
    // "+1% additional duration for the current Warcry for each enemy affected by Warcry" (owner, 2026-11-01): 5 + 3
    // enemies, 3 s x 1.08.
    CHECK(slash(true, {"+1% additional duration for the current Warcry for each enemy affected by Warcry",
                       "+3 to the minimum number of enemies affected by Warcry"}) ==
          Approx(plain * (1.0 + 0.059 * 8 * 3.0 * 1.08 / 8.0)));
}

TEST_CASE("Gear-triggered skills: a Warcry's or Empower skill's buff comes back no sooner than the trigger allows") {
    // Owner, 2026-11-01: buff skills a gear line triggers are up duration / cooldown of the time; the trigger's own
    // cooldown or interval holds them back further. Defensive skills and their own damage add nothing.
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Focused Slash";
        build["skills"]["active"] = {{{"name", "Focused Slash"}}};
        for (const char* l : lines) build["items"][0]["lines"].push_back(l);
        return loadBuild(gameData(), build);
    };
    const double plain = calculateMainSkillDps(run({})).hitDps;
    // Fearless Warcry (Lasts 3 s, Cooldown 8 s), triggered every 8 s: as a slotted one.
    const char* fearless = "Triggers Lv. 20 Fearless Warcry when hitting an enemy. Interval: 8s";
    CHECK(calculateMainSkillDps(run({fearless})).hitDps == Approx(plain * (1.0 + 0.059 * 5 * 3.0 / 8.0)));
    // Faster cooldowns do not beat the 8 s interval.
    const BuildState fast = run({fearless, "+30% Cooldown Recovery Speed"});
    REQUIRE(fast.buffUptimes.size() == 1);
    CHECK(fast.buffUptimes[0].uptime == Approx(3.0 / 8.0));
    // "Triggers ... every 12s": 3 s of every 12 s.
    CHECK(run({"Triggers Lv. 20 Fearless Warcry every 12s"}).buffUptimes.at(0).uptime == Approx(3.0 / 12.0));
    // A Defensive skill: recognised, no effect.
    const BuildState reform = run({"Triggers Lv. 20 Reform every 3 s"});
    CHECK(std::ranges::any_of(reform.lines, [](const LineReport& l) { return l.source == "Triggered: Reform" && l.inert; }));
    CHECK(calculateMainSkillDps(reform).hitDps == Approx(plain));
}

TEST_CASE("Recently counts come from the build's own rates") {
    // Owner, 2026-11-01. Kismet: Lion: Fearless Warcry is cast every 8 s, so 0.5 casts in the last 4 s on average:
    // +2.5% Warcry Effect.
    auto slash = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Focused Slash";
        build["skills"]["active"] = {{{"name", "Focused Slash"}}, {{"name", "Fearless Warcry"}}};
        for (const char* l : lines) build["items"][0]["lines"].push_back(l);
        return calculateMainSkillDps(loadBuild(gameData(), build)).hitDps;
    };
    const double fearless = slash({});
    const double lion = slash({"For each time Warcry has been cast recently, +5% Warcry Effect. Stacks up to 3 time(s)"});
    CHECK((lion - fearless) / fearless == Approx(0.059 * 5 * 0.025 * 3.0 / 8.0 / (1.0 + 0.059 * 5 * 3.0 / 8.0)));

    // "Each time they were hit by the supported skill recently": the hits of the last 4 s, up to the cap.
    const char* hits = "Enemies take +4.2% additional damage from the supported skill each time they were hit by the "
                       "supported skill recently. Stacks up to 5 time(s)";
    nlohmann::json build = attackBuild(false, false);
    const SkillDpsResult plain = calculateMainSkillDps(loadBuild(attackData(), build));
    REQUIRE(plain.castsPerSecond * plain.hitsPerCast * 4.0 >= 5.0);
    build["items"][0]["lines"].push_back(hits);
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(plain.dps * 1.21));
    build["config"]["vars"]["hits recently"] = 2.0;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(plain.dps * 1.084));
}

TEST_CASE("Warcry counts the dummy plus its minimum number of enemies, up to each line's cap (owner)") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const char* perEnemy = "+1% additional damage for each enemy affected by Warcry, up to +8%";
    CHECK(skillWith("Test Bolt", {perEnemy}).hitDps == Approx(plain * 1.05));
    CHECK(skillWith("Test Bolt", {perEnemy, "+2 to the minimum number of enemies affected by Warcry"}).hitDps == Approx(plain * 1.07));
    CHECK(skillWith("Test Bolt", {perEnemy, "+6 to the minimum number of enemies affected by Warcry"}).hitDps == Approx(plain * 1.08));
}

TEST_CASE("Agility Blessing: +4% increased speed and +2% additional damage per stack") {
    const SkillDpsResult plain = withLines({});
    nlohmann::json build = attackBuild(false, false);
    build["config"]["vars"]["agility blessing"] = 4;
    const SkillDpsResult blessed = calculateMainSkillDps(loadBuild(attackData(), build));
    CHECK(blessed.castsPerSecond == Approx(plain.castsPerSecond * 1.16));
    CHECK(blessed.hitDps == Approx(plain.hitDps * 1.16 * 1.08));
    // Divine Blessing generates Focus and Agility Blessing at max stacks.
    const SkillDpsResult divine = skillWith("Test Strike", {"Gain a Divine Blessing every 2s in the following order: "
                                                            "Focus Blessing - Agility Blessing - Tenacity Blessing"});
    CHECK(divine.hitDps == Approx(plain.hitDps * 1.16 * 1.08 * 1.20));
}

TEST_CASE("Stack-count conditions follow the Blessing stacks") {
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {"+30% additional damage when you have at least 4 stack(s) of Agility Blessing"}}});
    build["config"]["vars"]["agility blessing"] = 3;
    const SkillDpsResult three = calculateMainSkillDps(loadBuild(attackData(), build));
    build["config"]["vars"]["agility blessing"] = 4;
    const SkillDpsResult four = calculateMainSkillDps(loadBuild(attackData(), build));
    // The 4th stack adds +4% speed and 2% damage (1.08 / 1.06) and switches on the +30%.
    CHECK(four.hitDps == Approx(three.hitDps * (1.16 / 1.12) * (1.08 / 1.06) * 1.3));
}

TEST_CASE("Blur rating comes from config; Blur Effect scales only Blur's added effects") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const char* added = "Blur gains an additional effect: +1% additional damage for each Blur Rating";
    CHECK(skillWith("Test Bolt", {added}).hitDps == Approx(plain));                     // no Blur
    CHECK(skillWith("Test Bolt", {"Has Blur", added}).hitDps == Approx(plain * 1.5));   // 50 Rating on average
    CHECK(skillWith("Test Bolt", {"Has Blur", added, "+50% Blur Effect"}, {{"blur rating", 60}}).hitDps ==
          Approx(plain * 1.9));
    // A line that only checks Blur is not scaled.
    CHECK(skillWith("Test Bolt", {"Has Blur", "+50% Blur Effect", "+20% additional damage while Blur is active"}).hitDps ==
          Approx(plain * 1.2));
}

TEST_CASE("Blur Rating over time: 100 on gain, -10 a second, only Valerie's refresh resets it (tlidb, owner)") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const char* added = "Blur gains an additional effect: +1% additional damage for each Blur Rating";
    const char* source = "Gains Blur when the supported skill deals Damage Over Time";
    const char* refresh = "Refreshes Blur upon gaining Blur. Interval: 1s";
    const char* afterEnds = "+25% additional damage for 3 s after Blur ends";
    // A source alone: 100 -> 0 over 10 s, gained again at once: 50 on average, ends every 10 s.
    CHECK(skillWith("Test Bolt", {source, added}).hitDps == Approx(plain * 1.5));
    CHECK(skillWith("Test Bolt", {source}).blurRating == Approx(50.0));
    CHECK(skillWith("Test Bolt", {source}).blurCycle == Approx(10.0));
    CHECK(skillWith("Test Bolt", {source, refresh}).blurRating == Approx(95.0));
    CHECK(skillWith("Test Bolt", {source, refresh}).blurCycle == Approx(1.0));
    CHECK(skillWith("Test Bolt", {source, refresh}).blurRefreshed);
    CHECK(skillWith("Test Bolt", {source, afterEnds}).hitDps == Approx(plain * (1.0 + 0.25 * 3.0 / 10.0)));
    // Valerie's refresh every 1 s: 100 -> 90, 95 on average. Each refresh counts as losing and gaining Blur (owner),
    // so "+25% for 3 s after Blur ends" is always up.
    CHECK(skillWith("Test Bolt", {source, refresh, added}).hitDps == Approx(plain * 1.95));
    CHECK(skillWith("Test Bolt", {source, refresh, afterEnds}).hitDps == Approx(plain * 1.25));
    // The refresh does nothing without a Blur source.
    CHECK(skillWith("Test Bolt", {refresh, added}).hitDps == Approx(plain));
    // "Gains Blur for 1 s after losing Blur" alone: an 11 s cycle, 500 / 11 = 45.5 on average ("for each Blur Rating"
    // counts whole points: 45).
    CHECK(skillWith("Test Bolt", {"Gains Blur for 1 s after losing Blur", added}).hitDps == Approx(plain * 1.45));
    // Config still sets the Rating.
    CHECK(skillWith("Test Bolt", {source, added}, {{"blur rating", 80}}).hitDps == Approx(plain * 1.8));
}

TEST_CASE("Block Chance feeds damage lines; the dummy never blocks (owner)") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    // Crosser / Last Stand: +2% additional damage per +3% Attack or Spell Block Chance, the two added together (owner,
    // 2026-11-01), up to +90%.
    const char* crosser = "For every +3% Attack or Spell Block Chance, +2% additional damage, up to +90%";
    CHECK(skillWith("Test Bolt", {crosser, "+30% Attack Block Chance", "+30% Spell Block Chance"}).hitDps ==
          Approx(plain * 1.4));
    CHECK(skillWith("Test Bolt", {crosser, "+300% Attack and Spell Block Chance"}).hitDps == Approx(plain * 1.9));
    // Silent Sentry Shield-style threshold: more than 60%, not 60% itself.
    const char* above = "+100% additional damage when Spell Block Chance is greater than 60%";
    CHECK(skillWith("Test Bolt", {above, "+60% Spell Block Chance"}).hitDps == Approx(plain));
    CHECK(skillWith("Test Bolt", {above, "+61% Spell Block Chance"}).hitDps == Approx(plain * 2.0));
    // Block triggers never fire.
    CHECK(skillWith("Test Bolt", {"When Blocking in the Holy Domain, +20% additional damage for 10s, up to +80%",
                                  "+80% Spell Block Chance"}).hitDps == Approx(plain));
}

TEST_CASE("Movement: Config standing still while attacking / moved recently (owner)") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    auto run = [&](std::vector<std::string> lines, std::vector<std::string> on, std::vector<std::string> off) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", lines}});
        build["config"]["flags"] = on;
        build["config"]["flags_off"] = off;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Standing still while attacking is on by default; "when moving" lines count only with it off.
    const char* still = "+50% additional damage while standing still";
    const char* moving = "+50% additional damage when moving";
    CHECK(run({still}, {}, {}).hitDps == Approx(plain * 1.5));
    CHECK(run({moving}, {}, {}).hitDps == Approx(plain));
    CHECK(run({still}, {}, {"standing still while attacking"}).hitDps == Approx(plain));
    CHECK(run({moving}, {}, {"standing still while attacking"}).hitDps == Approx(plain * 1.5));
    // Moved recently is on when the build reads it, and its lines are fully on (owner): the cap of 4 stacks.
    const char* recent = "+10% additional damage for every 8 m of movement made recently. Stacks up to 4 times.";
    CHECK(run({recent}, {}, {}).hitDps == Approx(plain * 1.4));
    CHECK(run({recent}, {}, {"moved recently"}).hitDps == Approx(plain));
    CHECK(skillWith("Test Bolt", {recent}, {{"metres moved recently", 16}}).hitDps == Approx(plain * 1.2));   // set: 2 steps
    // Movement Speed does not change it.
    CHECK(run({recent, "+100% Movement Speed"}, {}, {}).hitDps == Approx(plain * 1.4));
    // A Blessing gained by moving is at max while the player moved recently.
    const char* agility = "+100% chance to gain 1 stack of Agility Blessing per 2 m you move";
    CHECK(run({agility}, {}, {}).hitDps > plain);
    CHECK(run({agility}, {}, {"moved recently"}).hitDps == Approx(plain));
}

TEST_CASE("Enemy counts: the Elite dummy counts as 5 enemies (owner)") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const char* perEnemy = "+6% additional damage per enemy affected, stacking up to 8 times";
    CHECK(skillWith("Test Bolt", {perEnemy}).hitDps == Approx(plain * 1.30));   // 5 of the 8 stacks
    CHECK(skillWith("Test Bolt", {perEnemy}, {{"enemy count", 1}}).hitDps == Approx(plain * 1.06));
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {perEnemy}}});
    build["config"]["flags"] = nlohmann::json::array({"not fighting an elite"});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps == Approx(plain * 1.06));
}

TEST_CASE("A buff gained when casting is up casts per second x its duration of the time") {
    const SkillDpsResult plain = skillWith("Test Bolt", {});
    const double up = std::min(1.0, plain.castsPerSecond * 0.25);
    CHECK(skillWith("Test Bolt", {"Gains a buff when casting this skill: +40% additional damage for 0.25 s"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 0.4 * up)));
    CHECK(skillWith("Test Bolt", {"Gains a buff when casting this skill: +40% additional damage for 4 s"}).hitDps ==
          Approx(plain.hitDps * 1.4));
}

TEST_CASE("Swift Claw sits at max stacks with Numbed; Endless Frenzy reads Knockback distance (owner)") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const char* claw = "For every 4 stack(s) of Numbed inflicted on the enemy, +2% Movement Speed, +3% additional damage, and "
                       "+7% Feline Figure Area. Stacks up to 10 time(s). Lasts for 10 s";
    auto withFlags = [&](std::vector<std::string> lines, std::vector<std::string> flags) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", lines}});
        build["config"]["flags"] = flags;
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    CHECK(withFlags({claw}, {}) == Approx(plain));   // no Numbed
    CHECK(withFlags({claw}, {"numbed"}) / withFlags({}, {"numbed"}) == Approx(1.3));
    // +0.6% additional damage per +1% Knockback distance, up to 100 steps.
    const char* frenzy = "For every +1% Knockback distance, 0.6% additional damage and -0.1 Projectile Max Deviation Angle. "
                         "Stacks up to 100 time(s)";
    CHECK(skillWith("Test Bolt", {frenzy}).hitDps == Approx(plain));
    CHECK(skillWith("Test Bolt", {frenzy, "+50% Knockback distance"}).hitDps == Approx(plain * 1.3));
    CHECK(skillWith("Test Bolt", {frenzy, "+250% Knockback distance"}).hitDps == Approx(plain * 1.6));
}

TEST_CASE("Burning Heart and Excruciating Thunder: duration x Skill Effect Duration over a fixed cooldown (owner)") {
    auto run = [&](std::vector<std::string> pact, std::vector<std::string> gear = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", gear}});
        build["pactspirits"] = nlohmann::json::array({{{"name", "Melting Flames"}, {"lines", pact}}});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Test Bolt is Cold: converted to Fire it takes Burning Heart's debuff, 3 s of every 5 s.
    const char* toFire = "Converts 100% of Cold Damage to Fire Damage";
    const std::vector<std::string> heart = {"Covers targets within a 5m radius with flames and debuffs enemies within the area.",
                                            "Debuff: + 26% additional Fire Damage taken by the enemy for 3s.", "Cooldown: 5 s."};
    const double fire = run({}, {toFire}).hitDps;
    CHECK(run(heart, {toFire}).hitDps == Approx(fire * (1.0 + 0.26 * 3.0 / 5.0)));
    // Skill Effect Duration lengthens it (+50%: 4.5 s of 5 s); Cooldown Recovery Speed does not shorten the cooldown.
    CHECK(run(heart, {toFire, "+50% Skill Effect Duration"}).hitDps / run({}, {toFire, "+50% Skill Effect Duration"}).hitDps ==
          Approx(1.0 + 0.26 * 4.5 / 5.0));
    CHECK(run(heart, {toFire, "+100% Cooldown Recovery Speed"}).hitDps /
              run({}, {toFire, "+100% Cooldown Recovery Speed"}).hitDps ==
          Approx(1.0 + 0.26 * 3.0 / 5.0));
    CHECK(run(heart).hitDps == Approx(run({}).hitDps));   // Cold damage: no Fire debuff
    // Excruciating Thunder: a Lightning damage buff, 5 s of every 10 s.
    const char* toLightning = "Converts 100% of Cold Damage to Lightning Damage";
    const std::vector<std::string> thunder = {
        "Bestows the surging power of lightning to the pact holder, granting + 14% additional Lightning Damage and + 15% "
        "additional Max Damage for 5s.",
        "Cooldown: 10s."};
    const SkillDpsResult buffed = run(thunder, {toLightning});
    CHECK(buffed.hitDps > run({}, {toLightning}).hitDps);
    CHECK(run(thunder, {toLightning, "+100% Skill Effect Duration"}).hitDps > buffed.hitDps);   // 10 s of 10 s
}

TEST_CASE("Intimidated: +12% additional damage taken, scaled by Intimidating Effect") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    CHECK(skillWith("Test Bolt", {"Enemies within 12m are Intimidated"}).hitDps == Approx(plain * 1.12));
    CHECK(skillWith("Test Bolt", {"Enemies within 12m are Intimidated", "+50% Intimidating effect"}).hitDps ==
          Approx(plain * 1.18));
}

TEST_CASE("Frail: +15% Spell Damage taken, scaled by Frail Effect") {
    const char* frail = "Inflicts Frail when dealing Spell Damage";
    const double plain = skillWith("Test Bolt", {}).hitDps;
    // Test Bolt's other enemy debuffs (if any) add to Frail in one damage-taken bucket, so compare the two.
    const double base = skillWith("Test Bolt", {frail}).hitDps / plain;
    CHECK(base == Approx(1.15));
    CHECK(skillWith("Test Bolt", {frail, "+40% Frail Effect"}).hitDps == Approx(plain * 1.21));
}

TEST_CASE("Paralysis: +15% damage taken as its own multiplier, scaled by Paralysis and Crowd Control Effects") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const char* paralyze = "Upon inflicting damage, there is a 100% chance to paralyze it";
    CHECK(skillWith("Test Bolt", {paralyze}).hitDps == Approx(plain * 1.15));
    // Its own multiplier: Frail's +15% multiplies with it.
    CHECK(skillWith("Test Bolt", {paralyze, "Inflicts Frail when dealing Spell Damage"}).hitDps ==
          Approx(skillWith("Test Bolt", {"Inflicts Frail when dealing Spell Damage"}).hitDps * 1.15));
    // +20% + 30% effect: 15% x 1.5 = 22.5%.
    CHECK(skillWith("Test Bolt", {paralyze, "+20% inflicted Paralysis Effect", "+30% Crowd Control Effects for you and Followers"})
              .hitDps == Approx(plain * 1.225));
}

TEST_CASE("Deep Chill's nova: a 25% chance to hit again against Frozen enemies") {
    const char* nova = "There is a 25% chance for the supported skill to release a nova of secondary Icy Blades centered around "
                       "the target that always Penetrate upon defeating Frost-Sealed enemies or hitting Frost-Sealed Elites";
    auto run = [&](bool frozen, bool withNova, double sealUptime = -1.0) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        if (withNova) ring["lines"].push_back(nova);
        build["items"].push_back(ring);
        build["config"]["flags"] = frozen ? nlohmann::json::array({"frozen"}) : nlohmann::json::array();
        if (sealUptime >= 0.0) build["config"]["vars"] = {{"frost-seal uptime", sealUptime}};
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    // Owner: the secondary Icy Blades are effectively another hit, at most once per cast, and only while the target
    // is Frost-Sealed (1 s every 3 s; 1-bolt dummy test x1.085). Test Bolt fires one hit per cast.
    CHECK(run(true, true) == Approx(run(true, false) * (1.0 + 0.25 / 3.0)));
    CHECK(run(true, true, 1.0) == Approx(run(true, false) * 1.25));   // "frost-seal uptime" overrides
    CHECK(run(false, true) == Approx(run(false, false)));
}

TEST_CASE("Lucky damage and min/max damage change the average roll") {
    const double plain = skillWith("Test Spark", {}).averageHit;   // 0-300 rolls 150 on average
    CHECK(skillWith("Test Spark", {"Lucky Damage"}).averageHit == Approx(plain * 200.0 / 150.0));
    CHECK(skillWith("Test Spark", {"+50% additional Max Damage"}).averageHit == Approx(plain * 225.0 / 150.0));
    CHECK(skillWith("Test Spark", {"Lucky Damage", "+50% additional Max Damage"}).averageHit == Approx(plain * 2.0));
}

TEST_CASE("Blends and core talents: Very Lucky, Transition, Impermanence, two-handed base damage, Play Safe") {
    // Thrice Lucky (tlidb hover: "Roll damage three times and take the most favorable result"): 0-300 averages 225.
    const double spark = skillWith("Test Spark", {}).averageHit;
    CHECK(skillWith("Test Spark", {"[Thrice Lucky] Very Lucky Damage"}).averageHit == Approx(spark * 225.0 / 150.0));
    CHECK(skillWith("Test Spark", {"Very Lucky Damage", "Lucky Damage"}).averageHit == Approx(spark * 225.0 / 150.0));
    CHECK(skillWith("Test Spark", {"Very Lucky Damage", "Unlucky Damage"}).averageHit == Approx(spark));   // ASSUMED
    CHECK(skillWith("Test Ripple", {"Very Lucky Damage"}).dps == Approx(skillWith("Test Ripple", {}).dps * 1.25));

    // Transition: chance x bonus on average, +8% for each of its three lines.
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    for (const char* t : {"[Transition] When casting a skill, there is a 50% chance for that cast to deal +16% additional damage",
                          "When casting a skill, there is a 25% chance for that cast to deal +32% additional damage",
                          "When casting a skill, there is a 10% chance for that cast to deal +80% additional damage"})
        CHECK(skillWith("Test Bolt", {t}).hitDps == Approx(bolt * 1.08));

    // Impermanence on a 240-240 physical weapon: (0.1 + 1.8) / 2 of the roll; a Lightning spell is untouched.
    const char* imp = "[Impermanence] -90% additional Min Physical Damage, and +80% additional Max Physical Damage";
    CHECK(skillWith("Test Strike", {imp}).hitDps == Approx(skillWith("Test Strike", {}).hitDps * 0.95));
    CHECK(skillWith("Test Spark", {imp}).averageHit == Approx(spark));

    // "for Two-Handed Weapons": the "holding a two-handed weapon" Config switch.
    auto twoHanded = [](bool holding) {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Belt"}, {"name", "Test Belt"},
                                  {"lines", {"+10% additional Base Damage for Two-Handed Weapons"}}});
        if (holding) build["config"]["flags"] = {"holding a two-handed weapon"};
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    CHECK(twoHanded(true) == Approx(twoHanded(false) * 1.1));

    // Play Safe: Cast Speed bonuses also speed up the Spell Burst charge. 4 casts/s with +100% Cast Speed: a 1 s
    // recharge bursts every 4th cast (1/s) instead of every 8th.
    auto burstsPerSecond = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).spellBurstsPerSecond;
    };
    const char* playSafe = "[Play Safe] 100% of the bonuses and additional bonuses to Cast Speed is also applied to Spell "
                           "Burst Charge Speed";
    CHECK(burstsPerSecond({"+3 Max Spell Burst", "+100% Cast Speed"}) == Approx(0.5));
    CHECK(burstsPerSecond({"+3 Max Spell Burst", "+100% Cast Speed", playSafe}) == Approx(1.0));
    CHECK(burstsPerSecond({"+3 Max Spell Burst", "+100% additional Cast Speed", playSafe}) == Approx(1.0));
    // Cast Speed for the main skill only (Quick Decision) does not count (owner's in-game test): 4 casts/s, 2 s
    // recharge -> every 8th cast.
    {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+3 Max Spell Burst", playSafe}}});
        BuildState st = loadBuild(attackData(), build);
        for (Mod m : parseModLine("+100% Cast Speed for the supported skill").mods) {
            m.skillScope = "Test Bolt";
            st.mods.add(m);
        }
        const SkillDpsResult quick = calculateMainSkillDps(st);
        CHECK(quick.castsPerSecond == Approx(4.0));
        CHECK(quick.spellBurstsPerSecond == Approx(0.5));
    }
}

TEST_CASE("Blends and core talents: Fervor sources, Origin, inert lines and lines that need a model") {
    auto stat = [](const char* line) {
        const ParseResult r = parseModLine(line, "test");
        return r.ok && !r.mods.empty() ? r.mods[0].stat : std::string();
    };
    CHECK(stat("[Ambition] +100% chance to gain 10 Fervor rating on hit") == "FervorSource");
    CHECK(stat("Gains Fervor when there are enemies Nearby") == "FervorSource");
    CHECK(stat("+30% additional Origin of Spirit Magus Effect") == "OriginEffect");
    CHECK(stat("[Joined Force] Adds 60% of the damage of the Off-Hand Weapon to the final damage of the Main-Hand Weapon") ==
          "OffHandMerge");
    for (const char* line : {"[Joined Force] Off-Hand Weapons do not participate in Attacks while Dual Wielding",
                             "Enemies +20% Injury Buffer",
                             "[Centralize] Gains additional Fervor Rating equal to 25% of the current Fervor Rating on hit. "
                             "Cooldown: 0.3 s",
                             "Consumes half of current Fervor Rating when hit. -0.8% additional damage per 1 point consumed",
                             "[Resistance] +1% chance to avoidElemental Ailments for every 1% effective Erosion Resistance",
                             "[Rotted Taboo] Takes 100 True Damage when casting a skill. Interval: 0.1s"}) {
        const ParseResult r = parseModLine(line, "test");
        CHECK(r.ok);
        CHECK(r.inert);
    }
    // Command is worked out now (owner, 2026-11-03): the core talent's gain feeds the troops' Command (Build.cpp).
    CHECK(stat("+ 4 Command per second") == "CommandPerSecond");
    // Sentry lines read now (owner, 2026-10-30): Max Sentry Quantity, and Cast Speed for Sentry skills only places them.
    CHECK(stat("[Sentry] Max Sentry Quantity +1") == "MaxSentryQuantity");
    CHECK(parseModLine("+100% additional Cast Speed for Sentry Skills", "test").inert);
    // "Doubles Max Warcry Skill Effects" doubles the per-enemy stack cap (owner, 2026-11-01).
    CHECK(stat("[Formless] Doubles Max Warcry Skill Effects") == "DoubleMaxWarcryStacks");
    // Lines that already parsed are untouched by the Sentry ones.
    CHECK(stat("+25% additional Sentry Damage") == "Damage");
}

TEST_CASE("Cohesion boosts one use per second; Caged Fury follows its Config switch") {
    // Test Bolt casts 2 times a second, so half its casts get +40% additional Crit Rating (owner, 2026-10-28).
    const char* cohesion = "[Cohesion] +40% additional Critical Strike Rating for the next Main Skill used every 1 s";
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const double boosted = skillWith("Test Bolt", {"+40% additional Critical Strike Rating"}).hitDps;
    REQUIRE(boosted > plain);
    CHECK(skillWith("Test Bolt", {cohesion}).hitDps == Approx((plain + boosted) / 2));
    // Once a second or slower, every use gets it.
    CHECK(skillWith("Test Bolt", {cohesion, "-50% Cast Speed"}).hitDps ==
          Approx(skillWith("Test Bolt", {"+40% additional Critical Strike Rating", "-50% Cast Speed"}).hitDps));

    // Caged Fury: off by default (moved less than 12 m), so the damage line counts.
    auto fury = [](bool moved) {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Belt"}, {"name", "Test Belt"},
                                  {"lines", {"[Caged Fury] If you have moved 12m or more in the last 1s, +15% additional "
                                             "Attack Speed and +15% Movement Speed",
                                             "If you have moved less than 12m in the last 1s, +35% additional damage and "
                                             "+35% Physique"}}});
        if (moved) build["config"]["flags"] = {"moved 12 m in the last 1 s"};
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult still = fury(false), moving = fury(true);
    CHECK(still.hitDps / still.castsPerSecond == Approx(moving.hitDps / moving.castsPerSecond * 1.35));
    CHECK(moving.castsPerSecond == Approx(still.castsPerSecond * 1.15));
}

TEST_CASE("Immolating World: True Flame Immolation replaces the main skill, 233 per Blessing stack consumed") {
    // Owner, 2026-10-28: 233 per Focus or Tenacity stack consumed at level 20; each cast refills 2.5% of their max per
    // 1% Cooldown Recovery Speed, so 40% refills them fully and 20% half; only triggered.
    const char* replaces = "Replaces the Main Skill with Lv. 20 True Flame Immolation";
    const char* trigger = "Triggers a Main Skill once every 0.5 s while having at least 20 Max Blessing Stack(s). The "
                          "interval is affected by Cast Speed";
    // 10 max stacks of each Blessing: 30 for the trigger, 20 Focus and Tenacity to consume.
    auto run = [&](const char* recovery) {
        return skillWith("Test Bolt", {replaces, trigger, "+6 to Max Tenacity Blessing Stacks", "+6 to Max Focus Blessing Stacks",
                                       "+6 to Max Agility Blessing Stacks", recovery});
    };
    const SkillDpsResult full = run("+40% Cooldown Recovery Speed"), half = run("+20% Cooldown Recovery Speed");
    REQUIRE(full.hitDps > 0.0);
    CHECK(full.castsPerSecond == Approx(2.0));   // 30 max stacks: once every 0.5 s
    CHECK(full.hitDps == Approx(half.hitDps * 2.0));   // 20 stacks consumed against 10
    // Its Cold damage is all converted to Fire.
    bool converted = false;
    for (const auto& f : full.factors) converted = converted || f.name.find("Conversion") != std::string::npos;
    CHECK(converted);
}

TEST_CASE("Curses worded \"... taken by Cursed enemies\" and gear that supports the main skill") {
    // Scorch, Timid, Electrocute, Vulnerability: the same as Biting Cold's "Cursed enemies +39% ... taken".
    for (const char* line : {"+39% additional Fire Damage taken by Cursed enemies", "+39% additional Hit Damage taken by Cursed enemies",
                             "+39% additional Physical Damage taken by Cursed enemies"}) {
        const ParseResult r = parseModLine(line, "test");
        REQUIRE(r.ok);
        CHECK_FALSE(r.inert);
        CHECK(r.mods.at(0).stat.ends_with("DamageTaken"));
    }
    const ParseResult dot = parseModLine("+39% additional Damage Over Time taken by Cursed enemies", "test");
    CHECK_FALSE(dot.ok);
    // "Hit" damage taken counts for hits only.
    CHECK(parseModLine("+39% additional Hit Damage taken by Cursed enemies", "test").mods.at(0).stat == "HitDamageTaken");
    const ParseResult sup = parseModLine("Main Skill is supported by Lv. 39 Cataclysm", "test");
    REQUIRE(sup.ok);
    CHECK(sup.mods.at(0).stat == "SupportMainSkill");
    CHECK(sup.mods.at(0).value == 39);
    CHECK(sup.mods.at(0).group == "cataclysm");
}

TEST_CASE("Magmaskull: Affliction's extra Hit Fire Damage taken, scaled by Affliction Effect up to +160%") {
    // Owner, 2026-10-28: a flat +29% while the enemy has Affliction, scaled by Affliction Effect, capped at +160%.
    const char* fire = "Converts 100% of Cold Damage to Fire Damage";
    const char* afflict = "+30 Affliction inflicted per second";
    const char* skull = "Affliction gains an additional effect: + 29% additional Hit Fire Damage taken, up to +160%";
    const double plain = skillWith("Test Bolt", {fire, afflict}).hitDps;
    CHECK(skillWith("Test Bolt", {fire, afflict, skull}).hitDps == Approx(plain * 1.29));
    CHECK(skillWith("Test Bolt", {fire, afflict, skull, "+100% Affliction Effect"}).hitDps ==
          Approx(skillWith("Test Bolt", {fire, afflict, "+100% Affliction Effect"}).hitDps * 1.58));
    CHECK(skillWith("Test Bolt", {fire, afflict, skull, "+900% Affliction Effect"}).hitDps ==
          Approx(skillWith("Test Bolt", {fire, afflict, "+900% Affliction Effect"}).hitDps * 2.6));
    // No Affliction on the enemy, no bonus; a Cold hit is not Fire.
    CHECK(skillWith("Test Bolt", {fire, skull}).hitDps == Approx(skillWith("Test Bolt", {fire}).hitDps));
    CHECK(skillWith("Test Bolt", {afflict, skull}).hitDps == Approx(skillWith("Test Bolt", {afflict}).hitDps));
    CHECK(parseModLine("Changes the initially inflicted Affliction to 100", "test").mods.at(0).stat == "AfflictionInitial");
}

TEST_CASE("True Flame: 65% of Affliction's Damage Over Time taken bonus on Fire hits while the enemy is Ignited") {
    // Core talent (owner, 2026-10-28): a separate additional Fire Hit Damage multiplier.
    const char* fire = "Converts 100% of Cold Damage to Fire Damage";
    const char* afflict = "+30 Affliction inflicted per second";
    const char* base = "Adds 100 - 100 Base Ignite Damage";
    const char* chance = "+100% Ignite chance";
    const char* flame = "When an enemy is Ignited, 65% of the additional bonus to Damage Over Time taken from Affliction is "
                        "also applied to your Fire Hit Damage";
    const double plain = skillWith("Test Bolt", {fire, afflict, base, chance}).hitDps;
    CHECK(skillWith("Test Bolt", {fire, afflict, base, chance, flame}).hitDps == Approx(plain * 1.65));
    // Affliction Effect raises the bonus: +100% Affliction is +200% DoT taken, 65% of it is +130%.
    CHECK(skillWith("Test Bolt", {fire, afflict, base, chance, flame, "+100% Affliction Effect"}).hitDps ==
          Approx(skillWith("Test Bolt", {fire, afflict, base, chance, "+100% Affliction Effect"}).hitDps * 2.3));
    // Not Ignited, no Affliction, or a Cold hit: nothing.
    CHECK(skillWith("Test Bolt", {fire, afflict, flame}).hitDps == Approx(skillWith("Test Bolt", {fire, afflict}).hitDps));
    CHECK(skillWith("Test Bolt", {fire, base, chance, flame}).hitDps ==
          Approx(skillWith("Test Bolt", {fire, base, chance}).hitDps));
    CHECK(skillWith("Test Bolt", {afflict, base, chance, flame}).hitDps ==
          Approx(skillWith("Test Bolt", {afflict, base, chance}).hitDps));
}

TEST_CASE("Gemma's Cold Pulse: a fixed 200 Spell Cold hit at its triggers' rate, and its buffs") {
    // Owner's dummy tests (2026-11-01): 117 a hit on an empty character (200 x its own +20% x the dummy's 0.49), no
    // range, base 5% crit, +1 Cold Skill Level changes nothing; Frostbite and Cold Damage bonuses raise it.
    const char* trigger = "When dealing Cold Damage, triggers Cold Pulse at the enemy's location. Interval: 4 s";
    const char* faster = "-2 s Cold Pulse Interval";
    const char* bloom = "Upon inflicting Frostbite, additionally casts Cold Pulse at the Frostbitten target once. Interval: 2s "
                        "for the same target";
    const char* frost = "Inflicts Frostbite when Cold Pulse hits an enemy";
    const char* buff = "+20% additional Cold Damage for you and your Minions for 6 s when Cold Pulse hits an enemy";
    const char* dance = "Enemies +8% additional Cold Damage taken for every Cold Pulse hit they took recently. Lasts for 8 s. "
                        "Stacks up to 4 time(s).";
    const char* infusion = "-20% Cold Resistance for 6 s when Cold Pulse hits an enemy";
    const SkillDpsResult bolt = skillWith("Test Bolt", {});
    CHECK(bolt.coldPulseDps == 0.0);
    const SkillDpsResult pulsed = skillWith("Test Bolt", {trigger});
    REQUIRE(pulsed.coldPulseDps > 0.0);
    CHECK(pulsed.hitDps == Approx(bolt.hitDps));
    CHECK(pulsed.dps == Approx(bolt.dps + pulsed.coldPulseDps));
    // Rates: every 4 s, every 2 s with Dance of Frost, and Blooming Frost Flower's 1 per 2 s on top.
    CHECK(skillWith("Test Bolt", {trigger, faster}).coldPulseDps == Approx(pulsed.coldPulseDps * 2));
    CHECK(skillWith("Test Bolt", {trigger, faster, bloom}).coldPulseDps == Approx(pulsed.coldPulseDps * 4));
    // A fixed level: skill levels leave it alone.
    CHECK(skillWith("Test Bolt", {trigger, "+10 Spell Skill Level"}).coldPulseDps == Approx(pulsed.coldPulseDps));
    // Its own buff reaches it and the main skill (always up: a pulse every 4 s or sooner, the buff 6 s).
    const SkillDpsResult buffed = skillWith("Test Bolt", {trigger, buff});
    CHECK(buffed.coldPulseDps == Approx(pulsed.coldPulseDps * 1.2));
    CHECK(buffed.hitDps == Approx(bolt.hitDps * 1.2));
    // Its Frostbite (base rating 10) raises both.
    const SkillDpsResult frozen = skillWith("Test Bolt", {trigger, frost});
    CHECK(frozen.hitDps == Approx(bolt.hitDps * 1.1));
    CHECK(frozen.coldPulseDps == Approx(pulsed.coldPulseDps * 1.1));
    // Dance of Frost's stacks: the pulse hits of 8 s, 2 at one every 4 s, 4 (the max) at one every 2 s.
    CHECK(skillWith("Test Bolt", {trigger, dance}).hitDps == Approx(bolt.hitDps * 1.16));
    CHECK(skillWith("Test Bolt", {trigger, faster, dance}).hitDps == Approx(bolt.hitDps * 1.32));
    CHECK(skillWith("Test Bolt", {trigger, faster, bloom, dance}).hitDps == Approx(bolt.hitDps * 1.32));
    // Frigid Infusion: the dummy's 30% Cold Resistance down to 10%.
    CHECK(skillWith("Test Bolt", {trigger, infusion}).hitDps == Approx(bolt.hitDps * 0.9 / 0.7));
}

TEST_CASE("Gemma's Frostbite: Deepfreeze's upper limit, additional Frostbite Effect, the memory's rating per affliction") {
    // Owner, 2026-11-01. The bonus is 1 + rating/100 x Frostbite Effect; Deepfreeze lifts the 120 cap to 200; "-50%
    // additional Frostbite Effect" multiplies the effect; First Flake of Strange Snow adds 50 rating per type of
    // Crowd Control Effect, Ailment and Curse on the enemy (Frostbite once), the bonus up to 350, past the cap.
    const char* frost = "Inflicts Frostbite when dealing Hit Cold Damage";
    const char* rating = "+150 to Max Frostbite Rating";   // 160, Frozen in both cases below
    const char* deepfreeze = "Frostbite Rating can exceed its upper limit, up to 200";
    const char* halved = "-50% additional Frostbite Effect";
    const char* flake = "Each type of Crowd Control Effect, Ailment, and Curse afflicting an enemy is deemed to have 50 "
                        "additional Frostbite Rating, up to 350";
    const SkillDpsResult capped = skillWith("Test Bolt", {frost, rating});
    CHECK(capped.frostbiteRating == 120.0);
    const SkillDpsResult lifted = skillWith("Test Bolt", {frost, rating, deepfreeze});
    CHECK(lifted.frostbiteRating == 160.0);
    CHECK(lifted.hitDps == Approx(capped.hitDps * 2.6 / 2.2));
    CHECK(skillWith("Test Bolt", {frost, rating, deepfreeze, halved}).hitDps == Approx(capped.hitDps * 1.8 / 2.2));
    CHECK(skillWith("Test Bolt", {frost, rating, deepfreeze, halved, "+50% Frostbite Effect"}).hitDps ==
          Approx(capped.hitDps * 2.2 / 2.2));
    // Frostbite and Freeze: +100. Weaken (Fallen Starlight) and a Curse: +50 each. Seven types reach the 350 cap.
    const SkillDpsResult flaked = skillWith("Test Bolt", {frost, rating, deepfreeze, flake});
    CHECK(flaked.frostbiteRating == 260.0);
    CHECK(flaked.hitDps == Approx(capped.hitDps * 3.6 / 2.2));
    const char* weaken = "+50% chance to Weaken nearby enemies when triggering any skill";
    CHECK(skillWith("Test Bolt", {frost, rating, deepfreeze, flake, weaken}).frostbiteRating == 310.0);
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {frost, rating, deepfreeze, flake, weaken, "+100% chance to inflict Paralysis on hit"}}});
    build["config"]["flags"] = {"cursed", "slowed", "blinded", "taunted"};
    build["config"]["vars"] = {{"curses on enemy", 2}};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).frostbiteRating == 160.0 + 350.0);
    // Without Frostbite on the enemy it does nothing.
    CHECK(skillWith("Test Bolt", {flake, weaken}).frostbiteRating == 0.0);
}

TEST_CASE("Spell Tangle: 2 Tangles at base, + Max Tangle Quantity up to 4; Nether King's Tangle Damage per minion Life") {
    // Owner, 2026-11-01: each Tangle casts at your Cast Speed. Owner, 2026-11-02: 1 Tangle affects a target at a time
    // (more with "You can apply N additional Tangle(s) to enemies"), unless the Nether King's "Tangle attaches to Minions
    // instead of enemies" puts them on the build's minions, where all of them work.
    auto tangled = [](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object(),
                      bool minions = false, bool troop = false) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        build["skills"]["active"][0]["supports"] = {{{"name", "Spell Tangle"}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        if (minions) {
            build["skills"]["active"].push_back({{"name", "Test Magus"}});
            ring["lines"].push_back("Tangle attaches to Minions instead of enemies");
        }
        if (troop) build["skills"]["active"].push_back({{"name", "Test Troop"}});
        build["items"].push_back(ring);
        if (!vars.empty()) build["config"]["vars"] = vars;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = skillWith("Test Bolt", {});
    const SkillDpsResult one = tangled({});
    CHECK(plain.tangles == 1.0);
    CHECK(one.tangles == 1.0);
    CHECK(one.dps == Approx(plain.dps));
    CHECK(tangled({"+2 Max Tangle Quantity"}).tangles == 1.0);
    CHECK(tangled({"+2 Max Tangle Quantity", "You can apply 1 additional Tangle(s) to enemies"}).tangles == 2.0);
    // On minions: every Tangle works.
    const SkillDpsResult two = tangled({}, {}, true);
    CHECK(two.tangles == 2.0);
    CHECK(tangled({"+2 Max Tangle Quantity"}, {}, true).tangles == 4.0);
    CHECK(tangled({"+5 Max Tangle Quantity"}, {}, true).tangles == 4.0);
    CHECK(tangled({"+2 Max Tangle Quantity"}, {}, true).dps == Approx(two.dps * 2));
    // The line without minions in the build does nothing.
    CHECK(tangled({"Tangle attaches to Minions instead of enemies"}).tangles == 1.0);
    // Dormant Entanglement (tlidb): +40% additional Tangle Damage for each inactivated Tangle: 4 Tangles, 1 active, 3
    // inactive is +120%; on minions none is inactive.
    CHECK(tangled({"+2 Max Tangle Quantity", "Has Dormant Entanglement"}).dps ==
          Approx(tangled({"+2 Max Tangle Quantity"}).dps * 2.2));
    CHECK(tangled({"+2 Max Tangle Quantity", "Has Dormant Entanglement"}, {}, true).dps ==
          Approx(tangled({"+2 Max Tangle Quantity"}, {}, true).dps));
    CHECK(parseModLine("Has Dormant Entanglement").mods.at(0).stat == "DormantEntanglement");
    // "+1% additional Tangle Damage for every 80 Max Life the nearest Synthetic Troop Minion has, up to +130%": the
    // minion's Max Life is the Config's; Tangles only, and only with a Synthetic Troop skill slotted.
    const char* nether = "When Tangle casts a skill, +1% additional Tangle Damage for every 80 Max Life the nearest "
                         "Synthetic Troop Minion has, up to +130%";
    const SkillDpsResult withTroop = tangled({}, {}, false, true);
    CHECK(tangled({nether}, {{"synthetic troop max life", 8000}}, false, true).dps == Approx(withTroop.dps * 2.0));
    CHECK(tangled({nether}, {{"synthetic troop max life", 20000}}, false, true).dps == Approx(withTroop.dps * 2.3));
    CHECK(tangled({nether}, {}, false, true).dps == Approx(withTroop.dps));
    CHECK(tangled({nether}, {{"synthetic troop max life", 8000}}).dps == Approx(one.dps));
    CHECK(skillWith("Test Bolt", {nether}, {{"synthetic troop max life", 8000}}).dps == Approx(plain.dps));
}

TEST_CASE("Chromatic Shot build lines: Lightchaser's main attribute ratio, Intimidated on hit") {
    // Lightchaser (owner, 2026-11-01): 0.5% additional damage per main-stat point becomes 0.625%.
    const SkillDpsResult none = skillWith("Test Bolt", {"+200 Intelligence", "The base main attribute no longer additionally increases damage"});
    const SkillDpsResult plain = skillWith("Test Bolt", {"+200 Intelligence"});
    const SkillDpsResult light =
        skillWith("Test Bolt", {"+200 Intelligence", "+25% additional damage ratio granted by the supported skill's main attribute"});
    REQUIRE(plain.hitDps > none.hitDps);
    CHECK(light.hitDps / none.hitDps - 1.0 == Approx((plain.hitDps / none.hitDps - 1.0) * 1.25));
    // Intimidated (tlidb): +12% additional damage taken.
    CHECK(skillWith("Test Bolt", {"+200 Intelligence", "+100% chance to inflict Intimidated on hit"}).hitDps == Approx(plain.hitDps * 1.12));
    // Wings of Light: +29% Spell damage taken per Crowd Control type on an Intimidated enemy, up to 6, scaled by
    // Intimidating Effect (owner, 2026-11-02). Paralysis is one type; without Intimidated it gives nothing.
    const char* wings = "Intimidated gains an additional base effect: +29% additional Spell and Ailment Damage taken for "
                        "each type of crowd control effect the target is under. Stacks up to 6 times";
    const char* intimidate = "+100% chance to inflict Intimidated on hit";
    const char* paralyze = "+100% chance to inflict Paralysis on hit";
    CHECK(skillWith("Test Bolt", {"+200 Intelligence", intimidate, wings}).hitDps == Approx(plain.hitDps * 1.12));
    CHECK(skillWith("Test Bolt", {"+200 Intelligence", paralyze, wings}).hitDps == Approx(plain.hitDps * 1.15));
    CHECK(skillWith("Test Bolt", {"+200 Intelligence", intimidate, paralyze, wings}).hitDps ==
          Approx(plain.hitDps * 1.12 * 1.15 * 1.29));
    CHECK(skillWith("Test Bolt", {"+200 Intelligence", intimidate, paralyze, wings, "+50% Intimidating effect"}).hitDps ==
          Approx(plain.hitDps * 1.18 * 1.15 * 1.435));
    // Nether King's Divinity's gear-style trigger: "when you or your Minions deal damage" curses the dummy like
    // "upon dealing damage" (the test data's Timid: +39% additional Hit Damage taken).
    CHECK(skillWith("Test Bolt", {"+200 Intelligence", "Triggers Lv. 1 Timid Curse when you or your Minions deal damage to "
                                  "enemies. Cooldown: 0.2 s"}).hitDps == Approx(plain.hitDps * 1.39));
    // Warlock's Slow and Blind chances on hit are two more types (owner, 2026-11-01).
    CHECK(skillWith("Test Bolt", {"+200 Intelligence", intimidate, wings, "+5% chance to inflict Slow on hit",
                                  "+20% chance to Blind the target on hit"}).hitDps == Approx(plain.hitDps * 1.12 * 1.58));
}

TEST_CASE("Lines the inert keywords used to drop (audit 2026-11-02): enemy debuffs, crowd control, Minion-triggered curses") {
    const SkillDpsResult plain = skillWith("Test Bolt", {});
    // "by enemies within 10 m" / "by nearby enemies": the dummy in Proximity; typed ones need that type.
    CHECK(skillWith("Test Bolt", {"+14% additional Cold Damage taken by enemies within 10 m"}).hitDps == Approx(plain.hitDps * 1.14));
    CHECK(skillWith("Test Bolt", {"+14% additional Fire Damage taken by enemies within 10 m"}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {"+25% additional Attack Horizontal Projectile Damage taken by nearby enemies"}).hitDps ==
          Approx(plain.hitDps));
    // Impending at its 5 stacks.
    CHECK(skillWith("Test Bolt", {"Every 0.25 s, +6% additional damage taken for enemies within 10 m. Stacks up to 5 times"}).hitDps ==
          Approx(plain.hitDps * 1.3));
    // Six Crowd Control Effects at once (Frostbite +10% at rating 10, Paralysis +15%), each type +0.4%.
    const char* six = "Inflicts Paralysis, Blind, Weaken, Slow, Taunt, and Frostbite on hit";
    const char* perType = "For every type of crowd control effect the enemy has, you and your Minions deal 0.4% additional "
                          "damage to them";
    const SkillDpsResult cc = skillWith("Test Bolt", {six});
    CHECK(cc.hitDps == Approx(plain.hitDps * 1.15 * 1.1));
    CHECK(skillWith("Test Bolt", {six, perType}).hitDps == Approx(cc.hitDps * 1.024));
    // Vorax grafts: Intimidated (+12%), Paralysis and Weaken.
    CHECK(skillWith("Test Bolt", {"Adds Intimidated when you or Minions deal damage"}).hitDps == Approx(plain.hitDps * 1.12));
    CHECK(skillWith("Test Bolt", {"Inflicts Paralysis and Weaken when you or Minions deal damage"}).hitDps ==
          Approx(plain.hitDps * 1.15));
    CHECK(skillWith("Test Bolt", {"+30% chance to inflict Paralysis, Weaken, Slow, and Blind when you or Minions deal damage"}).hitDps ==
          Approx(plain.hitDps * 1.15));
    // Lucky and added damage "to your and your Minions'".
    CHECK(parseModLine("Your and Minions' damage gains Lucky").mods.at(0).stat == "LuckyDamage");
    CHECK(skillWith("Test Bolt", {"Adds 6 - 9 Cold Damage to your and your Minions' Attacks and Spells"}).hitDps > plain.hitDps);
    // A curse triggered by Minions' damage: only with a Summon skill in the build (the test data's Timid: +39%).
    const char* timid = "Triggers Lv. 20 Timid Curse when Minions deal damage to enemies. Cooldown: 0.2 s";
    CHECK(skillWith("Test Bolt", {timid}).hitDps == Approx(plain.hitDps));
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["skills"]["active"].push_back({{"name", "Test Magus"}});
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {timid}}});
    const SkillDpsResult withMagus = calculateMainSkillDps(loadBuild(attackData(), build));
    build["items"].back()["lines"] = nlohmann::json::array();
    CHECK(withMagus.hitDps == Approx(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps * 1.39));
}

TEST_CASE("A support's \"The supported skill gains the Fire Tag\" counts for the skill's level and its tag lines") {
    // Chromatic Shot: Condensed Cold's tag grant is on its card only, not in the canvas support's rolled lines.
    auto run = [](bool condensed) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        if (condensed)
            build["skills"]["active"][0]["supports"] = {
                {{"name", "Test Condensed Fire (Noble)"}, {"stars", 1}, {"lines", nlohmann::json::array()}}};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+3 Fire Skill Level"}}});
        return loadBuild(attackData(), build);
    };
    const BuildState plain = run(false), fire = run(true);
    CHECK((plain.main.tags & bit(SkillTag::Fire)) == 0);
    CHECK((fire.main.tags & bit(SkillTag::Fire)) != 0);
    CHECK(fire.skillLevels.at("Test Bolt") == plain.skillLevels.at("Test Bolt") + 3);
    for (const char* tag : {"Cold", "Fire", "Lightning", "Erosion"})
        CHECK(parseModLine(std::string("The supported skill gains the ") + tag + " Tag").inert);
}

TEST_CASE("Euphoria buffs worded otherwise (Ice Bond, Arcane Circle, Speed Phantom) and lines when having Hasten") {
    // Owner, 2026-11-02: Ice Bond is up all the time; Arcane Circle counts the dummy as 5 enemies; Speed Phantom's
    // stacks are Config "remnant stacks", 1 by default.
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const ParseResult ice = parseModLine("While the buff is active, the character's other skills +24% additional Cold Damage "
                                         "against Frostbitten enemies");
    REQUIRE(ice.ok);
    CHECK(ice.mods.at(0).stat == "Damage");
    CHECK(ice.mods.at(0).type == ModType::Additional);
    CHECK(ice.mods.at(0).conditions.at(0).flag == "frostbitten");
    const char* arcane = "Each buff grants 2.35% additional Spell Damage. Stacks up to 15 times.";
    CHECK(skillWith("Test Bolt", {arcane}).hitDps == Approx(plain * (1.0 + 0.0235 * 5)));
    CHECK(skillWith("Test Bolt", {arcane}, {{"enemy count", 20.0}}).hitDps == Approx(plain * (1.0 + 0.0235 * 15)));
    const char* remnant = "For every 1 stack(s) of Euphoria, 2.5% additional Spell Damage, up to 8 stacks, lasting for 1.2s";
    CHECK(skillWith("Test Bolt", {remnant}).hitDps == Approx(plain * 1.025));
    CHECK(skillWith("Test Bolt", {remnant}, {{"remnant stacks", 4.0}}).hitDps == Approx(plain * 1.1));
    CHECK(skillWith("Test Bolt", {remnant}, {{"remnant stacks", 12.0}}).hitDps == Approx(plain * 1.2));
    // "+8% Attack Speed, Cast Speed, and Movement Speed when having Hasten" counts while the build has Hasten.
    const char* when = "+8% Attack Speed, Cast Speed, and Movement Speed when having Hasten";
    CHECK(skillWith("Test Bolt", {"Has Hasten", when}).castsPerSecond > skillWith("Test Bolt", {"Has Hasten"}).castsPerSecond);
    CHECK(skillWith("Test Bolt", {when}).castsPerSecond == Approx(skillWith("Test Bolt", {}).castsPerSecond));
}

TEST_CASE("Precise: Safety in Numbers counts your minions and your follower as allies (owner, 2026-11-02)") {
    const ParseResult safety = parseModLine("+5% Aura Effect for each ally affected by the supported skill, stacking up to 7 time(s)");
    REQUIRE(safety.ok);
    REQUIRE(safety.mods.at(0).per);
    CHECK(safety.mods.at(0).per->var == "allies affected");
    CHECK(safety.mods.at(0).per->maxSteps == Approx(7));
    nlohmann::json build = attackBuild(false, false);
    CHECK(loadBuild(attackData(), build).config.var("allies affected").value_or(-1) == Approx(0));
    build["skills"]["active"].push_back({{"name", "Test Magus"}});
    CHECK(loadBuild(attackData(), build).config.var("allies affected").value_or(-1) == Approx(1));
    build["follower"] = {{"name", "Test Follower"}, {"player_lines", nlohmann::json::array()}};
    CHECK(loadBuild(attackData(), build).config.var("allies affected").value_or(-1) == Approx(2));
    build["config"]["vars"] = {{"allies affected", 5.0}};
    CHECK(loadBuild(attackData(), build).config.var("allies affected").value_or(-1) == Approx(5));
}

TEST_CASE("Dual wielding's +30% Attack Block reaches the defences, with the lines while Dual Wielding") {
    const Defences one = calculateDefences(loadBuild(attackData(), attackBuild(false, false)));
    const Defences two = calculateDefences(loadBuild(attackData(), attackBuild(true, false)));
    CHECK(two.attackBlock == Approx(one.attackBlock + constants::kDualWieldAttackBlock));
    CHECK(two.spellBlock == Approx(one.spellBlock));
    nlohmann::json build = attackBuild(true, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+10% Attack and Spell Block while Dual Wielding"}}});
    const Defences lined = calculateDefences(loadBuild(attackData(), build));
    CHECK(lined.attackBlock == Approx(two.attackBlock + 10.0));
    CHECK(lined.spellBlock == Approx(two.spellBlock + 10.0));
}

TEST_CASE("Second round of dropped lines (owner, 2026-11-02): Life/Mana states, Low Life enemies, resistances, stacks") {
    auto with = [](std::initializer_list<const char*> lines, const nlohmann::json& vars, std::initializer_list<const char*> on,
                   std::initializer_list<const char*> off, const std::string& skill = "Test Bolt") {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (!vars.empty()) build["config"]["vars"] = vars;
        for (const char* f : on) build["config"]["flags"].push_back(f);
        for (const char* f : off) build["config"]["flags_off"].push_back(f);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = skillWith("Test Bolt", {});
    const char* fullLife = "+35% additional damage when at Full Life";
    const char* lowLife = "+20% additional damage at Low Life";
    const char* notFullMana = "+40% additional Spell Damage when not at Full Mana";
    const char* lowMana = "+20% Spell Damage at Low Mana";
    const char* quickWits = "[Quick Wits] +25% additional Spell Damage when the Energy Shield is not low";
    // Nothing sealed or lost: Full Life and Full Mana, not Low; Energy Shield not low.
    CHECK(skillWith("Test Bolt", {fullLife}).hitDps == Approx(plain.hitDps * 1.35));
    CHECK(skillWith("Test Bolt", {lowLife}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {notFullMana}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {lowMana}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {quickWits}).hitDps == Approx(plain.hitDps * 1.25));
    // Full is at least 95% left (owner, 2026-11-02).
    CHECK(with({fullLife}, {{"life lost", 5.0}}, {}, {}).hitDps == Approx(plain.hitDps * 1.35));
    CHECK(with({fullLife}, {{"life lost", 6.0}}, {}, {}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {"+20% additional damage at Full Energy Shield"}).hitDps == Approx(plain.hitDps * 1.2));
    // 40% lost (or sealed): neither Full nor Low; over 65% lost leaves under 35%: Low Life (tlidb).
    CHECK(with({fullLife, lowLife}, {{"life lost", 40.0}}, {}, {}).hitDps == Approx(plain.hitDps));
    CHECK(with({fullLife, lowLife}, {{"life lost", 65.0}}, {}, {}).hitDps == Approx(plain.hitDps));
    CHECK(with({fullLife, lowLife}, {{"life lost", 70.0}}, {}, {}).hitDps == Approx(plain.hitDps * 1.2));
    // "Non-Full Life state will be considered as Low Life".
    CHECK(with({lowLife, "Non-Full Life state will be considered as Low Life"}, {{"life lost", 40.0}}, {}, {}).hitDps ==
          Approx(plain.hitDps * 1.2));
    // The Config switches override what the seals give.
    CHECK(with({fullLife}, {}, {}, {"full life"}).hitDps == Approx(plain.hitDps));
    CHECK(with({notFullMana, lowMana}, {}, {"low mana"}, {"full mana"}).hitDps == Approx(plain.hitDps * 1.4 * 1.2));
    CHECK(with({quickWits}, {}, {"low energy shield"}, {}).hitDps == Approx(plain.hitDps));

    // "Loses Fervor at Low Life": Fervor goes at Low Life, but a fixed rating stays (owner, 2026-11-02).
    const char* fervor = "Have Fervor";
    const char* loses = "Loses Fervor at Low Life";
    const double withFervor = with({fervor}, {{"life lost", 70.0}}, {}, {}).dps;
    REQUIRE(withFervor > plain.dps);
    CHECK(with({fervor, loses}, {{"life lost", 70.0}}, {}, {}).dps == Approx(plain.dps));
    CHECK(with({fervor, loses}, {{"life lost", 40.0}}, {}, {}).dps == Approx(withFervor));
    CHECK(with({fervor, loses, "Has 130 point(s) of fixed Fervor Rating"}, {{"life lost", 70.0}}, {}, {}).dps ==
          Approx(with({fervor, "Has 130 point(s) of fixed Fervor Rating"}, {{"life lost", 70.0}}, {}, {}).dps));

    // Minions inflict damaging ailments with a minion chance and base ailment damage, whatever their damage type (owner,
    // 2026-11-02): Warlock's "+6% chance for Minions to inflict Damaging Ailments" and the slate's base damage put Ignite,
    // Wilt and Trauma on the dummy, 3 more types for Dirty Tricks. Without base damage, or without minions, none.
    {
        auto summoned = [](std::initializer_list<const char*> lines, bool magus) {
            nlohmann::json build = attackBuild(false, false);
            build["skills"]["main"] = "Test Bolt";
            build["skills"]["active"][0]["name"] = "Test Bolt";
            if (magus) build["skills"]["active"].push_back({{"name", "Test Magus"}});
            nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
            for (const char* l : lines) ring["lines"].push_back(l);
            build["items"].push_back(ring);
            return calculateMainSkillDps(loadBuild(attackData(), build));
        };
        const char* dirty = "Upon inflicting damage, +12% additional Hit Damage (multiplies) for every type of Ailment the enemy has";
        const char* chance = "+18% chance for Minions to inflict Damaging Ailments";
        const char* base = "Adds 10 - 10 Base Ailment Damage to Minions(Max Active Divinity: 1)";
        const double none = summoned({dirty, chance}, true).hitDps;
        CHECK(summoned({dirty, chance, base}, true).hitDps == Approx(none * std::pow(1.12, 3)));
        CHECK(summoned({dirty, chance, base}, false).hitDps == Approx(summoned({dirty, chance}, false).hitDps));
        CHECK(parseModLine("+20% Ignite chance for Minions").mods.at(0).stat == "MinionAilmentChance");
    }

    // The enemy at Low Life: off, unless a trait deems it so or the Config says it is.
    const char* againstLow = "+12% additional damage against Low Life enemies";
    CHECK(skillWith("Test Bolt", {againstLow}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {againstLow, "Upon inflicting damage, deem this enemy to be at Low Life for 4.5 s. This "
                                              "effect's Cooldown for the same enemy: 10 s"}).hitDps == Approx(plain.hitDps * 1.12));
    CHECK(with({againstLow}, {}, {"enemy at low life"}, {}).hitDps == Approx(plain.hitDps * 1.12));

    // "For every 1% Lightning Resistance, ...": the uncapped total.
    const SkillDpsResult resisted = skillWith("Test Bolt", {"+100% Lightning Resistance"});
    REQUIRE(resisted.defences.lightning.total > 60.0);
    CHECK(skillWith("Test Bolt", {"+100% Lightning Resistance", "For every 1% Lightning Resistance, +1% Attack and Cast Speed, "
                                                                "up to +275%"}).dps ==
          Approx(resisted.dps * (1.0 + resisted.defences.lightning.total / 100.0)));

    // "Adds Elemental Damage equal to 1% of Max Energy Shield": the full amount as each of Fire, Cold and Lightning.
    const SkillDpsResult shield = skillWith("Test Bolt", {"+1000 Max Energy Shield"});
    REQUIRE(shield.defences.maxEnergyShield > 0.0);
    const std::string n = std::format("{:g}", shield.defences.maxEnergyShield / 100.0);
    const std::string fire = "Adds " + n + " - " + n + " Fire Damage to Attacks and Spells";
    const std::string cold = "Adds " + n + " - " + n + " Cold Damage to Attacks and Spells";
    const std::string lightning = "Adds " + n + " - " + n + " Lightning Damage to Attacks and Spells";
    CHECK(skillWith("Test Bolt", {"+1000 Max Energy Shield", "Adds Elemental Damage equal to 1% of Max Energy Shield to Attacks "
                                                             "and Spells"}).hitDps ==
          Approx(skillWith("Test Bolt", {"+1000 Max Energy Shield", fire.c_str(), cold.c_str(), lightning.c_str()}).hitDps));

    // Juggernaut's 10 stacks add up: -100% Armor, 20% Elemental and Erosion Resistance.
    const ParseResult jug = parseModLine("[Juggernaut] -10% additional Armor and -2% Elemental and Erosion Resistance for enemies "
                                         "on Critical Strike for 8 s. Stacks up to 10 times");
    REQUIRE(jug.ok);
    REQUIRE(jug.mods.size() == 2);
    CHECK(jug.mods[0].stat == "EnemyArmor");
    CHECK(jug.mods[0].value == Approx(-100.0));
    CHECK(jug.mods[1].stat == "Penetration");
    CHECK(jug.mods[1].value == Approx(20.0));

    // Discord of the Second Will: every Crowd Control effect it picks from (Frostbite +10%, Paralysis +15%).
    CHECK(skillWith("Test Bolt", {"[Discord of the Second Will] When dealing damage, inflicts a random crowd control effect "
                                  "(except Freeze and Knockback), prioritizing effects that have not yet been inflicted. "
                                  "Interval: 1s"}).hitDps == Approx(plain.hitDps * 1.15 * 1.1));
    // Tendonslicer's debuff: an additional multiplier.
    CHECK(skillWith("Test Bolt", {"When the supported skill deals damage, there is a 50% chance to inflict a debuff: +10% damage "
                                  "taken by the enemy from the supported skill for 4 s"}).hitDps == Approx(plain.hitDps * 1.1));

    // Wilt's per-stack debuff: the engine's Wilt stacks (whole ones), multiplying; Config "wilt stacks" sets them.
    const char* wiltBase = "Adds 10 - 30 Base Wilt Damage";
    const char* wiltChance = "+100% Wilt chance";
    const char* perWilt = "Upon inflicting damage, +2% additional damage taken (multiplies) for enemies for each stack of Wilt "
                          "they have. Stacks up to 30 time(s)";
    const SkillDpsResult wilted = skillWith("Test Strike", {wiltBase, wiltChance});
    double wiltStacks = 0.0;
    for (const AilmentDps& a : wilted.ailments)
        if (a.name == "wilt") wiltStacks = a.stacks;
    REQUIRE(wiltStacks >= 1.0);
    CHECK(skillWith("Test Strike", {wiltBase, wiltChance, perWilt}).hitDps ==
          Approx(wilted.hitDps * std::pow(1.02, std::floor(wiltStacks))));
    CHECK(skillWith("Test Strike", {wiltBase, wiltChance, perWilt}, {{"wilt stacks", 10.0}}).hitDps ==
          Approx(wilted.hitDps * std::pow(1.02, 10.0)));
    // Trauma's: Hit Physical Damage taken per stack.
    CHECK(skillWith("Test Strike", {"+12% additional Hit Physical Damage taken for every stack of Trauma the enemy has, up to +60%"},
                    {{"trauma stacks", 1.0}}).hitDps == Approx(skillWith("Test Strike", {}).hitDps * 1.12));
    // Deterioration's: Deterioration Damage per stack on the enemy, up to 8.
    const SkillDpsResult rot = skillWith("Test Rot", {"+50% Deterioration Chance"}, {{"deterioration stacks", 5.0}});
    REQUIRE(rot.deteriorationDps > 0.0);
    CHECK(skillWith("Test Rot", {"+50% Deterioration Chance", "+10% additional Deterioration Damage taken per stack of "
                                 "Deterioration the enemy has. Stacks up to 8 time(s)"},
                    {{"deterioration stacks", 5.0}}).deteriorationDps == Approx(rot.deteriorationDps * 1.5));
}

TEST_CASE("An Igniting build keeps the enemy Ignited for lines against Ignited enemies") {
    // Warlord's nodes (owner, 2026-10-29, Mia's tree). ASSUMED: her own Ignite keeps the dummy Ignited.
    const char* fire = "Converts 100% of Cold Damage to Fire Damage";
    const char* base = "Adds 100 - 100 Base Ignite Damage";
    const char* chance = "+100% Ignite chance";
    const char* infiltrate = "Inflicts Fire Infiltration when dealing Fire Damage to Ignited enemies";
    const char* pen = "+6% Fire Penetration against Ignited enemies";
    const double plain = skillWith("Test Bolt", {fire, base, chance}).hitDps;
    // Fire Infiltration: +13% additional Fire Damage taken.
    CHECK(skillWith("Test Bolt", {fire, base, chance, infiltrate}).hitDps == Approx(plain * 1.13));
    CHECK(skillWith("Test Bolt", {fire, base, chance, pen}).hitDps > plain);
    // No Ignite (no base Ignite damage): neither line counts.
    CHECK(skillWith("Test Bolt", {fire, chance, infiltrate}).hitDps == Approx(skillWith("Test Bolt", {fire, chance}).hitDps));
    CHECK(skillWith("Test Bolt", {fire, chance, pen}).hitDps == Approx(skillWith("Test Bolt", {fire, chance}).hitDps));
}

TEST_CASE("Gear-triggered curses, Grudge's Paralysis, Mystic Spread and the Sage build's other lines") {
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    // Depicted Ward Ring: the curse is on the dummy, scaled by Curse Effect.
    const char* timid = "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 0.2 s";
    CHECK(skillWith("Test Bolt", {timid}).hitDps == Approx(bolt * 1.39));
    CHECK(skillWith("Test Bolt", {timid, "+100% Curse Effect"}).hitDps == Approx(bolt * 1.78));
    // It stays at its stated level: no level mods raise it (owner, 2026-10-29).
    CHECK(skillWith("Test Bolt", {timid, "+10 Spell Skill Level", "+2 to All Skills' Levels"}).hitDps /
              skillWith("Test Bolt", {"+10 Spell Skill Level", "+2 to All Skills' Levels"}).hitDps ==
          Approx(1.39));
    // Grudge: Paralysis only on a Cursed target.
    const char* grudge = "When the supported skill deals damage to a Cursed target, there is a +40% chance to Paralyze it";
    CHECK(skillWith("Test Bolt", {grudge}).hitDps == Approx(bolt));
    CHECK(skillWith("Test Bolt", {timid, grudge}).hitDps == Approx(bolt * 1.39 * 1.15));
    // Mystic Spread: +14% additional Spell Damage per stack, multiplying (owner, 2026-10-31: its tooltip says so), 1 + the
    // follower's Max Spell Burst held (owner: +3 keeps the 4-stack max; the app writes it as "follower max spell burst"),
    // the Config sets them.
    const char* mystic = "Grants 1 stack of Mystic Spread to allies when casting this skill. There is a 50% chance for allies "
                         "within this skill's area to gain 1 additional stack of Mystic Spread for each stack of Spell Burst "
                         "this unit consume";
    CHECK(skillWith("Test Bolt", {mystic}).hitDps == Approx(bolt * 1.14));
    CHECK(skillWith("Test Bolt", {mystic}, {{"follower max spell burst", 1.0}}).hitDps == Approx(bolt * 1.14 * 1.14));
    CHECK(skillWith("Test Bolt", {mystic}, {{"follower max spell burst", 3.0}}).hitDps == Approx(bolt * std::pow(1.14, 4)));
    CHECK(skillWith("Test Bolt", {mystic}, {{"follower max spell burst", 5.0}}).hitDps == Approx(bolt * std::pow(1.14, 4)));
    CHECK(skillWith("Test Bolt", {mystic}, {{"mystic spread stacks", 2.0}}).hitDps == Approx(bolt * 1.14 * 1.14));
    CHECK(skillWith("Test Strike", {mystic}).hitDps == Approx(skillWith("Test Strike", {}).hitDps));
    // The follower's Spell Aggression reaches you.
    CHECK(parseModLine("The Follower and allies have Spell Aggression", "test").mods.at(0).stat == "GainSpellAggression");
    auto stats = [](const char* line) {
        std::string out;
        for (const Mod& m : parseModLine(line, "test").mods) out += m.stat + " ";
        return out;
    };
    CHECK(stats("+30% Infiltration Effect taken by enemies for 4 s when the supported skill deals damage") ==
          "FireInfiltrationEffect ColdInfiltrationEffect LightningInfiltrationEffect ");
    CHECK(stats("+25 Affliction Per Second if the supported skill has dealt damage recently") == "AfflictionPerSecond ");
    // A minion line: only for Affliction the minions inflict, nothing for yours (owner, 2026-10-29).
    CHECK(parseModLine("+8 Affliction inflicted per second by Minions", "test").inert);
    CHECK(stats("When the supported skill deals Damage Over Time, it inflicts 8 Affliction on the enemy. Effect Cooldown: 1 s") ==
          "AfflictionPerSecond ");
    CHECK(stats("Affliction grants an additional 45.5% effect to the supported skill") == "AfflictionEffect ");
    // Cataclysm's even levels have a "+": "+36%" at Lv. 20, "+46%" at Lv. 40.
    CHECK(stats("Affliction grants an additional +46% effect to the supported skill") == "AfflictionEffect ");
    CHECK(parseModLine("Affliction grants an additional +36% effect to the supported skill", "test").mods.at(0).value == 36.0);
    CHECK(stats("+4% additional Ailment Damage dealt by Area Skills when there are at least 5 enemies within 10 m") ==
          "AilmentDamage ");
    CHECK(stats("Gains Blur per 5 stacks of Wilt inflicted") == "BlurSource ");
    for (const char* line : {"Always attempts to trigger the supported skill. Interval: 0.2s",
                             "+10% chance to be Ignited when you are hit by a Cursed enemy",
                             "41.75% Blinding Duration caused by the supported skill",
                             "+40% Ignite Chance against enemies that haven't been Ignited"}) {
        const ParseResult r = parseModLine(line, "test");
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Unlucky damage, Fire Infiltration, Cannot inflict, and conditions on ailments, weapons and triggers") {
    // Unlucky keeps the lower roll: 0-300 averages 100; with Lucky too they cancel (ASSUMED, as for crits).
    const double spark = skillWith("Test Spark", {}).averageHit;
    CHECK(skillWith("Test Spark", {"Unlucky Damage"}).averageHit == Approx(spark * 100.0 / 150.0));
    CHECK(skillWith("Test Spark", {"Unlucky Damage", "Lucky Damage"}).averageHit == Approx(spark));
    // Fire Infiltration (in-game tooltip): +13% additional Fire Damage taken, scaled by its effect.
    const char* toFire = "Converts 100% of Physical Damage to Fire Damage";
    const double fire = skillWith("Test Strike", {toFire}).hitDps;
    CHECK(skillWith("Test Strike", {toFire, "Inflicts Fire Infiltration on hit"}).hitDps == Approx(fire * 1.13));
    CHECK(skillWith("Test Strike", {toFire, "Inflicts Fire Infiltration on hit", "+100% Fire Infiltration Effect"}).hitDps ==
          Approx(fire * 1.26));
    CHECK(skillWith("Test Strike", {"Inflicts Fire Infiltration on hit"}).hitDps == Approx(skillWith("Test Strike", {}).hitDps));
    // Lightning Infiltration (in-game tooltip): the same +13% for Lightning Damage.
    const double sparkHit = skillWith("Test Spark", {}).hitDps;
    CHECK(skillWith("Test Spark", {"Inflicts Lightning Infiltration on hit"}).hitDps == Approx(sparkHit * 1.13));
    CHECK(skillWith("Test Spark", {"Inflicts Lightning Infiltration on hit", "+100% Lightning Infiltration Effect"}).hitDps ==
          Approx(sparkHit * 1.26));
    // "to enemies with Elemental Ailments": only while the target has one (Frostbite here); "Cannot inflict
    // Frostbite" takes it away.
    const char* frostbite = "Inflicts Frostbite when dealing Hit Cold Damage";
    const char* elemental = "+20% additional Elemental Damage to enemies with Elemental Ailments";
    const SkillDpsResult bitten = skillWith("Test Bolt", {frostbite});
    CHECK(skillWith("Test Bolt", {frostbite, elemental}).hitDps == Approx(bitten.hitDps * 1.2));
    CHECK(skillWith("Test Bolt", {elemental}).hitDps == Approx(skillWith("Test Bolt", {}).hitDps));
    CHECK(skillWith("Test Bolt", {frostbite, "Cannot inflict Frostbite"}).hitDps == Approx(skillWith("Test Bolt", {}).hitDps));
    // "when unarmed" needs no weapon; "when no enemies are nearby" is off against the dummy; a manually used skill is
    // one not triggered.
    const double strike = skillWith("Test Strike", {}).hitDps;
    CHECK(skillWith("Test Strike", {"+25% additional damage when unarmed"}).hitDps == Approx(strike));
    CHECK(skillWith("Test Strike", {"+30% additional Attack Damage when no enemies are nearby"}).hitDps == Approx(strike));
    CHECK(skillWith("Test Strike", {"+30% additional damage for manually used supported skill"}).hitDps == Approx(strike * 1.3));
}

TEST_CASE("Nearby (6 m) and Proximity (4 m) are assumed unless the Config says the player stands further away") {
    // Owner, 2026-10-28.
    auto run = [](std::initializer_list<const char*> lines, std::initializer_list<const char*> flags) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        for (const char* f : flags) build["config"]["flags"].push_back(f);
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const double plain = run({}, {});
    const char* taken = "+20% additional damage taken by Nearby enemies";
    CHECK(run({taken}, {}) == Approx(plain * 1.2));
    CHECK(run({taken}, {"not nearby the enemy"}) == Approx(plain));
    CHECK(run({"+15% additional Attack Damage dealt to Nearby enemies"}, {}) == Approx(plain * 1.15));
    // "when no enemies are Nearby / in Proximity" only counts from further away; out of Nearby is out of Proximity.
    const char* far = "+20% additional Attack Damage when no enemies are Nearby";
    const char* outside = "+20% additional Attack Damage when no enemies are in Proximity";
    CHECK(run({far}, {}) == Approx(plain));
    CHECK(run({far}, {"not nearby the enemy"}) == Approx(plain * 1.2));
    CHECK(run({outside}, {"not in proximity of the enemy"}) == Approx(plain * 1.2));
    CHECK(run({outside}, {"not nearby the enemy"}) == Approx(plain * 1.2));
    CHECK(run({far}, {"not in proximity of the enemy"}) == Approx(plain));
    // "when an Elite is Nearby" needs both the Elite and the distance.
    const char* elite = "+30% additional damage when an Elite is Nearby";
    CHECK(run({elite}, {}) == Approx(plain * 1.3));
    CHECK(run({elite}, {"not nearby the enemy"}) == Approx(plain));
    CHECK(run({elite}, {"not fighting an elite"}) == Approx(plain));
    // A check for one enemy: the dummy is that enemy (owner), while nearby.
    const char* lone = "+65% additional damage when there is only 1 enemy nearby";
    CHECK(run({lone}, {}) == Approx(plain * 1.65));
    CHECK(run({lone}, {"not nearby the enemy"}) == Approx(plain));
    // Long Shot: "no enemies nearby" fails while the dummy is nearby; from further away Fervor's additional effects
    // (not its basic Crit Rating) are +60% stronger: +75% at 100 Fervor Rating becomes +120%.
    const char* extra = "Fervor gains an additional base effect: +3% additional Attack Damage for every 4 Fervor Rating";
    const char* longShot = "When there are no enemies nearby, Fervor's effect on the supported skill additionally +60% "
                           "(does not apply to the basic effects of Fervor)";
    const double away = run({extra}, {"fervor", "not nearby the enemy"});
    CHECK(run({extra, longShot}, {"fervor", "not nearby the enemy"}) == Approx(away * 2.2 / 1.75));
    CHECK(run({extra, longShot}, {"fervor"}) == Approx(run({extra}, {"fervor"})));
    // Solar Ring / Corona (owner, 2026-10-30): the dummy is inside it, taking +40% / +60% additional damage, and counts
    // as within 3 m of you whatever the distance switches say; Config "enemy outside the solar ring" turns both off.
    CHECK(run({"Solar Ring"}, {}) == Approx(plain * 1.4));
    CHECK(run({"Corona"}, {}) == Approx(plain * 1.6));
    CHECK(run({"Solar Ring", taken}, {"not nearby the enemy"}) == Approx(plain * 1.4 * 1.2));
    CHECK(run({"Solar Ring", outside}, {"not in proximity of the enemy"}) == Approx(plain * 1.4));
    CHECK(run({"Solar Ring", taken}, {"not nearby the enemy", "enemy outside the solar ring"}) == Approx(plain));
}

TEST_CASE("Damage gained as another type is added on top and scaled by both types") {
    // Physical attack: the gained fire meets resistance and non-physical armor (0.7 x 0.7) instead of
    // 50% physical armor.
    const double plain = withLines({}).hitDps;
    CHECK(withLines({"Adds 50% of Physical Damage as Fire Damage"}).hitDps == Approx(plain * (1 + 0.5 * 0.49 / 0.5)));
    CHECK(withLines({"Adds 50% of Physical Damage as Fire Damage", "+100% additional Fire Damage"}).hitDps ==
          Approx(plain * (1 + 2 * 0.5 * 0.49 / 0.5)));
    CHECK(withLines({"Adds 50% of Physical Damage as Fire Damage", "+100% additional Physical Damage"}).hitDps ==
          Approx(plain * 2 * (1 + 0.5 * 0.49 / 0.5)));
    // Increased mods of both types, in one bucket (owner's sheet test: +81% Physical with +157% damage and +43%
    // Fire): physical 1 + 1 + 0.5, the gained fire 1 + 1 + 0.5 + 0.5.
    CHECK(withLines({"Adds 50% of Physical Damage as Fire Damage", "+100% damage", "+50% Physical Damage", "+50% Fire Damage"})
              .hitDps == Approx(plain * (2.5 + 0.5 * 3.0 * 0.49 / 0.5)));
    // Cold spell: fire meets the same mitigation as cold.
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    CHECK(skillWith("Test Bolt", {"Adds 50% of Cold Damage as Fire Damage"}).hitDps == Approx(bolt * 1.5));
    CHECK(skillWith("Test Bolt", {"Adds 50% of Cold Damage as Fire Damage", "+100% additional Fire Damage"}).hitDps ==
          Approx(bolt * 2.0));
}

TEST_CASE("Conversions from gear and talents apply to attacks and spells") {
    // Physical attack converted to cold: resistance and non-physical armor (0.7 x 0.7) instead of 50% armor.
    const double plain = withLines({}).hitDps;
    CHECK(withLines({"Converts 100% of Physical Damage to Cold Damage"}).hitDps == Approx(plain * 0.49 / 0.5));
    // Mods of the original type still apply, increased and additional (owner's sheet tests).
    CHECK(withLines({"Converts 100% of Physical Damage to Cold Damage", "+100% additional Physical Damage"}).hitDps ==
          Approx(plain * 2 * 0.49 / 0.5));
    CHECK(withLines({"Converts 100% of Physical Damage to Cold Damage", "+100% Physical Damage"}).hitDps ==
          Approx(plain * 2 * 0.49 / 0.5));
    // Cold spell, half converted to fire: +50% increased Cold reaches both halves, +100% Fire only the fire half
    // (in the same bucket), +100% additional Cold both halves, +100% additional Fire only the fire half.
    const double bolt = skillWith("Test Bolt", {"+50% Cold Damage"}).hitDps;   // x1.5
    CHECK(skillWith("Test Bolt", {"+50% Cold Damage", "Converts 50% of Cold Damage to Fire Damage"}).hitDps == Approx(bolt));
    CHECK(skillWith("Test Bolt", {"+50% Cold Damage", "Converts 50% of Cold Damage to Fire Damage", "+100% Fire Damage"}).hitDps ==
          Approx(bolt / 1.5 * (0.5 * 1.5 + 0.5 * 2.5)));
    CHECK(skillWith("Test Bolt", {"+50% Cold Damage", "Converts 50% of Cold Damage to Fire Damage", "+100% additional Cold Damage",
                                  "+100% additional Fire Damage"})
              .hitDps == Approx(bolt / 1.5 * (0.5 * 1.5 * 2 + 0.5 * 1.5 * 2 * 2)));
    // A mod for both types counts once, not once per type (owner: +81% Elemental on Chain Lightning's lightning->cold
    // raised the bucket by 81, not 162).
    const double plainBolt = skillWith("Test Bolt", {}).hitDps;
    CHECK(skillWith("Test Bolt", {"Converts 100% of Cold Damage to Fire Damage", "+50% Elemental Damage"}).hitDps ==
          Approx(plainBolt * 1.5));
}

TEST_CASE("Youga build without Biting Cold matches the curse-off prediction") {
    nlohmann::json build = youga();
    auto& active = build["skills"]["active"];
    for (auto it = active.begin(); it != active.end(); ++it) {
        if ((*it)["name"] == "Biting Cold") {
            active.erase(it);
            break;
        }
    }
    SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), build));
    describe(r);
    CHECK(r.dps == Approx(3.502e12).epsilon(0.005));   // hand calculation 3.631T, plus Deep Chill's nova while Frost-Sealed,
                                                        // less Freeze in Ailment Termination's count (3.82T until 2026-11-08)
}

TEST_CASE("Extra modifier lines count like any other source") {
    nlohmann::json build = youga();
    const double before = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    build["extra_lines"] = {"+100% additional damage"};
    const BuildState b = loadBuild(gameData(), build);
    CHECK(calculateMainSkillDps(b).dps == Approx(before * 2));
    CHECK(std::any_of(b.lines.begin(), b.lines.end(), [](const LineReport& l) { return l.source == "Extra modifiers" && l.ok; }));
}

TEST_CASE("Artificial Moon base trait affixes come only with the base trait at level 5") {
    auto moonLines = [](int baseLevel) {
        nlohmann::json build = youga();
        build["traits"]["nodes"][0]["level"] = baseLevel;
        int count = 0;
        for (const LineReport& l : loadBuild(gameData(), build).lines)
            if (l.source == "Trait: I Am the Ultimate One" &&
                (l.line == "Artificial Moon:" || l.line.find("for every +1 to Max Sentry Quantity") != std::string::npos))
                ++count;
        return count;
    };
    REQUIRE(youga()["traits"]["nodes"][0].value("name", "") == "I Am the Ultimate One");
    CHECK(moonLines(1) == 0);
    CHECK(moonLines(4) == 0);
    CHECK(moonLines(5) == 3);   // the label and its two affixes
}

TEST_CASE("Memory Revival lines that open the base trait slot are recognised") {
    for (const char* line : {"Base Traits now have Base Trait slots that can be installed with a Rare or lower Origin Memory. "
                             "Base Stats and the value of Random Affixes of the Memory installed in this slot: -32%",
                             "Base Traits now have Special Memory slots that can be installed with an Ultimate or lower Origin "
                             "Memory. Reduces the Base Stats and the value of Random Affixes of Memories installed in this slot by 60%",
                             "Base Traits gain additional affixes upon reaching max level", "Artificial Moon:"}) {
        const ParseResult r = parseModLine(line);
        INFO(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Board-adjusted slate lines replace a slate's own lines; core talents take the slate's effect") {
    const double base = calculateMainSkillDps(loadBuild(gameData(), youga())).dps;
    nlohmann::json build = youga();
    build["slates"].push_back({{"name", "Boosted"}, {"cell", {0, 2}}, {"lines", {"+1000% damage"}}, {"effective_lines", nlohmann::json::array()}});
    CHECK(calculateMainSkillDps(loadBuild(gameData(), build)).dps == Approx(base));
    build["slates"].back()["effective_lines"] = {"+10% damage"};
    const double boosted = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    CHECK(boosted > base);
    CHECK(boosted < base * 1.2);
}

TEST_CASE("Only slates on the board count; others are listed as inactive") {
    nlohmann::json build = youga();
    const double placed = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    build["slates"][0].erase("cell");   // Pedigree of Gods taken off the board, still in the slate list
    const BuildState b = loadBuild(gameData(), build);
    CHECK(calculateMainSkillDps(b).dps < placed * 0.5);
    CHECK(std::any_of(b.lines.begin(), b.lines.end(), [](const LineReport& l) {
        return l.source == "Slate: Pedigree of Gods" && l.error == "inactive: not on the board";
    }));
    nlohmann::json removed = youga();
    removed["slates"].erase(removed["slates"].begin());
    CHECK(calculateMainSkillDps(b).dps == Approx(calculateMainSkillDps(loadBuild(gameData(), removed)).dps));
}

TEST_CASE("Nether King board lines are recognised") {
    for (const char* line : {"When Judgment is active, +5% Effect Increase Multiplier for Divinity Slate along the connecting line",
                             "When Contamination is active, +12% Projection Effect for all Divinity Slate (Max Divinity Effect: 1)",
                             "When Contamination is active, diagonally adjacent spaces are also within its effect area (Max Active Divinity: 1)[Autocracy]",
                             "When Judgment is active, for every 1 Divinity Slate along the connecting line, gain:",
                             "When Banishment is active, for every 1 non-adjacent Divinity Slate, gains:"}) {
        const ParseResult r = parseModLine(line);
        INFO(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Combo: Starter 1, Starter 2 and Finisher in turn; the Finisher hits once more per Combo Point") {
    // At 100% weapon damage a hit is 240 x 0.5 armor x 1.0375 crit; 1.8 attacks/s before a stage's own speed.
    const double per100 = 120 * 1.0375, t = 1.0 / 1.8;
    // Starter 1: 200%. Starter 2: 4 hits of 50%, -50% additional attack speed. Finisher: 100% x (1 + 2 points)
    // x (1 + 30% Amplification per point consumed). "When this skill is triggered" never holds for the main skill.
    const SkillDpsResult r = skillWith("Test Combo", {});
    REQUIRE(r.components.size() == 3);
    CHECK(r.components[0].name == "combo starter 1");
    CHECK(r.components[2].name == "combo finisher");
    CHECK(r.dps == Approx(per100 * (2.0 + 2.0 + 3.0 * 1.6) / (4 * t)));
    CHECK(r.components[2].dps == Approx(per100 * 3.0 * 1.6 / (4 * t)));
    CHECK(r.castsPerSecond == Approx(3 / (4 * t)));

    // +1 Combo Point per Starter: 4 points, 5 Finisher hits; Amplification sources add (50% x 4 points).
    CHECK(skillWith("Test Combo", {"+1 Combo Points gained from Combo Starters", "+20% Combo Finisher Amplification"}).dps ==
          Approx(per100 * (2.0 + 2.0 + 5.0 * 3.0) / (4 * t)));
    // More points than the card's cap: still 4 extra hits, but "at least 8 points consumed" holds. Combo Damage
    // Enhancement affixes add together (2 x 50% = x2) and multiply every stage.
    CHECK(skillWith("Test Combo", {"+3 Combo Points gained from Combo Starters",
                                   "+50% Combo Damage Enhancement if the Combo Finisher cast recently consumes at least 8 Combo Point(s)",
                                   "+50% Combo Damage Enhancement if the Combo Finisher cast recently consumes at least 8 Combo Point(s)"}).dps ==
          Approx(2.0 * per100 * (2.0 + 2.0 + 5.0 * (1 + 0.3 * 8)) / (4 * t)));
    CHECK(skillWith("Test Combo", {"+2 Combo Points gained from Combo Starters",
                                   "+50% Combo Damage Enhancement if the Combo Finisher cast recently consumes at least 8 Combo Point(s)"}).dps ==
          Approx(per100 * (2.0 + 2.0 + 5.0 * (1 + 0.3 * 6)) / (4 * t)));
    // Combo Damage Enhancement does nothing for other skills.
    CHECK(skillWith("Test Strike", {"+50% Combo Damage Enhancement"}).dps == Approx(skillWith("Test Strike", {}).dps));

    // Stage-only lines apply to their stage.
    CHECK(skillWith("Test Combo", {"+50% additional damage for Combo Finishers"}).dps ==
          Approx(per100 * (2.0 + 2.0 + 3.0 * 1.6 * 1.5) / (4 * t)));
    CHECK(skillWith("Test Combo", {"+100% additional Attack Speed for Combo Starters"}).dps ==
          Approx(per100 * (2.0 + 2.0 + 3.0 * 1.6) / (t / 2 + t + t)));
}

TEST_CASE("Combo: an extra Finisher charge casts the Finisher again with the same points") {
    const double per100 = 120 * 1.0375, t = 1.0 / 1.8;
    CHECK(skillWith("Test Combo", {"+1 Combo Finisher charge(s)"}).dps ==
          Approx(per100 * (2.0 + 2.0 + 2 * 3.0 * 1.6) / (5 * t)));
}

TEST_CASE("Combo: Spectral Slash style Clones, a full-damage base Clone plus 30% Clones per point") {
    const double per100 = 120 * 1.0375, t = 1.0 / 1.8;
    // Owner's dummy with 2 points: the Finisher's hit and the base Clone at full damage, 2 Clones at 30%
    // (268, ~268, 80, 81). Starter 1 inflicts Mark, +30% additional damage taken for Starter 2 and the Finisher.
    CHECK(skillWith("Test Clones", {}).dps == Approx(per100 * (1.0 + 1.3 + 1.3 * (2.0 + 2 * 0.3)) / (3 * t)));
    // "Up to 4 Clone(s)" caps the Clones from points, on top of the base Clone (owner's recording with 4 points:
    // 455, 455 and four 136/137s); 6 points still make 4.
    CHECK(skillWith("Test Clones", {"+1 Combo Points gained from Combo Starters"}).dps ==
          Approx(per100 * (1.0 + 1.3 + 1.3 * (2.0 + 4 * 0.3)) / (3 * t)));
    CHECK(skillWith("Test Clones", {"+2 Combo Points gained from Combo Starters"}).dps ==
          Approx(per100 * (1.0 + 1.3 + 1.3 * (2.0 + 4 * 0.3)) / (3 * t)));
}

TEST_CASE("Combo: Multistrike's extra attacks are the next stages") {
    const double per100 = 120 * 1.0375, t = 1.0 / 1.8, e = 1.0 / 1.2;
    const double s1 = 2.0, s2 = 2.0, fin = 3.0 * 1.6;
    // 200%: every chain is Starter 1, Starter 2, Finisher, with 10% compounding increment and faster follow-ups.
    CHECK(skillWith("Test Combo", {"+200% Multistrike Chance", "Multistrikes deal 10% increasing damage"}).dps ==
          Approx(per100 * (s1 + s2 * 1.1 + fin * 1.21) / (t + 2 * t * e + t * e)));
    // 100%: chains of two start on every stage in turn, so each stage is a first and a follow-up attack equally often.
    CHECK(skillWith("Test Combo", {"+100% Multistrike Chance"}).dps ==
          Approx(per100 * 2 * (s1 + s2 + fin) / ((t + 2 * t + t) * (1 + e))));
}

TEST_CASE("Combo skill cards load as Starter 1, Starter 2 and Finisher") {
    nlohmann::json build = youga();
    build["skills"]["main"] = "Crescent Slash";
    build["skills"]["active"] = nlohmann::json::array({{{"name", "Crescent Slash"}}});
    const MainSkill crescent = loadBuild(gameData(), build).main;
    CHECK((crescent.tags & bit(SkillTag::Combo)) != 0);
    REQUIRE(crescent.attackComponents.size() == 3);
    CHECK(crescent.attackComponents[0].name == "combo starter 1");
    CHECK(crescent.attackComponents[1].hits == 6);
    CHECK(crescent.attackComponents[1].weaponDamagePct == Approx(83));
    CHECK(crescent.attackComponents[2].name == "combo finisher");
    CHECK(crescent.attackComponents[2].hitsPerPointCap == 4);

    build["skills"]["main"] = "Spectral Slash";
    build["skills"]["active"][0]["name"] = "Spectral Slash";
    const MainSkill spectral = loadBuild(gameData(), build).main;
    REQUIRE(spectral.attackComponents.size() == 3);
    CHECK(spectral.attackComponents[2].hitsPerPointCap == 4);
    CHECK(spectral.attackComponents[2].baseExtraHits == 1);
    CHECK(spectral.attackComponents[2].extraHitFalloffPct == Approx(70));
    CHECK(crescent.attackComponents[2].baseExtraHits == 0);

    // A gem below level 20 reads its own row of the card.
    nlohmann::json bare;
    bare["skills"]["main"] = "Spectral Slash";
    bare["skills"]["active"] = nlohmann::json::array({{{"name", "Spectral Slash"}, {"level", 17}}});
    const MainSkill level17 = loadBuild(gameData(), bare).main;
    CHECK(level17.level == 17);
    REQUIRE(level17.attackComponents.size() == 3);
    CHECK(level17.attackComponents[0].weaponDamagePct == Approx(375));
    CHECK(level17.attackComponents[2].weaponDamagePct == Approx(117));}

TEST_CASE("Energy: character level, item Energy and Max Energy feed remaining Energy lines") {
    // 100 levels + 122 on the two-handed weapon = 222 Energy: +44% additional damage at +1% per 5.
    nlohmann::json build = attackBuild(false, false);
    build["config"]["vars"]["character level"] = 100;
    build["items"][0]["energy"] = 122;
    const double plain = calculateMainSkillDps(loadBuild(attackData(), build)).dps;
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"},
                           {"lines", {"+1% additional damage and +1% additional Minion Damage for every 5 remaining Energy, up to +50% additional damage"}}};
    build["items"].push_back(ring);
    BuildState b = loadBuild(attackData(), build);
    CHECK(b.config.var("energy").value_or(0) == Approx(222));
    CHECK(calculateMainSkillDps(b).dps == Approx(plain * 1.44));
    // +1000 Max Energy: capped at +50%.
    build["items"][1]["lines"].push_back("+1000 Max Energy");
    b = loadBuild(attackData(), build);
    CHECK(b.config.var("energy").value_or(0) == Approx(1222));
    CHECK(calculateMainSkillDps(b).dps == Approx(plain * 1.5));
    // Without a Config level, the build's own character_level (Talents tab, game-log import) counts.
    build["config"]["vars"].erase("character level");
    build["character_level"] = 97;
    CHECK(loadBuild(attackData(), build).config.var("energy").value_or(0) == Approx(1219));
}

TEST_CASE("Energy unlocks support skill slots: 0/10/15/50/100 for actives, 10/10/15/50/100 for passives") {
    // Owner's screenshot: rows unlocked to slots 4, 4, 3, 2 and 1 spend 75 + 75 + 25 + 10 + 0 = 185 of 188.
    nlohmann::json build = attackBuild(false, false);
    build["config"]["vars"]["character level"] = 103;
    build["items"][0]["energy"] = 85;
    auto withSupportIn = [](int slot) {
        nlohmann::json supports = nlohmann::json::array({nullptr, nullptr, nullptr, nullptr, nullptr});
        supports[slot - 1] = {{"name", "Test Support"}};
        return supports;
    };
    nlohmann::json active = nlohmann::json::array();
    for (int last : {4, 4, 3, 2}) active.push_back({{"name", "Test Strike"}, {"supports", withSupportIn(last)}});
    active.push_back({{"name", "Test Shot"}, {"supports", nlohmann::json::array()}});
    build["skills"]["active"] = active;
    BuildState b = loadBuild(attackData(), build);
    CHECK(b.config.var("energy spent").value_or(0) == Approx(185));
    CHECK(b.config.var("remaining energy").value_or(0) == Approx(3));
    // A passive skill's first support slot already costs 10.
    build["skills"]["passive"] = nlohmann::json::array({{{"name", "Test Aura"}, {"supports", withSupportIn(1)}}});
    CHECK(loadBuild(attackData(), build).config.var("energy spent").value_or(0) == Approx(195));
}

TEST_CASE("Empower: Aim's Euphoria buffs Projectile skills, scaled by Empower Effect, for its uptime") {
    // Mass Effect +20% per +1 Charge (its own +1 Max Charges) and Well-Fought Battle 3 x 10%: +50% Empower Effect,
    // so +35% x 1.5 = +52.5% additional damage. The -16% Attack Speed is not scaled by Empower Effect.
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Shot";
    build["skills"]["active"] = nlohmann::json::array({{{"name", "Test Shot"}}});
    const double plain = calculateMainSkillDps(loadBuild(attackData(), build)).dps;
    build["skills"]["active"].push_back(
        {{"name", "Test Aim"}, {"supports", {{{"name", "Test Mass Effect"}}, {{"name", "Test Battle"}}}}});
    build["config"]["vars"]["test aim uptime"] = 1.0;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(plain * 1.525 * 0.84));
    // A talent's "+1 Max Charges" (Lich) is one more +1 Charge, not counting the base charge (owner): +70%.
    nlohmann::json charged = build;
    charged["items"][0]["lines"].push_back("+1 Max Charges");
    CHECK(calculateMainSkillDps(loadBuild(attackData(), charged)).dps == Approx(plain * 1.595 * 0.84));

    // Uptime: 6 s of every 10 s cooldown, then 7.5 s with +25% Skill Effect Duration (owner: the character's own
    // duration and Cooldown Recovery Speed). Each line counts at that share.
    build["config"]["vars"].erase("test aim uptime");
    BuildState b = loadBuild(attackData(), build);
    REQUIRE(b.buffUptimes.size() == 1);
    CHECK(b.buffUptimes[0].uptime == Approx(0.6));
    CHECK(calculateMainSkillDps(b).dps == Approx(plain * (1 + 0.525 * 0.6) * (1 - 0.16 * 0.6)));
    build["items"][0]["lines"].push_back("+25% Skill Effect Duration");
    CHECK(loadBuild(attackData(), build).buffUptimes[0].uptime == Approx(0.75));

    // A melee skill only gets the slower speed.
    build["items"][0]["lines"].push_back("+100% Cooldown Recovery Speed");
    build["skills"]["main"] = "Test Strike";
    build["skills"]["active"][0]["name"] = "Test Strike";
    const double strike = calculateMainSkillDps(loadBuild(attackData(), attackBuild(false, false))).dps;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(strike * 0.84));
}

TEST_CASE("Spirit Magus Origin buffs the summoner, scaled by Origin of Spirit Magus effect") {
    nlohmann::json build = attackBuild(false, false);
    const double plain = calculateMainSkillDps(loadBuild(attackData(), build)).dps;
    build["skills"]["passive"] = nlohmann::json::array({{{"name", "Test Magus"}, {"supports", {{{"name", "Test Superpower"}}}}}});
    // x(1 + 8.25% x 1.52) damage and x(1 + 6% x 1.52) attack speed.
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(plain * 1.1254 * 1.0912));
}

TEST_CASE("Enhanced Mark: +15% additional Projectile Damage taken") {
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"Inflicts Enhanced Mark when the supported skill hits"}}});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps ==
          Approx(calculateMainSkillDps(loadBuild(attackData(), attackBuild(false, false))).dps));   // melee
    build["skills"]["main"] = "Test Shot";
    build["skills"]["active"][0]["name"] = "Test Shot";
    nlohmann::json plain = build;
    plain["items"].erase(plain["items"].size() - 1);
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps ==
          Approx(calculateMainSkillDps(loadBuild(attackData(), plain)).dps * 1.15));
}

TEST_CASE("Deep Chill's +80 Crit Rating against Frozen enemies is multiplied by increased Crit Rating") {
    const char* frozen[] = {"Inflicts Frostbite when dealing Hit Cold Damage", "+90 to Max Frostbite Rating"};
    const char* deepChill = "+80 Critical Strike Rating against Frozen enemies for the supported skill";
    // Spells start at 500 rating; +100% increased doubles it to 1000 (10%), and the +80 to 1160 (11.6%). Owner,
    // 2026-10-25: at 97.41% sheet crit and +664% bonus, the Frozen dummy showed no normal hits in a minute (flat
    // would have left 1.8%).
    const double without = skillWith("Test Bolt", {frozen[0], frozen[1], "+100% Critical Strike Rating"}).critChance;
    const double with = skillWith("Test Bolt", {frozen[0], frozen[1], "+100% Critical Strike Rating", deepChill}).critChance;
    CHECK(without == Approx(0.10));
    CHECK(with == Approx(0.116));
    // Not against a target that isn't Frozen.
    CHECK(skillWith("Test Bolt", {"+100% Critical Strike Rating", deepChill}).critChance == Approx(0.10));
}

TEST_CASE("A target at exactly 100 Frostbite Rating is Frozen") {
    const char* frostbite = "Inflicts Frostbite when dealing Hit Cold Damage";
    const char* vsFrozen = "+50% additional damage against Frozen enemies";
    // Base 10 + 89 = 99: not Frozen; base 10 + 90 = 100: Frozen (owner, 2026-10-25).
    const SkillDpsResult at99 = skillWith("Test Bolt", {frostbite, "+89 to Max Frostbite Rating", vsFrozen});
    const SkillDpsResult at99Plain = skillWith("Test Bolt", {frostbite, "+89 to Max Frostbite Rating"});
    CHECK(at99.frostbiteRating == 99);
    CHECK(at99.hitDps == Approx(at99Plain.hitDps));
    const SkillDpsResult at100 = skillWith("Test Bolt", {frostbite, "+90 to Max Frostbite Rating", vsFrozen});
    const SkillDpsResult at100Plain = skillWith("Test Bolt", {frostbite, "+90 to Max Frostbite Rating"});
    CHECK(at100.frostbiteRating == 100);
    CHECK(at100.hitDps == Approx(at100Plain.hitDps * 1.5));
    // Frostbite switched on in the Config keeps the build's rating (it was left at 0).
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+20 to Max Frostbite Rating"}}});
    build["config"]["flags"] = nlohmann::json::array({"frostbitten"});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).frostbiteRating == 30);
    // Focus Blessing "upon inflicting damage to a Frostbitten enemy" counts whoever Frostbites it (Girth, 2026-11-01:
    // Thunder Spike's): 4 stacks, +5% additional damage each.
    const double plain = calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    build["items"].back()["lines"].push_back(
        "+100% chance to gain a stack of Focus Blessing upon inflicting damage to a Frostbitten enemy. Interval: 0.1s");
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps == Approx(plain * 1.2));
}

TEST_CASE("Numbed: 10 stacks of +5% additional Lightning Damage taken, scaled by Numbed Effect") {
    auto spark = [](std::initializer_list<const char*> lines, double stacks = -1.0) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Spark";
        build["skills"]["active"][0]["name"] = "Test Spark";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (stacks >= 0.0) build["config"]["vars"] = {{"numbed stacks", stacks}};
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const char* numb = "Inflicts Numbed when dealing Hit Lightning Damage";
    const double plain = spark({});
    CHECK(spark({numb}) == Approx(plain * 1.5));                                      // tlidb: 10 x 5%, one multiplier
    CHECK(spark({numb}, 4.0) == Approx(plain * 1.2));                                 // Config "numbed stacks"
    CHECK(spark({numb, "+20% Numbed Effect", "+50% additional Numbed Effect"}) ==
          Approx(plain * (1.0 + 0.5 * 1.2 * 1.5)));                                   // owner: scales the per-stack value
    CHECK(spark({numb, "[Conductive] Changes the base effect of Numbed to: +11% additional Lightning Damage taken"}) ==
          Approx(plain * 2.1));
    CHECK(spark({numb, "Assassin's Dirge"}) == Approx(plain * 1.8));
    // A Cold skill never Numbs.
    nlohmann::json cold = attackBuild(false, false);
    cold["skills"]["main"] = "Test Bolt";
    cold["skills"]["active"][0]["name"] = "Test Bolt";
    const double bolt = calculateMainSkillDps(loadBuild(attackData(), cold)).hitDps;
    cold["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {numb}}});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), cold)).hitDps == Approx(bolt));
}

TEST_CASE("Numbed: Electric Punishment, at-least-N-stacks lines, crit Numb and buffs on Critical Strike") {
    auto spark = [](std::initializer_list<const char*> lines, double stacks = -1.0) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Spark";
        build["skills"]["active"][0]["name"] = "Test Spark";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (stacks >= 0.0) build["config"]["vars"] = {{"numbed stacks", stacks}};
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const char* numb = "Inflicts Numbed when dealing Hit Lightning Damage";
    const char* punish = "+16% additional damage to Numbed enemies. For every stack of Numbed the enemy has, +1% additional damage";
    const double numbed = spark({numb}).hitDps;
    // One line, one multiplier (owner): 1 + 16% + 10 x 1%.
    CHECK(spark({numb, punish}).hitDps == Approx(numbed * 1.26));
    CHECK(spark({punish}).hitDps == Approx(spark({}).hitDps));   // not Numbed: nothing

    // Test Spark rolls 0-300; +50% additional Max Damage only at 10 stacks.
    const char* manip = "+50% additional Max Lightning Damage to an enemy when they have at least 10 stack(s) of Numbed";
    CHECK(spark({numb, manip}).averageHit == Approx(spark({numb}).averageHit * 225.0 / 150.0));
    CHECK(spark({numb, manip}, 9.0).averageHit == Approx(spark({numb}, 9.0).averageHit));

    // Chaotic Ending: crits Numb while the skill can crit (spells have base crit).
    CHECK(spark({"Critical Strikes are guaranteed to inflict Numbed."}).hitDps == Approx(numbed));

    // A buff on Critical Strike for 2 s is up while a crit lands within 2 s: 1 - (1 - c)^(hits/s x 2) (owner).
    const SkillDpsResult buffed = spark({numb, "+50% additional Numbed Effect on Critical Strike with Lightning Damage for 2 s"});
    const double c = buffed.critChance, hits = buffed.castsPerSecond * buffed.hitsPerCast;
    const double up = 1.0 - std::pow(1.0 - c, hits * 2.0);
    REQUIRE(up > 0.0);
    REQUIRE(up < 1.0);
    CHECK(buffed.hitDps == Approx(numbed / 1.5 * (1.0 + 0.5 * (1.0 + 0.5 * up))));
}

TEST_CASE("Elemental Fusion stops the main skill's Ignite, Frostbite and Numbed, not other sources'") {
    const char* fusion = "Cannot inflict Ignite, Frostbite or Numbed";
    auto run = [](const char* skill, std::vector<const char*> lines, std::vector<const char*> followerAilments = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (!followerAilments.empty()) build["follower"] = {{"name", "Test Follower"}, {"ailments", followerAilments}};
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const char* numb = "Inflicts Numbed when dealing Hit Lightning Damage";
    const double spark = run("Test Spark", {}).hitDps;
    CHECK(run("Test Spark", {numb}).hitDps == Approx(spark * 1.5));
    CHECK(run("Test Spark", {numb, fusion}).hitDps == Approx(spark));
    // Owner: the follower still Numbs the target.
    CHECK(run("Test Spark", {numb, fusion}, {"Numbed"}).hitDps == Approx(spark * 1.5));

    const double bolt = run("Test Bolt", {}).hitDps;
    CHECK(run("Test Bolt", {"Inflicts Frostbite when dealing Hit Cold Damage"}).hitDps > bolt);
    CHECK(run("Test Bolt", {"Inflicts Frostbite when dealing Hit Cold Damage", fusion}).hitDps == Approx(bolt));

    CHECK(ailmentDps(run("Test Strike", {"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance"}), "ignite") > 0.0);
    CHECK(ailmentDps(run("Test Strike", {"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance", fusion}), "ignite") == 0.0);
    // Wilt is not elemental.
    CHECK(ailmentDps(run("Test Strike", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance", fusion}), "wilt") > 0.0);
}

TEST_CASE("Ignite limit and additional Ignite stacks let Ignite hold several independent stacks") {
    // Test Strike: 1.8 hits/s x 50% x 4 s = 3.6 Ignites applied per duration; 100 fire per stack x 0.7 resistance.
    const char* base[] = {"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance"};
    CHECK(ailmentDps(withLines({base[0], base[1]}), "ignite") == Approx(70));                       // 1 stack by default
    CHECK(ailmentDps(withLines({base[0], base[1], "+1 Ignite limit"}), "ignite") == Approx(140));   // 2 stacks
    CHECK(ailmentDps(withLines({base[0], base[1], "+5 Ignite limit"}), "ignite") == Approx(252));   // hit rate: 3.6
    CHECK(ailmentDps(withLines({base[0], base[1], "+5 Ignite limit", "Inflicts 1 additional stack(s) of Ignite"}),
                     "ignite") == Approx(420));                                                    // 7.2, capped at 6

    // "+1 Ignite limit for Numbed enemies": only while the target is Numbed (here by the follower).
    auto withFollower = [&](bool numbed) {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"},
                                  {"lines", {base[0], base[1], "+1 Ignite limit for Numbed enemies"}}});
        if (numbed) build["follower"] = {{"name", "Test Follower"}, {"ailments", {"Numbed"}}};
        return ailmentDps(calculateMainSkillDps(loadBuild(attackData(), build)), "ignite");
    };
    CHECK(withFollower(false) == Approx(70));
    CHECK(withFollower(true) == Approx(140));
}

TEST_CASE("Additional Ignite Damage per stack of Ignite on the enemy, and per stack additionally inflicted") {
    const char* base[] = {"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance"};
    const char* perStack = "For each stack of Ignite an enemy has, +9% additional Ignite Damage to the enemy, up to +27%";
    CHECK(ailmentDps(withLines({base[0], base[1], perStack}), "ignite") == Approx(70 * 1.09));               // 1 stack
    CHECK(ailmentDps(withLines({base[0], base[1], "+1 Ignite limit", perStack}), "ignite") == Approx(140 * 1.18));
    // 3.6 stacks on average count as 3 whole stacks, which already reach the +27% cap.
    CHECK(ailmentDps(withLines({base[0], base[1], "+5 Ignite limit", perStack}), "ignite") == Approx(252 * 1.27));
    CHECK(ailmentDps(withLines({base[0], base[1], "+5 Ignite limit", "Inflicts 1 additional stack(s) of Ignite",
                                "For each stack of Ignite additionally inflicted, +21% additional Ignite Damage"}),
                     "ignite") == Approx(420 * 1.21));
}

TEST_CASE("Burning Shot's explosion: a share of the Ignite DPS once per cooldown, Fiery Blast and Ignition") {
    const char* ignite[] = {"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance"};
    const char* explode = "This skill causes an explosion upon hitting an Ignited enemy, dealing True Damage equal to 100% of the "
                          "Ignite DPS taken by the enemy to enemies within a 3m radius. This effect's Cooldown for the same enemy: 5s";
    const char* fiery = "When a Projectile of the supported skill hits, +20% additional damage for the explosion for every stack "
                        "of Ignite the enemy has";
    const char* ignition = "When the supported skill's explosions deal damage, +34% additional Ignite Damage taken by enemies for 4 s";

    // Test Strike: Ignite 70 DPS (1 stack); 1.8 hits/s, so one explosion every 5 s: 70 x 1 x 0.2.
    SkillDpsResult r = withLines({ignite[0], ignite[1], explode});
    CHECK(r.explosionDps == Approx(14));
    CHECK(r.dps == Approx(r.hitDps + 70 + 14));
    CHECK(withLines({explode}).explosionDps == 0.0);   // no Ignite, nothing to explode
    CHECK(withLines({ignite[0], ignite[1], explode, "The supported skill no longer causes explosions on hit"}).explosionDps == 0.0);

    // Fiery Blast: +20% per Ignite stack, one multiplier; 2 stacks with +1 Ignite limit.
    CHECK(withLines({ignite[0], ignite[1], explode, fiery}).explosionDps == Approx(14 * 1.2));
    CHECK(withLines({ignite[0], ignite[1], explode, fiery, "+1 Ignite limit"}).explosionDps == Approx(140 * 1.4 * 0.2));

    // Ignition: +34% for 4 s after each explosion every 5 s: up 80%, so x1.272 on Ignite (and on the explosion).
    SkillDpsResult ign = withLines({ignite[0], ignite[1], explode, ignition});
    CHECK(ailmentDps(ign, "ignite") == Approx(70 * 1.272));
    CHECK(ign.explosionDps == Approx(14 * 1.272));
    CHECK(ailmentDps(withLines({ignite[0], ignite[1], ignition}), "ignite") == Approx(70));   // no explosion, no debuff

    // Combustion: "+15% additional Ignite Duration" multiplies Ignite's duration (3.6 -> 4.14 applied; still 1 stack).
    CHECK(ailmentDps(withLines({ignite[0], ignite[1], "+5 Ignite limit", "+15% additional Ignite Duration"}), "ignite") ==
          Approx(252 * 1.15));
}

TEST_CASE("Additional Affliction effect, Paralysis for Attacks only, and damage against Elites") {
    // +50% and +30% additional: Affliction 100 x 1.5 x 1.3.
    SkillDpsResult a = withLines({"Adds 100 - 100 Base Ignite Damage", "+50% Ignite chance", "+30 Affliction inflicted per second",
                                  "+50% Affliction Effect", "+30% additional Affliction effect"});
    CHECK(ailmentDps(a, "ignite") == Approx(70 * (1 + 1.5 * 1.3)));

    const char* attacksParalyze = "+100% chance for Attacks to inflict Paralysis on hit";
    CHECK(skillWith("Test Strike", {attacksParalyze}).hitDps == Approx(skillWith("Test Strike", {}).hitDps * 1.15));
    CHECK(skillWith("Test Bolt", {attacksParalyze}).hitDps == Approx(skillWith("Test Bolt", {}).hitDps));

    // "against Elites" always counts on the dummy, an Elite (owner); "not fighting an elite" turns it off.
    auto rot = [](bool elite) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Rot";
        build["skills"]["active"][0]["name"] = "Test Rot";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {"+20% additional Erosion Damage against Elites"}}});
        if (!elite) build["config"]["flags"] = {"not fighting an elite"};
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    CHECK(rot(true) == Approx(rot(false) * 1.2));
}

TEST_CASE("Blessings sit at max when gained on the dummy; the Config sets fewer, up to the max; Sacrifice") {
    const char* sacrifice = "[Sacrifice] Changes the base effect of Tenacity Blessing to: +8% additional damage";
    const char* onHit = "+50% chance to gain 1 stack(s) of Tenacity Blessing when hitting an enemy";
    const double plain = skillWith("Test Bolt", {}).hitDps;
    // No way to gain it: no stacks, so Sacrifice does nothing.
    CHECK(skillWith("Test Bolt", {sacrifice}).hitDps == Approx(plain));
    // Gained on hit: 4 stacks x 8%, one multiplier; +2 max stacks -> 6.
    CHECK(skillWith("Test Bolt", {sacrifice, onHit}).hitDps == Approx(plain * 1.32));
    CHECK(skillWith("Test Bolt", {sacrifice, onHit, "+2 to Max Tenacity Blessing Stacks"}).hitDps == Approx(plain * 1.48));
    // The Config sets fewer, and never more than the max.
    CHECK(skillWith("Test Bolt", {sacrifice, onHit}, {{"tenacity blessing", 1.0}}).hitDps == Approx(plain * 1.08));
    CHECK(skillWith("Test Bolt", {sacrifice, onHit}, {{"tenacity blessing", 9.0}}).hitDps == Approx(plain * 1.32));
    // Gained only on defeat: a dummy never dies, so no stacks unless the Config sets them.
    const char* onDefeat = "+5% chance to gain 1 stack of Tenacity Blessing on defeat";
    CHECK(skillWith("Test Bolt", {sacrifice, onDefeat}).hitDps == Approx(plain));
    CHECK(skillWith("Test Bolt", {sacrifice, onDefeat}, {{"tenacity blessing", 2.0}}).hitDps == Approx(plain * 1.16));
    // Focus Blessing the same way: gained upon inflicting damage, +5% per stack at 4 stacks.
    CHECK(skillWith("Test Bolt", {"Gains 1 stack of Focus Blessing upon inflicting damage. Interval: 1 s"}).hitDps ==
          Approx(plain * 1.2));
}

TEST_CASE("Divine Grace: +4% additional damage per Blessing stack, adding within a Blessing, multiplying across them") {
    // A Blending Ritual (tlidb's Belt page), worn by the owner on Omni-Elixir Notes. It caps every Blessing at 4, max
    // stack bonuses and permanent stacks included (owner, 2026-10-28). ASSUMED: the change replaces Sacrifice's.
    const char* grace = "[Divine Grace] Changes the base effect of all Blessings to: +4% additional damage and -4% additional "
                        "damage taken (multiplies)";
    const char* fixed = "Max stacks of each Blessing: 4";
    const char* focusOnHit = "+100% chance to gain 1 stack of Focus Blessing on hit";
    const char* tenacityOnHit = "+50% chance to gain 1 stack(s) of Tenacity Blessing when hitting an enemy";
    const char* sacrifice = "[Sacrifice] Changes the base effect of Tenacity Blessing to: +8% additional damage";
    const double plain = skillWith("Test Bolt", {}).hitDps;
    CHECK(skillWith("Test Bolt", {grace, fixed}).hitDps == Approx(plain));
    // A Blessing's stacks add up (4 x 4% = +16%); different Blessings multiply (owner, 2026-11-02).
    CHECK(skillWith("Test Bolt", {grace, fixed, focusOnHit}).hitDps == Approx(plain * 1.16));
    CHECK(skillWith("Test Bolt", {grace, fixed, focusOnHit, "+2 to Max Focus Blessing Stacks"}).hitDps == Approx(plain * 1.16));
    CHECK(skillWith("Test Bolt", {grace, fixed, focusOnHit, "Own 2 additional stacks of Focus Blessing"}).hitDps ==
          Approx(plain * 1.16));
    CHECK(skillWith("Test Bolt", {grace, fixed, "Own 2 additional stacks of Focus Blessing"}).hitDps == Approx(plain * 1.08));
    CHECK(skillWith("Test Bolt", {grace, fixed, focusOnHit, tenacityOnHit, sacrifice}).hitDps == Approx(plain * 1.16 * 1.16));
    // Its damage taken multiplies with every stack (owner, 2026-11-02): 4 stacks take 0.96^4 in the defences.
    const SkillDpsResult without = skillWith("Test Bolt", {fixed, focusOnHit});
    const SkillDpsResult graced = skillWith("Test Bolt", {grace, fixed, focusOnHit});
    CHECK(graced.defences.physicalEhp.taken == Approx(without.defences.physicalEhp.taken * std::pow(0.96, 4)));
    CHECK(graced.defences.fireEhp.taken == Approx(without.defences.fireEhp.taken * std::pow(0.96, 4)));
}

TEST_CASE("Blessings: additional stacks, max stack sharing, sources that need the build, stack conditions") {
    const char* sacrifice = "[Sacrifice] Changes the base effect of Tenacity Blessing to: +8% additional damage";
    const char* onHit = "+50% chance to gain 1 stack(s) of Tenacity Blessing when hitting an enemy";
    const double plain = skillWith("Test Bolt", {}).hitDps;
    // Additional stacks are permanent and raise the max (owner): with a source 4 + 2, without one just the 2.
    CHECK(skillWith("Test Bolt", {sacrifice, onHit, "Own 2 additional stacks of Tenacity Blessing"}).hitDps == Approx(plain * 1.48));
    CHECK(skillWith("Test Bolt", {sacrifice, "Own 2 additional stacks of Tenacity Blessing"}).hitDps == Approx(plain * 1.16));
    // The sheet's max counts them: 4 + 1 + 2.
    bool maxRow = false;
    for (const SheetStat& st : skillWith("Test Bolt", {onHit, "+1 to Max Tenacity Blessing Stacks",
                                                       "Own 2 additional stacks of Tenacity Blessing"}).sheet)
        if (st.name == "Max Tenacity Blessing") maxRow = st.value == "7";
    CHECK(maxRow);
    // "At max" means the regular stacks are full; "at least N" counts the additional ones (owner).
    const char* atMax = "+10% additional damage when at max Tenacity Blessing";
    CHECK(skillWith("Test Bolt", {onHit, atMax}).hitDps == Approx(plain * 1.1));
    CHECK(skillWith("Test Bolt", {onHit, atMax}, {{"tenacity blessing", 3.0}}).hitDps == Approx(plain));
    const char* atLeast6 = "When Tenacity Blessing is at least at 6 stack(s), +10% additional damage";
    CHECK(skillWith("Test Bolt", {onHit, atLeast6}).hitDps == Approx(plain));
    CHECK(skillWith("Test Bolt", {onHit, atLeast6, "Own 2 additional stacks of Tenacity Blessing"}).hitDps == Approx(plain * 1.1));
    // Will: any Blessing at 6 stacks.
    const char* will = "+10% additional damage when any Blessing is at least at 6 stack(s)";
    CHECK(skillWith("Test Bolt", {onHit, will}).hitDps == Approx(plain));
    CHECK(skillWith("Test Bolt", {onHit, will, "+2 to Max Tenacity Blessing Stacks"}).hitDps == Approx(plain * 1.1));

    // Focus takes Tenacity's max stack bonuses (Immolating World), or the bigger of Agility's and Tenacity's
    // (Predicted Justice): 4 + 2 stacks of +5%.
    const char* focusOnHit = "+100% chance to gain 1 stack of Focus Blessing on hit";
    CHECK(skillWith("Test Bolt", {focusOnHit, "+2 to Max Tenacity Blessing Stacks",
                                  "Bonuses to Max Stacks of Tenacity Blessing also apply to Focus Blessing"}).hitDps ==
          Approx(plain * 1.3));
    CHECK(skillWith("Test Bolt", {focusOnHit, "+1 to Max Tenacity Blessing Stacks", "+2 to Max Agility Blessing Stacks",
                                  "The biggest max stack bonus of Agility Blessing or Tenacity Blessing is also applied to the "
                                  "max stack bonus of Focus Blessing"}).hitDps == Approx(plain * 1.3));
    // Providential Grace: max stacks against max stacks (owner).
    const char* grace = "+10% additional damage if the max stacks of Focus Blessing is not lower than the stacks of other Blessings";
    CHECK(skillWith("Test Bolt", {grace}).hitDps == Approx(plain * 1.1));
    CHECK(skillWith("Test Bolt", {grace, "+1 to Max Agility Blessing Stacks"}).hitDps == Approx(plain));

    // Sources that need something else: a curse to cast, a Frostbite to damage, a non-crit hit.
    const char* onCurse = "When casting a Curse, simultaneously apply 1 stack(s) of Tenacity Blessing";
    CHECK(skillWith("Test Bolt", {sacrifice, onCurse}).hitDps == Approx(plain));
    const char* nonCrit = "+20% chance for Non-Critical Strikes to grant 1 stack of Focus Blessing";
    CHECK(skillWith("Test Bolt", {nonCrit}).hitDps == Approx(plain * 1.2));   // 5% crit: plenty of non-crits
    const SkillDpsResult allCrit = skillWith("Test Bolt", {"+100000 Spell Critical Strike Rating"});
    REQUIRE(allCrit.critChance == Approx(1.0));
    CHECK(skillWith("Test Bolt", {nonCrit, "+100000 Spell Critical Strike Rating"}).hitDps == Approx(allCrit.hitDps));
    // Unable to gain Agility Blessing: no stacks even with a source. (Consumption below.)
    const char* agilityOnHit = "+100% chance to gain 1 stack of Agility Blessing on hit";
    CHECK(skillWith("Test Bolt", {agilityOnHit, "Unable to gain Agility Blessing"}).hitDps == Approx(plain));
}

TEST_CASE("Thea and Blessing gear: God's Boon, Divine Realm, Desecration, Banquet, Prophecy of Punishment, trigger") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const char* focusOnHit = "+100% chance to gain 1 stack of Focus Blessing on hit";
    const double focus = skillWith("Test Bolt", {focusOnHit}).hitDps;   // x1.2
    // God's Boon every 15 s (Focus refills at once): its 10 s buffs up 2/3 of the time. "+11% per consumed stack, up
    // to 5" counts the 4 consumed stacks (ASSUMED reading).
    const char* boon = "God's Boon: Consumes all Focus Blessings to grant self God's Boon. Cooldown: 15 s";
    const char* perStack = "+11% additional damage for each stack of Focus Blessing that God's Boon consumes. Lasts for 10 s. "
                           "Stacks up to 5 time(s)";
    const char* atMax = "+52% additional damage if God's Boon consumes max stacks of Focus Blessing. Lasts for 10 s";
    CHECK(skillWith("Test Bolt", {focusOnHit, boon, perStack}).hitDps < focus * (1.0 + 0.44 * 2.0 / 3.0) + 1e-6 * focus);
    CHECK(skillWith("Test Bolt", {focusOnHit, boon, atMax}).hitDps / skillWith("Test Bolt", {focusOnHit, boon}).hitDps ==
          Approx(1.0 + 0.52 * 2.0 / 3.0));
    // +50% additional Cooldown Recovery Speed: every 10 s, always up.
    CHECK(skillWith("Test Bolt", {focusOnHit, boon, atMax, "+50% additional Cooldown Recovery Speed for God's Boon"}).hitDps /
              skillWith("Test Bolt", {focusOnHit, boon, "+50% additional Cooldown Recovery Speed for God's Boon"}).hitDps ==
          Approx(1.52));
    // The character's own Cooldown Recovery Speed shortens the cooldown, and Skill Effect Duration lengthens the
    // buffs (owner): +50% of either keeps the buff up all the time.
    CHECK(skillWith("Test Bolt", {focusOnHit, boon, atMax, "+50% Cooldown Recovery Speed"}).hitDps /
              skillWith("Test Bolt", {focusOnHit, boon, "+50% Cooldown Recovery Speed"}).hitDps ==
          Approx(1.52));
    CHECK(skillWith("Test Bolt", {focusOnHit, boon, atMax, "+50% Skill Effect Duration"}).hitDps /
              skillWith("Test Bolt", {focusOnHit, boon, "+50% Skill Effect Duration"}).hitDps ==
          Approx(1.52));

    // Divine Realm: "+6% additional damage for every stack of Blessing", all types together, up to 8 stacks.
    const char* realm = "Click the Trait Skill to use Divine Realm on the closest enemy for 8 s. Cooldown: 8 s";
    const char* perBlessing = "+6% additional damage for every stack of Blessing when the Divine Realm is active. Stacks up to 8 time(s)";
    const char* divine = "Gain a Divine Blessing every 2s in the following order: Focus Blessing - Agility Blessing - Tenacity Blessing";
    CHECK(skillWith("Test Bolt", {perBlessing, focusOnHit}).hitDps == Approx(focus));   // no Realm
    CHECK(skillWith("Test Bolt", {realm, perBlessing, focusOnHit}).hitDps == Approx(focus * 1.24));
    // Outside, Tenacity becomes Agility (Agility's max stays 4); inside, Agility's source still counts for Tenacity.
    const char* toAgility = "Converts all Tenacity Blessing to Agility Blessing when outside the Divine Realm";
    const SkillDpsResult outside = skillWith("Test Bolt", {realm, divine, toAgility});
    const SkillDpsResult insideRun = [&] {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {realm, divine, toAgility}}});
        build["config"]["flags"] = nlohmann::json::array({"inside divine realm"});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    }();
    CHECK(outside.hitDps == Approx(insideRun.hitDps));   // Agility at max either way (it has its own source)
    const char* inRealm = "When in the Divine Realm, +45% additional damage to enemies in the Divine Realm";
    CHECK(skillWith("Test Bolt", {realm, inRealm}).hitDps == Approx(plain));   // outside by default

    // Desecration: +15% additional Erosion Damage taken per stack, at its max; Blasphemer turns +2 max Focus into +2
    // Desecration (3 -> 5).
    const char* desecrate = "Click the Trait Skill to inflict Desecration on the enemy with the highest rarity within 15m. "
                            "Cooldown: 5s. Inflicts one-third of the max stacks each time (rounded up)";
    const char* erosion = "Converts 100% of Cold Damage to Erosion Damage";
    const double eroded = skillWith("Test Bolt", {erosion}).hitDps;
    CHECK(skillWith("Test Bolt", {erosion, desecrate}).hitDps == Approx(eroded * std::pow(1.15, 3)));
    CHECK(skillWith("Test Bolt", {erosion, desecrate, "+2 to Max Focus Blessing Stacks",
                                  "Converts the effects of affixes that increase Max Blessings Stacks into effects that reduce Max "
                                  "Blessings Stacks and increase Max Desecration Stacks. Increases Max Desecration Stacks by up "
                                  "to 4 for each type of Blessings"}).hitDps == Approx(eroded * std::pow(1.15, 5)));

    // Prophecy of Punishment: Lucky and +5% Max Damage per Agility stack when Agility equals Focus.
    const char* prophecy = "Deals Lucky Damage and +5% additional Max Damage per stack of Agility Blessing when the number of "
                           "Agility Blessing stacks equals the number of Focus Blessing stacks";
    const char* agilityOnHit = "+100% chance to gain 1 stack of Agility Blessing on hit";
    CHECK(skillWith("Test Bolt", {prophecy, focusOnHit, agilityOnHit}).hitDps >
          skillWith("Test Bolt", {focusOnHit, agilityOnHit}).hitDps);
    CHECK(skillWith("Test Bolt", {prophecy, focusOnHit}).hitDps == Approx(focus));   // 4 Focus, 0 Agility

    // Immolating World: cast once every 0.5 s at 20 max Blessing stacks (12 base + 8).
    const char* trigger = "Triggers a Main Skill once every 0.5 s while having at least 20 Max Blessing Stack(s). The interval "
                          "is affected by Cast Speed";
    CHECK(skillWith("Test Bolt", {trigger}).castsPerSecond == Approx(skillWith("Test Bolt", {}).castsPerSecond));
    CHECK(skillWith("Test Bolt", {trigger, "+8 to Max Focus Blessing Stacks"}).castsPerSecond == Approx(2.0));
    // Cast Speed shortens the interval, additional Cast Speed too, and it rounds to the nearest frame at 30 a second
    // (Mia's dummy runs, 2026-10-29): 0.333 s is 10 frames, 0.357 s (10.7 frames) is 11 (2.73 a second, not 2.8).
    CHECK(skillWith("Test Bolt", {trigger, "+8 to Max Focus Blessing Stacks", "+50% Cast Speed"}).castsPerSecond ==
          Approx(3.0));
    CHECK(skillWith("Test Bolt", {trigger, "+8 to Max Focus Blessing Stacks", "+50% additional Cast Speed"}).castsPerSecond ==
          Approx(3.0));
    CHECK(skillWith("Test Bolt", {trigger, "+8 to Max Focus Blessing Stacks", "+40% Cast Speed"}).castsPerSecond ==
          Approx(30.0 / 11.0));
    // A negative additional lengthens it: 0.5 s / 0.85 = 0.588 s, 18 frames.
    CHECK(skillWith("Test Bolt", {trigger, "+8 to Max Focus Blessing Stacks", "-15% additional Cast Speed"}).castsPerSecond ==
          Approx(30.0 / 18.0));
    CHECK(skillWith("Test Bolt", {"+50% additional Cast Speed"}).castsPerSecond ==
          Approx(skillWith("Test Bolt", {}).castsPerSecond * 1.5));
    // Mia's breakpoint runs: frames = 15 / total speed, to the nearest frame. x2.31 is 6.49 frames (6, as x2.58),
    // x2.20 is 6.82 (7, 14% less); x3.37 is 4.45 (4, 7.5 a second, +25% over x3.21's 5); x6.09 is 2.46 (2, 15 a second).
    auto trig = [&](std::initializer_list<const char*> speed) {
        std::vector<const char*> lines = {trigger, "+8 to Max Focus Blessing Stacks"};
        lines.insert(lines.end(), speed);
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).castsPerSecond;
    };
    CHECK(trig({"+158% Cast Speed"}) == Approx(5.0));
    CHECK(trig({"+131% Cast Speed"}) == Approx(5.0));
    CHECK(trig({"+120% Cast Speed"}) == Approx(30.0 / 7.0));
    CHECK(trig({"+120% Cast Speed", "+46% additional Cast Speed"}) == Approx(6.0));
    CHECK(trig({"+131% Cast Speed", "+46% additional Cast Speed"}) == Approx(7.5));
    CHECK(trig({"+317% Cast Speed", "+35% additional Cast Speed"}) == Approx(10.0));
    CHECK(trig({"+316% Cast Speed", "+46% additional Cast Speed"}) == Approx(15.0));

    // The Sheet shows the interval and the next breakpoint: x3.373 is 4 frames; 3 frames needs x4.286 (15 / 3.5).
    const SkillDpsResult fast = skillWith("Test Bolt", {trigger, "+8 to Max Focus Blessing Stacks", "+131% Cast Speed",
                                                        "+46% additional Cast Speed"});
    auto sheetRow = [&](const std::string& name) -> const SheetStat* {
        for (const SheetStat& s : fast.sheet)
            if (s.name == name) return &s;
        return nullptr;
    };
    REQUIRE(sheetRow("Trigger interval"));
    CHECK(sheetRow("Trigger interval")->value == "0.133 s (4 frames), 7.50 /s");
    REQUIRE(sheetRow("Next breakpoint"));
    CHECK(sheetRow("Next breakpoint")->value == "x4.286 total Cast Speed (+27.1%): 3 frames, 10.00 /s");
    // The sheet's casts per second is the hand-cast speed, as in game (Test Bolt's base x 3.373), not the trigger's 7.5.
    REQUIRE(sheetRow("Spells cast per second"));
    CHECK(sheetRow("Spells cast per second")->value != "7.50 /s");
    // No trigger, no rows.
    for (const SheetStat& s : skillWith("Test Bolt", {"+131% Cast Speed"}).sheet) CHECK(s.name != "Trigger interval");
}

TEST_CASE("Immolating World's trigger ignores Cast Speed for the supported skill only") {
    // ASSUMED (owner, 2026-10-29): the trigger is the gear's, so a support's Cast Speed (Quick Decision) does not
    // shorten its interval, though it still speeds up casting the skill by hand.
    GameData data = attackData();
    nlohmann::json rows = nlohmann::json::array();
    for (int i = 1; i <= 40; ++i)
        rows.push_back({{"level", i}, {"text", {"+50% additional Attack and Cast Speed for the supported skill"}}});
    data.skills["Test Quick"] = {{"name", "Test Quick"}, {"tags", {"Support"}}, {"stats", nlohmann::json::object()},
                                 {"levels", rows}};
    auto casts = [&](std::initializer_list<const char*> lines, bool supported) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Bolt";
        nlohmann::json bolt = {{"name", "Test Bolt"}};
        if (supported) bolt["supports"] = nlohmann::json::array({{{"name", "Test Quick"}}});
        b["skills"]["active"] = nlohmann::json::array({bolt});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, b)).castsPerSecond;
    };
    const char* trigger = "Triggers a Main Skill once every 0.5 s while having at least 20 Max Blessing Stack(s). The interval "
                          "is affected by Cast Speed";
    CHECK(casts({trigger, "+8 to Max Focus Blessing Stacks"}, true) == Approx(2.0));
    // The character's own additional Cast Speed still counts: 0.333 s, 10 frames.
    CHECK(casts({trigger, "+8 to Max Focus Blessing Stacks", "+50% additional Cast Speed"}, true) == Approx(3.0));
    CHECK(casts({}, true) == Approx(casts({}, false) * 1.5));
}

TEST_CASE("Ice Puppet's Ice Cage: 4 stacks on a Frostbitten target, up all the time on the dummy (owner)") {
    const char* cage = "Focus energy to create an ice prison Near yourself and the Pact Holder, which debuffs Frostbitten enemies "
                       "inside every second and makes them take +10% additional Cold Damage, up to 4 stacks, for 6s.";
    auto run = [&](std::vector<std::string> pactLines, bool frostbitten, std::vector<std::string> gear = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", gear}});
        build["pactspirits"] = nlohmann::json::array({{{"name", "Ice Puppet"}, {"lines", pactLines}}});
        if (frostbitten) build["config"]["flags"] = nlohmann::json::array({"frostbitten"});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const double chilled = run({}, true).hitDps;
    // The prison's 6 s and the debuff's 6 s after it cover the fixed 10 s cooldown: +40% additional Cold Damage taken.
    const SkillDpsResult caged = run({cage, "Cooldown: 10s"}, true);
    CHECK(caged.hitDps == Approx(chilled * 1.4));
    CHECK(run({cage, "Cooldown: 10s"}, false).hitDps == Approx(run({}, false).hitDps));   // needs Frostbite
    // A longer cooldown (made-up 20 s) shows the uptime; Cooldown Recovery Speed does not shorten it, Skill Effect
    // Duration lengthens the debuff.
    CHECK(run({cage, "Cooldown: 20s"}, true).hitDps == Approx(chilled * (1.0 + 0.4 * 12.0 / 20.0)));
    CHECK(run({cage, "Cooldown: 20s"}, true, {"+100% Cooldown Recovery Speed"}).hitDps /
              run({}, true, {"+100% Cooldown Recovery Speed"}).hitDps ==
          Approx(1.0 + 0.4 * 12.0 / 20.0));
    CHECK(run({cage, "Cooldown: 20s"}, true, {"+50% Skill Effect Duration"}).hitDps /
              run({}, true, {"+50% Skill Effect Duration"}).hitDps ==
          Approx(1.0 + 0.4 * 15.0 / 20.0));
}

TEST_CASE("Blessing consumption against generation (owner): spent per cast, taken every period") {
    const double plain = skillWith("Test Bolt", {}).hitDps;
    const char* hammer = "If the summoner has Tenacity Blessing stacks when casting this skill, consumes 1 stack of Tenacity "
                         "Blessing to make this cast deal +30% additional damage";
    // Gained on every hit, more than one a cast: every cast gets the bonus.
    CHECK(skillWith("Test Bolt", {hammer, "+100% chance to gain 1 stack of Tenacity Blessing on hit"}).hitDps == Approx(plain * 1.3));
    // No source: nothing to spend.
    CHECK(skillWith("Test Bolt", {hammer}).hitDps == Approx(plain));
    // Permanent stacks are never consumed, so they cannot pay for it (ASSUMED).
    CHECK(skillWith("Test Bolt", {hammer, "Own 2 additional stacks of Tenacity Blessing"}).hitDps == Approx(plain));
    // One stack every 10 s: that share of the casts gets it.
    const char* slow = "Gains a stack of Tenacity Blessing per 10 s while standing still";
    const SkillDpsResult slowRun = skillWith("Test Bolt", {hammer, slow});
    REQUIRE(slowRun.castsPerSecond > 0.1);
    CHECK(slowRun.hitDps == Approx(plain * (1.0 + 0.3 * 0.1 / slowRun.castsPerSecond)));

    // Waiting Attack: one Agility stack every 4 s, all taken every 8 s: 2 stacks (+10%) and 1 held on average.
    const char* waiting = "Consumes all Agility Blessing every 8s. For each stack consumed, +5% additional damage in the next 8s";
    const char* every4 = "Gains a stack of Agility Blessing per 4 s while standing still";
    CHECK(skillWith("Test Bolt", {every4, waiting}).hitDps ==
          Approx(skillWith("Test Bolt", {every4, "+10% additional damage"}, {{"agility blessing", 1.0}}).hitDps));
    // Gained on every hit: the max (4) is taken each time (+20%); refilling takes 4 / hits per second, so the
    // stacks held average 4 x (1 - refill / 16).
    const char* onHit = "+100% chance to gain 1 stack of Agility Blessing on hit";
    const SkillDpsResult held = skillWith("Test Bolt", {onHit});
    const double refill = 4.0 / (held.castsPerSecond * held.hitsPerCast);
    REQUIRE(refill < 8.0);
    CHECK(skillWith("Test Bolt", {onHit, waiting}).hitDps ==
          Approx(skillWith("Test Bolt", {onHit, "+20% additional damage"}, {{"agility blessing", 4.0 * (1.0 - refill / 16.0)}}).hitDps));
}

TEST_CASE("Damage cap: 15T a second, only with Config \"damage cap\"") {
    // 3T per 6 frames at 30 frames a second (owner). Off by default: DPS shows uncapped.
    BuildState b = loadBuild(gameData(), youga3());
    b.config.flags["damage cap"] = true;
    const SkillDpsResult small = calculateMainSkillDps(b);
    CHECK(small.dps == Approx(small.uncappedDps));   // under the cap: unchanged
    for (Mod m : parseModLine("+1000% additional damage").mods) b.mods.add(m);
    b.config.flags["damage cap"] = false;
    const SkillDpsResult off = calculateMainSkillDps(b);
    REQUIRE(off.dps > constants::kDamageCapPerSecond);
    CHECK(off.uncappedDps == off.dps);
    b.config.flags["damage cap"] = true;
    const SkillDpsResult on = calculateMainSkillDps(b);
    CHECK(on.dps == Approx(constants::kDamageCapPerSecond));
    CHECK(on.uncappedDps > on.dps);
}

TEST_CASE("Damage cap per window: 3T in every 6 frames") {
    // Test Bolt casts 2 times a second, one hit each: 2 of every 5 windows hold one cast. With every hit (crit or not)
    // past 3T, each of those windows keeps 3T, so 6T a second, though the average is far over 15T.
    const nlohmann::json on = {{"damage cap", true}, {"damage cap per window", true}};
    auto capped = [&](std::initializer_list<const char*> lines, const nlohmann::json& flags) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        BuildState b = loadBuild(attackData(), build);
        for (const auto& [k, v] : flags.items()) b.config.flags[k] = v.get<bool>();
        return calculateMainSkillDps(b);
    };
    const SkillDpsResult big = capped({"+100000% additional damage", "+100000% additional damage", "+100000% additional damage", "+100000% additional damage", "+100000% additional damage"}, on);
    REQUIRE(big.uncappedDps / big.castsPerSecond > 10 * constants::kDamageCapPerWindow);
    CHECK(big.dps == Approx(big.castsPerSecond * constants::kDamageCapPerWindow).epsilon(0.01));
    CHECK(big.cappedWindows == Approx(big.castsPerSecond / 5.0).epsilon(0.01));
    // The flat cap alone keeps 15T.
    CHECK(capped({"+100000% additional damage", "+100000% additional damage", "+100000% additional damage", "+100000% additional damage", "+100000% additional damage"}, {{"damage cap", true}}).dps ==
          Approx(constants::kDamageCapPerSecond));
    // Far under the cap nothing changes.
    const SkillDpsResult small = capped({}, on);
    CHECK(small.dps == Approx(small.uncappedDps));
    CHECK(small.cappedWindows == 0.0);
}

TEST_CASE("Attack and cast speed stop at 30 per second") {
    CHECK(skillWith("Test Bolt", {"+4000% Cast Speed"}).castsPerSecond == Approx(constants::kMaxActionsPerSecond));
    CHECK(skillWith("Test Strike", {"+4000% Attack Speed"}).castsPerSecond == Approx(constants::kMaxActionsPerSecond));
    CHECK(skillWith("Test Bolt", {}).castsPerSecond < constants::kMaxActionsPerSecond);
}

TEST_CASE("Spell Ripple: Pulses of 150% of the final hit, 50% of hits, at most one per 0.03 s") {
    const char* ripple = "[Spell Ripple] Main Spell Skills on hit have a 50% chance to spawn a Pulse, dealing True Damage equal to "
                         "150% of Hit Damage. Interval: 0.03s";
    // Test Bolt: 2 casts/s, one bolt: 1 Pulse/s of 1.5 hits, so +75% of the hit DPS.
    const SkillDpsResult r = skillWith("Test Bolt", {ripple});
    CHECK(r.rippleDps == Approx(0.75 * r.hitDps));
    CHECK(r.dps == Approx(r.hitDps * 1.75));
    CHECK(r.hitDps == Approx(skillWith("Test Bolt", {}).hitDps));   // nothing else changes
    // Each Tangle copy rolls, one Pulse per hit at most (owner's runs, 2026-11-08): 4 Tangles, 1 - 0.5^4 of hits Pulse.
    auto youga = [&](std::initializer_list<const char*> lines) {
        BuildState b = loadBuild(gameData(), youga3());
        for (const char* l : lines)
            for (Mod m : parseModLine(l).mods) b.mods.add(m);
        return calculateMainSkillDps(b);
    };
    const SkillDpsResult y = youga({ripple});
    CHECK(y.tangles == 4);
    CHECK(y.rippleDps == Approx(1.5 * (1.0 - 0.0625) / 4 * y.hitDps));
    // Fast enough to pass the 0.03 s timer: at most 33.3 Pulses/s. Casts stop at 30/s, so it takes several bolts:
    // 30 casts x 3 bolts = 90 hits/s, 45 rolls, 33.3 Pulses.
    const SkillDpsResult fast = youga({ripple, "+4000% Cast Speed"});
    REQUIRE(fast.castsPerSecond == Approx(constants::kMaxActionsPerSecond));
    const double hits = fast.castsPerSecond * 3.0, allHits = hits * fast.tangles;
    REQUIRE(hits * 0.5 > 1.0 / 0.03);
    CHECK(fast.rippleDps == Approx((1.0 / 0.03) * 1.5 * fast.hitDps / allHits));
    // Attacks do not spawn Pulses.
    CHECK(skillWith("Test Strike", {ripple}).rippleDps == 0.0);
}

TEST_CASE("Spell Ripple: each Tangle copy rolls, one Pulse per hit (owner's dummy runs)") {
    // Owner's asdasd on the dummy (2026-11-08), Pulses alone: +35% at 4 Tangles (3 and 2 bolts), +54% at 2 Tangles.
    // Each copy rolls 50% and the copies' frame lets one Pulse through: 1.5 x (1 - 0.5^T) / T = +35.2% and +56.3%
    // (one roll per hit would give +18.75% and +37.5%, as the 2026-10-27 runs on the old build read; unexplained).
    // Here only Malign Embrace's "+2 Max Tangle Quantity" is taken away.
    const char* ripple = "[Spell Ripple] Main Spell Skills on hit have a 50% chance to spawn a Pulse, dealing True Damage equal to "
                         "150% of Hit Damage. Interval: 0.03s";
    auto youga = [&](bool malignTangles) {
        nlohmann::json build = youga3();
        if (!malignTangles)
            for (auto& item : build["items"]) {
                auto& lines = item["lines"];
                lines.erase(std::remove(lines.begin(), lines.end(), "+2 Max Tangle Quantity"), lines.end());
            }
        BuildState b = loadBuild(gameData(), build);
        for (Mod m : parseModLine(ripple).mods) b.mods.add(m);
        return calculateMainSkillDps(b);
    };
    const SkillDpsResult four = youga(true), two = youga(false);
    REQUIRE(four.tangles == 4);
    REQUIRE(two.tangles == 2);
    CHECK(four.rippleDps == Approx(1.5 * 0.9375 / 4 * four.hitDps));
    CHECK(two.rippleDps == Approx(1.5 * 0.75 / 2 * two.hitDps));
}

TEST_CASE("Tangles attach to a target once; additional Tangles attach more; I Am the Ultimate One attaches all (owner)") {
    auto tangles = [](bool ultimate, int additional) {
        nlohmann::json build = youga3();
        if (!ultimate) build["traits"]["nodes"][0]["name"] = "Kept Out";
        BuildState b = loadBuild(gameData(), build);
        for (int i = 0; i < additional; ++i)
            for (Mod m : parseModLine("You can apply 1 additional Tangle(s) to enemies").mods) b.mods.add(m);
        return calculateMainSkillDps(b).tangles;
    };
    REQUIRE(tangles(true, 0) == 4);
    CHECK(tangles(true, 1) == 4);
    CHECK(tangles(false, 0) == 1);
    CHECK(tangles(false, 1) == 2);
    CHECK(tangles(false, 5) == 4);
}


TEST_CASE("Defences: Max Life, Max Mana and Max Energy Shield from level, flat, increased and additional lines") {
    auto run = [](std::initializer_list<const char*> lines, double level = 0.0) {
        nlohmann::json build = attackBuild(false, false);
        if (level > 0.0) build["config"]["vars"]["character level"] = level;
        nlohmann::json chest = {{"slot", "Chest"}, {"name", "Test Chest"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) chest["lines"].push_back(l);
        build["items"].push_back(chest);
        return calculateDefences(loadBuild(attackData(), build));
    };
    // tlidb: 50 Life and 40 Mana, +13 and +5 for every level gained; level 100 by default.
    const Defences base = run({});
    CHECK(base.maxLife == Approx(50 + 13 * 99));
    CHECK(base.maxMana == Approx(40 + 5 * 99));
    CHECK(base.maxEnergyShield == 0.0);
    CHECK(run({}, 1).maxLife == Approx(50));
    // (base + flat) x (1 + increased) x additional.
    CHECK(run({"+100 Max Life", "+20% Max Life", "+10% additional Max Life"}).maxLife ==
          Approx((1337 + 100) * 1.2 * 1.1));
    CHECK(run({"+65 Max Mana", "+50% Max Mana"}).maxMana == Approx(600 * 1.5));
    CHECK(run({"+4% Max Life, Max Mana, and Max Energy Shield"}).maxMana == Approx(535 * 1.04));
    // Gear Energy Shield is local to its item; Max Energy Shield lines scale the total.
    CHECK(run({"+331 gear Energy Shield", "+59% gear Energy Shield"}).maxEnergyShield == Approx(331 * 1.59));
    CHECK(run({"+331 gear Energy Shield", "+59% gear Energy Shield", "+100 Max Energy Shield",
               "+10% Max Energy Shield"}).maxEnergyShield == Approx((331 * 1.59 + 100) * 1.1));
    // "Adds X% of Max Life to Energy Shield" uses the final Max Life.
    CHECK(run({"+20% Max Life", "Adds 10% of Max Life to Energy Shield"}).maxEnergyShield == Approx(1337 * 1.2 * 0.1));
}

TEST_CASE("Sealed Mana: card % x supports' Mana Cost Multipliers / Sealed Mana Compensation") {
    GameData data = attackData();
    auto table = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    data.skills["Test Ward"] = {{"name", "Test Ward"}, {"tags", {"Spell", "Aura", "Persistent"}},
                                {"stats", {{"Sealed Mana", "50%"}}}, {"levels", table({})}};
    data.skills["Test Costly"] = {{"name", "Test Costly"}, {"tags", {"Support"}},
                                  {"stats", {{"Mana Cost Multiplier", "110.0%"}}},
                                  {"levels", table({"-20% Sealed Mana Compensation for the supported skill"})}};
    data.skills["Test Lifeward"] = {{"name", "Test Lifeward"}, {"tags", {"Support"}},
                                    {"stats", {{"Mana Cost Multiplier", "100.0%"}}},
                                    {"levels", table({"Replaces Sealed Mana of the supported skill with Sealed Life"})}};
    auto run = [&](nlohmann::json passives, std::initializer_list<const char*> lines = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = passives;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateDefences(loadBuild(data, build));
    };
    const nlohmann::json bare = {{{"name", "Test Ward"}}};
    CHECK(run(bare).sealedManaPercent == Approx(50));
    CHECK(run(bare).sealedMana == Approx(535 * 0.5));
    CHECK(run(bare).unsealedMana == Approx(535 * 0.5));
    // The global compensation divides every seal.
    CHECK(run(bare, {"+25% Sealed Mana Compensation"}).sealedManaPercent == Approx(50 / 1.25));
    // A support's multiplier raises the seal; its own compensation line applies to that skill only.
    const nlohmann::json costly = {{{"name", "Test Ward"}, {"supports", {{{"name", "Test Costly"}}}}}};
    CHECK(run(costly).sealedManaPercent == Approx(50 * 1.1 / 0.8));
    CHECK(run(costly, {"+25% Sealed Mana Compensation"}).sealedManaPercent == Approx(50 * 1.1 / 1.05));
    // Two seals add up, to at most 100%.
    nlohmann::json two = {{{"name", "Test Ward"}, {"supports", {{{"name", "Test Costly"}}}}}, {{"name", "Test Ward"}}};
    CHECK(run(two).sealedManaPercent == Approx(100));
    // More than the game allows. Both are "Test Ward", so the support's own -20% reaches the second one too.
    CHECK(run(two).manaSealNeeded == Approx(50 * 1.1 / 0.8 + 50 / 0.8));
    CHECK(run(two).seals.size() == 2);
    // Sealed Life instead of Mana.
    const Defences life = run({{{"name", "Test Ward"}, {"supports", {{{"name", "Test Lifeward"}}}}}});
    CHECK(life.sealedManaPercent == 0.0);
    CHECK(life.sealedLifePercent == Approx(50));
    CHECK(life.sealedLife == Approx(1337 * 0.5));
    REQUIRE(life.seals.size() == 1);
    CHECK(life.seals[0].life);
}

TEST_CASE("Lines scaling with Max Mana read the calculated value") {
    const double base = withLines({}).hitDps;
    // 535 Max Mana at level 100: +5% additional damage.
    CHECK(withLines({"+1% additional damage for every 100 Max Mana"}).hitDps == Approx(base * 1.05));
    CHECK(withLines({"For every 100 Max Mana, +1% additional damage"}).hitDps == Approx(base * 1.05));
}

TEST_CASE("Off The Beaten Track fixes each support's Mana Multiplier; Ward adds Sealed Mana and Life as Energy Shield") {
    GameData data = attackData();
    auto table = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    data.skills["Test Ward"] = {{"name", "Test Ward"}, {"tags", {"Spell", "Aura", "Persistent"}},
                                {"stats", {{"Sealed Mana", "50%"}}}, {"levels", table({})}};
    data.skills["Test Costly"] = {{"name", "Test Costly"}, {"tags", {"Support"}},
                                  {"stats", {{"Mana Cost Multiplier", "110.0%"}}}, {"levels", table({})}};
    data.skills["Test Lifeward"] = {{"name", "Test Lifeward"}, {"tags", {"Support"}},
                                    {"stats", {{"Mana Cost Multiplier", "100.0%"}}},
                                    {"levels", table({"Replaces Sealed Mana of the supported skill with Sealed Life"})}};
    auto run = [&](nlohmann::json passives, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = passives;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateDefences(loadBuild(data, build));
    };
    const nlohmann::json two = {{{"name", "Test Ward"}, {"supports", {{{"name", "Test Costly"}}, {{"name", "Test Costly"}}}}}};
    CHECK(run(two, {}).sealedManaPercent == Approx(50 * 1.1 * 1.1));
    CHECK(run(two, {"Support Skill's Mana Multiplier is fixed at 95%."}).sealedManaPercent == Approx(50 * 0.95 * 0.95));
    // Ward: shares of the sealed amounts.
    CHECK(run({{{"name", "Test Ward"}}}, {"Adds 13% of Sealed Mana as Energy Shield"}).maxEnergyShield ==
          Approx(535 * 0.5 * 0.13));
    CHECK(run({{{"name", "Test Ward"}, {"supports", {{{"name", "Test Lifeward"}}}}}},
              {"Adds 13% of Sealed Mana as Energy Shield", "Adds 13% of Sealed Life as Energy Shield"})
              .maxEnergyShield == Approx(1337 * 0.5 * 0.13));
}

TEST_CASE("Defences: Armor, Evasion, resistances and Block by the tlidb manual's rules") {
    auto run = [](std::initializer_list<const char*> lines, nlohmann::json vars = nlohmann::json::object()) {
        nlohmann::json build = attackBuild(false, false);
        if (!vars.empty()) build["config"]["vars"] = vars;
        nlohmann::json chest = {{"slot", "Chest"}, {"name", "Test Chest"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) chest["lines"].push_back(l);
        build["items"].push_back(chest);
        return calculateDefences(loadBuild(attackData(), build));
    };
    // Armor: gear and flat lines, scaled; reduction against a level 90 enemy, 60% of it against non-Physical.
    const Defences armor = run({"+1000 Gear Armor", "+500 Armor", "+20% Armor", "+10% additional Armor"});
    CHECK(armor.armor == Approx(1500 * 1.2 * 1.1));
    const double reduction = 1980.0 / (0.9 * 1980.0 + 3000 + 300 * 90);
    CHECK(armor.armorReduction == Approx(reduction));
    CHECK(armor.armorReductionNonPhysical == Approx(reduction * 0.6));
    CHECK(run({"+1000 Armor", "+15% Armor Effective Rate for Non-Physical Damage"}).armorReductionNonPhysical ==
          Approx(1000.0 / (900 + 3000 + 27000) * 0.75));
    CHECK(run({"+1000 Armor"}, {{"enemy level", 50}}).armorReduction == Approx(1000.0 / (900 + 3000 + 15000)));
    CHECK(run({"+10000000 Armor"}).armorReduction == Approx(0.8));   // capped
    // Evasion: 2 per level gained; evade chance against 680 Accuracy, at most 75%.
    const Defences evasion = run({"+1000 gear Evasion", "+50% Evasion"});
    CHECK(evasion.evasion == Approx((2 * 99 + 1000) * 1.5));
    CHECK(evasion.evadeChance ==
          Approx(1.0 - 680 * 1.15 / (680 + 0.5 * std::pow((2 * 99 + 1000) * 1.5, 0.75))));
    CHECK(run({"+100000000 Evasion"}).evadeChance == Approx(0.75));
    CHECK(run({}).evadeChance == 0.0);   // too little Evasion evades nothing
    // Resistances: Elemental counts for all three; the effective one stops at the max (60% + lines, at most 90%).
    const Defences res = run({"+40% Elemental Resistance", "+30% Fire and Cold Resistance", "+20% Elemental and Erosion Resistance",
                              "+5% Max Fire Resistance", "+40% Max Cold Resistance"});
    CHECK(res.fire.total == Approx(90));
    CHECK(res.fire.max == Approx(65));
    CHECK(res.fire.effective == Approx(65));
    CHECK(res.cold.max == Approx(90));
    CHECK(res.cold.effective == Approx(90));
    CHECK(res.lightning.effective == Approx(60));
    CHECK(res.erosion.effective == Approx(20));
    CHECK(run({"-30% Erosion Resistance"}).erosion.effective == Approx(-30));
    // Block: chances up to 100%; the ratio from 30%, up to 60% (+ upper limit lines), never above 80%.
    const Defences block = run({"+30% Attack Block Chance", "+80% Spell Block Chance", "+30% Spell Block Chance", "+20% Block Ratio"});
    CHECK(block.attackBlock == Approx(30));
    CHECK(block.spellBlock == Approx(100));
    CHECK(block.blockRatio == Approx(50));
    CHECK(run({"+50% Block Ratio"}).blockRatio == Approx(60));
    CHECK(run({"+50% Block Ratio", "+50% Block Ratio Upper Limit"}).blockRatio == Approx(80));
    // Last Stand: "Block Ratio is set to 0%" whatever adds to it.
    CHECK(run({"+50% Block Ratio", "Block Ratio is set to 0%"}).blockRatio == Approx(0));
    // Combined lines.
    CHECK(run({"+80 Armor and Evasion"}).armor == Approx(80));
    CHECK(run({"+100 Max Life and Max Energy Shield"}).maxEnergyShield == Approx(100));
    CHECK(run({"+10% Max Life and Max Mana"}).maxMana == Approx(535 * 1.1));
}

TEST_CASE("Sealed Mana Compensation for a named skill or a tag reaches only that skill's seal") {
    GameData data = attackData();
    auto table = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    data.skills["Steadfast"] = {{"name", "Steadfast"}, {"tags", {"Aura", "Area"}},
                                {"stats", {{"Sealed Mana", "50%"}}}, {"levels", table({})}};
    data.skills["Precise: Steadfast"] = {{"name", "Precise: Steadfast"}, {"tags", {"Aura", "Area"}},
                                         {"stats", {{"Sealed Mana", "50%"}}}, {"levels", table({})}};
    data.skills["Test Focus"] = {{"name", "Test Focus"}, {"tags", {"Focus", "Persistent"}},
                                 {"stats", {{"Sealed Mana", "20%"}}}, {"levels", table({})}};
    auto run = [&](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = {{{"name", "Steadfast"}}, {{"name", "Test Focus"}}, {{"name", "Precise: Steadfast"}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateDefences(loadBuild(data, build));
    };
    auto seal = [](const Defences& d, const std::string& skill) {
        for (const Defences::Seal& s : d.seals)
            if (s.skill == skill) return s.percent;
        return -1.0;
    };
    const Defences named = run({"+25% Sealed Mana Compensation for Steadfast"});
    CHECK(seal(named, "Steadfast") == Approx(50 / 1.25));
    CHECK(seal(named, "Test Focus") == Approx(20));
    CHECK(seal(named, "Precise: Steadfast") == Approx(50 / 1.25));   // an aura's lines cover its Precise version
    const Defences tagged = run({"+25% Sealed Mana Compensation for Focus Skills", "+25% Sealed Mana Compensation for Aura Skills"});
    CHECK(seal(tagged, "Steadfast") == Approx(50 / 1.25));
    CHECK(seal(tagged, "Test Focus") == Approx(20 / 1.25));
}

TEST_CASE("Guaranteed Critical Strikes and Passive Skill Level") {
    CHECK(withLines({"This skill is guaranteed to land Critical Strikes"}).critChance == Approx(1.0));
    GameData data = attackData();
    nlohmann::json rows = nlohmann::json::array();
    for (int i = 1; i <= 40; ++i)
        rows.push_back({{"level", i}, {"text", {"Activates the Aura, you and allies within a certain area gain the following buff:",
                                                std::format("+{}% additional damage", i)}}});
    data.skills["Test Wrath"] = {{"name", "Test Wrath"}, {"tags", {"Aura", "Area"}}, {"stats", nlohmann::json::object()},
                                 {"levels", rows}};
    auto run = [&](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = {{{"name", "Test Wrath"}, {"level", 20}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build)).hitDps;
    };
    // The aura's level 22 line replaces its level 20 one.
    CHECK(run({"+2 Passive Skill Level"}) / run({}) == Approx(1.22 / 1.20));
}

TEST_CASE("Lone Walker's Aura Effect per Sealed Mana Compensation counts each aura's own compensation") {
    // Owner, 2026-10-30: Restrain on one aura, "for Aura Skills" and "for <aura>" lines all count, each for its aura.
    GameData data = attackData();
    auto aura = [](int value) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i)
            rows.push_back({{"level", i}, {"text", {"Activates the Aura, you and allies within a certain area gain the following buff:",
                                                    std::format("+{}% additional damage", value)}}});
        return rows;
    };
    data.skills["Test Wrath"] = {{"name", "Test Wrath"}, {"tags", {"Aura", "Area"}},
                                 {"stats", {{"Sealed Mana", "20%"}}}, {"levels", aura(20)}};
    data.skills["Test Calm"] = {{"name", "Test Calm"}, {"tags", {"Aura", "Area"}},
                                {"stats", {{"Sealed Mana", "20%"}}}, {"levels", aura(10)}};
    nlohmann::json restrain = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        restrain.push_back({{"level", i}, {"text", {"Supports Passive Skill.", "+30% Sealed Mana Compensation for the supported skill"}}});
    data.skills["Test Restrain"] = {{"name", "Test Restrain"}, {"tags", {"Support"}},
                                    {"stats", {{"Mana Cost Multiplier", "100.0%"}}}, {"levels", restrain}};
    auto run = [&](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = {{{"name", "Test Wrath"}, {"level", 20}, {"supports", {{{"name", "Test Restrain"}}}}},
                                      {{"name", "Test Calm"}, {"level", 20}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build)).hitDps;
    };
    const double plain = run({}) / (1.2 * 1.1);
    const char* walker = "+1% Aura Effect per +1% Sealed Mana Compensation";
    CHECK(run({walker}) == Approx(plain * 1.26 * 1.1));   // Restrain's +30% only on Test Wrath
    CHECK(run({walker, "+20% Sealed Mana Compensation for Aura Skills"}) == Approx(plain * 1.30 * 1.12));
    CHECK(run({walker, "+25% Sealed Mana Compensation for Test Calm"}) == Approx(plain * 1.26 * 1.125));
}

TEST_CASE("Armor against non-Physical Damage: the 80% cap comes after the 60% share (owner)") {
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Chest"}, {"name", "Test Chest"},
                              {"lines", {"+10000000 Armor", "+80% Armor Effective Rate for Non-Physical Damage"}}});
    const Defences d = calculateDefences(loadBuild(attackData(), build));
    CHECK(d.armorReduction == Approx(0.8));
    CHECK(d.armorReductionNonPhysical == Approx(0.8));   // 1.11 x 140% before the cap
    nlohmann::json plain = attackBuild(false, false);
    plain["items"].push_back({{"slot", "Chest"}, {"name", "Test Chest"}, {"lines", {"+10000000 Armor"}}});
    // The share of an uncapped reduction: about 1 / 0.9 x 60%.
    CHECK(calculateDefences(loadBuild(attackData(), plain)).armorReductionNonPhysical == Approx(0.6 / 0.9).epsilon(0.01));
}

TEST_CASE("EHP: the pool, hit damage taken by type, avoidance, and damage over time") {
    auto run = [](std::initializer_list<const char*> lines, nlohmann::json flags = nlohmann::json::array()) {
        nlohmann::json build = attackBuild(false, false);
        if (!flags.empty()) build["config"]["flags"] = flags;
        nlohmann::json chest = {{"slot", "Chest"}, {"name", "Test Chest"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) chest["lines"].push_back(l);
        build["items"].push_back(chest);
        return calculateDefences(loadBuild(attackData(), build));
    };
    // Pool: Life + Energy Shield; Mana taken first stretches it until Mana runs out.
    CHECK(run({"+663 Max Energy Shield"}).ehpPool == Approx(1337 + 663));
    CHECK(run({"20% of damage is taken from Mana before Life"}).ehpPool == Approx(1337 / 0.8));   // Mana lasts (334 of 535)
    CHECK(run({"60% of damage is taken from Mana before Life"}).ehpPool == Approx(1337 + 535));   // Mana runs out first
    // Half bypassing Energy Shield: Life goes at half the rate while Energy Shield lasts.
    CHECK(run({"+1000 Max Energy Shield", "Half of the damage taken bypasses Energy Shield"}).ehpPool == Approx(1337 + 1000));
    CHECK(run({"+5000 Max Energy Shield", "Half of the damage taken bypasses Energy Shield"}).ehpPool == Approx(1337 * 2));

    // Hits: Armor for Physical, Armor's non-Physical share and resistance for the rest, damage-taken lines on top.
    const Defences d = run({"+3000 Armor", "+40% Fire Resistance", "-20% additional Physical Damage taken", "+10% damage taken"});
    const double armor = 3000.0 / (0.9 * 3000 + 3000 + 27000);
    CHECK(d.physicalEhp.taken == Approx((1 - armor) * 0.8 * 1.1));
    CHECK(d.fireEhp.taken == Approx((1 - armor * 0.6) * 0.6 * 1.1));
    CHECK(d.fireEhp.maxHit == Approx(1337 / d.fireEhp.taken));
    CHECK(d.erosionEhp.taken == Approx((1 - armor * 0.6) * 1.1));
    // Damage over time: no Armor.
    CHECK(d.fireEhp.dotEhp == Approx(1337 / (0.6 * 1.1)));
    CHECK(d.physicalEhp.dotEhp == Approx(1337 / (0.8 * 1.1)));
    // Taken conversion: converted Physical meets Fire Resistance; "random Elemental" is a third each.
    const Defences conv = run({"+75% Fire Resistance", "Converts 40% of Physical Damage taken to Fire Damage"});
    CHECK(conv.physicalEhp.taken == Approx(0.6 + 0.4 * 0.4));   // fire resistance stops at 60%
    const Defences random = run({"+60% Cold Resistance", "Converts 30% of Physical Damage taken to random Elemental Damage"});
    CHECK(random.physicalEhp.taken == Approx(0.7 + 0.1 + 0.1 * 0.4 + 0.1));
    // Taken conversion applies to every form of damage (tlidb Damage Type Conversion).
    CHECK(random.physicalEhp.dotEhp == Approx(1337 / (0.7 + 0.1 + 0.04 + 0.1)));
    // Avoidance: evade, Chance to Avoid Damage and Block; spells meet 60% of Evasion (owner).
    const Defences avoid = run({"+30000 Evasion", "+40% Attack Block Chance", "+20% Spell Block Chance",
                                "+10% chance to avoid damage"});
    auto evade = [](double e) { return 1.0 - 680 * 1.15 / (680 + 0.5 * std::pow(e, 0.75)); };
    CHECK(avoid.evadeChance == Approx(evade(30000 + 198)));
    CHECK(avoid.spellEvadeChance == Approx(evade((30000 + 198) * 0.6)));
    CHECK(avoid.coldEhp.attackEhp == Approx(avoid.coldEhp.maxHit / ((1 - avoid.evadeChance) * 0.9 * (1 - 0.4 * 0.3))));
    CHECK(avoid.coldEhp.spellEhp == Approx(avoid.coldEhp.maxHit / ((1 - avoid.spellEvadeChance) * 0.9 * (1 - 0.2 * 0.3))));
    CHECK(run({"+30000 Evasion", "Spell Damage will not additionally reduce Evasion by default"}).spellEvadeChance ==
          Approx(evade(30000 + 198)));
    CHECK(run({"+30000 Evasion", "+50% additional Evasion on Spell Damage"}).spellEvadeChance ==
          Approx(evade((30000 + 198) * 0.6 * 1.5)));
    CHECK(run({"+80% chance to avoid damage"}).avoidChance == Approx(0.6));   // capped
    // Lines that read your defences see them.
    CHECK(run({"+60000 Armor", "-35% additional Damage Over Time taken when having at least 50000 Armor"}).erosionEhp.dotEhp ==
          Approx(1337 / 0.65));
}

TEST_CASE("Unlucky Critical Strike keeps the worse roll; Lucky and Unlucky together cancel (owner)") {
    const double c = withLines({}).critChance;
    REQUIRE(c > 0.0);
    CHECK(withLines({"Unlucky Critical Strike"}).critChance == Approx(c * c));
    CHECK(withLines({"Lucky Critical Strike"}).critChance == Approx(1 - (1 - c) * (1 - c)));
    CHECK(withLines({"Lucky Critical Strike", "Unlucky Critical Strike"}).critChance == Approx(c));
}

TEST_CASE("Passive skills: Passive Skill Level reaches them, Active Skill Level does not (owner)") {
    GameData data = attackData();
    nlohmann::json rows = nlohmann::json::array();
    for (int i = 1; i <= 40; ++i)
        rows.push_back({{"level", i}, {"text", {"Activates the Aura, you and allies within a certain area gain the following buff:",
                                                std::format("+{}% additional damage", i)}}});
    data.skills["Test Wrath"] = {{"name", "Test Wrath"}, {"tags", {"Aura", "Area"}}, {"stats", nlohmann::json::object()},
                                 {"levels", rows}};
    data.skills["Summon Test Magus"] = {{"name", "Summon Test Magus"}, {"tags", {"Spell", "Summon"}},
                                        {"stats", {{"Sealed Mana", "20%"}}}, {"levels", rows}};
    auto build = [&](std::initializer_list<const char*> lines) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["passive"] = {{{"name", "Test Wrath"}, {"level", 20}}, {{"name", "Summon Test Magus"}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        return loadBuild(data, b);
    };
    // The aura's line is read at its level: 20 with Active Skill Level, 22 with Passive Skill Level.
    auto auraValue = [](const BuildState& b) {
        for (const Mod& m : b.mods.mods())
            if (m.source == "Aura: Test Wrath" && m.stat == "Damage") return m.value;
        return -1.0;
    };
    CHECK(auraValue(build({})) == Approx(20));
    CHECK(auraValue(build({"+2 Active Skill Level"})) == Approx(20));
    CHECK(auraValue(build({"+2 Passive Skill Level"})) == Approx(22));
    // Levels for all skills and for the card's own tags still reach it; ones for other tags do not.
    CHECK(auraValue(build({"+2 Skill Level"})) == Approx(22));
    CHECK(auraValue(build({"+2 Aura Skill Level"})) == Approx(22));
    CHECK(auraValue(build({"+2 Fire Skill Level"})) == Approx(20));
    CHECK(auraValue(build({"+2 Support Skill Level"})) == Approx(20));
    // An Aura granted by gear keeps its written level: no level bonus reaches it (owner, 2026-11-03, tested in game).
    auto grantedValue = [](const BuildState& b) {
        for (const Mod& m : b.mods.mods())
            if (m.source.starts_with("Granted: ") && m.stat == "Damage") return m.value;
        return -1.0;
    };
    CHECK(grantedValue(build({"You have a Lv. 15 Test Wrath"})) == Approx(15));
    CHECK(grantedValue(build({"You have a Lv. 15 Test Wrath", "+2 Skill Level", "+2 Aura Skill Level", "+2 Passive Skill Level"})) ==
          Approx(15));
    // Spirit Magus skills' compensation reaches "Summon ... Magus".
    const Defences d = calculateDefences(build({"+25% Sealed Mana Compensation for Spirit Magus Skills"}));
    for (const Defences::Seal& s : d.seals)
        if (s.skill == "Summon Test Magus") CHECK(s.percent == Approx(20 / 1.25));
}

TEST_CASE("Supports gain the levels of every tag on their card (owner)") {
    GameData data = attackData();
    nlohmann::json rows = nlohmann::json::array();
    for (int i = 1; i <= 40; ++i)
        rows.push_back({{"level", i}, {"text", {std::format("+{}% additional damage for the supported skill", i)}}});
    data.skills["Test Fire Support"] = {{"name", "Test Fire Support"}, {"tags", {"Fire", "Support"}},
                                        {"stats", nlohmann::json::object()}, {"levels", rows}};
    auto level = [&](std::initializer_list<const char*> lines, bool socketed = true, bool onWeapon = false) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Bolt";
        const nlohmann::json support = {{"name", "Test Fire Support"}};
        nlohmann::json bolt = {{"name", "Test Bolt"}};
        if (socketed) bolt["supports"] = nlohmann::json::array({support});
        b["skills"]["active"] = nlohmann::json::array({bolt});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) (onWeapon ? b["items"][0]["lines"] : ring["lines"]).push_back(l);   // [0]: the Main Hand
        b["items"].push_back(ring);
        const BuildState state = loadBuild(data, b);
        for (const Mod& m : state.mods.mods())
            if (m.source == "Support: Test Fire Support (Test Bolt)" && m.stat == "Damage") return m.value;
        return -1.0;
    };
    CHECK(level({}) == Approx(20));
    // Its card's Fire tag, Support Skill Level and All Skills' levels reach it; levels for a tag it lacks do not.
    CHECK(level({"+2 Fire Skill Level"}) == Approx(22));
    CHECK(level({"+2 Fire Skill Level", "+1 Support Skill Level", "+1 Skill Level"}) == Approx(24));
    CHECK(level({"+2 Cold Skill Level"}) == Approx(20));
    // Gear's "Main Skill is supported by Lv. 30 ..." gains level bonuses as a socketed support does, on a weapon or any
    // other gear (owner, 2026-11-03, tested in game; this replaced the 2026-10-29 ruling).
    CHECK(level({"Main Skill is supported by Lv. 30 Test Fire Support", "+2 Fire Skill Level", "+1 Support Skill Level"}, false, true) ==
          Approx(33));
    CHECK(level({"Main Skill is supported by Lv. 30 Test Fire Support", "+2 Cold Skill Level"}, false, true) == Approx(30));
    CHECK(level({"Main Skill is supported by Lv. 30 Test Fire Support", "+2 Fire Skill Level"}, false) == Approx(32));

    // The Skills tab shows these levels (BuildState::skillLevels): the skill by name, a support as "<skill>|<support>".
    nlohmann::json b = attackBuild(false, false);
    b["skills"]["main"] = "Test Bolt";
    b["skills"]["active"] = nlohmann::json::array({{{"name", "Test Bolt"}, {"level", 18},
                                                    {"supports", nlohmann::json::array({{{"name", "Test Fire Support"}}})}}});
    b["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                          {"lines", {"+2 Fire Skill Level", "+1 Support Skill Level", "+1 Main Skill Level"}}});
    const BuildState state = loadBuild(data, b);
    CHECK(state.skillLevels.at("Test Bolt") == 19);   // gem 18, Main Skill Level; Fire and Support levels miss it
    CHECK(state.skillLevels.at("Test Bolt|Test Fire Support") == 23);

    // The Sheet's "Not on the in-game sheet" lists them with the gem level and each line that adds levels.
    const SkillDpsResult r = calculateMainSkillDps(state);
    auto row = [&](const std::string& name) -> const SheetStat* {
        for (const SheetStat& s : r.sheet)
            if (s.name == name) return &s;
        return nullptr;
    };
    const SheetStat* bolt = row("Skill Level: Test Bolt");
    const SheetStat* support = row("Support Level: Test Fire Support");
    REQUIRE(bolt);
    REQUIRE(support);
    CHECK(bolt->group == "Not on the in-game sheet");
    CHECK(bolt->value == "19");
    REQUIRE(bolt->sources.size() == 2);
    CHECK(bolt->sources[0].source == "Gem level");
    CHECK(bolt->sources[0].value == "18");
    CHECK(bolt->sources[1].value == "+1");
    CHECK(support->value == "23");
    CHECK(support->sources.size() == 3);   // gem 20, +2 Fire, +1 Support
}

TEST_CASE("A skill with two main stats adds both into one sum (owner)") {
    GameData data = attackData();
    nlohmann::json rows = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", {"Deals 100-100 Spell Fire Damage"}}});
    data.skills["Test Twin"] = {{"name", "Test Twin"}, {"tags", {"Spell", "Fire"}},
                                {"stats", {{"Cast Speed", "1"}, {"Main Stat", "Strength, Intelligence"}}}, {"levels", rows}};
    auto run = [&](std::initializer_list<const char*> lines) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Twin";
        b["skills"]["active"][0]["name"] = "Test Twin";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, b)).hitDps;
    };
    const double plain = run({});
    REQUIRE(plain > 0.0);
    // +0.5% per point of either (True Flame Immolation): 200 points are x2, not x1.5 x1.5.
    CHECK(run({"+100 Strength"}) == Approx(plain * 1.5));
    CHECK(run({"+100 Strength", "+100 Intelligence"}) == Approx(plain * 2.0));
    CHECK(run({"+100 Dexterity"}) == Approx(plain));
}

namespace {

// Test Bolt with Test Elixir in the second slot (the Scent Bottle with the Test_Sage trait) and Timid in the third.
SkillDpsResult elixirWith(std::initializer_list<const char*> lines, const nlohmann::json& ingredients, bool sage = true,
                          bool curse = false) {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Elixir"}, {"ingredients", ingredients}}};
    if (curse) build["skills"]["active"].push_back({{"name", "Timid"}});
    if (sage) build["traits"] = {{"tree", "Test_Sage"}, {"nodes", {{{"name", "Test Note"}, {"level", 1}}}}};
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) ring["lines"].push_back(l);
    build["items"].push_back(ring);
    return calculateMainSkillDps(loadBuild(attackData(), build));
}

} // namespace

TEST_CASE("Elixir skills: charges, uptime, Elixir Skill Effect, Ingredients and Pungent Stimulant Salt (owner)") {
    const nlohmann::json none = nlohmann::json::array();
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    // No Charging Progress: never cast.
    CHECK(elixirWith({}, none).hitDps == Approx(bolt));
    // 3 progress a second: a charge every 5 s, the 3 s effect up 60% of the time.
    const char* progress = "Elixir Skills gain 3 Charging Progress every second";
    CHECK(elixirWith({progress}, none).hitDps == Approx(bolt * (1.0 + 0.10 * 0.6)));
    // Elixir Skill Effect scales the effect; Duration lengthens it (a recast refreshes it, so up 100%).
    CHECK(elixirWith({progress, "+100% Elixir Skill Effect"}, none).hitDps == Approx(bolt * (1.0 + 0.20 * 0.6)));
    CHECK(elixirWith({progress, "+100% Elixir Skill Effect Duration"}, none).hitDps == Approx(bolt * 1.10));
    CHECK(elixirWith({progress, "+60% additional Elixir Skill Effect while affected by no more than 1 Elixir Skills"}, none)
              .hitDps == Approx(bolt * (1.0 + 0.16 * 0.6)));
    // The cooldown caps the casts: 30 progress a second would be 2 casts, 0.5 s cooldown allows 2.
    CHECK(elixirWith({"Elixir Skills gain 60 Charging Progress every second"}, none).hitDps == Approx(bolt * 1.10));
    // Scattered Spore: 0.2 casts a second, each stack lasts 8 s: 1.6 of 2 stacks of +5% additional damage taken, the
    // stacks adding (owner, 2026-10-29).
    CHECK(elixirWith({progress}, {"Scattered Spore"}).hitDps == Approx(bolt * 1.06 * 1.08));
    // Ingredients only on the Basic Scent Bottle's skill.
    CHECK(elixirWith({progress}, {"Scattered Spore"}, false).hitDps == Approx(bolt * 1.06));
    // Husk: 5 progress per Critical Strike, at most one per 0.5 s.
    const SkillDpsResult husk = elixirWith({progress}, {"Husk"});
    const double crits = husk.castsPerSecond * husk.hitsPerCast * husk.critChance;
    REQUIRE(crits > 0.0);
    CHECK(husk.hitDps == Approx(bolt * (1.0 + 0.10 * std::min(1.0, (3.0 + 5.0 * std::min(2.0, crits)) / 15.0 * 3.0))));
    // Pungent Stimulant Salt: 260% of the Scent Bottle's Elixir Skill Effect bonus (+20% here) as Curse Effect, up to +70%.
    const char* prepares = "Every 6 s, randomly prepares an installed Empower or Curse Skill while an Elixir Skill of the Basic "
                           "Scent Bottle is active";
    const char* share = "260% of the Skill Effect Bonus applied to Elixir Skills of the Basic Scent Bottle is also applied to "
                        "its prepared Curse Skills, up to +70%";
    const double cursed = elixirWith({progress, "+100% Elixir Skill Effect Duration"}, none, true, true).hitDps;
    CHECK(cursed == Approx(bolt * 1.10 * 1.39));
    CHECK(elixirWith({progress, "+100% Elixir Skill Effect Duration", "+20% Elixir Skill Effect", prepares, share}, none, true,
                     true).hitDps == Approx(bolt * 1.12 * (1.0 + 0.39 * 1.52)));
    // It does not reach a gear-triggered Curse (owner, 2026-10-29: Mia's ring's Timid).
    CHECK(elixirWith({progress, "+100% Elixir Skill Effect Duration", "+20% Elixir Skill Effect", prepares, share,
                      "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 0.2 s"},
                     none).hitDps == Approx(bolt * 1.12 * 1.39));
    // "While an Elixir Skill is active" and "for every Elixir Skill cast recently" (0.2 casts a second: 0.8 recently).
    CHECK(parseModLine("+8% additional damage and Minion Damage while an Elixir Skill is active", "test").mods.at(0).stat ==
          "Damage");
    CHECK(elixirWith({progress, "+8% additional damage while an Elixir Skill is active"}, none).hitDps ==
          Approx(bolt * 1.06 * 1.08));
    CHECK(parseModLine("1.5% Elixir Skill Effect for every Elixir Skill cast recently. Stacks up to 12 time(s)", "test")
              .mods.at(0).stat == "ElixirEffect");
    // The Config's "elixir skills cast recently" wins over the count from the cast rate (12 casts: +18%).
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Elixir"}}};
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {progress, "1.5% Elixir Skill Effect for every Elixir Skill cast recently. Stacks up to 12 time(s)"}}});
    build["config"]["vars"]["elixir skills cast recently"] = 12.0;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps == Approx(bolt * (1.0 + 0.10 * 1.18 * 0.6)));
}

TEST_CASE("Curse limit: one Curse on an enemy, plus additional Curses; the best ones stay (owner)") {
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Hex"}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    const char* timid = "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 0.2 s";
    CHECK(run({}) == Approx(bolt * 1.20));
    // Timid (+39%) and Test Hex (+20%) overwrite each other: Timid, the better one, stays.
    CHECK(run({timid}) == Approx(bolt * 1.39));
    // A second Curse slot keeps both.
    CHECK(run({timid, "You can cast 1 additional Curses"}) == Approx(bolt * 1.39 * 1.20));
    // An overwritten curse's supports go with it: Deepened Curse counts only "if affected by curses inflicted by the
    // supported skill".
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    const nlohmann::json deepened = {
        {"name", "Deepened Curse"}, {"stars", 1},
        {"lines", {"Enemies take +5% additional damage if affected by curses inflicted by the supported skill for at least 2 s"}}};
    build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Hex"}, {"supports", nlohmann::json::array({deepened})}}};
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {timid}}});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps == Approx(bolt * 1.39));
}

TEST_CASE("Ishtar Chant of Conquest: Spell Aggression effect and Lightning Beam's Spell Damage taken") {
    // The letter's "+50% effect for Spell Aggression applied by the Follower" scales the Spell Aggression it gives you.
    const ParseResult aggression = parseModLine("+50% effect for Spell Aggression applied by the Follower", "test");
    REQUIRE(aggression.ok);
    CHECK(aggression.mods.at(0).stat == "SpellAggressionEffect");
    CHECK(aggression.mods.at(0).value == 50.0);
    // Lightning Beam: +5% additional Spell Damage taken per hit recently, 2 stacks that multiply; a follower debuff
    // with no cooldown is always up (owner), the Config sets "follower hits recently".
    const char* beam = "5% additional Spell Damage taken by enemies (multiplies) for each time this skill hits recently. "
                       "Stacks up to 2 time(s)";
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    CHECK(skillWith("Test Bolt", {beam}).hitDps == Approx(bolt * 1.05 * 1.05));
    CHECK(skillWith("Test Bolt", {beam}, {{"follower hits recently", 1.0}}).hitDps == Approx(bolt * 1.05));
    CHECK(skillWith("Test Strike", {beam}).hitDps == Approx(skillWith("Test Strike", {}).hitDps));
}

TEST_CASE("Synthetic Troop Module affixes: what the minions give you counts, their own stats do not (owner)") {
    auto run = [](const nlohmann::json& module) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"] = {{{"name", "Test Bolt"}}, module};
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const nlohmann::json bare = {{"name", "Module: Test Captain"}};
    const SkillDpsResult plain = run(bare);
    // Agile Protocol: +30% Attack and Cast Speed for you.
    nlohmann::json agile = bare;
    agile["module_affixes"] = {"Agile Protocol"};
    CHECK(run(agile).castsPerSecond == Approx(plain.castsPerSecond * 1.3));
    // The same from a game import's affix id.
    nlohmann::json byId = bare;
    byId["module_affix_ids"] = {772000026};
    CHECK(run(byId).castsPerSecond == Approx(plain.castsPerSecond * 1.3));
    // Cold Protocol: the minions' Cold Infiltration on the enemy (+13% additional Cold Damage taken).
    nlohmann::json cold = bare;
    cold["module_affixes"] = {"Cold Protocol"};
    CHECK(run(cold).hitDps == Approx(plain.hitDps * 1.13));
    // A minion's own stat does nothing for you.
    nlohmann::json crit = bare;
    crit["module_affixes"] = {"Critical Strike Program"};
    CHECK(run(crit).hitDps == Approx(plain.hitDps));
    // Weakness Infiltration's "+30% Infiltration Effect taken by enemies" is a debuff on the enemy: the Module's copy
    // counts for your hits and stacks with the main skill's (owner).
    const nlohmann::json weakness = {{"name", "Weakness Infiltration"}, {"stars", 1},
                                     {"lines", {"+30% Infiltration Effect taken by enemies for 4 s when the supported skill deals damage"}}};
    nlohmann::json weakModule = cold;
    weakModule["supports"] = nlohmann::json::array({weakness});
    CHECK(run(weakModule).hitDps == Approx(plain.hitDps * (1.0 + 0.13 * 1.3)));
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"] = {{{"name", "Test Bolt"}, {"supports", nlohmann::json::array({weakness})}}, weakModule};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps == Approx(plain.hitDps * (1.0 + 0.13 * 1.6)));
    // Game bug (owner, 2026-10-31): on a Module, each minion applies the +30% and the copies add up (4 minions: +120%).
    // Config "weakness infiltration minion bug" (on by default) switches the extra copies off.
    nlohmann::json squad = weakModule;
    squad["name"] = "Module: Test Squad";
    CHECK(run(squad).hitDps == Approx(plain.hitDps * (1.0 + 0.13 * 2.2)));
    nlohmann::json squadBuild = attackBuild(false, false);
    squadBuild["skills"]["main"] = "Test Bolt";
    squadBuild["skills"]["active"] = {{{"name", "Test Bolt"}}, squad};
    squadBuild["config"]["flags_off"] = {"weakness infiltration minion bug"};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), squadBuild)).hitDps == Approx(plain.hitDps * (1.0 + 0.13 * 1.3)));
    // Modularization: Sever (Noble): "+1.2% additional damage for the summoner" is yours (the minion is always there);
    // the minions' immunity and -99% damage stay theirs.
    const nlohmann::json sever = {{"name", "Modularization: Sever (Noble)"}, {"stars", 1},
                                  {"lines", {"Minions summoned by the supported skill are immune to damage",
                                             "-99% additional damage for Minions summoned by the supported skill",
                                             "+1.2% additional damage for the summoner when there is at least 1 Minion summoned by the supported skill"}}};
    nlohmann::json severModule = bare;
    severModule["supports"] = nlohmann::json::array({sever});
    CHECK(run(severModule).hitDps == Approx(plain.hitDps * 1.012));
    // Aura Overwrite: a granted Aura.
    const ParseResult aura = parseModLine("Minions summoned by this skill grant a Lv. 1 Precise: Charged Flames to you and allies", "test");
    REQUIRE(aura.ok);
    CHECK(aura.mods.at(0).stat == "GrantSkill");
    CHECK(aura.mods.at(0).group == "precise: charged flames");
}

TEST_CASE("Hand attacks and casts run at the sheet speed, with no frame steps (owner's dummy runs, 2026-10-29)") {
    // Thunder Spike at 1.64-3.20 attacks a second and Ring of Ice at 1.62-2.45 casts a second read the sheet speed on
    // the dummy (within 1%); rounding to 30 fps frames, nearest or up, missed by 4-6%. Only Immolating World's trigger
    // rounds to frames.
    auto run = [](const char* skill, const char* speed) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = skill;
        b["skills"]["active"] = nlohmann::json::array({{{"name", skill}}});
        b["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {speed}}});
        return calculateMainSkillDps(loadBuild(attackData(), b));
    };
    // 2.42 and 2.54 attacks a second (+21% and +27% on a 1.626 weapon, 23% additional) are 12.4 and 11.8 frames.
    const SkillDpsResult a = run("Test Strike", "+21% Attack Speed"), b = run("Test Strike", "+27% Attack Speed");
    CHECK(b.castsPerSecond / a.castsPerSecond == Approx(1.27 / 1.21));
    CHECK(b.hitDps / a.hitDps == Approx(1.27 / 1.21));
    const SkillDpsResult c = run("Test Bolt", "+89% Cast Speed"), d = run("Test Bolt", "+96% Cast Speed");
    CHECK(d.castsPerSecond / c.castsPerSecond == Approx(1.96 / 1.89));
    CHECK(d.hitDps / c.hitDps == Approx(1.96 / 1.89));
}

TEST_CASE("Armor DMG Mitigation Penetration counts in full against the dummy's 30% non-physical armour cut (owner)") {
    // Ring of Ice on the dummy: +8% read x1.08-1.10 and +16% x1.21 (full value: x1.114 and x1.229; taking it off
    // before armour's 60% non-physical share, as the in-game sheet's range average suggests, would be x1.069 and x1.137).
    auto hit = [](const char* line) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Bolt";
        b["skills"]["active"] = nlohmann::json::array({{{"name", "Test Bolt"}}});
        if (*line) b["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {line}}});
        return calculateMainSkillDps(loadBuild(attackData(), b)).hitDps;
    };
    const double none = hit("");
    CHECK(hit("+8% Armor DMG Mitigation Penetration") == Approx(none * 78.0 / 70.0));
    CHECK(hit("+16% Armor DMG Mitigation Penetration") == Approx(none * 86.0 / 70.0));
}

TEST_CASE("Standing still: hammer lines, The Brave: Static and a gear-triggered Aim (owner, 2026-10-29)") {
    GameData data = attackData();
    nlohmann::json aim = nlohmann::json::array();
    for (int i = 1; i <= 30; ++i)
        aim.push_back({{"level", i},
                       {"text", {"Casts the skill and gains Euphoria:", "+35% additional damage for Projectile and Beam Skills",
                                 "-16% Attack and Cast Speed while this skill lasts. This effect is not affected by the effects of "
                                 "Empower Skills",
                                 "Lasts 6s."}}});
    data.skills["Test Aim"] = {{"name", "Test Aim"}, {"tags", {"Spell", "Persistent", "Empower"}},
                               {"stats", {{"Cooldown", "10 s"}}}, {"levels", aim}};
    auto run = [&](const char* skill, std::initializer_list<const char*> lines, bool still = true) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = skill;
        b["skills"]["active"] = nlohmann::json::array({{{"name", skill}}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        if (!still) b["config"]["flags_off"] = {"standing still while attacking"};
        return calculateMainSkillDps(loadBuild(data, b));
    };
    // Hammers: the damage while standing still, the Attack Speed always.
    const char* hammer = "+33% additional Attack Damage after standing still for 0.1s. -15% additional Attack Speed";
    const SkillDpsResult plain = run("Test Strike", {}), still = run("Test Strike", {hammer}),
                         moving = run("Test Strike", {hammer}, false);
    CHECK(still.castsPerSecond == Approx(plain.castsPerSecond * 0.85));
    CHECK(moving.castsPerSecond == Approx(plain.castsPerSecond * 0.85));
    CHECK(still.hitDps == Approx(plain.hitDps * 1.33 * 0.85));
    CHECK(moving.hitDps == Approx(plain.hitDps * 0.85));
    // The Brave: Static at its +48% cap while standing still.
    const char* brave = "+12% additional damage every 0.25s while standing still, up to +48% additional damage";
    CHECK(run("Test Strike", {brave}).hitDps == Approx(plain.hitDps * 1.48));
    CHECK(run("Test Strike", {brave}, false).hitDps == Approx(plain.hitDps));
    CHECK(parseModLine("Removes the effect when no longer standing still", "test").inert);
    CHECK(parseModLine("Has Lv. 25 Precise: Rejuvenation while standing still", "test").mods.at(0).stat == "ExtraAura");
    // Aim triggered while standing still: Euphoria is up 6 s of its 10 s cooldown, so +35% x 0.6 for a Projectile skill;
    // +50% Cooldown Recovery Speed makes it 6 s of 6.67 s (x 0.9). Moving too: the player stops now and then to trigger
    // it (owner, 2026-11-02); Config "stands still to trigger gear skills" off, no Aim.
    const char* trigger = "Triggers Lv. 20 Test Aim while standing still. Interval: 1 s";
    const SkillDpsResult arrows = run("Test Arrows", {}), aimed = run("Test Arrows", {trigger}),
                         faster = run("Test Arrows", {trigger, "+50% Cooldown Recovery Speed"});
    CHECK(aimed.averageHit == Approx(arrows.averageHit * (1.0 + 0.35 * 0.6)));
    CHECK(aimed.castsPerSecond < arrows.castsPerSecond);
    CHECK(faster.averageHit == Approx(arrows.averageHit * (1.0 + 0.35 * 0.9)));
    CHECK(run("Test Arrows", {trigger}, false).averageHit == Approx(aimed.averageHit));
    {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Arrows";
        b["skills"]["active"] = nlohmann::json::array({{{"name", "Test Arrows"}}});
        b["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {trigger}}});
        b["config"]["flags_off"] = {"stands still to trigger gear skills"};
        CHECK(calculateMainSkillDps(loadBuild(data, b)).averageHit == Approx(arrows.averageHit));
    }
    // Not a Projectile or Beam skill: no damage from Euphoria.
    CHECK(run("Test Strike", {trigger}).averageHit == Approx(plain.averageHit));
}

TEST_CASE("Life consumed recently comes from the build's Life costs (Crimson King)") {
    // Owner, 2026-11-01. Test Strike attacks 1.8 times a second: 10% of Life per use is 72% in 4 s, 20% is 144%.
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Crimson"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).dps;
    };
    const char* crimson = "+60% Critical Strike Rating and Critical Strike Damage if you have consumed more than 100% Life recently";
    const double plain = run({}), both = run({"+60% Critical Strike Rating", "+60% Critical Strike Damage"});
    REQUIRE(both > plain);
    CHECK(run({crimson, "Consumes 10% of current Life on skill use"}) == Approx(plain));
    CHECK(run({crimson, "Consumes 20% of current Life on skill use"}) == Approx(both));
    CHECK(run({crimson, "Consumes 20% of current Life when you use Attack Skills"}) == Approx(both));
    // Per second: 30% x 4 s.
    CHECK(run({crimson, "Consumes 30% of current Life and Energy Shield per second"}) == Approx(both));
    CHECK(parseModLine(crimson).mods.size() == 2);
}

TEST_CASE("Stacks gained on defeat are a Config number, 0 on the dummy (Eternity)") {
    // Owner, 2026-11-01. Eternal Morale (tlidb hover): +4% damage, +1% Attack and Cast Speed, +0.2% Skill Effect
    // Duration for each stack.
    auto run = [](std::initializer_list<const char*> lines, std::optional<double> stacks = {}) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Eternity"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (stacks) build["config"]["vars"]["eternal morale stacks"] = *stacks;
        return loadBuild(attackData(), build);
    };
    const char* morale = "+75% chance to gain 1 stack(s) of Eternal Morale on defeat. Stacks up to 300 time(s)";
    const double plain = calculateMainSkillDps(run({})).dps;
    const BuildState none = run({morale});
    CHECK(none.config.var("eternal morale stacks").value_or(-1.0) == 0.0);
    CHECK(calculateMainSkillDps(none).dps == Approx(plain));
    CHECK(calculateMainSkillDps(run({morale}, 10.0)).dps ==
          Approx(calculateMainSkillDps(run({"+40% damage", "+10% Attack and Cast Speed", "+2% Skill Effect Duration"})).dps));
    // Up to the line's cap.
    CHECK(calculateMainSkillDps(run({morale}, 1000.0)).dps == Approx(calculateMainSkillDps(run({morale}, 300.0)).dps));
    CHECK(std::ranges::all_of(none.lines, [](const LineReport& l) { return l.ok; }));
}

TEST_CASE("Random effects: each is up its share of the time (Rat King's Megagon Dice)") {
    // Owner, 2026-11-01: one of N effects at a time, each up 1/N (here x 2 s / 4 s when it lasts half the interval).
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["items"][0]["lines"].push_back("+50% additional Max Damage");   // a damage range to roll in
        nlohmann::json dice = {{"slot", "Ring 1"}, {"name", "Test Dice"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) dice["lines"].push_back(l);
        build["items"].push_back(dice);
        return calculateMainSkillDps(loadBuild(attackData(), build)).dps;
    };
    const double plain = run({}), lucky = run({"Lucky Damage"}), luckyCrit = run({"Lucky Critical Strike"});
    REQUIRE(lucky > plain);
    CHECK(run({"Randomly triggers one of the following effects every 4 s for 2 s", "Lucky Damage"}) ==
          Approx((plain + lucky) / 2.0));
    // Lucky and Unlucky take turns: half the time each.
    CHECK(run({"Randomly triggers one of the following effects every 5 s for 5 s", "Lucky Damage", "Unlucky Damage"}) ==
          Approx((lucky + run({"Unlucky Damage"})) / 2.0));
    // A line with a number after the effects is not one of them. The crit chance and the damage roll are averaged on
    // their own, not state by state, so two effects that touch different rolls read 0.05% high here (ASSUMED: close
    // enough).
    CHECK(run({"Randomly triggers one of the following effects every 5 s for 5 s", "Lucky Critical Strike", "Lucky Damage",
               "+10% Attack Speed"}) == Approx((luckyCrit + lucky) / 2.0 * run({"+10% Attack Speed"}) / plain).epsilon(0.001));
    // A Lucky effect beside one that is always on changes nothing while both hold.
    CHECK(run({"Lucky Damage", "Randomly triggers one of the following effects every 5 s for 5 s", "Lucky Damage"}) ==
          Approx(lucky));
}

TEST_CASE("Gear that triggers the main skill every interval adds a cast each interval") {
    // Owner, 2026-11-01: "Triggers the Main Active Skill every 1.5 s" and Hunter's Hand's "Trigger the Main Skill for
    // every 2 m of movement. Interval: 3 s" are one more cast every interval, beside your own.
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        for (const char* l : lines) build["items"][0]["lines"].push_back(l);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = run({});
    REQUIRE(plain.castsPerSecond == Approx(2.0));
    const SkillDpsResult every = run({"Triggers the Main Active Skill every 1.5 s"});
    CHECK(every.castsPerSecond == Approx(2.0 + 1.0 / 1.5));
    CHECK(every.dps == Approx(plain.dps * (2.0 + 1.0 / 1.5) / 2.0));
    CHECK(run({"Trigger the Main Skill for every 2 m of movement. Interval: 3 s"}).castsPerSecond == Approx(2.0 + 1.0 / 3.0));
    // Cast Speed speeds up your own casts only.
    CHECK(run({"Triggers the Main Active Skill every 1.5 s", "+50% Cast Speed"}).castsPerSecond == Approx(3.0 + 1.0 / 1.5));
}

TEST_CASE("Youga's Spacetime Illusion: extra casts of the main Spell") {
    // Owner, 2026-10-30.
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = run({});
    REQUIRE(plain.castsPerSecond == Approx(2.0));
    // One Illusion casts once every 1.5 s; its casts are yours.
    constexpr const char* kOwn = "Own Spacetime Illusion";
    const SkillDpsResult one = run({kOwn});
    CHECK(one.castsPerSecond == Approx(2.0 + 1.0 / 1.5));
    CHECK(one.dps == Approx(plain.dps * (2.0 + 1.0 / 1.5) / 2.0));
    // Cast Frequency; Me and Myself: +13% for every +5% Cooldown Recovery Speed or 2.5% additional (2 + 2 steps).
    CHECK(run({kOwn, "+60% Spacetime Illusion Cast Frequency"}).castsPerSecond == Approx(2.0 + 1.6 / 1.5));
    CHECK(run({kOwn, "For every +5% Cooldown Recovery Speed or 2.5% additional Cooldown Recovery Speed, +13% Spacetime "
                     "Illusion Cast Frequency",
               "+12% Cooldown Recovery Speed", "+5% additional Cooldown Recovery Speed"})
              .castsPerSecond == Approx(2.0 + 1.52 / 1.5));
    // Its stacking buffs sit at max: +15% Cooldown Recovery Speed, +100% additional damage.
    CHECK(run({kOwn, "+10% additional damage for you and Spacetime Illusion for each time Spacetime Illusion consumed Mana "
                     "recently. Stacks up to 10 time(s)"})
              .dps == Approx(one.dps * 2.0));
    // I'm an Illusion: two Illusions, none of your own casts, +11% additional damage on theirs.
    const SkillDpsResult only = run({kOwn, "Unable to cast the Main Skill", "+1 Spacetime Illusion upper limit",
                                     "+11% additional Spacetime Illusion Damage"});
    CHECK(only.castsPerSecond == Approx(2.0 / 1.5));
    CHECK(only.dps == Approx(plain.dps * (2.0 / 1.5) / 2.0 * 1.11));
    // Make it Quick: 70% of +100% Cast Speed as additional Illusion damage (up to 300%).
    const SkillDpsResult quick = run({"+100% Cast Speed"});
    constexpr const char* kQuick = "70% of the bonuses for Cast Speed is also applied to additional Spacetime Illusion "
                                   "Damage, up to 300%.";
    CHECK(run({kOwn, "+100% Cast Speed", kQuick}).dps == Approx(quick.dps * (4.0 + 1.7 / 1.5) / 4.0));
    // Eeeendless Mana: the Illusion casts as fast as you do, +1.6% additional damage for every +4% Cast Frequency.
    CHECK(run({kOwn, "+60% Spacetime Illusion Cast Frequency", "Seals 25% Max Mana. Spacetime Illusion no longer has "
                                                               "Cast Frequency limitations",
               "1.6% additional Spacetime Illusion Damage for every +4% Spacetime Illusion Cast Frequency"})
              .dps == Approx(plain.dps * (2.0 + 2.0 * 1.24) / 2.0));
}

TEST_CASE("Youga's Spacetime Elapse: Turbulence from recorded Damage Over Time") {
    // Owner, 2026-10-30: Twisted Spacetime is kept up by the DoT and moved with its Speed-up stacks full.
    auto run = [](std::initializer_list<const char*> lines, bool omen = false) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"},
                               {"lines", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (omen) build["config"]["flags"] = nlohmann::json::array({"ill omen"});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = run({});
    const double wilt = ailmentDps(plain, "wilt");
    REQUIRE(wilt > 0.0);
    constexpr const char* kCast = "Clicking the Trait Skill or dealing Damage Over Time to an enemy casts Twisted Spacetime. "
                                  "Interval: 2 s. Lasts for 6 s";
    constexpr const char* kRecord = "Records 50% of Damage Over Time, Reaping Damage, and Additional Damage dealt to enemies "
                                    "while Twisted Spacetime is active";
    // Nothing without Twisted Spacetime.
    CHECK(run({kRecord}).turbulenceDps == 0.0);
    const SkillDpsResult turb = run({kCast, kRecord});
    CHECK(turb.turbulenceDps == Approx(wilt * 0.5));
    CHECK(turb.dps == Approx(plain.dps + wilt * 0.5));
    // Speed-up (+11% for each of 5 s) and Pause (+100%) add to the recorded damage.
    CHECK(run({kCast, kRecord, "For every 1 s Twisted Spacetime lasts, +11% to all recorded damage for Twisted Spacetime. "
                               "Stacks up to 5 time(s)",
               "+100% to all recorded damage for Twisted Spacetime"})
              .turbulenceDps == Approx(wilt * 0.5 * 2.55));
    // "While Twisted Spacetime lasts" holds while it is cast; Torment is +15% additional DoT at its 3 stacks.
    CHECK(ailmentDps(run({"+30% additional Damage Over Time while Twisted Spacetime lasts"}), "wilt") == Approx(wilt));
    CHECK(ailmentDps(run({kCast, "+30% additional Damage Over Time while Twisted Spacetime lasts"}), "wilt") == Approx(wilt * 1.3));
    CHECK(ailmentDps(run({"Gains a stack of Torment when dealing Damage Over Time"}), "wilt") == Approx(wilt * 1.15));
    // Ill Omen counts the Turbulence (tlidb's hover): 0.4 x the DoT.
    CHECK(run({kCast, kRecord, "Cursed enemies can gain Ill Omen"}, true).illOmenDps == Approx(wilt * 1.5 * 0.4));
}

TEST_CASE("Typed crit lines apply to the hit's own type and what it was converted from") {
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Test Bolt is Cold: the Cold line multiplies its crits, the Fire one does not, until the Cold is converted to Fire.
    const SkillDpsResult plain = run({});
    CHECK(run({"+14% additional Cold Damage on Critical Strike"}).critHitRatio == Approx(plain.critHitRatio * 1.14));
    CHECK(run({"+14% additional Fire Damage on Critical Strike"}).critHitRatio == Approx(plain.critHitRatio));
    CHECK(run({"+50% Fire Critical Strike Damage"}).critMultiplier == Approx(plain.critMultiplier));
    constexpr const char* kConvert = "Converts 100% of Cold Damage to Fire Damage";
    CHECK(run({kConvert, "+14% additional Fire Damage on Critical Strike"}).critHitRatio == Approx(plain.critHitRatio * 1.14));
    CHECK(run({kConvert, "+50% Fire Critical Strike Damage"}).critMultiplier == Approx(plain.critMultiplier + 0.5));
}

TEST_CASE("Hyper Metabolism and Follower Paralysis and Affliction lines") {
    const ParseResult charging = parseModLine("The supported skill gains 0.95 Charging Progress every second.");
    REQUIRE(charging.ok);
    REQUIRE(charging.mods.size() == 1);
    CHECK(charging.mods[0].stat == "ElixirChargingProgress");
    CHECK(charging.mods[0].value == Approx(0.95));
    const ParseResult paralysis = parseModLine("Inflicts Paralysis on enemies within 10m of this unit when casting the supported skill");
    REQUIRE(paralysis.ok);
    REQUIRE(paralysis.mods.size() == 1);
    CHECK(paralysis.mods[0].stat == "InflictParalysis");
    const ParseResult affliction = parseModLine("+8% additional Affliction Effect for allies for 4 s when this skill deals damage");
    REQUIRE(affliction.ok);
    REQUIRE(affliction.mods.size() == 1);
    CHECK(affliction.mods[0].stat == "AfflictionEffect");
    CHECK(affliction.mods[0].type == ModType::Additional);
}

TEST_CASE("Pungent Stimulant Salt multiplies a prepared Empower skill's effect") {
    // Owner, 2026-10-30: the Scent Bottle Elixir's share (260% of its Skill Effect Bonus, up to +100%) is its own
    // multiplier on the Empower skill. Mia's Sage with Secret Origin Unleash in place of Scorch: its Scent Bottle is far
    // past the cap, so the Euphoria's additional damage doubles with the trait picked.
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage.json");
    nlohmann::json build = nlohmann::json::parse(in);
    for (auto& s : build["skills"]["active"])
        if (s.is_object() && s.value("name", "") == "Scorch") s = {{"name", "Secret Origin Unleash"}, {"supports", nlohmann::json::array()}};
    auto euphoria = [](const nlohmann::json& b) {
        const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), b));
        for (const std::string& line : r.breakdown.sections.at("Additional damage"))
            if (line.ends_with("Empower: Secret Origin Unleash")) return std::stod(line);
        return 0.0;
    };
    const double with = euphoria(build);
    REQUIRE(with > 0.0);
    nlohmann::json without = build;
    for (auto& pick : without["traits"]["picks"])
        if (pick == "Pungent Stimulant Salt") pick = "";
    auto& nodes = without["traits"]["nodes"];
    for (auto it = nodes.begin(); it != nodes.end();)
        it = it->value("name", "") == "Pungent Stimulant Salt" ? nodes.erase(it) : it + 1;
    CHECK(with == Approx(2.0 * euphoria(without)).epsilon(0.01));
}

TEST_CASE("Elixir skills take +Skill Level lines") {
    // Owner, 2026-10-31: Mia's Scorpion Stinger Distillate, a level 20 gem, is level 22 with Fallen Starlight's "+2 to
    // All Skills' Levels": +20.75% Attack and Cast Speed instead of level 20's +20% (her buff: +145.44%).
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage.json");
    nlohmann::json build = nlohmann::json::parse(in);
    auto speed = [](const nlohmann::json& b) {
        const BuildState s = loadBuild(gameData(), b);
        for (const auto& e : s.elixirs)
            if (e.name == "Scorpion Stinger Distillate")
                for (const Mod& m : e.effects)
                    if (m.stat == "CastSpeed") return m.value;
        return 0.0;
    };
    CHECK(speed(build) == Approx(20.75));
    for (auto& skill : build["skills"]["active"])
        if (skill.is_object() && skill.value("name", "") == "Scorpion Stinger Distillate") skill["level"] = 18;
    CHECK(speed(build) == Approx(20.0));
}

TEST_CASE("Additional damage applied to Life: the lines add together and multiply every hit") {
    // Owner (2026-10-31): the dummy takes hits to Life, so it counts; Mia's sheet shows it as "additional damage
    // against Life" (6% from an 8% talent that her Inverse Image reduces).
    const ParseResult life = parseModLine("8% additional damage applied to Life");
    REQUIRE(life.ok);
    REQUIRE(life.mods.size() == 1);
    CHECK(life.mods[0].stat == "Damage");
    CHECK(life.mods[0].type == ModType::Additional);
    CHECK(life.mods[0].value == Approx(8.0));
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    CHECK(run({"8% additional damage applied to Life"}).hitDps == Approx(run({}).hitDps * 1.08));
    // Owner: these lines add together, then multiply once.
    CHECK(run({"8% additional damage applied to Life", "10% additional damage applied to Life"}).hitDps ==
          Approx(run({}).hitDps * 1.18));
}

TEST_CASE("Full DPS: the main skill plus the active skills marked to be included") {
    nlohmann::json b = youga();
    const double main = calculateMainSkillDps(loadBuild(gameData(), b)).dps;
    // Nothing marked: the main skill alone (a flag on the main skill itself changes nothing).
    b["skills"]["active"][0]["full_dps"] = true;
    FullDpsResult alone = calculateFullDps(gameData(), b);
    REQUIRE(alone.parts.size() == 1);
    CHECK(alone.parts[0].main);
    CHECK(alone.dps == Approx(main));
    // Ice Lances in Blink's slot, included: worked out as if it were the main skill, and added.
    b["skills"]["active"][2] = {{"name", "Ice Lances"}, {"supports", nlohmann::json::array()}, {"full_dps", true}};
    const double mainNow = calculateMainSkillDps(loadBuild(gameData(), b)).dps;
    CHECK(mainNow == Approx(main));
    nlohmann::json asMain = b;
    asMain["skills"]["main"] = "Ice Lances";
    const double other = calculateMainSkillDps(loadBuild(gameData(), asMain)).dps;
    FullDpsResult both = calculateFullDps(gameData(), b);
    REQUIRE(both.parts.size() == 2);
    CHECK(both.parts[1].skill == "Ice Lances");
    CHECK(other > 0.0);
    CHECK_FALSE(both.parts[1].main);
    CHECK(both.parts[1].dps == Approx(other));
    CHECK(both.dps == Approx(main + other));
    CHECK(buildDps(gameData(), b) == Approx(main + other));

    // "Main Skill" lines stay with the build's main skill (owner, 2026-11-01): the included skill gets neither the
    // level nor the support, while the main skill (worked out as itself) does.
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"},
                           {"lines", {"+3 Main Skill Level", "Main Skill is supported by Lv. 20 Spell Amplification"}}};
    nlohmann::json withRing = b;
    withRing["items"].push_back(ring);
    asMain["items"].push_back(ring);
    FullDpsResult ringed = calculateFullDps(gameData(), withRing);
    REQUIRE(ringed.parts.size() == 2);
    CHECK(ringed.parts[0].dps > main);
    CHECK(ringed.parts[1].dps == Approx(other));
    CHECK(calculateMainSkillDps(loadBuild(gameData(), asMain)).dps > other);   // as the real main skill it gets them
}

TEST_CASE("The same support twice on a skill: only the higher-level copy applies") {
    // Owner, 2026-11-01: a socketed Control Spell and a wand's "Main Skill is supported by Lv. 25 Control Spell" do
    // not stack; the higher level applies.
    GameData data = attackData();
    nlohmann::json rows = nlohmann::json::array();
    for (int i = 1; i <= 40; ++i)
        rows.push_back({{"level", i}, {"text", {"+" + std::to_string(i) + "% additional damage for the supported skill"}}});
    data.skills["Test Amp"] = {{"name", "Test Amp"}, {"tags", {"Support"}}, {"levels", rows}};
    auto dps = [&](bool socketed, int gearLevel) {
        nlohmann::json build = attackBuild(false, false);
        if (socketed) build["skills"]["active"][0]["supports"] = {{{"name", "Test Amp"}}};
        if (gearLevel > 0)
            build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                      {"lines", {"Main Skill is supported by Lv. " + std::to_string(gearLevel) + " Test Amp"}}});
        return calculateMainSkillDps(loadBuild(data, build)).dps;
    };
    const double none = dps(false, 0);
    CHECK(dps(true, 0) == Approx(none * 1.20));
    CHECK(dps(false, 25) == Approx(none * 1.25));
    CHECK(dps(true, 25) == Approx(none * 1.25));   // the gear's Lv 25, not both
    CHECK(dps(true, 10) == Approx(none * 1.20));   // the socketed Lv 20
}

TEST_CASE("Weapon damage lines without \"Deals\": Berserking Blade's Sweep Slash and Steep Strike") {
    nlohmann::json b = youga();
    b["skills"]["active"][2] = {{"name", "Berserking Blade"}, {"supports", nlohmann::json::array()}, {"level", 20}};
    b["skills"]["main"] = "Berserking Blade";
    const BuildState s = loadBuild(gameData(), b);
    REQUIRE(s.main.attackComponents.size() == 2);
    CHECK(s.main.attackComponents[0].name == "sweep slash");
    CHECK(s.main.attackComponents[1].name == "steep strike");
    CHECK(s.main.attackComponents[1].weaponDamagePct == Approx(2.0 * s.main.attackComponents[0].weaponDamagePct).epsilon(0.01));
}

TEST_CASE("Rosa's build (owner, 2026-10-31): Spell Damage for attacks, Feline Stimulant, Attack Aggression") {
    const double plain = skillWith("Test Strike", {}).dps;
    REQUIRE(plain > 0.0);
    CHECK(skillWith("Test Strike", {"+50% additional Spell Damage"}).dps == Approx(plain));
    CHECK(skillWith("Test Strike", {"+50% additional Spell Damage", "Bonus and additional bonus to Spell Damage and also apply to Attack Damage"})
              .dps == Approx(plain * 1.5));
    // Feline Stimulant at max: +5% additional Attack Damage per stack (multiplies), 3 stacks plus "+2 to Max".
    const char* feline = "Gains 1 stack of Feline Stimulant when triggering a Main Skill";
    CHECK(skillWith("Test Strike", {feline}).dps == Approx(plain * std::pow(1.05, 3)));
    CHECK(skillWith("Test Strike", {feline, "+2 to Max Feline Stimulant stacks"}).dps == Approx(plain * std::pow(1.05, 5)));
    // Pure Heart: 5 stacks.
    CHECK(skillWith("Test Strike", {"Gains 1 stack of Pure Heart when using an Attack Mobility Skill"}).dps ==
          Approx(plain * std::pow(1.05, 5)));
    // Attack Aggression: +5% additional Attack Speed and Attack Damage.
    CHECK(skillWith("Test Strike", {"Has Attack Aggression when reaching Max Feline Stimulant stacks"}).dps ==
          Approx(plain * 1.05 * 1.05));
}

TEST_CASE("Law of Trinity: one Elemental type per hit at 5x, weighted against its flat share") {
    const double plain = skillWith("Test Strike", {}).dps;
    // The weapon's Physical does not deal damage; equal Fire, Cold and Lightning: a third each, 5x.
    std::initializer_list<const char*> three = {"Adds 50 - 50 Fire Damage", "Adds 50 - 50 Cold Damage", "Adds 50 - 50 Lightning Damage"};
    const double withThree = skillWith("Test Strike", three).dps;
    const double elemental = withThree - plain;
    REQUIRE(elemental > 0.0);
    CHECK(skillWith("Test Strike", {"Adds 50 - 50 Fire Damage", "Adds 50 - 50 Cold Damage", "Adds 50 - 50 Lightning Damage",
                                    "Law of Trinity"})
              .dps == Approx(elemental * 5.0 / 3.0).epsilon(0.01));
    // The Sheet shows each element's rows, Trinity's 5x in its Additional row, and leaves out types at 0 (owner, 2026-10-31).
    const SkillDpsResult trinitySheet = skillWith("Test Strike", {"Adds 50 - 50 Fire Damage", "Adds 50 - 50 Cold Damage",
                                                                  "Adds 50 - 50 Lightning Damage", "Law of Trinity"});
    auto sheetValue = [&](const std::string& name) {
        for (const SheetStat& row : trinitySheet.sheet)
            if (row.name == name) return row.value;
        return std::string("(none)");
    };
    CHECK(sheetValue("Additional Cold Damage") == "400%");
    CHECK(sheetValue("Fire Damage") != "(none)");
    CHECK(sheetValue("Erosion Damage Bonus") == "(none)");
    CHECK(sheetValue("Additional Erosion Damage") == "(none)");
    // One type alone is never picked (owner): nothing.
    CHECK(skillWith("Test Strike", {"Adds 50 - 50 Fire Damage", "Law of Trinity"}).dps == Approx(0.0).margin(1e-6));
    CHECK(skillWith("Test Strike", {"Law of Trinity"}).dps == Approx(0.0).margin(1e-6));
}

TEST_CASE("Rosa's Realm of Mercury: uptime from the Pts cycle or Config, and Mercury Baptism") {
    std::initializer_list<const char*> rosa = {
        "Adds 50 - 50 Lightning Damage", "Gains Mystic Mercury",
        "Upon reaching max Mercury Pts, Mystic Mercury becomes Realm of Mercury. Realm of Mercury consumes 30 Mercury Pts every "
        "second. When Mercury Pt is 0, Realm of Mercury becomes Mystic Mercury again",
        "Inside Realm of Mercury, selects the enemy with the highest rarity that took damage from you recently and records 20% of "
        "the non-Channeled Attack Elemental Hit Damage dealt to this enemy. Every 0.5 s, it casts Mercury Baptism on all enemies "
        "within it and gains 5 Mercury Pts"};
    // Config override.
    const SkillDpsResult half = skillWith("Test Strike", rosa, {{"realm of mercury uptime", 50.0}});
    CHECK(half.realmUptime == Approx(0.5));
    CHECK(half.baptismDps > 0.0);
    // Worked out: Max Mercury Pts is 100 (owner, 2026-11-01), which takes 10 attacks; Realm drains 30 - 2 x 5 = 20 Pts/s,
    // so lasts 5 s.
    CHECK(constants::kDefaultMaxMercuryPts == 100.0);
    const SkillDpsResult cycle = skillWith("Test Strike", rosa);
    const double mystic = 10.0 / cycle.castsPerSecond;
    CHECK(cycle.realmUptime == Approx(5.0 / (5.0 + mystic)).epsilon(0.05));

    // Mercury Baptism's Infiltration (13% additional damage taken) lasts 6 s; under Law of Trinity each hit is a random
    // Elemental type, so all three stay on (owner, 2026-11-01): x1.13 on every Elemental hit.
    const char* realm = *(rosa.begin() + 2);
    const char* baptism = *(rosa.begin() + 3);
    const nlohmann::json fullRealm = {{"realm of mercury uptime", 100.0}};
    const double without = skillWith("Test Strike", {"Adds 50 - 50 Lightning Damage", "Adds 50 - 50 Fire Damage",
                                                     "Adds 50 - 50 Cold Damage", "Law of Trinity", "Gains Mystic Mercury",
                                                     realm, baptism}, fullRealm).dps;
    const double with = skillWith("Test Strike", {"Adds 50 - 50 Lightning Damage", "Adds 50 - 50 Fire Damage",
                                                  "Adds 50 - 50 Cold Damage", "Law of Trinity", "Gains Mystic Mercury", realm,
                                                  baptism,
                                                  "Mercury Baptism inflicts an Infiltration Effect of the same type as the "
                                                  "highest recorded damage. If the highest recorded damage type is Fire, it "
                                                  "inflicts Fire Infiltration. If the highest recorded damage type is "
                                                  "Lightning, it inflicts Lightning Infiltration. If the highest recorded "
                                                  "damage type is Cold, it inflicts Cold Infiltration"}, fullRealm).dps;
    CHECK(with == Approx(without * 1.13));
}

TEST_CASE("Worn weapon types set the holding switches; other skills' Numbed and Frostbite reach the worked-out skill") {
    nlohmann::json build = attackBuild(true, false);
    build["items"][0]["craft"] = {{"type", "One-Handed Axe"}};
    build["items"][1]["craft"] = {{"type", "STR Shield"}};
    const BuildState held = loadBuild(attackData(), build);
    CHECK(held.config.flag("holding a one-handed weapon"));
    CHECK(held.config.flag("holding a shield"));
    CHECK_FALSE(held.config.flag("holding a two-handed weapon"));
    CHECK_FALSE(held.config.flag("off-hand slot empty"));
    CHECK(loadBuild(attackData(), attackBuild(false, false)).config.flag("off-hand slot empty"));
    CHECK_FALSE(held.config.flag("wielding a wand or tin staff"));
    // Prophet: Mind Blade's "when (not) wielding a Wand or Tin Staff" (coverage pass, 2026-11-03).
    nlohmann::json caster = attackBuild(false, false);
    caster["items"][0]["craft"] = {{"type", "Tin Staff"}};
    CHECK(loadBuild(attackData(), caster).config.flag("wielding a wand or tin staff"));

    // Owner, 2026-10-31: Thunder Spike's Numbed and its Glacial Freeze's Frostbite count for Berserking Blade.
    GameData data = attackData();
    auto table = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    data.skills["Test Spike"] = {{"name", "Test Spike"}, {"tags", {"Attack", "Lightning"}},
                                 {"levels", table({"Inflicts Numbed when this skill deals Hit Lightning Damage"})}};
    data.skills["Test Freeze"] = {{"name", "Test Freeze"}, {"tags", {"Support", "Cold"}},
                                  {"levels", table({"Inflicts Frostbite when the supported skill deals Hit Cold Damage"})}};
    nlohmann::json both = attackBuild(false, false);
    const double alone = calculateMainSkillDps(loadBuild(data, both)).dps;
    both["skills"]["active"].push_back({{"name", "Test Spike"}, {"supports", {{{"name", "Test Freeze"}}}}});
    const BuildState b = loadBuild(data, both);
    CHECK(std::ranges::find(b.externalAilments, "Numbed") != b.externalAilments.end());
    CHECK(std::ranges::find(b.externalAilments, "Frostbite") != b.externalAilments.end());
    const SkillDpsResult r = calculateMainSkillDps(b);
    CHECK(r.frostbiteRating > 0.0);
    CHECK(r.dps == Approx(alone));   // Physical hits: Numbed's Lightning Damage taken does nothing here

    // Owner, 2026-11-01: every source of an enemy debuff counts, not only the main skill's. Another skill's support
    // Paralyzes (+15% additional damage taken) and its Wilt (chance and base damage) is an Ailment on the enemy.
    data.skills["Test Paralyze"] = {{"name", "Test Paralyze"}, {"tags", {"Support"}},
                                    {"levels", table({"There is a 100% chance to paralyze it", "+30% Wilt Chance",
                                                      "Adds 10 - 20 Base Wilt Damage"})}};
    nlohmann::json para = attackBuild(false, false);
    para["skills"]["active"].push_back({{"name", "Test Spike"}, {"supports", {{{"name", "Test Paralyze"}}}}});
    const BuildState p = loadBuild(data, para);
    CHECK(p.externalDebuffs.contains("InflictParalysis"));
    CHECK(std::ranges::find(p.externalAilments, "Wilt") != p.externalAilments.end());
    CHECK(calculateMainSkillDps(p).dps == Approx(alone * 1.15));
}

TEST_CASE("Owner's answers, 2026-11-01: triggered main skill, skill slots, Projectile Speed as Projectile Damage") {
    auto table = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    GameData data = attackData();
    data.skills["Test Medium"] = {{"name", "Test Medium"}, {"tags", {"Support"}},
                                  {"description", {{"Triggers the supported skill when you attack."}}}, {"levels", table({})}};
    nlohmann::json build = attackBuild(false, false);
    CHECK_FALSE(loadBuild(data, build).config.flag("skill triggered"));
    CHECK(loadBuild(data, build).config.flag("attack skill in first slot"));
    build["skills"]["active"][0]["supports"] = {{{"name", "Test Medium"}}};
    CHECK(loadBuild(data, build).config.flag("skill triggered"));

    // Blind Vision: the share of increased Projectile Speed is increased damage for Projectile skills.
    CHECK(skillWith("Test Shot", {"+100% Projectile Speed", "50% of the Projectile Speed bonus is also applied to Projectile Damage"}).dps ==
          Approx(skillWith("Test Shot", {"+100% Projectile Speed", "+50% Projectile Damage"}).dps));
    CHECK(skillWith("Test Strike", {"+100% Projectile Speed", "50% of the Projectile Speed bonus is also applied to Projectile Damage"}).dps ==
          Approx(skillWith("Test Strike", {}).dps));
}

TEST_CASE("Rumbling Thunder: increased Movement Speed as additional Attack Speed, capped; Focus Speed into Movement Speed") {
    const char* rumbling = "75% of the bonuses for Movement Speed is also applied to the additional Attack Speed of the skill, up to +60% additional Attack Speed";
    const double plain = skillWith("Test Strike", {}).castsPerSecond;
    REQUIRE(plain > 0.0);
    CHECK(skillWith("Test Strike", {rumbling, "+40% Movement Speed"}).castsPerSecond == Approx(plain * 1.30));
    CHECK(skillWith("Test Strike", {rumbling, "+200% Movement Speed"}).castsPerSecond == Approx(plain * 1.60));   // the cap
    CHECK(skillWith("Test Strike", {rumbling, "+40% additional Movement Speed"}).castsPerSecond == Approx(plain));   // bonuses only
    CHECK(skillWith("Test Strike", {rumbling, "+100% Focus Speed",
                                    "30% of the bonuses to Focus Speed is also applied to Movement Speed, up to +50% Movement Speed"})
              .castsPerSecond == Approx(plain * (1.0 + 0.75 * 0.30)));
}

TEST_CASE("Owner's answers, 2026-11-01: one aura's effect, Max Damage to DoT, Blur gain and fixed Blur, Warcry stacks") {
    // Aura Effect for one aura (and its Precise version): only that aura's lines grow.
    const ParseResult named = parseModLine("+150% Erosion Amplification Aura Effect");
    REQUIRE(named.ok);
    CHECK(named.mods.at(0).stat == "AuraEffectFor:erosion amplification");
    CHECK(parseModLine("+120% Precise Projectiles Aura effect").mods.at(0).stat == "AuraEffectFor:precise projectiles");
    CHECK(parseModLine("-20% additional Fearless Sealed Mana Compensation").mods.at(0).stat == "SealedManaCompensationFor:fearless");
    ModDB db;
    Config cfg;
    Mod line = Mod{};
    line.stat = "Damage";
    line.type = ModType::Additional;
    line.value = 10.0;
    line.effectStat = "AuraEffect";
    line.effectScope = "Precise: Erosion Amplification";
    db.add(line);
    db.add(named.mods[0]);
    const EvalContext ctx{0, 0, &cfg, "", nullptr};
    CHECK(db.more({"Damage"}, ctx) == Approx(1.25));   // 10% x 2.5
    line.effectScope = "Spell Amplification";
    ModDB other;
    other.add(line);
    other.add(named.mods[0]);
    CHECK(other.more({"Damage"}, ctx) == Approx(1.10));

    // Blur: 20 Rating a second outlasts the 10 a second it loses, so it sits at 100; a fixed rating holds past it.
    CHECK(skillWith("Test Strike", {"Has Blur"}).blurRating == Approx(50.0));
    CHECK(skillWith("Test Strike", {"Has Blur", "Gain 20 Blur Rating per second"}).blurRating == Approx(100.0));
    CHECK(skillWith("Test Strike", {"Has Blur", "Has 150 point(s) of fixed Blur Rating"}).blurRating == Approx(150.0));

    // No effect on the dummy.
    for (const char* inert : {"+3 Max Warcry Skill Charges", "100% chance to spread Ignite to Nearby enemies upon inflicting Ignite",
                              "#！S10赛季玩法-宠物大点"})
        CHECK(parseModLine(inert).inert);
    // Every shot consumes ammo, except while Blank Firing (owner, 2026-11-08).
    const ParseResult ammoLine = parseModLine("+82% additional damage when consuming ammo");
    REQUIRE(ammoLine.mods.at(0).conditions.size() == 1);
    CHECK(ammoLine.mods.at(0).conditions[0].flag == "blank firing");
    CHECK(ammoLine.mods.at(0).conditions[0].negate);
    CHECK(parseModLine("+60% Projectile Damage against enemies in proximity").mods.at(0).type == ModType::Increased);
    const ParseResult distant = parseModLine("Projectile Damage increases with the distance traveled, dealing up to +48% damage to Distant enemies");
    REQUIRE(distant.ok);
    CHECK(distant.mods.at(0).conditions.at(0).flag == "distant");
    CHECK(parseModLine("90% of the bonuses and additional bonuses for Max Damage is also applied to Damage Over Time").mods.at(0).stat ==
          "MaxDamageToDot");
    CHECK(parseModLine("15% of the bonus to Erosion Damage also applied to Deterioration Damage, up to +30%").mods.at(0).stat ==
          "ErosionToDeterioration");
}

TEST_CASE("tlidb lookups, 2026-11-01: Torment sources and effect, Meditate, Crowd Control count, Bond and Growth inert") {
    // Torment: +5% additional DoT per stack, 3 stacks; from Reaping only while the build reaps; Torment Effect scales it.
    const ParseResult reap = parseModLine("Gains a stack of Torment when Reaping");
    REQUIRE(reap.ok);
    CHECK(reap.mods.at(0).stat == "TormentOnReap");
    CHECK(parseModLine("+40% Torment Effect").mods.at(0).stat == "TormentEffect");
    const ParseResult extra = parseModLine("Torment gains an additional effect: +4% additional Reaping Recovery Speed");
    REQUIRE(extra.ok);
    CHECK(extra.mods.at(0).effectStat == "TormentEffect");
    CHECK(extra.mods[0].conditions.at(0).flag == "torment");
    // Meditate: 5 stacks of +10% Multistrike increment while standing still.
    const ParseResult meditate = parseModLine("Gains 2 stacks of Meditate per second while standing still");
    REQUIRE(meditate.ok);
    CHECK(meditate.mods.at(0).stat == "MultistrikeIncrement");
    CHECK(meditate.mods[0].value == 50.0);
    CHECK(meditate.mods[0].conditions.at(0).flag == "standing still while attacking");
    // Crowd Control: one step per type on the enemy.
    const ParseResult cc = parseModLine("+12% additional Erosion Damage to an enemy for each type of Crowd Control Effect they are under");
    REQUIRE(cc.ok);
    CHECK(cc.mods.at(0).per->var == "crowd control types");
    CHECK(cc.mods[0].damageTypes == bit(DamageType::Erosion));
    // Minion mechanics: no effect on the player's damage.
    for (const char* inert : {"+1 Max Bond Stacks", "Can obtain Bond",
                              "Upon reaching the cap of Meditate, Critical Strikes can lose no more than 10 Fervor Rating, with an interval of 3 s"})
        CHECK(parseModLine(inert).inert);
}

TEST_CASE("Synthetic Troop Modules can be picked for an active skill slot") {
    // Alpha feedback (Mia, 2026-11-01): a Module could not be set as a skill. tlidb's Active and Passive Skill pages
    // leave Modules out, so the scraper's skilltypes step marks them active (they sit in an active slot in game).
    int modules = 0;
    for (const auto& [name, card] : gameData().skills.items()) {
        if (!name.starts_with("Module:")) continue;
        ++modules;
        CHECK(card.value("category", "") == "active");
    }
    CHECK(modules >= 18);
}

TEST_CASE("Pantheon's Elegy: a Dirge stands for its lines, and a Corroded one adds its line") {
    // Alpha feedback (Mia, 2026-11-01): the Dirges were not supported. Their lines are tlidb's hover cards
    // (keystones.json); a Corroded belt's Dirge comes with one more line after the name.
    GameData data = attackData();
    data.keystones = gameData().keystones;
    data.skills["Test Strike"]["stats"]["Main Stat"] = "Strength";
    auto run = [&](std::vector<std::string> lines, std::string weapon = "") {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json belt = {{"slot", "Belt"}, {"name", "Pantheon's Elegy"}, {"lines", lines}};
        build["items"].push_back(belt);
        if (!weapon.empty()) build["items"][0]["craft"] = {{"type", weapon}};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const SkillDpsResult plain = run({});
    REQUIRE(plain.critChance < 1.0);
    // God of War's Dirge: "Guaranteed to land Critical Strikes".
    const SkillDpsResult war = run({"God of War's Dirge"});
    CHECK(war.critChance == Approx(1.0));
    CHECK(run({"God of War's Dirge +20% additional damage on Critical Strike"}).dps == Approx(war.dps * 1.20));
    // God of Machines's Dirge: the main Spell is also triggered every 0.2 s, 5 more casts a second.
    {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        const double own = calculateMainSkillDps(loadBuild(data, build)).castsPerSecond;
        build["items"].push_back({{"slot", "Belt"}, {"name", "Pantheon's Elegy"}, {"lines", {"God of Machines's Dirge"}}});
        CHECK(calculateMainSkillDps(loadBuild(data, build)).castsPerSecond == Approx(own + 5.0));
    }
    // Goddess of Knowledge's Dirge: the main attribute no longer adds damage, so Strength does nothing.
    const double noStr = run({"The base main attribute no longer additionally increases damage"}).dps;
    CHECK(run({"The base main attribute no longer additionally increases damage", "+200 Strength"}).dps == Approx(noStr));
    CHECK(run({"+200 Strength"}).dps > plain.dps);
    // Bladerunner's Dirge: each line holds only with its weapon worn.
    CHECK(run({"+100% Critical Strike Damage while wielding a Dagger"}).dps == Approx(plain.dps));
    CHECK(run({"+100% Critical Strike Damage while wielding a Dagger"}, "Dagger").dps > plain.dps);
    const ParseResult ms = parseModLine("Multistrikes deal 40% increasing damage while wielding a Sword");
    REQUIRE(ms.ok);
    REQUIRE(ms.mods.size() == 1);
    CHECK(ms.mods[0].stat == "MultistrikeIncrement");
    REQUIRE(ms.mods[0].conditions.size() == 1);
    CHECK(ms.mods[0].conditions[0].flag == "wielding a sword");
    // Ranger's Dirge: both Aggressions and +200% of their Effect while the build has Fervor.
    const ParseResult ranger = parseModLine("While having Fervor, gains Attack Aggression and Spell Aggression, and +200% Attack "
                                            "Aggression and Spell Aggression Effect");
    REQUIRE(ranger.ok);
    REQUIRE(ranger.mods.size() == 4);
    for (const Mod& mod : ranger.mods) CHECK((mod.conditions.size() == 1 && mod.conditions[0].flag == "fervor"));
    CHECK(parseModLine("Loses Fervor when there are no enemies in Proximity").inert);
    // Prophet's Dirge.
    const ParseResult frost = parseModLine("Upon inflicting damage, inflicts Frostbite");
    REQUIRE(frost.ok);
    CHECK(frost.mods[0].stat == "InflictFrostbite");
    // Its Max Frostbite Rating counts the kinds of damage the hits deal: Physical alone is one (+20), with Cold added
    // two (+40).
    const char* prophetRating = "+20 to Max Frostbite Rating for each damage type among Physical/Elemental/Erosion dealt recently";
    const double plainRating = run({"Upon inflicting damage, inflicts Frostbite"}).frostbiteRating;
    CHECK(run({"Upon inflicting damage, inflicts Frostbite", prophetRating}).frostbiteRating == Approx(plainRating + 20.0));
    CHECK(run({"Upon inflicting damage, inflicts Frostbite", prophetRating, "Adds 5 - 5 Cold Damage"}).frostbiteRating ==
          Approx(plainRating + 40.0));

    // Goddess of Knowledge's Dirge: +2% per 3 points of the lowest attribute, up to 80%, once per attribute tied for
    // lowest (the bonuses multiply).
    const char* lowest = "+2% additional damage per 3 points of your lowest attribute among Strength, Dexterity, and "
                         "Intelligence. (Up to 80%. If the lowest attributes are tied, the bonuses from each tied "
                         "attribute multiply with one another)";
    auto stats = [](int str, int dex, int intel) {
        return std::vector<std::string>{"+" + std::to_string(str) + " Strength", "+" + std::to_string(dex) + " Dexterity",
                                        "+" + std::to_string(intel) + " Intelligence"};
    };
    auto with = [&](std::vector<std::string> lines) {
        lines.push_back(lowest);
        return run(lines).dps;
    };
    CHECK(with(stats(30, 60, 60)) == Approx(run(stats(30, 60, 60)).dps * 1.20));   // 10 steps: +20%
    CHECK(with(stats(30, 30, 60)) == Approx(run(stats(30, 30, 60)).dps * 1.20 * 1.20));   // two tied
    CHECK(with(stats(300, 300, 300)) == Approx(run(stats(300, 300, 300)).dps * 1.80 * 1.80 * 1.80));   // capped, three tied
}

TEST_CASE("Pantheon's Elegy: the owner's answers for Elementalist, Shadowdancer, Onslaughter and Goddess of Hunting") {
    GameData data = attackData();
    data.keystones = gameData().keystones;
    for (const char* card : {"Timid", "Precise: Swiftness"}) data.skills[card] = gameData().skills[card];
    auto run = [&](std::vector<std::string> lines, std::string weapon = "", bool swiftness = false) {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Belt"}, {"name", "Pantheon's Elegy"}, {"lines", lines}});
        if (!weapon.empty()) build["items"][0]["craft"] = {{"type", weapon}};
        if (swiftness) build["skills"]["passive"] = {{{"name", "Precise: Swiftness"}}};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const SkillDpsResult plain = run({});

    // Elementalist's Dirge lowers the resistance as Penetration does (owner, 2026-11-01).
    const ParseResult res = parseModLine("-35% Elemental Resistance for enemies within 20m");
    REQUIRE(res.ok);
    REQUIRE(res.mods.size() >= 1);
    CHECK(res.mods[0].stat == "Penetration");
    CHECK(res.mods[0].value == Approx(35.0));

    // Shadowdancer's Dirge: the Physical hit is mitigated as Lightning: 30% resistance and the 30% non-physical armor
    // cut instead of 50% armor, x0.7 x0.7 / 0.5 = x0.98, its Physical bonuses kept (the Dirge's own +20% too).
    CHECK(run({"Converts Physical Damage taken by enemies within 10m to Lightning Damage"}).dps == Approx(plain.dps * 0.98));
    CHECK(run({"Shadowdancer's Dirge"}).dps == Approx(plain.dps * 0.98 * 1.20));

    // Onslaughter's Dirge: Lv. 25 Timid (+42% additional Hit Damage taken) on the dummy, only with a Two-Handed weapon.
    CHECK(run({"Onslaughter's Dirge"}).dps == Approx(plain.dps));
    const double twoHanded = run({}, "Two-Handed Sword").dps;
    CHECK(run({"Onslaughter's Dirge"}, "Two-Handed Sword").dps == Approx(twoHanded * 1.42));

    // Goddess of Hunting's Dirge: Precise: Swiftness also gives +120% Attack and Cast Speed, scaled by Aura Effect,
    // and nothing without the Aura.
    CHECK(run({"Goddess of Hunting's Dirge"}).dps == Approx(plain.dps));
    CHECK(run({"Goddess of Hunting's Dirge"}, "", true).castsPerSecond ==
          Approx(run({"+120% Attack and Cast Speed"}, "", true).castsPerSecond));
    CHECK(run({"Goddess of Hunting's Dirge", "+50% Aura Effect"}, "", true).castsPerSecond ==
          Approx(run({"+180% Attack and Cast Speed", "+50% Aura Effect"}, "", true).castsPerSecond));
}

TEST_CASE("Owner's rulings of 2026-11-03: fixed values, restrictions, returning projectiles, moving") {
    auto run = [](const char* skill, std::initializer_list<const char*> lines, std::initializer_list<const char*> flags = {},
                  std::initializer_list<const char*> flagsOff = {}) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = skill;
        b["skills"]["active"] = nlohmann::json::array({{{"name", skill}}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        for (const char* f : flags) b["config"]["flags"].push_back(f);
        for (const char* f : flagsOff) b["config"]["flags_off"].push_back(f);
        return loadBuild(attackData(), b);
    };
    const SkillDpsResult plain = calculateMainSkillDps(run("Test Strike", {}));

    // "Fixed at" sets the weapon's base; its bonuses still scale it (Demons' Touch, Death's Touch).
    {
        nlohmann::json b = attackBuild(false, false);
        b["items"][0]["lines"].push_back("Weapon Attack Speed is fixed at 1.35");
        b["items"][0]["lines"].push_back("The Critical Strike Rating is fixed at 600 for the Weapon");
        const BuildState fixed = loadBuild(attackData(), b);
        REQUIRE(fixed.weapons.size() == 1);
        CHECK(fixed.weapons[0].attackSpeed == Approx(1.35 * 1.2));
        CHECK(fixed.weapons[0].critRating == Approx(600 * 1.5));
    }
    // "Critical Strikes cannot deal additional damage": a crit hits for x1.
    CHECK(calculateMainSkillDps(run("Test Strike", {"Critical Strikes cannot deal additional damage"})).averageHit == Approx(240));
    // "Physical Damage can't be converted to other types of damage": the conversion is dropped.
    const char* toLightning = "Converts 100% of Physical Damage to Lightning Damage";
    const SkillDpsResult converted = calculateMainSkillDps(run("Test Strike", {toLightning}));
    CHECK(converted.hitDps != Approx(plain.hitDps));
    CHECK(calculateMainSkillDps(run("Test Strike", {toLightning, "Physical Damage can't be converted to other types of damage"}))
              .hitDps == Approx(plain.hitDps));
    // "+30% Attack Speed for 2 s upon hitting an Elite": the dummy is an Elite.
    CHECK(calculateMainSkillDps(run("Test Strike", {"+30% Attack Speed for 2 s upon hitting an Elite. Effect cannot stack"}))
              .castsPerSecond == Approx(1.8 * 1.3));
    // A Fervor Rating gain is a Fervor source: max Fervor's +200% Critical Strike Rating.
    CHECK(calculateMainSkillDps(run("Test Strike", {"Gains 3 Fervor Rating on a Critical Strike"})).critChance ==
          Approx(plain.critChance * 3));

    // Returning Projectiles that hit again: the cast's hits come twice, the returning ones scaled by their own bonus.
    const SkillDpsResult arrows = calculateMainSkillDps(run("Test Arrows", {}));
    const char* back = "Normal Projectiles will return after reaching their max range and will hit enemies on their path again";
    CHECK(calculateMainSkillDps(run("Test Arrows", {back})).hitDps == Approx(arrows.hitDps * 2));
    CHECK(calculateMainSkillDps(run("Test Arrows", {back, "+100% additional Returning Projectile Damage"})).hitDps ==
          Approx(arrows.hitDps * 3));
    CHECK(calculateMainSkillDps(run("Test Strike", {back})).hitDps == Approx(plain.hitDps));   // not a Projectile skill
    // "Projectile Quantity is fixed at 1": one projectile, whatever the Quantity bonuses (owner, 2026-11-03).
    const char* spread = "Has Shotgun Effect";
    CHECK(calculateMainSkillDps(run("Test Arrows", {spread, "+2 Projectile Quantity"})).projectiles == Approx(3));
    CHECK(calculateMainSkillDps(run("Test Arrows", {spread, "+2 Projectile Quantity", "Projectile Quantity is fixed at 1"}))
              .projectiles == Approx(1));

    // "Unable to use Empower Skills": a gear-triggered Aim gives nothing.
    const char* aim = "Triggers Lv. 20 Test Aim while standing still. Interval: 1 s";
    CHECK(calculateMainSkillDps(run("Test Arrows", {aim})).averageHit > arrows.averageHit);
    CHECK(calculateMainSkillDps(run("Test Arrows", {aim, "Unable to use Empower Skills"})).averageHit == Approx(arrows.averageHit));

    // Gear triggered by moving: the curse is up while the Config says the player moved recently (on when a line reads it).
    const char* moving = "Triggers Lv. 20 Timid when moving. Cooldown: 5 s";
    const BuildState mover = run("Test Strike", {moving});
    CHECK(std::ranges::find(mover.curses, "Timid") != mover.curses.end());
    CHECK(run("Test Strike", {moving}, {}, {"moved recently"}).curses.empty());
    // "For every Mobility Skill cast recently ... Stacks up to 4 time(s)": at its cap with "used mobility skill recently".
    const char* elegy = "+20% additional Channeled Skill Damage and Ailment Damage dealt by Channeled Skills for every Mobility "
                        "Skill cast recently (multiplies). Stacks up to 4 time(s)";
    const double channel = calculateMainSkillDps(run("Test Channel", {})).hitDps;
    CHECK(calculateMainSkillDps(run("Test Channel", {elegy})).hitDps == Approx(channel));
    CHECK(calculateMainSkillDps(run("Test Channel", {elegy}, {"used mobility skill recently"})).hitDps ==
          Approx(channel * std::pow(1.2, 4)));

    // Lines for one ring slot: kept only there (Ring 1 is the left ring, ASSUMED).
    const BuildState left = run("Test Strike", {"Grants 10 Blur Rating per second when equipped in the right Ring slot"});
    CHECK(std::ranges::any_of(left.lines, [](const LineReport& l) { return l.error == "inactive: only in the right ring slot"; }));
    CHECK(std::ranges::none_of(left.mods.mods(), [](const Mod& m) { return m.stat == "BlurRatingPerSecond"; }));

    // Dragon Breath Armor: no Fire Damage unless you are Ignited; its own line Ignites you on the dummy.
    CHECK(run("Test Strike", {"You always receive +3 Ignite Damage when there are enemies nearby"}).config.flag("you are ignited"));
    const ParseResult noFire = parseModLine("You cannot deal Fire Damage unless you are Ignited");
    REQUIRE(noFire.mods.size() == 1);
    CHECK(noFire.mods[0].conditions.at(0).flag == "you are ignited");
    CHECK(noFire.mods[0].conditions.at(0).negate);

    // Scorch in place of Ignite: on an Ignited dummy, -20% Elemental and Erosion Resistance (30% -> 10%).
    const double rot = calculateMainSkillDps(run("Test Rot", {}, {"ignited"})).hitDps;
    CHECK(calculateMainSkillDps(run("Test Rot", {"Inflicts Scorch instead of Ignite"}, {"ignited"})).hitDps ==
          Approx(rot * 0.9 / 0.7));
}

TEST_CASE("Synthetic Troops: more summonable troops add Module minions; fixed at 1 holds one (owner, 2026-11-03)") {
    const nlohmann::json weakness = {{"name", "Weakness Infiltration"}, {"stars", 1},
                                     {"lines", {"+30% Infiltration Effect taken by enemies for 4 s when the supported skill deals damage"}}};
    auto run = [&](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"] = {{{"name", "Test Bolt"}},
                                     {{"name", "Module: Test Squad"}, {"module_affixes", {"Cold Protocol"}},
                                      {"supports", nlohmann::json::array({weakness})}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    // The minion bug: +30% Infiltration Effect per minion. 4 minions, then 6, then 1.
    const double four = run({});
    CHECK(run({"+2 to Max Summonable Synthetic Troops"}) == Approx(four / (1.0 + 0.13 * 2.2) * (1.0 + 0.13 * 2.8)));
    CHECK(run({"The number of Max Synthetic Troops In Map is fixed at 1"}) == Approx(four / (1.0 + 0.13 * 2.2) * (1.0 + 0.13 * 1.3)));
    // "+1 Synthetic Troop Skill Level" reaches skills tagged Synthetic Troop.
    const Mod level = parseModLine("+1 Synthetic Troop Skill Level").mods.at(0);
    CHECK(level.stat == "SkillLevel");
    CHECK(level.requiredTags == bit(SkillTag::SyntheticTroop));
}

// Focus skills (owner, 2026-11-03): each gains Focus Pts its own way (its card) and spends them on a strike, worked out
// as the Focus skill with its own supports and added to the main skill's DPS.
TEST_CASE("Focus skills strike from their Focus Pts (owner, 2026-11-03)") {
    auto withFocus = [](const char* buildFile, const char* main, const char* focus, nlohmann::json supports,
                        double metres = -1.0) {
        std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/" + buildFile);
        nlohmann::json build = nlohmann::json::parse(in);
        build["skills"]["main"] = main;
        build["skills"]["passive"][3] = {{"name", focus}, {"supports", supports}};
        if (metres >= 0.0) build["config"]["vars"]["metres moved per second"] = metres;
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    const nlohmann::json none = nlohmann::json::array();
    const nlohmann::json faster = {{{"name", "Focus Acceleration"}}};
    // Corrosion Focus: 65 Pts a second, 50 per orb explosion, set off by casts of the main skill (at most every 0.15 s).
    const SkillDpsResult corrosion = withFocus("Mia_Sage_2.json", "True Flame Immolation", "Corrosion Focus", none);
    INFO("casts " << corrosion.castsPerSecond << " focus " << corrosion.focusDps);
    CHECK(corrosion.focusDps > 0.0);
    // Focus Acceleration's +75% Focus Speed: 75% more Focus Pts, so 75% more explosions while casts keep up.
    const SkillDpsResult quicker = withFocus("Mia_Sage_2.json", "True Flame Immolation", "Corrosion Focus", faster);
    const double rate = std::min(corrosion.castsPerSecond, 65.0 / 50.0), quickRate = std::min(corrosion.castsPerSecond, 65.0 * 1.75 / 50.0);
    // (Within 2%: effects that last a while after a hit, as Weakness Infiltration's, are up a little more often.)
    CHECK(quicker.focusDps == Approx(corrosion.focusDps * quickRate / rate).epsilon(0.02));
    // Flame Focus strikes only on a defeat.
    CHECK(withFocus("Mia_Sage_2.json", "True Flame Immolation", "Flame Focus", none).focusDps == 0.0);
    // Acuteness Focus: 25 Pts per Melee hit at most every 0.2 s, so 1.25 Acute Strikes a second at most.
    const SkillDpsResult acute = withFocus("Girth_Rosa.json", "Berserking Blade", "Acuteness Focus", none);
    INFO("hits " << acute.castsPerSecond * acute.hitsPerCast << " focus " << acute.focusDps);
    CHECK(acute.focusDps > 0.0);
    // Thunder Focus: 5 Pts per 2 m moved, from Config "metres moved per second"; none when standing still.
    CHECK(withFocus("Girth_Rosa.json", "Berserking Blade", "Thunder Focus", none).focusDps == 0.0);
    const SkillDpsResult thunder = withFocus("Girth_Rosa.json", "Berserking Blade", "Thunder Focus", none, 8.0);
    const SkillDpsResult thunderFast = withFocus("Girth_Rosa.json", "Berserking Blade", "Thunder Focus", none, 16.0);
    CHECK(thunder.focusDps > 0.0);
    // 2.5 Pts a metre: 20 then 40 Pts a second, 0.2 then 0.4 Thunderstrikes a second. (Its DPS does not quite double on
    // this build: Rosa's Realm of Mercury fills from the strike's own attacks, as for a Full DPS skill.)
    auto said = [](const SkillDpsResult& r, const std::string& text) {
        return std::ranges::any_of(r.breakdown.sections.at("DPS"), [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    CHECK(said(corrosion, "Corrosion Focus: 65 Focus Pts a second, 1.3 strikes a second"));
    CHECK(said(acute, "Acuteness Focus: 125 Focus Pts a second, 1.25 strikes a second"));   // 6 hits a second, gains at 5
    // Ice Focus: 30 Pts every 0.4 s on the Frostbitten dummy, 45 per Glacial Spike every 0.5 s at most.
    CHECK(said(withFocus("Girth_Rosa.json", "Berserking Blade", "Ice Focus", none), "Ice Focus: 75 Focus Pts a second, 1.67 strikes a second"));
    CHECK(said(withFocus("Girth_Rosa.json", "Berserking Blade", "Ice Focus", faster), "Ice Focus: 138 Focus Pts a second, 2 strikes a second"));   // +84% at its level
    CHECK(said(thunder, "Thunder Focus: 20 Focus Pts a second, 0.2 strikes a second"));
    CHECK(said(thunderFast, "Thunder Focus: 40 Focus Pts a second, 0.4 strikes a second"));
}

// The owner's answers of 2026-11-03 to the open coverage questions.
TEST_CASE("Owner's answers of 2026-11-03: beams, returns, cooldown limits, Stab In The Back") {
    // High Energy Beam: all its beams hit the dummy, later ones at its 70% Shotgun falloff (+2 Beams: 1 + 2 x 30%).
    auto beam = [](std::initializer_list<const char*> lines) {
        std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Girth_Rosa.json");
        nlohmann::json build = nlohmann::json::parse(in);
        build["skills"]["main"] = "High Energy Beam";
        build["skills"]["active"][0] = {{"name", "High Energy Beam"}, {"supports", nlohmann::json::array()}};
        build["skills"].erase("real_main");
        for (const char* l : lines) build["extra_lines"].push_back(l);
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    CHECK(beam({"+2 Beams"}).hitsPerCast == Approx(beam({}).hitsPerCast * 1.6));

    // A return chance: that share of the projectiles hit again.
    CHECK(parseModLine("14% chance for Attack Horizontal Projectiles to return").mods.at(0).stat == "ReturnChance");

    // "Cooldown cannot be increased above 24s" (Selves of All Realms' card) / "cannot be reduced below 0.2s": the
    // cooldown after Cooldown Recovery Speed stays within them. (Selves itself is taken as always up.)
    auto aimCooldown = [](const char* limit, const char* recovery) {
        GameData data = attackData();
        data.skills["Test Aim"]["description"] = nlohmann::json::array({nlohmann::json::array({limit})});
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Shot";
        build["skills"]["active"] = nlohmann::json::array({{{"name", "Test Shot"}}, {{"name", "Test Aim"}}});
        build["items"][0]["lines"].push_back(recovery);
        const BuildState b = loadBuild(data, build);
        const auto aim = std::ranges::find_if(b.buffUptimes, [](const auto& u) { return u.name == "Test Aim"; });
        return aim == b.buffUptimes.end() ? -1.0 : aim->cooldown;
    };
    CHECK(aimCooldown("Cooldown cannot be increased above 24s.", "-50% additional Cooldown Recovery Speed") == Approx(20.0));
    CHECK(aimCooldown("Cooldown cannot be increased above 12s.", "-50% additional Cooldown Recovery Speed") == Approx(12.0));
    CHECK(aimCooldown("Cooldown cannot be reduced below 8s", "+100% Cooldown Recovery Speed") == Approx(8.0));

    // Stab In The Back: every Main Skill cast spends Blur for +30% when a source gives it back at once; with only "Gains
    // Blur for 1 s after losing Blur", one cast in ceil(1 s x casts a second).
    const char* stab = "While Blur is active, loses Blur after casting a Main Skill, and +30% additional damage for that cast";
    const SkillDpsResult plain = skillWith("Test Bolt", {});
    CHECK(skillWith("Test Bolt", {"Has Blur"}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {"Has Blur", stab}).hitDps == Approx(plain.hitDps * 1.3));
    const double share = 1.0 / std::ceil(plain.castsPerSecond - 1e-9);
    CHECK(skillWith("Test Bolt", {"Gains Blur for 1 s after losing Blur", stab}).hitDps == Approx(plain.hitDps * (1.0 + 0.3 * share)));
    CHECK(skillWith("Test Bolt", {stab}).hitDps == Approx(plain.hitDps));   // no Blur
}

// A Focus skill's buff takes Focus Effect (owner, 2026-11-03); the card's "for this skill" lines stay the skill's own.
TEST_CASE("Focus Effect scales a Focus skill's buff (owner, 2026-11-03)") {
    auto run = [](std::initializer_list<const char*> lines) {
        GameData data = attackData();
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i)
            rows.push_back({{"level", i},
                            {"text", {"Activates Focus and gains a buff:", "+20% additional Physical Damage",
                                      "This skill gains 25 Focus Pts on Melee hits. Interval: 0.2 s",
                                      "+4% additional damage for this skill", "Test Spikes:", "Deals 100% Weapon Attack Damage."}}});
        data.skills["Test Focus"] = {{"name", "Test Focus"}, {"tags", {"Area", "Focus", "Physical", "Attack"}},
                                     {"stats", {{"Sealed Mana", "20%"}}}, {"levels", rows}};
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = nlohmann::json::array({{{"name", "Test Focus"}}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const double plain = calculateMainSkillDps(loadBuild(attackData(), attackBuild(false, false))).hitDps;
    const SkillDpsResult focused = run({});
    CHECK(focused.hitDps == Approx(plain * 1.2));   // the buff; "+4% ... for this skill" is the Focus skill's only
    CHECK(focused.focusDps > 0.0);
    CHECK(run({"+100% Focus Effect"}).hitDps == Approx(plain * 1.4));
    CHECK(run({"When Focus Skills are equipped in the Passive Skill Slot: -70% additional Focus Skill Damage, +70% Focus "
               "Buff Effect"}).hitDps == Approx(plain * 1.34));
    CHECK(run({"When Focus Skills are equipped in the Active Skill Slot: +30% additional Focus Skill Damage, -10% Focus "
               "Buff Effect"}).hitDps == Approx(plain * 1.2));
}

// The owner's answers to the second set of coverage questions (2026-11-03).
TEST_CASE("Set 2 rulings: Focus supports, Transcendence, Melting Strike (owner, 2026-11-03)") {
    auto girth = [](const char* focus, nlohmann::json supports, std::initializer_list<const char*> extra = {}) {
        std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Girth_Rosa.json");
        nlohmann::json build = nlohmann::json::parse(in);
        build["skills"]["main"] = "Berserking Blade";
        build["skills"]["passive"][3] = {{"name", focus}, {"supports", supports}};
        for (const char* l : extra) build["extra_lines"].push_back(l);
        build["config"]["vars"]["metres moved per second"] = 8.0;   // Thunder Focus: 20 Pts a second
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    auto said = [](const SkillDpsResult& r, const std::string& text) {
        return std::ranges::any_of(r.breakdown.sections.at("DPS"), [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    const nlohmann::json none = nlohmann::json::array();
    // "+30 Focus Pts required to trigger the supported skill" (Dull Pain): each Acute Strike spends 130 of the 125 a second.
    CHECK(said(girth("Acuteness Focus", none, {"+30 Focus Pts required to trigger the supported skill"}),
               "Acuteness Focus: 125 Focus Pts a second, 0.962 strikes a second"));
    // "+40% additional Thunder Focus Damage": that Focus skill's strikes only.
    const SkillDpsResult thunder = girth("Thunder Focus", none, {});
    const SkillDpsResult boosted = girth("Thunder Focus", none, {"+40% additional Thunder Focus Damage"});
    CHECK(boosted.focusDps > thunder.focusDps);
    CHECK(boosted.hitDps == Approx(thunder.hitDps));
    // Mortal's Reverie: Transcendence 4 s per 1000 Pts spent: Acuteness spends 125 a second, so it is up half the time.
    CHECK(said(girth("Acuteness Focus", none, {"For every 1000 Focus Pts of the same skill consumed, gain Transcendence for 4 s"}),
               "Transcendence up 50%"));
    // Flame Focus: Flint: Melting Strike on hit, 15 Pts per Ignite inflicted.
    const SkillDpsResult flame = girth("Flame Focus", none, {"+100% chance to Ignite targets"});
    CHECK(flame.focusDps == 0.0);   // a defeat sets it off
    const SkillDpsResult flint = girth("Flame Focus", {{{"name", "Flame Focus: Flint (Magnificent)"}}}, {"+100% chance to Ignite targets"});
    CHECK(flint.focusDps > 0.0);
    CHECK(said(flint, "Flame Focus: 90.1 Focus Pts a second, 0.901 strikes a second"));   // 6.01 hits x 15 Pts
}

TEST_CASE("Set 2 rulings: granted buffs, Triple and Quadruple Damage, Spell Burst on waves (owner, 2026-11-03)") {
    // "Gains Lv. 20 Precise: Acuteness Focus Buff": its +15.6% additional Physical Damage, no strikes.
    GameData data = attackData();
    data.skills["Precise: Acuteness Focus"] = *gameData().skill("Precise: Acuteness Focus");
    data.skills["Summon Thunder Magus"] = *gameData().skill("Summon Thunder Magus");
    auto run = [&](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const SkillDpsResult plain = run({});
    const SkillDpsResult focus = run({"Gains Lv. 20 Precise: Acuteness Focus Buff"});
    CHECK(focus.hitDps == Approx(plain.hitDps * 1.156));
    CHECK(focus.focusDps == 0.0);
    // "Gains the Origin of Spirit Magus Effect of a Lv. 20 Thunder Magus": +7.25% additional damage per hit.
    CHECK(run({"Gains the Origin of Spirit Magus Effect of a Lv. 20 Thunder Magus"}).averageHit == Approx(plain.averageHit * 1.0725));
    // Three-Eyed Cat needs an Aura, Focus and an Origin at once; the granted ones count.
    const char* cat = "+30% additional damage when simultaneously affected by Aura, Focus, and Origin of Spirit Magus";
    CHECK(run({cat, "Gains Lv. 20 Precise: Acuteness Focus Buff"}).hitDps == Approx(focus.hitDps));
    nlohmann::json withAura = attackBuild(false, false);
    withAura["config"]["vars"]["auras"] = 1;
    withAura["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                 {"lines", {cat, "Gains Lv. 20 Precise: Acuteness Focus Buff",
                                            "Has Lv. 20 Thunder Magus Origin of Spirit Magus Effect"}}});
    nlohmann::json noCat = withAura;
    noCat["items"].back()["lines"].erase(0);
    CHECK(calculateMainSkillDps(loadBuild(data, withAura)).hitDps ==
          Approx(calculateMainSkillDps(loadBuild(data, noCat)).hitDps * 1.3));

    // Triple Damage rolled first: 50% Triple, else Double at 50%: 0.5 x 3 + 0.5 x 1.5 = 2.25 against 1.
    CHECK(run({"+50% chance to deal Triple Damage", "+50% chance to deal Double Damage"}).hitDps ==
          Approx(plain.hitDps * 2.25));
    // The Double chance past 100% is the Quadruple chance: 150% gives half the hits x4, half x2.
    CHECK(run({"+150% chance to deal Double Damage",
               "For every 1% overflown Double Damage Chance, there is a 1% chance to deal Quadruple Damage instead"}).hitDps ==
          Approx(plain.hitDps * 3.0));

    // Spell Burst spent by eruptions (owner: per eruption; only the part the card names): Flame Jet erupts twice a
    // second, Spell Burst (3) fills every 2 s, so a quarter of the eruptions' Fire Bombs take +100% x 3. The eruption's
    // own hit (10) does not: (10 + 200 x 1.75) / 210.
    const double jet = skillWith("Test Jet", {"+3 Max Spell Burst"}).hitDps;
    CHECK(skillWith("Test Jet", {"+3 Max Spell Burst", "When the supported skill erupts Fire Bombs, if Spell Burst is at max "
                                 "stacks, you can consume Spell Burst. +100% additional Hit Damage for these Fire Bombs for "
                                 "each stack consumed"}).hitDps == Approx(jet * (10.0 + 200.0 * 1.75) / 210.0));
    // "+50% chance to immediately gain 1 stack(s) of Spell Burst Charge when using a skill" (owner, 2026-11-03): the
    // Terra skill's recasts and the casts of the other skills ticked for Full DPS (a fast Path of Flames; here Test
    // Bolt) fill it faster. Stacks a second: 3 / 2 s + 0.5 x uses; the share of the 2 eruptions a second that find it full.
    auto withBolt = [](bool ticked) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Jet";
        build["skills"]["active"][0]["name"] = "Test Jet";
        build["skills"]["active"][1] = {{"name", "Test Bolt"}, {"supports", nlohmann::json::array()}, {"full_dps", ticked}};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines",
            {"+3 Max Spell Burst", "+50% chance to immediately gain 1 stack(s) of Spell Burst Charge when using a skill",
             "When the supported skill erupts Fire Bombs, if Spell Burst is at max stacks, you can consume Spell Burst. +100% "
             "additional Hit Damage for these Fire Bombs for each stack consumed"}}});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    auto share = [](const SkillDpsResult& r, double uses) { return std::min(1.0, (1.5 + 0.5 * uses) / 3.0 / r.castsPerSecond); };
    const SkillDpsResult alone = withBolt(false);
    const SkillDpsResult ticked = withBolt(true);
    nlohmann::json boltBuild = attackBuild(false, false);
    boltBuild["skills"]["main"] = "Test Bolt";
    boltBuild["skills"]["active"][0]["name"] = "Test Bolt";
    const double bolt = calculateMainSkillDps(loadBuild(attackData(), boltBuild)).castsPerSecond;
    REQUIRE(bolt > 0.0);
    const double terra = (alone.hitDps / jet * 210.0 - 10.0) / 200.0 - 1.0;   // the share the Terra recasts alone give, x 3
    CHECK(ticked.hitDps == Approx(jet * (10.0 + 200.0 * (1.0 + terra + 3.0 * (share(ticked, bolt) - share(ticked, 0.0)))) / 210.0));
    CHECK(ticked.hitDps > alone.hitDps);
}

TEST_CASE("Synthetic Troops deal their minions' damage (owner, 2026-11-03)") {
    const GameData& data = gameData();
    auto troopBuild = [](const char* main, int level = 20, std::initializer_list<const char*> supports = {},
                         std::initializer_list<const char*> lines = {}) {
        nlohmann::json skill = {{"name", main}, {"level", level}, {"supports", nlohmann::json::array()}};
        for (const char* sup : supports) skill["supports"].push_back({{"name", sup}, {"level", 20}});
        nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", main}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return build;
    };
    auto dps = [&](const nlohmann::json& build) { return calculateMainSkillDps(loadBuild(data, build)).dps; };

    // Machine Guard: 4 troops using Overpower (54% of the Lv. 20 Base Damage 300, cast speed 1.43); Onslaught Punch is a
    // gap closer, used only when far from the enemy, never on the dummy (owner). The dummy's armor takes half; 500
    // Critical Strike Rating is 5% at x1.5.
    REQUIRE(loadBuild(data, troopBuild("Summon Machine Guard")).main.minions.skills.size() == 1);
    const double guard = 4 * 1.43 * 300 * 0.54 * 0.5 * (0.95 + 0.05 * 1.5);
    CHECK(dps(troopBuild("Summon Machine Guard")) == Approx(guard));
    // Above Lv. 20 the Base Damage stays and each level adds +10% additional damage (multiplies) up to Lv. 30.
    CHECK(dps(troopBuild("Summon Machine Guard", 25)) == Approx(guard * std::pow(1.1, 5)));

    // Your lines reach the troops only when they name Minions; debuffs on the enemy count for them.
    CHECK(dps(troopBuild("Summon Machine Guard", 20, {}, {"+100% damage"})) == Approx(guard));
    CHECK(dps(troopBuild("Summon Machine Guard", 20, {}, {"+20% Minion Damage"})) == Approx(guard * 1.2));
    CHECK(dps(troopBuild("Summon Machine Guard", 20, {}, {"Enemies take +20% additional damage"})) == Approx(guard * 1.2));
    CHECK(dps(troopBuild("Summon Machine Guard", 20, {}, {"+50% Minion Critical Strike Damage"})) ==
          Approx(guard / (0.95 + 0.05 * 1.5) * (0.95 + 0.05 * 2.0)));

    // Command, one multiplier of +3% a point, settles where its return (13 a second, +7 for every whole 10 points) catches
    // up with the gains. It moves in 0.1 s ticks, return then gain, and shows the lower value two thirds of a tick (the
    // owner's recording, 2026-11-04): 5.5 a second holds none, 15 averages 8.9, 21 averages 18.3.
    CHECK(loadBuild(data, troopBuild("Summon Machine Guard", 20, {}, {"+ 5.5 Command per second"})).config.var("command") == 0.0);
    CHECK(dps(troopBuild("Summon Machine Guard", 20, {}, {"+ 15 Command per second"})) == Approx(guard * (1 + 0.03 * 8.9)).epsilon(0.002));
    CHECK(dps(troopBuild("Summon Machine Guard", 20, {}, {"+ 21 Command per second"})) == Approx(guard * (1 + 0.03 * 18.3)).epsilon(0.002));
    // The recording: 38 a second flickers 40, 36, 39, 36 and averages 37.6; 42 climbs past 40 and averages 46.9.
    CHECK(loadBuild(data, troopBuild("Summon Machine Guard", 20, {}, {"+ 38 Command per second"})).config.var("command").value_or(0.0) ==
          Approx(37.57).epsilon(0.005));
    CHECK(loadBuild(data, troopBuild("Summon Machine Guard", 20, {}, {"+ 42 Command per second"})).config.var("command").value_or(0.0) ==
          Approx(46.9).epsilon(0.005));
    CHECK(dps(troopBuild("Summon Machine Guard", 20, {}, {"+ 21 Command per second", "-90 Max Command"})) == Approx(guard * (1 + 0.03 * 8.67)).epsilon(0.002));

    // Mechanical Modification: half the troops (rounding up), +150% additional damage for each.
    const BuildState halved = loadBuild(data, troopBuild("Summon Machine Guard", 20, {"Mechanical Modification"}));
    CHECK(halved.main.minions.troops == 2);
    CHECK(calculateMainSkillDps(halved).dps == Approx(guard / 2 * 2.5));
    // At most 6 Synthetic Troops in a map.
    CHECK(loadBuild(data, troopBuild("Summon Machine Guard", 20, {}, {"+4 to Max Summonable Synthetic Troops"})).main.minions.troops == 6);

    // Grim Phantom: its Destructive Light Cannon (157%, cast speed 1) comes with each of your casts of the skill, High
    // Energy Beam (46%, 1.25) in between. Their Physical Damage is converted to Lightning, taken through the dummy's 30%
    // resistance and 30% non-Physical armor. At 0.5 recasts a second each phantom spends half its time on the Cannon.
    nlohmann::json phantomBuild = troopBuild("Summon Grim Phantom");
    phantomBuild["config"]["vars"]["troop skill casts per second"] = 0.5;
    const BuildState phantom = loadBuild(data, phantomBuild);
    REQUIRE(phantom.main.minions.skills.size() == 2);
    CHECK(calculateMainSkillDps(phantom).dps ==
          Approx(phantom.main.minions.troops * 300 * 0.7 * 0.7 * (0.95 + 0.05 * 1.5) * (0.5 * 1.57 + 0.5 * 1.25 * 0.46)));
    phantomBuild["config"]["vars"]["troop skill casts per second"] = 0.0;
    CHECK(dps(phantomBuild) == Approx(phantom.main.minions.troops * 1.25 * 300 * 0.46 * 0.7 * 0.7 * (0.95 + 0.05 * 1.5)));

    // A Module's affixes for its own minions: Damage Boost Program: Fire on Ratlin Stormer Captains, whose damage is Fire.
    nlohmann::json ratlin = troopBuild("Module: Ratlin Stormer Captain");
    const double plainRatlin = dps(ratlin);
    CHECK(plainRatlin > 0.0);
    ratlin["skills"]["active"][0]["module_affixes"] = {"Damage Boost Program: Fire"};
    CHECK(dps(ratlin) == Approx(plainRatlin * 1.15));
    ratlin["skills"]["active"][0]["module_affixes"] = {"Damage Boost Program: Cold"};
    CHECK(dps(ratlin) == Approx(plainRatlin));

    // Max Life, as any Life: base x increased x additional (the nearest troop's, for Spell Tangle).
    CHECK(loadBuild(data, troopBuild("Summon Machine Guard")).config.var("synthetic troop max life") == Approx(1500));
    CHECK(loadBuild(data, troopBuild("Summon Machine Guard", 20, {"Defense Form"}, {"+20% Minion Max Life"}))
              .config.var("synthetic troop max life") == Approx(1500 * 1.2 * 1.1475));

    // Full DPS: a second troop skill ticked adds its troops' damage.
    nlohmann::json both = troopBuild("Summon Machine Guard");
    both["skills"]["active"].push_back({{"name", "Summon Spider Tank"}, {"level", 20}, {"supports", nlohmann::json::array()}, {"full_dps", true}});
    nlohmann::json tank = troopBuild("Summon Spider Tank");
    const FullDpsResult full = calculateFullDps(data, both);
    CHECK(full.dps == Approx(dps(both) + dps(tank)));
}

TEST_CASE("Synthetic Troops, set 2: shotguns, cast buffs, Blitz Strike, resistance cuts, Minion Skill Level (owner, 2026-11-03)") {
    const GameData& data = gameData();
    auto troopBuild = [](const char* main, std::initializer_list<const char*> lines = {}) {
        nlohmann::json skill = {{"name", main}, {"level", 20}, {"supports", nlohmann::json::array()}};
        nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", main}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return build;
    };
    auto dps = [&](const nlohmann::json& build) { return calculateMainSkillDps(loadBuild(data, build)).dps; };
    const double crit = 0.95 + 0.05 * 1.5;
    const double fire = 0.7 * 0.7;   // the dummy's 30% resistance and 30% non-Physical armor

    // "+N Minion Skill Level" raises the skills that summon Minions (tlidb /cn/): Lv. 25 is x1.1^5.
    const double guard = 4 * 1.43 * 300 * 0.54 * 0.5 * crit;
    CHECK(dps(troopBuild("Summon Machine Guard", {"+5 Minion Skill Level"})) == Approx(guard * std::pow(1.1, 5)));
    // Your auras reach the troops (owner, 2026-11-07): Weapon Amplification Lv. 20, +35% additional Physical Damage.
    nlohmann::json amplified = troopBuild("Summon Machine Guard");
    amplified["skills"]["passive"] = {{{"name", "Weapon Amplification"}, {"level", 20}, {"supports", nlohmann::json::array()}}};
    CHECK(dps(amplified) == Approx(dps(troopBuild("Summon Machine Guard")) * 1.35));

    // Ratlin Stormer Captain (all Fire): Blitz Strike every 8 s; Burst Hammer in between, its 3 waves hitting with the
    // Shotgun Effect (later ones at 36%), and the Burst Hammer after each Blitz Strike at +100%.
    const double hammers = (1.0 - 0.125 / 0.83) * 0.83;
    const double ratlin = 4 * 300 * crit * fire * (0.125 * 0.75 + hammers * 0.64 * (1 + 2 * 0.36) * (1 + 0.125 / hammers));
    CHECK(dps(troopBuild("Module: Ratlin Stormer Captain")) == Approx(ratlin));
    // A cut to the enemy's resistance is a debuff, so it reaches the troops: 30% becomes -5%.
    CHECK(dps(troopBuild("Module: Ratlin Stormer Captain", {"-35% Elemental Resistance for enemies within 20m"})) ==
          Approx(ratlin / 0.7 * 1.05));

    // Huge Ember Automaton: Searing Crush every 10 s gains "+50% additional damage dealt. Lasts 5 s", up half the time,
    // for both its skills.
    const double crushes = 0.1, strikes = (1.0 - 0.1 / 0.42) * 1.43;
    CHECK(dps(troopBuild("Module: Huge Ember Automaton")) ==
          Approx(4 * 300 * crit * fire * 1.25 * (crushes * 1.49 + strikes * 0.54)));
}

TEST_CASE("Synthetic Troops, set 3: Dark Gate's Command, halving after the cap, Double Damage, ailments (owner, 2026-11-03)") {
    const GameData& data = gameData();
    auto troopBuild = [](const char* main, std::initializer_list<const char*> supports = {},
                         std::initializer_list<const char*> lines = {}) {
        nlohmann::json skill = {{"name", main}, {"level", 20}, {"supports", nlohmann::json::array()}};
        for (const char* sup : supports) skill["supports"].push_back({{"name", sup}, {"level", 20}});
        nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", main}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return build;
    };
    auto dps = [&](const nlohmann::json& build) { return calculateMainSkillDps(loadBuild(data, build)).dps; };

    // Mechanical Modification halves after the map's cap: 4 + 4 troops are 6, then 3.
    CHECK(loadBuild(data, troopBuild("Summon Machine Guard", {"Mechanical Modification"}, {"+4 to Max Summonable Synthetic Troops"}))
              .main.minions.troops == 3);

    // Dark Gate's Euphoria "Gains 19.5 Command" once per its 5 s cooldown: Command falls back at 20 a second down to 10,
    // then 13 a second, in 0.1 s ticks: it averages about 1.95 over 5 s.
    nlohmann::json gate = troopBuild("Summon Machine Guard");
    gate["skills"]["active"].push_back({{"name", "Dark Gate"}, {"level", 20}, {"supports", nlohmann::json::array()}});
    CHECK(loadBuild(data, gate).config.var("command").value_or(0.0) == Approx(1.95).epsilon(0.01));

    // Double Damage, as yours: a 20% chance is x1.2.
    const double guard = dps(troopBuild("Summon Machine Guard"));
    CHECK(dps(troopBuild("Summon Machine Guard", {}, {"+20% chance for Minions to deal Double Damage"})) == Approx(guard * 1.2));

    // Ailments, as yours: Ratlin Stormer Captains landing many hits keep the one Ignite up, 10 Base Ignite Damage a
    // second through the dummy's 30% Fire Resistance.
    const double ratlin = dps(troopBuild("Module: Ratlin Stormer Captain"));
    CHECK(dps(troopBuild("Module: Ratlin Stormer Captain", {}, {"+30% Ignite chance for Minions", "Adds 10 - 10 Base Ignite Damage to Minions"})) ==
          Approx(ratlin + 10 * 0.7));
    // Lean Phantom's Sin of the Fallen (every 10 s) Wilts with its own "+100% Wilt Chance ... adds 5 - 5 Base Wilt
    // Damage": 4 troops x 0.1 a second x 1.5 s = 0.6 stacks of 5 Erosion a second.
    const SkillDpsResult lean = calculateMainSkillDps(loadBuild(data, troopBuild("Module: Lean Phantom")));
    REQUIRE(lean.ailments.size() == 1);
    CHECK(lean.ailments[0].name == "wilt");
    CHECK(lean.ailments[0].dps == Approx(0.6 * 5 * 0.7));
}

TEST_CASE("Synthetic Troops, set 4: recasts and resummons, Pyromania, Destructive Light Cannon's beams (owner, 2026-11-03)") {
    const GameData& data = gameData();
    auto troopBuild = [](const char* main, std::initializer_list<const char*> lines = {}) {
        nlohmann::json skill = {{"name", main}, {"level", 20}, {"supports", nlohmann::json::array()}};
        nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", main}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return build;
    };
    auto dps = [&](const nlohmann::json& build) { return calculateMainSkillDps(loadBuild(data, build)).dps; };
    const double crit = 0.95 + 0.05 * 1.5;
    const double fire = 0.7 * 0.7;   // the dummy's 30% resistance and 30% non-Physical armor

    // Summon Grim Phantom is cast on its 5 s cooldown (it summons the phantoms by itself): each phantom's Destructive
    // Light Cannon comes 0.2 times a second, High Energy Beam fills the rest.
    const BuildState phantom = loadBuild(data, troopBuild("Summon Grim Phantom"));
    const double cannon = 0.2 * 1.57, beam = 0.8 * 1.25 * 0.46;
    CHECK(calculateMainSkillDps(phantom).dps == Approx(phantom.main.minions.troops * 300 * fire * crit * (cannon + beam)));
    // "For every 1 Beam(s), this skill +21.5% additional damage": the phantoms' +2 Beams make it +43%.
    CHECK(dps(troopBuild("Summon Grim Phantom", {"+2 Beams for minions summoned by this skill"})) ==
          Approx(phantom.main.minions.troops * 300 * fire * crit * (cannon * 1.43 + beam)));

    // Without a recast the troops stay: Ratlin Stormer Captains use Blitz Strike every 8 s (set 2).
    const double hammerHit = 0.64 * (1 + 2 * 0.36);
    auto ratlin = [&](double blitz) {   // Blitz Strikes a second; Burst Hammers (0.83 a second) fill the rest
        const double hammers = (1.0 - blitz / 0.83) * 0.83;
        return 4 * 300 * crit * fire * (blitz * 0.75 + hammers * hammerHit * (1 + std::min(1.0, blitz / std::max(hammers, 1e-9))));
    };
    CHECK(dps(troopBuild("Module: Ratlin Stormer Captain")) == Approx(ratlin(0.125)));
    // Recast twice a second (Config "troop skill casts per second"), they are resummoned one at a time: each troop is new
    // every 2 s, its cooldown starting over, so it uses Blitz Strike once every 2 s.
    nlohmann::json recast = troopBuild("Module: Ratlin Stormer Captain");
    recast["config"]["vars"]["troop skill casts per second"] = 2.0;
    CHECK(dps(recast) == Approx(ratlin(0.5)));
    // Rally's +1 at a time: each troop is new every second, Blitz Strike as often as its 0.83 cast speed allows.
    recast["items"][0]["lines"].push_back("Synthetic Troop Minions summoned at a time +1");
    CHECK(dps(recast) == Approx(4 * 300 * crit * fire * 0.83 * 0.75));
    // An Activation Medium every 0.5 s, or Config "recast troop skills at cast speed", is held to the Module's own 4 s
    // cooldown (ASSUMED): each troop is new every 16 s, two Blitz Strikes a cycle, as often as without recasts.
    const char* rhythm = "Triggers the supported skill on the closest enemy within 20m every 0.5s";
    CHECK(dps(troopBuild("Module: Ratlin Stormer Captain", {rhythm})) == Approx(ratlin(0.125)));
    nlohmann::json fast = troopBuild("Module: Ratlin Stormer Captain");
    fast["config"]["flags"] = {"recast troop skills at cast speed"};
    CHECK(dps(fast) == Approx(ratlin(0.125)));
    // Moto's Order Calling cuts the Modules' cooldown to 0.1 s (owner, 2026-11-04): the 0.5 s Medium recasts it every
    // 0.5 s, each troop is new every 2 s and uses Blitz Strike once in that time.
    CHECK(dps(troopBuild("Module: Ratlin Stormer Captain", {rhythm, "The cooldown of Modularization Skills is reduced to 0.1s"})) ==
          Approx(ratlin(0.5)));
    // A Firebomb every 15 s becomes two every 16 s once Chief Machinists are resummoned every 16 s.
    const double machinist = dps(troopBuild("Module: Chief Machinist"));
    CHECK(dps(troopBuild("Module: Chief Machinist", {rhythm})) > machinist);

    // Chief Machinist: Firebomb every 15 s; Pyromania's Flame Terra in between deals 68% of Base Damage a second as
    // Persistent Fire Damage, through the dummy's resistance, without crit or armor.
    CHECK(machinist == Approx(4 * 300 * (1.0 / 15 * 0.73 * fire * crit + 0.68 * 0.7)));
}

TEST_CASE("Moto's Order Calling: Overload, Overload Program, Charge Forward, Radiation Field (owner, 2026-11-04)") {
    const GameData& data = gameData();
    auto troopBuild = [](const char* main, std::vector<const char*> lines = {}) {
        nlohmann::json skill = {{"name", main}, {"level", 20}, {"supports", nlohmann::json::array()}};
        nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", main}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return build;
    };
    auto dps = [&](const nlohmann::json& build) { return calculateMainSkillDps(loadBuild(data, build)).dps; };
    const char* orderCalling = "Within 4 s after a Summon Skill is cast, all your Minions will gain Overload. Cooldown: 12 s";
    const char* grants = "Overload grants +60% additional damage";
    const char* fast = "The cooldown of Modularization Skills is reduced to 0.1s";
    const char* rhythm = "Triggers the supported skill on the closest enemy within 20m every 0.5s";
    const char* allIn = "+140% additional Overload Effect when a Minion gains Overload for the first time";
    const char* program = "Gains Overload for 6 s after a Synthetic Troop Minion is spawned";
    const char* defeated = "Synthetic Troop Minions will be defeated 6 s after spawning";
    const std::vector<const char*> moto = {orderCalling, grants, fast, rhythm};
    auto with = [&](std::initializer_list<const char*> more) {
        std::vector<const char*> v = moto;
        v.insert(v.end(), more);
        return troopBuild("Module: Ratlin Stormer Captain", v);
    };
    const double plain = dps(troopBuild("Module: Ratlin Stormer Captain", {fast, rhythm}));

    // Recast every 0.5 s, each Ratlin lives 2 s. Order Calling comes every 12 s (24 casts); the troops summoned within
    // 4 s of it (9 of the 24 casts) gain its 4 s Overload, which outlasts them, and those summoned in the last 1.5 s
    // before the next one gain it for 0.5, 1 and 1.5 s: up (9 x 2 + 3) / 48 = 43.75% of the time, at +60%.
    const double up = (9 * 2 + 3) / 48.0;
    CHECK(dps(with({})) == Approx(plain * (1 + up * 0.6)));
    // "+22% additional damage when Minions have Overload" counts for the same share; All In's +140% for a first one.
    CHECK(dps(with({"+22% additional damage when Minions have Overload"})) == Approx(plain * (1 + up * (1.6 * 1.22 - 1))));
    CHECK(dps(with({allIn})) == Approx(plain * (1 + up * 1.44)));

    // Overload Program: every troop spawns with a first Overload and lives 6 s unless resummoned first; with All In
    // it is +144%, until an Order Calling refreshes it (3 of the 48 s, as above) to +60%. Never resummoned, the
    // troops are gone.
    CHECK(dps(with({program, defeated, allIn})) == Approx(plain * (45.0 / 48 * 2.44 + 3.0 / 48 * 1.6)));
    CHECK(dps(troopBuild("Module: Ratlin Stormer Captain", {orderCalling, grants, program, defeated})) == 0.0);
    // Its "+30% additional Overload Effect": +78%.
    CHECK(dps(with({program, defeated, "+30% additional Overload Effect"})) == Approx(plain * 1.78));

    // Charge Forward: +18% Overload Effect for every whole 5 Command; 21 Command a second averages 18.3, three steps.
    const char* command = "+ 21 Command per second";
    CHECK(dps(with({program, defeated, command, "+18% Overload Effect for every 5 Command owned, up to +180%"})) ==
          Approx(dps(with({program, defeated, command})) / 1.6 * (1 + 0.6 * 1.54)));

    // Summon Grim Phantom, cast on its 5 s cooldown, gives Overload every 15 s: up 4 s of every 15.
    const double phantom = dps(troopBuild("Summon Grim Phantom"));
    CHECK(dps(troopBuild("Summon Grim Phantom", {orderCalling, grants})) == Approx(phantom * (1 + 4.0 / 15 * 0.6)).epsilon(0.005));
    // Veteran's +180% additional Overload Duration: 11.2 s of every 15.
    CHECK(dps(troopBuild("Summon Grim Phantom", {orderCalling, grants, "+180% additional Overload Duration"})) ==
          Approx(phantom * (1 + 11.2 / 15 * 0.6)).epsilon(0.005));

    // Any minion skill's cast gives it, not only the troop skill's: Machine Guards never resummoned, with a Summon skill
    // cast every 4 s on its cooldown, are under Overload 4 s of every 12.
    nlohmann::json others = troopBuild("Summon Machine Guard", {orderCalling, grants});
    others["config"]["vars"]["other summon skill casts per second"] = 0.25;
    const double guardPlain = dps(troopBuild("Summon Machine Guard"));
    CHECK(dps(others) == Approx(guardPlain * (1 + 4.0 / 12 * 0.6)).epsilon(0.005));
    CHECK(dps(troopBuild("Summon Machine Guard", {orderCalling, grants})) == Approx(guardPlain));
    // Dark Gate, a Summon skill cast on its 5 s cooldown, counts.
    nlohmann::json gate = troopBuild("Summon Machine Guard", {orderCalling, grants});
    gate["skills"]["active"].push_back({{"name", "Dark Gate"}, {"level", 20}, {"supports", nlohmann::json::array()}});
    CHECK(loadBuild(data, gate).summonCycles == std::vector{5.0});
    // Its cooldown decides when Order Calling comes: the first cast after 12 s is the one at 15 s, Overload up 4 s of
    // 15. Its own buff lasts the 3 s of its card: +7.8% additional Minion Damage up 3 s of 5, its Command as before.
    const BuildState gated = loadBuild(data, gate);
    REQUIRE(gated.buffUptimes.size() == 1);
    CHECK(gated.buffUptimes[0].uptime == Approx(0.6));
    nlohmann::json gateOnly = gate;
    gateOnly["items"][0]["lines"] = nlohmann::json::array();
    CHECK(dps(gate) == Approx(dps(gateOnly) * (1 + 4.0 / 15 * 0.6)).epsilon(0.005));

    // "+N Minion Skill Level" raises skills that summon Minions, not Dark Gate or Machine Army (owner, 2026-11-04).
    nlohmann::json levelled = gate;
    levelled["items"][0]["lines"] = nlohmann::json::array({"+2 Minion Skill Level"});
    levelled["skills"]["active"][1]["level"] = 16;
    levelled["skills"]["active"].push_back({{"name", "Machine Army"}, {"level", 16}, {"supports", nlohmann::json::array()}});
    const BuildState levelledState = loadBuild(data, levelled);
    CHECK(levelledState.skillLevels.at("Dark Gate") == 16);
    CHECK(levelledState.skillLevels.at("Machine Army") == 16);
    CHECK(levelledState.skillLevels.at("Summon Machine Guard") == 22);
    // Nor Radical Order, a Summon-tagged Aura: Lv. 15 stays +30% in game with +3 Minion Skill Level (owner, 2026-11-04).
    nlohmann::json order = troopBuild("Summon Machine Guard");
    order["items"][0]["lines"] = nlohmann::json::array({"+3 Minion Skill Level"});
    order["skills"]["passive"] = nlohmann::json::array({{{"name", "Radical Order"}, {"level", 15}, {"supports", nlohmann::json::array()}}});
    const BuildState orderState = loadBuild(data, order);
    CHECK(orderState.skillLevels.at("Radical Order") == 15);
    nlohmann::json noOrder = order;
    noOrder["skills"]["passive"] = nlohmann::json::array();
    CHECK(dps(order) == Approx(dps(noOrder) * 1.30));

    // Maniacal Army's 15 Command a second, a support's line scoped to its skill, averages 8.9 Command.
    nlohmann::json maniacal = troopBuild("Summon Machine Guard");
    maniacal["skills"]["active"][0]["supports"].push_back({{"name", "Maniacal Army"}, {"level", 20}});
    CHECK(loadBuild(data, maniacal).config.var("command").value_or(0.0) == Approx(8.9).epsilon(0.002));

    // A support on the troop skill applies to the minions' skills by their tags (owner, 2026-11-04), without Minion
    // words: Aimed Shot takes Quick Decision's speed and Wind Projectiles' and Multiple Projectiles' damage. Overpower
    // is no Projectile skill.
    auto supported = [&](const char* main, const char* support) {
        nlohmann::json build = troopBuild(main);
        build["skills"]["active"][0]["supports"].push_back({{"name", support}, {"level", 20}});
        return dps(build);
    };
    const double tank = dps(troopBuild("Summon Spider Tank"));
    CHECK(supported("Summon Spider Tank", "Quick Decision") == Approx(tank * 1.245));
    CHECK(supported("Summon Spider Tank", "Wind Projectiles") == Approx(tank * 1.25));
    CHECK(supported("Summon Spider Tank", "Multiple Projectiles") == Approx(tank * 1.15));
    CHECK(supported("Summon Machine Guard", "Wind Projectiles") == Approx(guardPlain));

    // Bond is up on the dummy once the build can obtain it (owner, 2026-11-04).
    CHECK(dps(troopBuild("Summon Machine Guard", {"Can obtain Bond", "+5% additional Minion Damage while having Bond"})) ==
          Approx(dps(troopBuild("Summon Machine Guard", {"Can obtain Bond"})) * 1.05));
    CHECK(dps(troopBuild("Summon Machine Guard", {"+5% additional Minion Damage while having Bond"})) == Approx(guardPlain));

    // Veteran's +20% Attack and Cast Speed with Overload: up the whole time with Overload Program, x1.2 on Machine Guards.
    const std::vector<const char*> overloaded = {orderCalling, grants, rhythm, program, defeated};
    std::vector<const char*> veteran = overloaded;
    veteran.push_back("Minions +20% Attack and Cast Speed when they have Overload");
    CHECK(dps(troopBuild("Summon Machine Guard", veteran)) == Approx(dps(troopBuild("Summon Machine Guard", overloaded)) * 1.2));

    // Your main stats reach the skill's damage (owner, 2026-11-04): Aimed Shot's Dexterity and Intelligence as one sum,
    // +0.5% additional a point; Strength is not its main stat.
    CHECK(dps(troopBuild("Summon Spider Tank", {"+100 Intelligence", "+10 Dexterity", "+50 Strength"})) == Approx(tank * 1.55));

    // Moto1_Test's minion lines (owner, 2026-11-04), on Machine Guards (4 troops).
    const double guard4 = guardPlain;
    CHECK(dps(troopBuild("Summon Machine Guard", {"+20% chance for Synthetic Troop Minions to deal Double Damage"})) == Approx(guard4 * 1.2));
    CHECK(dps(troopBuild("Summon Machine Guard", {"Minions deal 8% additional damage to Life"})) == Approx(guard4 * 1.08));
    // Machine Army: +4.4% additional damage for each of the 4 troops on the field.
    CHECK(dps(troopBuild("Summon Machine Guard", {"For each Minion on the field, all Minions +4.4% additional damage."})) ==
          Approx(guard4 * (1 + 4 * 0.044)));
    // Reflection: +6% for each type of Aura affecting them (Config "auras").
    nlohmann::json reflection = troopBuild("Summon Machine Guard", {"Minions +6% additional damage for each type of Aura they are affected by"});
    reflection["config"]["vars"]["auras"] = 2;
    CHECK(dps(reflection) == Approx(guard4 * 1.12));
    // Mechanical Throne: +20% Attack and Cast Speed for 4 s on Double Damage, up the whole time at a 100% chance.
    CHECK(dps(troopBuild("Summon Machine Guard", {"+100% chance for Synthetic Troop Minions to deal Double Damage",
                                                  "+20% Minion Attack and Cast Speed for 4 s when your Synthetic Troops deal Double Damage"})) ==
          Approx(guard4 * 2 * 1.2));
    // Summon Spider Tank's own "+3% additional Spider Tank Damage for every Spider Tank summoned by this skill": 4 tanks.
    nlohmann::json noTanks = troopBuild("Summon Spider Tank");
    noTanks["config"]["vars"]["troops summoned"] = 0;
    CHECK(dps(troopBuild("Summon Spider Tank")) == Approx(dps(noTanks) * 1.12));

    // Radiation Field: +8% additional damage for every Aura affecting you, and your minions for those affecting them.
    nlohmann::json guard = troopBuild("Summon Machine Guard", {"+8% additional damage for every Aura affecting you and your Minions"});
    guard["config"]["vars"]["auras"] = 2;
    CHECK(dps(guard) == Approx(dps(troopBuild("Summon Machine Guard")) * 1.16));
}

// Spirit Magi: the same rules as Synthetic Troops (owner, 2026-11-04).
TEST_CASE("Legendary lines for every Minion reach only the minions (2026-11-06)") {
    const GameData& data = gameData();
    auto troops = [&](std::initializer_list<const char*> lines, std::optional<double> command = {}) {
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        nlohmann::json build = {{"name", "troops"},
                                {"skills", {{"main", "Summon Machine Guard"},
                                            {"active", {{{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}}}}}},
                                {"items", {ring}}};
        if (command) build["config"]["vars"]["command"] = *command;
        return calculateMainSkillDps(loadBuild(data, build)).dps;
    };
    for (const char* line : {"+40% Armor DMG Mitigation Penetration for Minions", "+30% Elemental and Erosion Resistance Penetration for Minions",
                             "+8% Cold Penetration for Minions", "Adds 30% of Physical Damage as Erosion Damage for Minions",
                             "Converts 100% of Minion Physical Damage to Erosion Damage",
                             "+40% additional damage for Minions when having at least 70 Command"}) {
        const ParseResult r = parseModLine(line, "test");
        INFO(line);
        REQUIRE(r.ok);
        REQUIRE_FALSE(r.inert);
        for (const Mod& mod : r.mods) CHECK((mod.requiredTags & bit(SkillTag::Minion)) != 0);
    }

    // Iron Nest: at the Command it names, not below it.
    const char* nest = "+40% additional damage for Minions when having at least 70 Command";
    CHECK(troops({nest}, 80.0) == Approx(troops({}, 80.0) * 1.4));
    CHECK(troops({nest}, 60.0) == Approx(troops({}, 60.0)));

    // Illusory Chimera's joined line is Decayed Mind's two lines.
    const ParseResult chimera = parseModLine("Converts 100% of Minion Physical Damage to Erosion Damage and adds 25% of Physical Damage as Erosion Damage for Minions", "test");
    REQUIRE(chimera.ok);
    REQUIRE_FALSE(chimera.inert);
    CHECK(chimera.mods.size() == 2);
    CHECK(troops({"Converts 100% of Minion Physical Damage to Erosion Damage and adds 25% of Physical Damage as Erosion Damage for Minions"}) ==
          Approx(troops({"Converts 100% of Minion Physical Damage to Erosion Damage", "Adds 25% of Physical Damage as Erosion Damage for Minions"})));

    // Troublemaker's rating is the Spirit Magi's.
    const ParseResult magi = parseModLine("+200 Spirit Magi Critical Strike Rating", "test");
    REQUIRE(magi.ok);
    CHECK(magi.mods.at(0).stat == "CritRating");
    CHECK((magi.mods.at(0).requiredTags & bit(SkillTag::SpiritMagus)) != 0);

    // Pale Mist's Embrace: 25% of Skill Area as Area Damage, with its cap.
    const ParseResult mist = parseModLine("25% of the increase/decrease on Skill Area is also applied to Area Damage, up to +125%", "test");
    REQUIRE(mist.ok);
    REQUIRE_FALSE(mist.inert);
    CHECK(mist.mods.at(0).value == Approx(25.0));
    const char* mistLine = "25% of the increase/decrease on Skill Area is also applied to Area Damage, up to +125%";
    const double area = skillWith("Test Terra", {"+40% Skill Area"}).dps;
    CHECK(skillWith("Test Terra", {"+40% Skill Area", mistLine}).dps == Approx(area * 1.10));
    CHECK(skillWith("Test Terra", {"+1000% Skill Area", mistLine}).dps == Approx(skillWith("Test Terra", {"+1000% Skill Area"}).dps * 2.25));
    const ParseResult branch = parseModLine("25% of the increase/decrease on Skill Area is also applied to Projectile Speed", "test");
    REQUIRE(branch.ok);
    REQUIRE_FALSE(branch.inert);
    CHECK(branch.mods.at(0).stat == "ProjectileSpeed");
}

TEST_CASE("Spirit Magi deal their skills' damage (owner, 2026-11-04)") {
    GameData data = attackData();
    data.minions = gameData().minions;
    for (const char* n : {"Summon Frost Magus", "Glacier Ripples", "Permafrost Cast", "Frost Release", "Summon Thunder Magus", "Lightning Star",
                          "Thunderlight Arrow", "Thundercloud Surge", "Summon Fire Magus", "Blazing Dance", "Blazing Incineration", "Blazing Spin",
                          "Summon Rock Magus", "Shattered Stone", "Rock Blast", "Gold Rush", "Elemental Duo", "Nourishment of Life",
                          "Ice Earthshaker", "Molten Rising", "Lightning Surge", "Towering Mountains", "World of Thorns"})
        data.skills[n] = *gameData().skill(n);
    auto magus = [&](const char* name, double growth, std::initializer_list<const char*> lines = {}, nlohmann::json supports = nlohmann::json::array(), int level = 20) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = name;
        build["skills"]["active"][0] = {{"name", name}, {"level", level}, {"supports", supports}};
        if (growth > 0.0) build["config"]["vars"]["spirit magus growth"] = growth;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    auto said = [](const SkillDpsResult& r, const std::string& text) {
        return std::ranges::any_of(r.breakdown.sections.at("Troops"), [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    // Stage 1: Frost Release every 10 s at 1.67 casts a second, Glacier Ripples (110%) in the time left at 1.25.
    const SkillDpsResult one = magus("Summon Frost Magus", 100.0);
    REQUIRE(one.dps > 0.0);
    CHECK(said(one, "Stage 1"));
    CHECK(said(one, "Enhanced Skill chance 0%"));
    CHECK(said(one, "Frost Release whenever ready"));
    // The Empower cycle (dummy clips, 2026-11-04, ASSUMED): whole uses fill the 10 s, then its cast: 13 x 0.8 + 0.6 = 11 s, and
    // 19 x 0.533 + 0.4 with 54% cast speed, whose 0.519 s uses round to 16 frames. Euphoria's 5 steps come to 255% over 13 hits.
    const double cycle = 11.0;
    CHECK(said(one, "(cooldown 10 s): 0.0909 a second"));
    CHECK(said(magus("Summon Frost Magus", 100.0, {"+54% Minion Cast Speed"}), "(cooldown 10 s): 0.0949 a second"));
    CHECK(said(one, "Euphoria: 13 hits a cycle take 255% of steps"));
    // The owner's dummy clips (2026-11-04): a hit is Base Damage x card %, so Lv. 16 (124, Shattered Stone 102%) against Lv. 20
    // (300, 107%); increased damage adds up (81%, then 27% more: 1.81 to 2.08).
    CHECK(magus("Summon Rock Magus", 100.0, {}, nlohmann::json::array(), 16).dps == Approx(magus("Summon Rock Magus", 100.0).dps * (124.0 * 102.0) / (300.0 * 107.0)));
    CHECK(magus("Summon Rock Magus", 100.0, {"+108% Minion Damage"}).dps == Approx(magus("Summon Rock Magus", 100.0, {"+81% Minion Damage"}).dps * 2.08 / 1.81));
    // Stage 2: 30% of the uses are Thunderlight Arrow (189%), 3 hits a proc less the one back-to-back procs share.
    const double thunderOne = magus("Summon Thunder Magus", 100.0).dps;
    CHECK(magus("Summon Thunder Magus", 200.0).dps == Approx(thunderOne * (0.7 * 232.0 + 0.3 * 189.0 * 2.7) / 232.0));
    // Stage 5: +50% additional damage on Stage 4.
    CHECK(magus("Summon Frost Magus", 500.0).dps == Approx(magus("Summon Frost Magus", 400.0).dps * 1.5));
    // Growth starts at 100 and items add to it: +100 is Stage 2, +400 Stage 5; Config sets it.
    CHECK(said(magus("Summon Frost Magus", 0.0), "Stage 1"));
    CHECK(said(magus("Summon Frost Magus", 0.0, {"+100 initial Growth for Spirit Magi"}), "Stage 2"));
    CHECK(said(magus("Summon Frost Magus", 0.0, {"+400 initial Growth for Spirit Magi"}), "Stage 5"));
    CHECK(said(magus("Summon Frost Magus", 300.0, {"+400 initial Growth for Spirit Magi"}), "Stage 3"));
    // "For every 20 Growth ... +1% additional damage, up to +10% additional damage": 100 Growth is +5%, 500 stops at +10%.
    const char* perGrowth = "For every 20 Growth a Spirit Magus has, it deals +1% additional damage, up to +10% additional damage";
    CHECK(magus("Summon Frost Magus", 100.0, {perGrowth}).dps == Approx(one.dps * 1.05));
    CHECK(magus("Summon Frost Magus", 500.0, {perGrowth}).dps == Approx(magus("Summon Frost Magus", 500.0).dps * 1.1));
    // Spirit Magus and Minion Skill Level raise it, past Lv. 20 by the level multiplier.
    CHECK(said(magus("Summon Frost Magus", 100.0, {"+1 Spirit Magus Skill Level"}), "Lv. 21"));
    CHECK(said(magus("Summon Frost Magus", 100.0, {"+2 Minion Skill Level"}), "Lv. 22"));
    // The Summon card's tags count, not its minion skills' (owner, 2026-11-04): Lightning Star is an Attack.
    CHECK(said(magus("Summon Frost Magus", 100.0, {"+1 Spell Skill Level"}), "Lv. 21"));
    CHECK(said(magus("Summon Thunder Magus", 100.0, {"+1 Lightning Skill Level"}), "Lv. 21"));
    CHECK(said(magus("Summon Thunder Magus", 100.0, {"+1 Attack Skill Level"}), "Lv. 20"));
    // Only the Magus' own lines reach it.
    CHECK(magus("Summon Frost Magus", 100.0, {"+30% additional Spirit Magus Skill Damage"}).dps == Approx(one.dps * 1.3));
    CHECK(magus("Summon Frost Magus", 100.0, {"+100% additional damage"}).dps == Approx(one.dps));
    CHECK(said(magus("Summon Frost Magus", 100.0, {"+50% chance for Spirit Magi to use an Enhanced Skill"}), "Enhanced Skill chance 50%"));
    // Enhanced Skill damage reaches only the Enhanced Skill.
    CHECK(magus("Summon Thunder Magus", 200.0, {"+100% additional Spirit Magus Enhanced Skill Damage and Ailment Damage dealt by Enhanced Skills"}).dps ==
          Approx(thunderOne * (0.7 * 232.0 + 0.3 * 378.0 * 2.7) / 232.0));
    // Nourishment (owner, 2026-11-04): +30% additional while any stack is left, whatever the count. A stack every 0.1 s, never
    // lost, is on every use; one every 5 s, always lost on the next use, on 1 use in 5 x 1.2727 a second.
    const char* nourishment = "Nourishment: When using a skill, +30% additional damage dealt by this skill. Lasts 15 s and stacks up to 10 time(s).";
    const double rockOne = magus("Summon Rock Magus", 100.0).dps;
    CHECK(magus("Summon Rock Magus", 100.0, {nourishment, "Grants 4 stack(s) of Nourishment to all Spirit Magi when using Trait Skills. Cooldown: 0.1 s"}).dps == Approx(rockOne * 1.3));
    CHECK(magus("Summon Rock Magus", 100.0, {nourishment, "Grants 1 stack(s) of Nourishment to all Spirit Magi when using Trait Skills. Cooldown: 5 s",
                                             "When a Spirit Magus casts a skill, +100% chance for it to lose 1 stack of Nourishment"}).dps ==
          Approx(rockOne * (1.0 + 0.3 / (5.0 * (10.4 / 11.0 * 1.25 + 1.0 / 11.0)))).epsilon(0.002));
    // Cooldown Recovery Speed shortens the gain: +100% makes it every 2.5 s.
    CHECK(said(magus("Summon Rock Magus", 100.0, {nourishment, "Grants 1 stack(s) of Nourishment to all Spirit Magi when using Trait Skills. Cooldown: 5 s",
                                                  "+100% Cooldown Recovery Speed"}), "every 2.5 s"));
    // Empower Effect and Origin Effect add to it (ASSUMED): 100% of +50% and 60% of +50%: x1.8.
    CHECK(magus("Summon Rock Magus", 100.0, {nourishment, "Grants 4 stack(s) of Nourishment to all Spirit Magi when using Trait Skills. Cooldown: 0.1 s",
                                             "100% of your Empower Skill Effect bonus is also applied to Spirit Magi's Nourishment", "+50% Empower Skill Effect",
                                             "60% of the bonus applied to Origin of Spirit Magus is also applied to Spirit Magi's Nourishment",
                                             "+50% Origin of Spirit Magus Effect"}).dps == Approx(rockOne * (1.0 + 0.3 * 1.8)));
    // Gentle Zephyr: no Nourishment bonus and Enhanced chance fixed at 0%.
    const SkillDpsResult zephyr = magus("Summon Rock Magus", 200.0, {nourishment, "Grants 4 stack(s) of Nourishment to all Spirit Magi when using Trait Skills. Cooldown: 0.1 s",
                                                                     "Spirit Magi do not lose Nourishment when casting non-Ultimates but do not gain Nourishment bonuses",
                                                                     "The chance for Spirit Magi to use an Enhanced Skill is fixed at 0%"});
    CHECK(zephyr.dps == Approx(rockOne));
    // Full Bloom (owner, 2026-11-04): Gentle Zephyr's Magus casts its Ultimate; 10 stacks x 14% take 8 s to 3.33 s, 5 whole uses of
    // 0.8 s. Hits: Molten Rising 4, Towering Mountains 2, Lightning Surge 8. 54% speed is +27% additional damage.
    auto bloom = [&](const char* name, std::initializer_list<const char*> more = {}) {
        std::vector<const char*> lines{nourishment, "Grants 4 stack(s) of Nourishment to all Spirit Magi when using Trait Skills. Cooldown: 5 s",
                                       "When a Spirit Magus casts a skill, +30% chance for it to lose 1 stack of Nourishment",
                                       "Spirit Magi do not lose Nourishment when casting non-Ultimates but do not gain Nourishment bonuses",
                                       "The chance for Spirit Magi to use an Enhanced Skill is fixed at 0%",
                                       "After gaining a total of 10 stacks of Nourishment, Spirit Magi enter Full Bloom for 12 s",
                                       "When a Spirit Magus casts the Ultimate while having Full Bloom, +14% additional Ultimate Cooldown Recovery Speed for every stack of Nourishment"};
        lines.insert(lines.end(), more);
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = name;
        build["skills"]["active"][0] = {{"name", name}, {"level", 20}, {"supports", nlohmann::json::array()}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const SkillDpsResult iceBloom = bloom("Summon Frost Magus");
    CHECK(said(iceBloom, "Ice Earthshaker whenever ready (cooldown 8 s): 0.25 a second"));
    CHECK(said(iceBloom, "Ice Earthshaker: 2064% of Base Damage"));
    CHECK(said(bloom("Summon Fire Magus"), "Molten Rising: 637% of Base Damage"));
    CHECK(said(bloom("Summon Fire Magus"), "4 hits a use"));
    CHECK(said(bloom("Summon Rock Magus"), "2 hits a use"));
    CHECK(said(bloom("Summon Thunder Magus"), "Lightning Surge: 301% of Base Damage"));
    CHECK(said(bloom("Summon Thunder Magus"), "8 hits a use"));
    CHECK(said(bloom("Summon Frost Magus", {"+54% Minion Cast Speed"}), "Full Bloom: +27.0% additional damage"));
    CHECK(!said(magus("Summon Frost Magus", 100.0), "Ice Earthshaker"));
    CHECK(bloom("Summon Frost Magus", {"+100% additional Spirit Magus Ultimate Damage and Ailment Damage dealt by Ultimate."}).dps > iceBloom.dps);
    // Socialite: a second Magus, and with Elemental Duo a third, the map's cap raised to 3.
    const char* socialite[2] = {"+1 to Max Spirit Magi In Map", "Max Summonable Spirit Magi of Spirit Magus Skills +1"};
    CHECK(magus("Summon Rock Magus", 100.0, {socialite[0], socialite[1]}).dps == Approx(rockOne * 2.0));
    CHECK(magus("Summon Rock Magus", 100.0, {socialite[0], socialite[1]}, {{{"name", "Elemental Duo"}}}).dps == Approx(rockOne * 3.0 * 1.25));
    // World Within: the Magus' own element, 1% a point up to its cap; Armor for Rock.
    const char* within = "For every 1% Fire, Cold, Lightning Resistance, or Erosion Resistance, or every 500 Armor, +1% chance for the corresponding Spirit Magi to use an Enhanced Skill, up to +28%";
    CHECK(said(magus("Summon Frost Magus", 100.0, {within, "+10% Cold Resistance", "+40% Fire Resistance"}), "Enhanced Skill chance 10%"));
    CHECK(said(magus("Summon Frost Magus", 100.0, {within, "+40% Cold Resistance"}), "Enhanced Skill chance 28%"));
    CHECK(said(magus("Summon Rock Magus", 100.0, {within, "+5000 Armor"}), "Enhanced Skill chance 10%"));
    // Elemental Duo: a second Magus and +25% additional damage.
    CHECK(magus("Summon Frost Magus", 100.0, {}, {{{"name", "Elemental Duo"}}}).dps == Approx(one.dps * 2.5));
    // Thunder: an Empower buff on speed, no damage of its own, Physical converted to Lightning.
    const SkillDpsResult thunder = magus("Summon Thunder Magus", 100.0);
    CHECK(thunder.dps > 0.0);
    CHECK(said(thunder, "Thundercloud Surge buff"));
    // Rock: Rock Blast lands 6 strikes of 47% a use at half the card's speed (the owner's clip), so 1.25 uses a second as
    // Shattered Stone: Stage 2 against Stage 1 is the 30% of uses at 5.1 strikes (6, less the 3 of a shared use) in place of 107%.
    CHECK(magus("Summon Rock Magus", 200.0).dps == Approx(magus("Summon Rock Magus", 100.0).dps * (0.7 * 107.0 + 0.3 * 47.0 * 5.1) / 107.0));
    // Permafrost Cast and Blazing Incineration: 2 hits a proc, 1.7 a use at 30%.
    CHECK(said(magus("Summon Frost Magus", 200.0), "Permafrost Cast: 300% of Base Damage"));
    CHECK(said(magus("Summon Frost Magus", 200.0), "1.7 hits a use"));
    // Gold Rush: +6% for each of the Elite dummy's 5 enemies, up 6 s of each cycle, against 1 enemy.
    {
        nlohmann::json rock = attackBuild(false, false);
        rock["skills"]["main"] = "Summon Rock Magus";
        rock["skills"]["active"][0] = {{"name", "Summon Rock Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        const double elite = calculateMainSkillDps(loadBuild(data, rock)).dps;
        rock["config"]["vars"]["enemy count"] = 1.0;
        CHECK(elite == Approx(calculateMainSkillDps(loadBuild(data, rock)).dps * (1.0 + 0.3 * 6.0 / cycle) / (1.0 + 0.06 * 6.0 / cycle)));
    }
    // Fire: Blazing Spin's Persistent damage for the 6 s of each cycle.
    CHECK(said(magus("Summon Fire Magus", 100.0), "Blazing Spin: 136% of Base Damage a second"));

    // In a Passive slot, ticked for Full DPS, it is one more part.
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["passive"] = {{{"name", "Summon Frost Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}}};
    CHECK(calculateFullDps(data, build).parts.size() == 1);
    build["skills"]["passive"][0]["full_dps"] = true;
    const FullDpsResult full = calculateFullDps(data, build);
    REQUIRE(full.parts.size() == 2);
    CHECK(full.parts[1].dps > 0.0);

    // An Empower Skill's Growth: Nourishment of Life's 107.5 at Lv. 20 is Stage 2 for its 6 s of each 10 s, and it drops
    // back to Stage 1 after: the DPS of each, by the time.
    nlohmann::json nourished = attackBuild(false, false);
    nourished["skills"]["main"] = "Summon Frost Magus";
    nourished["skills"]["active"][0] = {{"name", "Summon Frost Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}};
    nourished["skills"]["active"][1] = {{"name", "Nourishment of Life"}, {"level", 20}, {"supports", nlohmann::json::array()}};
    const SkillDpsResult nourishedDps = calculateMainSkillDps(loadBuild(data, nourished));
    CHECK(said(nourishedDps, "Empower Growth up 60% of the time"));
    CHECK(nourishedDps.dps == Approx(0.6 * magus("Summon Frost Magus", 207.5).dps + 0.4 * one.dps));
    // A Config Growth holds it.
    nourished["config"]["vars"]["spirit magus growth"] = 100.0;
    CHECK(calculateMainSkillDps(loadBuild(data, nourished)).dps == Approx(one.dps));

    // Iris's Active slot: the Origin counts for your own skill as in a Passive slot.
    nlohmann::json passive = attackBuild(false, false);
    passive["skills"]["passive"] = {{{"name", "Summon Fire Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}}};
    nlohmann::json activeSlot = attackBuild(false, false);
    activeSlot["skills"]["active"][1] = {{"name", "Summon Fire Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}};
    auto rating = [&](const nlohmann::json& j) {
        const BuildState state = loadBuild(data, j);
        return state.mods.sum(ModType::Base, {"CritRating"}, EvalContext{bit(SkillTag::Attack) | bit(SkillTag::Spell), 0, &state.config});
    };
    CHECK(rating(passive) > rating(attackBuild(false, false)));
    CHECK(rating(activeSlot) == Approx(rating(passive)));
}

TEST_CASE("Legendary effects read from their cards and hover cards (2026-11-05)") {
    GameData data = attackData();
    data.keystones = gameData().keystones;
    data.skills["Biting Cold"] = *gameData().skill("Biting Cold");
    auto run = [&](std::initializer_list<const char*> lines, bool boots = false, std::initializer_list<const char*> flags = {}) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (boots) build["items"].push_back({{"slot", "Boots"}, {"name", "Test Boots"}, {"lines", nlohmann::json::array()}});
        for (const char* f : flags) build["config"]["flags"].push_back(f);
        return loadBuild(data, build);
    };
    auto hit = [&](std::initializer_list<const char*> lines, bool boots = false, std::initializer_list<const char*> flags = {}) {
        return calculateMainSkillDps(run(lines, boots, flags)).hitDps;
    };
    const char* toFire = "Converts 100% of Physical Damage to Fire Damage";
    const char* toCold = "Converts 100% of Physical Damage to Cold Damage";
    const char* frostbite = "Inflicts Frostbite when dealing Hit Cold Damage";
    const double plain = hit({});
    REQUIRE(plain > 0.0);

    // A restriction removes what it names (owner, 2026-11-03): only the named type is left, after conversion.
    CHECK(hit({"Only Fire Damage can be dealt"}) == Approx(0.0));
    CHECK(hit({"Only Physical Damage can be dealt"}) == Approx(plain));
    CHECK(hit({toFire, "Only Fire Damage can be dealt"}) == Approx(hit({toFire})));
    CHECK(hit({"Extreme Coldness"}) == Approx(0.0));
    CHECK(hit({toCold, "Extreme Coldness"}) == Approx(hit({toCold, "+50 to Max Frostbite Rating"})));
    // A named effect with a line joined on: both count.
    CHECK(hit({"Extreme Coldness | +20 to Max Frostbite Rating"}) == Approx(0.0));
    CHECK(hit({toFire, "Corroded Heart | +10% additional damage"}) == Approx(hit({toFire, "Corroded Heart"}) * 1.1));

    // Corroded Heart: the cut works as Penetration, like the Elementalist's Dirge (owner, 2026-11-01).
    CHECK(hit({toFire, "Corroded Heart"}) == Approx(hit({toFire, "Damage penetrates 40% Elemental and Erosion Resistance"})));
    CHECK(hit({toFire, "Corroded Heart"}) > hit({toFire}));

    // Cage: 4 stacks of +14% (multiplies) on Cold Damage, while Frostbite is inflicted.
    const char* cage = "Gains 1 stack(s) of Cage when inflicting Frostbite. Interval: 1 s";
    CHECK(hit({toCold, frostbite, cage}) == Approx(hit({toCold, frostbite}) * std::pow(1.14, 4)));
    CHECK(hit({toCold, cage}) == Approx(hit({toCold})));
    CHECK(hit({toFire, frostbite, cage}) == Approx(hit({toFire, frostbite})));

    // Infiltrations are +13% additional damage taken of their type.
    const char* grasp = "[Penetrating] When dealing Fire, Lightning, or Cold Damage, inflicts Fire Infiltration, Lightning Infiltration, or Cold Infiltration respectively.";
    CHECK(hit({toFire, grasp}) == Approx(hit({toFire}) * 1.13));
    CHECK(hit({toCold, grasp}) == Approx(hit({toCold}) * 1.13));
    CHECK(hit({grasp}) == Approx(plain));
    CHECK(hit({toCold, frostbite, "Inflicts Cold Infiltration when dealing damage to enemies with a Frostbite Rating of 1 or above"}) ==
          Approx(hit({toCold, frostbite}) * 1.13));
    CHECK(hit({toCold, frostbite, "Inflicts Cold Infiltration when dealing damage to enemies with a Frostbite Rating of 1000 or above"}) ==
          Approx(hit({toCold, frostbite})));
    const char* biting = "Triggers Lv. 20 Biting Cold when moving. Cooldown: 5 s";
    const char* dream = "Inflicts Cold Infiltration on enemies cursed by Biting Cold";
    CHECK(hit({toCold, dream}) == Approx(hit({toCold})));
    CHECK(hit({toCold, biting, dream}, false, {"moved recently"}) == Approx(hit({toCold, biting}, false, {"moved recently"}) * 1.13));

    // Legless Bird's Lament: the line counts only with Boots worn.
    const char* legless = "+5% additional damage and Minion Damage when equipped with Boots";
    CHECK(hit({legless}, true) == Approx(plain * 1.05));
    CHECK(hit({legless}) == Approx(plain));
    const BuildState barefoot = run({legless});
    CHECK(std::ranges::any_of(barefoot.lines, [](const LineReport& l) { return l.error == "inactive: only with Boots equipped"; }));
}

TEST_CASE("Legendary rulings of 2026-11-05: resistance, armor and being Ignited") {
    GameData data = attackData();
    data.keystones = gameData().keystones;
    auto run = [&](const char* skill, std::initializer_list<const char*> lines, std::initializer_list<const char*> flags = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        for (const char* f : flags) build["config"]["flags"].push_back(f);
        return loadBuild(data, build);
    };
    auto hit = [&](std::initializer_list<const char*> lines, std::initializer_list<const char*> flags = {}) {
        return calculateMainSkillDps(run("Test Bolt", lines, flags)).hitDps;
    };
    const double plain = hit({});
    REQUIRE(plain > 0.0);

    // Sage's Insight: each line counts when the Spell deals its type in any amount, and cuts the other three, so Test Bolt
    // (Cold) with Fire added cuts Cold once, Fire once and Lightning twice.
    const char* onFire = "When a Spell hit inflicts Fire Damage, -20% Cold, Lightning, and Erosion Resistance for the target for 3 s";
    const char* onCold = "When a Spell hit inflicts Cold Damage, -20% Fire, Lightning, and Erosion Resistance for the target for 3 s";
    const char* asFire = "Adds 30% of Cold Damage as Fire Damage";
    const char* asLightning = "Adds 30% of Cold Damage as Lightning Damage";
    CHECK(hit({onFire}) == Approx(plain));
    CHECK(hit({onCold}) == Approx(plain));
    CHECK(hit({asFire, onFire, onCold}) ==
          Approx(hit({asFire, "Damage penetrates 20% Cold Resistance", "Damage penetrates 20% Fire Resistance"})));
    CHECK(hit({asFire, asLightning, onFire, onCold}) ==
          Approx(hit({asFire, asLightning, "Damage penetrates 20% Cold Resistance", "Damage penetrates 20% Fire Resistance",
                      "Damage penetrates 40% Lightning Resistance"})));
    // Added damage is a type the skill deals.
    const char* flatFire = "Adds 10 - 10 Fire Damage to Spells";
    CHECK(hit({flatFire, onFire}) > hit({flatFire}));

    // When Winter Comes: 30% on a Barrage Skill at max stacks; nothing on other skills.
    const char* winter = "-3% Elemental Resistance for enemies when a Barrage Skill hits. Stacks up to 10 time(s). Lasts for 2 s";
    const char* starFire = "Converts 100% of Physical Damage to Fire Damage";
    CHECK(calculateMainSkillDps(run("Test Star", {starFire, winter})).dps ==
          Approx(calculateMainSkillDps(run("Test Star", {starFire, "Damage penetrates 30% Fire Resistance"})).dps));
    CHECK(hit({winter}) == Approx(plain));

    // The Coward's Counterfire: the dummy's armor (30% against Cold) is ignored, also joined to its named effect.
    const char* noArmor = "Ignores Armor when an Elite is Nearby";
    CHECK(hit({noArmor}) == Approx(plain / 0.7));
    CHECK(hit({noArmor, "+16% Armor DMG Mitigation Penetration"}) == Approx(plain / 0.7));   // counts as 0: Penetration does nothing
    CHECK(hit({"Corroded Heart | Ignores Armor when an Elite is Nearby"}) == Approx(hit({"Corroded Heart"}) / 0.7));

    // Sun's Embrace: the resistance x3 on an Ignited enemy, after "-X% Resistance" cuts and before Penetration.
    const char* toFire = "Converts 100% of Cold Damage to Fire Damage";
    const char* sun = "Additionally increases Ignited enemies' Fire Resistance by 200%";
    const char* cut = "-50% Elemental and Erosion Resistance for enemies within 15m";
    const double fire = hit({toFire});
    CHECK(hit({toFire, sun}) == Approx(fire));
    CHECK(hit({toFire, sun}, {"ignited"}) == Approx(fire * 0.1 / 0.7));
    CHECK(hit({toFire, sun, cut}, {"ignited"}) == Approx(fire * 1.6 / 0.7));
    CHECK(hit({toFire, sun, "Damage penetrates 20% Fire Resistance"}, {"ignited"}) == Approx(fire * 0.3 / 0.7));

    // Dragon Breath Armor: its lines read Config "you are ignited"; a line that Ignites you turns it on.
    const char* ignores = "Damage ignores enemy Fire Resistance when you are Ignited";
    const char* ignitesYou = "You always receive +1 Ignite Damage when there are enemies nearby";
    CHECK(run("Test Bolt", {ignores}).config.flags.contains("you are ignited"));
    CHECK_FALSE(run("Test Bolt", {ignores}).config.flag("you are ignited"));
    CHECK_FALSE(run("Test Bolt", {}).config.flags.contains("you are ignited"));
    CHECK(hit({toFire, ignores}) == Approx(fire));
    CHECK(hit({toFire, ignores}, {"you are ignited"}) == Approx(fire / 0.7));
    CHECK(hit({toFire, ignores, ignitesYou}) == Approx(fire / 0.7));
    // Ignored resistance counts as 0: neither Penetration nor cuts do anything.
    CHECK(hit({toFire, ignores, "Damage penetrates 20% Fire Resistance"}, {"you are ignited"}) == Approx(fire / 0.7));
    CHECK(hit({toFire, ignores, cut}, {"you are ignited"}) == Approx(fire / 0.7));
}

TEST_CASE("Legendary rulings of 2026-11-05: conditions") {
    auto run = [](const char* skill, std::initializer_list<const char*> lines, nlohmann::json config = nlohmann::json::object()) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        for (auto& [key, value] : config.items()) build["config"]["vars"][key] = value;
        return loadBuild(attackData(), build);
    };
    auto dps = [&](const char* skill, std::initializer_list<const char*> lines, nlohmann::json config = nlohmann::json::object()) {
        return calculateMainSkillDps(run(skill, lines, std::move(config)));
    };

    // Vow's Grasp: exactly 1 Aura, and Precise: Rejuvenation counts as one, for every line reading the Auras on you.
    const char* vow = "+20% additional Melee Physical Damage when the character is only affected by 1 Aura";
    const char* rejuvenation = "Obtain a Lv. 20 Precise: Rejuvenation buff";
    const double strike = dps("Test Strike", {}).hitDps;
    CHECK(dps("Test Strike", {vow}).hitDps == Approx(strike));
    CHECK(dps("Test Strike", {vow, rejuvenation}).hitDps == Approx(strike * 1.2));
    CHECK(run("Test Strike", {rejuvenation}).config.var("auras").value_or(0.0) == 1.0);
    CHECK(dps("Test Strike", {vow}, {{"auras", 1}}).hitDps == Approx(strike * 1.2));
    CHECK(dps("Test Strike", {vow, rejuvenation}, {{"auras", 2}}).hitDps == Approx(strike));
    // "while standing still": not with the Config's switch off.
    nlohmann::json moving = attackBuild(false, false);
    moving["config"]["flags_off"].push_back("standing still while attacking");
    moving["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"Has Lv. 25 Precise: Rejuvenation while standing still"}}});
    CHECK(loadBuild(attackData(), moving).config.var("auras").value_or(0.0) == 0.0);
    moving["config"]["flags_off"] = nlohmann::json::array();
    CHECK(loadBuild(attackData(), moving).config.var("auras").value_or(0.0) == 1.0);

    // Magmaskull: the dummy is at Max Affliction unless Affliction per second is 0 or less; Config "affliction" overrides.
    const char* fire = "Converts 100% of Cold Damage to Fire Damage";
    const char* afflict = "+30 Affliction inflicted per second";
    const char* skull = "+12% additional Hit Fire Damage to enemies with Max Affliction";
    const double bolt = dps("Test Bolt", {fire, afflict}).hitDps;
    CHECK(dps("Test Bolt", {fire, afflict, skull}).hitDps == Approx(bolt * 1.12));
    CHECK(dps("Test Bolt", {fire, skull}).hitDps == Approx(dps("Test Bolt", {fire}).hitDps));
    CHECK(dps("Test Bolt", {fire, "-30 Affliction inflicted per second", skull}).hitDps == Approx(dps("Test Bolt", {fire}).hitDps));
    CHECK(dps("Test Bolt", {fire, afflict, skull}, {{"affliction", 99}}).hitDps == Approx(bolt));
    CHECK(dps("Test Bolt", {fire, skull}, {{"affliction", 100}}).hitDps == Approx(dps("Test Bolt", {fire}).hitDps * 1.12));
    CHECK(dps("Test Bolt", {afflict, skull}).hitDps == Approx(dps("Test Bolt", {afflict}).hitDps));   // Cold: not Fire Damage
    // Over a 60 s fight it reaches 100 after 3.33 s.
    CHECK(dps("Test Bolt", {fire, afflict, skull}, {{"fight duration", 60}}).hitDps ==
          Approx(dps("Test Bolt", {fire, afflict}, {{"fight duration", 60}}).hitDps * (1.0 + 0.12 * (1.0 - 100.0 / 30.0 / 60.0))));

    // Vajra Handguards: the Infiltrations add, so all three are +75%, on the Finisher only.
    const char* vajra = "+25% additional Combo Finisher Damage to an enemy for every Infiltration Effect the enemy has";
    auto stage = [](const SkillDpsResult& r, std::string_view name) {
        for (const auto& c : r.components)
            if (c.name == name) return c.dps;
        return 0.0;
    };
    const SkillDpsResult combo = dps("Test Combo", {});
    REQUIRE(stage(combo, "combo finisher") > 0.0);
    const char* fireInfiltration = "Inflicts Fire Infiltration when this skill hits";
    const char* coldInfiltration = "Inflicts Cold Infiltration when this skill hits";
    const char* lightningInfiltration = "Inflicts Lightning Infiltration when this skill hits";
    CHECK(stage(dps("Test Combo", {vajra}), "combo finisher") == Approx(stage(combo, "combo finisher")));
    CHECK(stage(dps("Test Combo", {vajra, fireInfiltration}), "combo finisher") == Approx(stage(combo, "combo finisher") * 1.25));
    CHECK(stage(dps("Test Combo", {vajra, fireInfiltration, coldInfiltration, lightningInfiltration}), "combo finisher") ==
          Approx(stage(combo, "combo finisher") * 1.75));
    CHECK(stage(dps("Test Combo", {vajra, fireInfiltration}), "combo starter 1") == Approx(stage(combo, "combo starter 1")));
    CHECK(stage(dps("Test Combo", {vajra}, {{"infiltration effects", 2}}), "combo finisher") == Approx(stage(combo, "combo finisher") * 1.5));

    // Devouring Tide: on a chain's extra attacks; with an initial count, on every attack of the chain.
    const char* tide = "Adds 30% of Physical Damage as Fire Damage during Multistrike";
    const char* always = "Adds 30% of Physical Damage as Fire Damage";
    const char* multistrike = "+100% Multistrike Chance";
    const char* moved = "+1 to the initial Multistrike Count";
    CHECK(dps("Test Strike", {tide}).hitDps == Approx(strike));
    const double hitPlain = dps("Test Strike", {}).averageHit;
    const double gain = dps("Test Strike", {always}).averageHit / hitPlain;
    REQUIRE(gain > 1.0);
    const double chain = dps("Test Strike", {multistrike}).hitDps;
    CHECK(dps("Test Strike", {multistrike, tide}).hitDps == Approx(chain * (1.0 + gain) / 2.0));
    CHECK(dps("Test Strike", {multistrike, moved, tide}).hitDps == Approx(chain * gain));
    // A Combo skill's chain: the Finisher gains only where it is an extra attack.
    CHECK(dps("Test Combo", {multistrike, tide}).hitDps > dps("Test Combo", {multistrike}).hitDps);
    CHECK(dps("Test Combo", {tide}).hitDps == Approx(combo.hitDps));

    // Strayed Healer's Waistguard: true unless the build has a Restoration Skill; Config turns it around.
    const char* healer = "+25% additional Wilt Damage if you haven't used any Restoration Skills recently";
    const char* extraStack = "+40% chance to inflict an additional stack of Wilt if you haven't used any Restoration Skills recently";
    const char* wilt = "Adds 10 - 30 Base Wilt Damage";
    const char* chance = "+100% Wilt chance";
    const double rot = ailmentDps(dps("Test Strike", {wilt, chance}), "wilt");
    REQUIRE(rot > 0.0);
    CHECK(ailmentDps(dps("Test Strike", {wilt, chance, healer}), "wilt") == Approx(rot * 1.25));
    CHECK(ailmentDps(dps("Test Strike", {wilt, chance, extraStack}), "wilt") == Approx(rot * 1.4));
    CHECK_FALSE(run("Test Strike", {healer}).config.flag("used restoration skill recently"));
    CHECK(run("Test Strike", {healer}).config.flags.contains("used restoration skill recently"));

    GameData data = attackData();
    data.skills["Test Tonic"] = {{"name", "Test Tonic"}, {"tags", {"Restoration"}}, {"stats", nlohmann::json::object()},
                                 {"levels", nlohmann::json::array()}};
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["active"].push_back({{"name", "Test Tonic"}, {"level", 20}});
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {wilt, chance, healer}}});
    CHECK(loadBuild(data, build).config.flag("used restoration skill recently"));
    CHECK(ailmentDps(calculateMainSkillDps(loadBuild(data, build)), "wilt") == Approx(rot));
}

TEST_CASE("Legendary rulings of 2026-11-05: named effects") {
    GameData data = attackData();
    data.keystones = gameData().keystones;
    auto run = [&](const char* skill, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    auto bolt = [&](std::initializer_list<const char*> lines) { return run("Test Bolt", lines).hitDps; };
    const double plain = bolt({});
    REQUIRE(plain > 0.0);

    // The Three Saints: equal levels pick each element a third of the time.
    const char* oracle = "Oracle of the Saints";
    CHECK(bolt({oracle}) == Approx(plain));
    // Levels multiply their element's hit, the lower levels are picked more: 1, 2 and 0 levels pick 1/3, 1/6 and 1/2.
    CHECK(bolt({oracle, "+1 Fire Skill Level", "+2 Cold Skill Level"}) ==
          Approx(plain * (1.39 / 3.0 + 1.39 * 1.39 / 6.0 + 0.5)));
    CHECK(bolt({"Mantra of the Saints", "+1 Fire Skill Level", "+2 Cold Skill Level"}) ==
          Approx(plain * (1.36 / 3.0 + 1.36 * 1.36 / 6.0 + 0.5)));
    // They no longer raise the skill's level: Test Bolt's own +2 Cold is the one element never picked.
    CHECK(bolt({"+2 Cold Skill Level"}) > plain);
    CHECK(bolt({oracle, "+2 Cold Skill Level"}) == Approx(plain));
    // Up to 9 levels each.
    CHECK(bolt({oracle, "+12 Fire Skill Level", "+12 Cold Skill Level", "+12 Lightning Skill Level"}) == Approx(plain * std::pow(1.39, 9)));
    // Forced conversion: only the element picked gets its bonuses, whatever the skill's type; conversions are ignored.
    CHECK(bolt({oracle, "+50% Fire Damage"}) == Approx(plain * (1.5 / 3.0 + 2.0 / 3.0)));
    CHECK(bolt({oracle, "+50% Cold Damage"}) == Approx(plain * (1.5 / 3.0 + 2.0 / 3.0)));
    CHECK(bolt({oracle, "Converts 100% of Cold Damage to Fire Damage"}) == Approx(plain));
    // Levels from resistance: 60% is 3 steps of 20% and 50% is 2, in whole levels. 3 and 1 levels pick 1/8, 3/8 and 1/2.
    const char* perResistance = "+1 to corresponding Elemental Skill Level for every 20% Effective Elemental Resistance you have";
    CHECK(bolt({oracle, perResistance, "+60% Fire Resistance", "+1 Cold Skill Level"}) ==
          Approx(plain * (std::pow(1.39, 3) / 8.0 + 1.39 * 3.0 / 8.0 + 0.5)));
    CHECK(bolt({oracle, perResistance, "+50% Fire Resistance", "+1 Cold Skill Level"}) ==
          Approx(plain * (1.39 * 1.39 / 6.0 + 1.39 / 3.0 + 0.5)));
    // Attacks are not converted.
    CHECK(run("Test Strike", {oracle}).hitDps == Approx(run("Test Strike", {}).hitDps));

    // Almighty: the chest's Energy at its max, 122.
    nlohmann::json chest = attackBuild(false, false);
    chest["items"].push_back({{"slot", "Chest"}, {"name", "Test Chest"}, {"energy", 50}, {"lines", nlohmann::json::array()}});
    const double rolled = loadBuild(data, chest).config.var("energy").value_or(0.0);
    chest["items"].back()["lines"].push_back("Almighty");
    CHECK(loadBuild(data, chest).config.var("energy").value_or(0.0) == Approx(rolled + 72.0));
    CHECK(parseModLine("Almighty").inert);

    // Supreme Throne: 10 stacks of +1% additional Channeled Skill Damage, at max on the dummy.
    const char* throne = "Gains 2 stacks of Throne every 0.5 s when channeling, up to 10 stacks";
    CHECK(run("Test Channel", {throne}).hitDps == Approx(run("Test Channel", {}).hitDps * 1.1));
    CHECK(run("Test Channel", {"Gains 1 Throne at max channeled stacks, up to 10 stacks"}).hitDps == Approx(run("Test Channel", {}).hitDps * 1.1));
    CHECK(run("Test Bolt", {throne}).hitDps == Approx(plain));
    // Frozen Will: a gear trigger, so Shattering's own damage is not counted.
    CHECK(parseModLine("Hitting a Frostbitten enemy triggers Shattering. Interval: 1 s").inert);

    // Hatred of the Last Dragon stays unimplemented: Ordrak's attack has no value yet.
    CHECK_FALSE(parseModLine("Hatred of the Last Dragon").ok);

    // Silent Monologue: from 100000 Evasion each hit deals its highest or lowest value. Half each averages the same as a
    // roll, Lucky keeps the better of two (3/4) and Reap What You Sow's Unlucky Damage the worse (1/4).
    const char* gray = "No Gray Between";
    const char* reap = "Reap What You Sow";
    const char* evasion = "+200000 gear Evasion";
    const char* lucky = "Lucky Damage";
    const char* range = "+100% additional Max Damage";   // the test weapon has no range of its own
    auto strike = [&](std::initializer_list<const char*> lines) { return run("Test Strike", lines).hitDps; };
    const double even = strike({range, evasion});
    const double luckyHit = strike({range, evasion, lucky});
    REQUIRE(luckyHit > even);   // two thirds of the range against a half
    const double spread = (luckyHit - even) * 6.0;
    CHECK(strike({range, evasion, gray}) == Approx(even));
    CHECK(strike({range, evasion, gray, lucky}) == Approx(even + spread / 4.0));
    CHECK(strike({range, evasion, gray, reap}) == Approx(even - spread / 4.0));
    CHECK(strike({range, "+1000 gear Evasion", gray, reap}) == Approx(strike({range, "+1000 gear Evasion"})));   // no Extremity
    CHECK(parseModLine("While having Extremity, gains Lucky Evading and -10% Evade Upper Limit when dealing Max Damage. Lasts 8s").inert);
    // Power of Conviction reads your Evasion: +1% per 600, up to +200%.
    const SkillDpsResult some = run("Test Strike", {"+60000 gear Evasion", "Power of Conviction"});
    const double steps = std::floor(some.defences.evasion / 600.0);
    const std::string line = std::format("+{:g}% additional Max Damage", steps);
    CHECK(some.hitDps == Approx(run("Test Strike", {"+60000 gear Evasion", line.c_str()}).hitDps));
    CHECK(strike({range, evasion, "Power of Conviction"}) == Approx(strike({range, evasion, "+200% additional Max Damage"})));
}

TEST_CASE("Legendary rulings of 2026-11-05: cast shares") {
    auto run = [](const char* skill, std::initializer_list<const char*> lines, nlohmann::json vars = nlohmann::json::object()) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        // Fast enough that a 0.5 s interval misses some casts.
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+100% Attack and Cast Speed"}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        for (auto& [key, value] : vars.items()) build["config"]["vars"][key] = value;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    auto every = [](double casts, double interval) { return casts * interval > 1.0 ? 1.0 / (casts * interval) : 1.0; };

    // Shamed: one cast in each 0.5 s. A Multistrike's attacks each count as a cast.
    const char* momentum = "[Momentum] +30% additional Attack Damage for the next Main Skill every 0.5 s. Refreshes the interval on defeat.";
    const SkillDpsResult strike = run("Test Strike", {});
    REQUIRE(strike.castsPerSecond > 2.0);
    CHECK(run("Test Strike", {momentum}).hitDps == Approx(strike.hitDps * (1.0 + 0.3 * every(strike.castsPerSecond, 0.5))));
    const char* multistrike = "+100% Multistrike Chance";
    const SkillDpsResult chain = run("Test Strike", {multistrike});
    REQUIRE(chain.castsPerSecond > strike.castsPerSecond);
    CHECK(run("Test Strike", {multistrike, momentum}).hitDps == Approx(chain.hitDps * (1.0 + 0.3 * every(chain.castsPerSecond, 0.5))));
    CHECK(run("Test Bolt", {momentum}).hitDps == Approx(run("Test Bolt", {}).hitDps));   // Attack Damage only

    // Golden Touch: the Elixir still needs its charges, so nothing changes.
    CHECK(parseModLine("Triggers the Elixir Skill in the second slot when casting a Main Skill. Interval: 1.5 s").inert);

    // Ruinous Star: one cast in each 0.5 s is converted to Erosion, the others deal their usual damage.
    const char* obliterate = "Every 0.5 s, your next non-Channeled Main Skill is enhanced by Obliterate";
    const char* toErosion = "Converts 100% of Physical Damage to Erosion Damage";
    const double share = every(strike.castsPerSecond, 0.5);
    const double converted = run("Test Strike", {toErosion}).hitDps;
    REQUIRE(converted != Approx(strike.hitDps));
    CHECK(run("Test Strike", {obliterate}).hitDps == Approx((1.0 - share) * strike.hitDps + share * converted));
    CHECK(run("Test Strike", {"Every 0.1 s, your next non-Channeled Main Skill is enhanced by Obliterate"}).hitDps == Approx(converted));
    CHECK(run("Test Channel", {obliterate}).hitDps == Approx(run("Test Channel", {}).hitDps));   // not Channeled
    CHECK(run("Test Terra", {obliterate}).hitDps == Approx(run("Test Terra", {}).hitDps));       // not Terra

    // Only enhanced casts inflict Deterioration, and each stack ticks: 3 ticks in 1 s, 5 with Duration, the increments adding.
    const char* chance = "+50% Deterioration Chance";
    const char* needs = "Skills not enhanced by Obliterate cannot inflict Deterioration";
    const char* ticks = "Deterioration no longer deals True Damage when it expires. Instead, it deals True Damage once every 0.33s while "
                        "it lasts. The damage gains a 30% additional damage increment each time, up to 5 time(s)";
    const SkillDpsResult rot = run("Test Rot", {});
    const double rotShare = every(rot.castsPerSecond, 0.5);
    CHECK(run("Test Rot", {chance, needs}).deteriorationDps == 0.0);
    CHECK(run("Test Rot", {chance, needs, obliterate}).deteriorationDps == Approx(rot.hitDps * rotShare * 0.5 * 0.6));
    CHECK(run("Test Rot", {chance, ticks}).deteriorationDps == Approx(rot.hitDps * 0.5 * 0.6 * 3.9));
    CHECK(run("Test Rot", {chance, ticks, "+70% Deterioration Duration"}).deteriorationDps == Approx(rot.hitDps * 0.5 * 0.6 * 8.0));
    CHECK(run("Test Rot", {chance, ticks, "+300% Deterioration Duration"}).deteriorationDps == Approx(rot.hitDps * 0.5 * 0.6 * 8.0));
    // A Spell converted to Erosion by Obliterate inflicts it too.
    CHECK(run("Test Bolt", {chance, needs, obliterate}).deteriorationDps > 0.0);

    // Heart of the Storm: up 8 s of each 10 s; +125% at 10 m, growing evenly, 4 m unless set.
    const char* windfield = "Automatically generates a windfield centered on yourself for 8 s. Cooldown: 10 s";
    const char* storm = "You gain Storm while inside the windfield";
    const SkillDpsResult arrow = run("Test Arrow", {});
    REQUIRE(arrow.hitDps > 0.0);
    CHECK(run("Test Arrow", {windfield}).hitDps == Approx(arrow.hitDps));
    CHECK(run("Test Arrow", {windfield, storm}).hitDps == Approx(arrow.hitDps * (1.0 + 0.8 * 0.5)));
    CHECK(run("Test Arrow", {windfield, storm}, {{"metres from the dummy", 10}}).hitDps == Approx(arrow.hitDps * (1.0 + 0.8 * 1.25)));
    CHECK(run("Test Arrow", {windfield, storm}, {{"metres from the dummy", 20}}).hitDps == Approx(arrow.hitDps * (1.0 + 0.8 * 1.25)));
    // Cooldown Recovery Speed and Duration change the share of the time.
    CHECK(run("Test Arrow", {windfield, storm, "+25% Cooldown Recovery Speed"}).hitDps == Approx(arrow.hitDps * 1.5));
    CHECK(run("Test Arrow", {windfield, storm, "+25% Skill Effect Duration"}).hitDps == Approx(arrow.hitDps * 1.5));
    // Storm Effect: the skill's uses of the last 4 s, up to 10.
    const char* effect = "For each Attack Horizontal Projectile Skill used recently, +10% Storm Effect. Stacks up to 10 time(s)";
    const double uses = std::min(10.0, arrow.castsPerSecond * 4.0);
    CHECK(run("Test Arrow", {windfield, storm, effect}).hitDps == Approx(arrow.hitDps * (1.0 + 0.8 * 0.5 * (1.0 + 0.1 * uses))));
    CHECK(run("Test Strike", {windfield, storm}).hitDps == Approx(strike.hitDps));   // Attack Horizontal Projectiles only
}

TEST_CASE("Legendary rulings of 2026-11-05: Arena and Laceration") {
    auto run = [](std::initializer_list<const char*> lines, bool mobility = false, nlohmann::json vars = nlohmann::json::object()) {
        nlohmann::json build = attackBuild(false, false);
        if (mobility) build["skills"]["active"].push_back({{"name", "Test Leap"}, {"level", 20}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        for (auto& [key, value] : vars.items()) build["config"]["vars"][key] = value;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Legendary Soldier Spectacles: inside the Arena all the time with a Mobility Skill: 1 Notoriety and 4 stacks of Renown,
    // which ignores the enemy's Armor. No doubling: the dummy is not Low-Life.
    const char* arena = "Creates an Arena after using a Mobility Skill. Interval: 2 s";
    const char* renown = "Gains 1 stack of Renown every 1 s while inside the Arena. Renown lasts for 10 s";
    const char* armor = "Ignores enemy Armor when you have at least 4 stack(s) of Renown";
    const double plain = run({}, true).hitDps;
    REQUIRE(plain > 0.0);
    const SkillDpsResult same = run({"+2000 Critical Strike Rating", "+100% Critical Strike Damage", "+20% Attack and Cast Speed",
                                     "+80 Attack Critical Strike Rating", "+96% Critical Strike Damage", "+28% additional damage",
                                     "Ignores Armor when an Elite is Nearby"}, true);
    REQUIRE(same.hitDps > plain);
    CHECK(run({arena, renown, armor}, true).hitDps == Approx(same.hitDps));
    CHECK(run({arena, renown, armor}).hitDps == Approx(run({}).hitDps));   // no Mobility Skill, no Arena
    // Under 4 stacks the Armor counts.
    const SkillDpsResult three = run({"+2000 Critical Strike Rating", "+100% Critical Strike Damage", "+20% Attack and Cast Speed",
                                      "+60 Attack Critical Strike Rating", "+72% Critical Strike Damage", "+21% additional damage"}, true);
    CHECK(run({arena, renown, armor}, true, {{"renown stacks", 3}}).hitDps == Approx(three.hitDps));
    // Aura Statuses: Aura Effect raises them.
    CHECK(run({arena, "+50% Aura Effect"}, true).castsPerSecond == Approx(run({"+30% Attack and Cast Speed"}, true).castsPerSecond));
    CHECK(parseModLine("Enemies with Notoriety have Giantism").inert);

    // Ralph's Dreadcrest: 30 stacks of +8% additional Physical Damage add up, and the Effect counts Trauma's stacks.
    const char* inflict = "Adds 10 - 30 Base Trauma Damage";
    const char* chance = "+100% Trauma chance";
    const char* laceration = "Gains 1 stack of Laceration when inflicting Trauma";
    const char* effect = "+34% Laceration Effect for each stack of Trauma";
    const double hit = run({inflict, chance}).hitDps;
    CHECK(run({laceration}).hitDps == Approx(run({}).hitDps));   // no Trauma, no Laceration
    CHECK(run({inflict, chance, laceration}).hitDps == Approx(hit * 3.4));
    CHECK(run({inflict, chance, laceration}, false, {{"laceration stacks", 10}}).hitDps == Approx(hit * 1.8));
    CHECK(run({inflict, chance, laceration, effect}).hitDps == Approx(hit * (1.0 + 2.4 * 1.34)));
    CHECK(run({inflict, chance, laceration, effect, "+1 Trauma limit"}).hitDps == Approx(hit * (1.0 + 2.4 * 1.68)));
}

TEST_CASE("Legendary rulings of 2026-11-05: Gash and Finisher Combo Points") {
    // Crimson Gash: 21 charges at most. Each cast's Gash slows the next charges: at 7 stacks -280% is 3.8 times as long, so 3 s
    // restores 1 charge and the last 3 s of a 6 s Terra 6: 7 charges, and 7 stacks again, up for half the Terra.
    const char* charges = "Max Terra Charge Stacks +20";
    const double perCharge = skillWith("Test Terra", {}, {{"terra charges consumed", 0}}).dps;
    CHECK(skillWith("Test Terra", {charges, "When consuming Terra Charge, gains 1 stack(s) of Gash for every 1 stack(s) of Terra Charge consumed"}).dps ==
          Approx(perCharge * (1 + 0.26 * 7) * (1 + 0.5 * (std::pow(1.12, 7) - 1))));
    CHECK(skillWith("Test Terra", {charges, "When consuming Terra Charge, gains 4 stack(s) of Gash for every 3 stack(s) of Terra Charge consumed"}).dps ==
          Approx(perCharge * (1 + 0.26 * 7) * (1 + 0.5 * (std::pow(1.12, 8) - 1))));

    // Stacks add and keep their own timers. 3 charges every 1 s: the stacks of the last 3 s, 8 at most, so 8 all the time. Every 2 s:
    // 6 for the first second, then 3 once the older ones run out. At 8 a new stack replaces the oldest.
    const char* gashLine = "When consuming Terra Charge, gains 1 stack(s) of Gash for every 1 stack(s) of Terra Charge consumed";
    auto every = [&](double seconds) {
        return skillWith("Test Terra", {"Max Terra Charge Stacks +2", "+1000% Terra Charge Recovery Speed", gashLine},
                         {{"terra recast interval", seconds}}).dps;
    };
    CHECK(every(1.0) == Approx(perCharge * (1 + 0.26 * 3) * std::pow(1.12, 8)));
    CHECK(every(2.0) == Approx(perCharge * (1 + 0.26 * 3) * (std::pow(1.12, 6) + std::pow(1.12, 3)) / 2.0));

    // Config "cast terra at full charges": at +300% and 8 stacks (-20%, so 0.6 s a charge) 21 charges fill in 5 s, not the Terra's 6 s,
    // so Gash is up 3 s of each 5 s. The switch is off by default and listed for Terra skills.
    auto terra = [](bool atFull) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Terra";
        build["skills"]["active"][0]["name"] = "Test Terra";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {"Max Terra Charge Stacks +20", "+300% Terra Charge Recovery Speed",
                                             "When consuming Terra Charge, gains 1 stack(s) of Gash for every 1 stack(s) of Terra Charge consumed"}}});
        if (atFull) build["config"]["flags"].push_back("cast terra at full charges");
        return loadBuild(attackData(), build);
    };
    CHECK(terra(false).config.flags.contains("cast terra at full charges"));
    CHECK_FALSE(terra(false).config.flag("cast terra at full charges"));
    const double gashUp = std::pow(1.12, 8) - 1;
    CHECK(calculateMainSkillDps(terra(false)).dps == Approx(perCharge * (1 + 0.26 * 21) * (1 + 0.5 * gashUp)));
    CHECK(calculateMainSkillDps(terra(true)).dps == Approx(perCharge * (1 + 0.26 * 21) * (1 + 0.6 * gashUp)));

    // Heart of Animitta: a Finisher's crit puts a point into the next Finisher, averaged by the share of Finishers that have it.
    // Test Combo's Finisher has 3 hits and x1.6 Amplification with 2 points, 4 and x1.9 with 3.
    auto finisher = [](std::initializer_list<const char*> lines) {
        const SkillDpsResult r = skillWith("Test Combo", lines);
        for (const auto& c : r.components)
            if (c.name == "combo finisher") return std::pair{c.dps, r.critChance};
        return std::pair{0.0, 0.0};
    };
    const char* point = "Gains 1 Combo Point(s) on Critical Strike from Combo Finishers. Each skill cast can only trigger this effect once. "
                        "During Spell Burst, this effect only takes effect on the first skill cast when Spell Burst is activated";
    const auto [plain, crit] = finisher({});
    REQUIRE(plain > 0.0);
    REQUIRE(crit > 0.0);
    REQUIRE(crit < 1.0);
    const double chance = 1.0 - std::pow(1.0 - crit, 3.0);
    CHECK(finisher({point}).first == Approx(plain * ((1.0 - chance) + chance * (4.0 * 1.9) / (3.0 * 1.6))));
}

TEST_CASE("Legendary rulings of 2026-11-05: Ash and the constellations") {
    GameData data = attackData();
    data.skills["Test Flame"] = data.skills["Test Bolt"];
    data.skills["Test Flame"]["name"] = "Test Flame";
    data.skills["Test Flame"]["tags"] = {"Spell", "Fire"};
    data.skills["Test Dew"] = {{"name", "Test Dew"}, {"tags", {"Persistent", "Elixir"}}, {"stats", nlohmann::json::object()},
                               {"levels", nlohmann::json::array({nlohmann::json{{"level", 1}, {"text", {"Casts this skill and gains an Elixir Effect:", "+50% Damage", "Lasts for 3s"}}}})}};
    auto build = [&](const char* skill, std::initializer_list<const char*> lines, int corroded = 0) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = skill;
        b["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        nlohmann::json purple = nlohmann::json::array();
        for (int i = 0; i < corroded; ++i) purple.push_back({{"corroded", true}, {"values", nlohmann::json::array()}});
        purple.push_back({{"corroded", false}, {"values", nlohmann::json::array()}});
        b["items"].push_back({{"slot", "Belt"}, {"name", "Test Belt"}, {"lines", nlohmann::json::array()},
                              {"craft", {{"kind", "legendary"}, {"legendary", {{"lines", purple}}}}}});
        return loadBuild(data, b);
    };
    auto dps = [&](const char* skill, std::initializer_list<const char*> lines, int corroded = 0) {
        return calculateMainSkillDps(build(skill, lines, corroded));
    };

    // Hot Night's Embrace: every 5 casts, Ash for 1 s, so with c casts a second it starts every max(5 / c, 1 + 1 / c) s.
    const char* ash = "Every 5 time(s) a Fire Skill is cast, gains Ash for 1 s";
    const SkillDpsResult flame = dps("Test Flame", {});
    REQUIRE(flame.hitDps > 0.0);
    const SkillDpsResult burning = dps("Test Flame", {"Cannot inflict Critical Strike", "+30% additional Fire Damage"});
    REQUIRE(burning.critChance == 0.0);
    const double share = 1.0 / std::max(5.0 / flame.castsPerSecond, 1.0 + 1.0 / flame.castsPerSecond);
    CHECK(dps("Test Flame", {ash}).hitDps == Approx((1.0 - share) * flame.hitDps + share * burning.hitDps));
    // At 20 casts a second it comes back on the first cast after it drops: 1 s of each 1.05 s.
    const char* fast = "+1900% Cast Speed";
    const SkillDpsResult quick = dps("Test Flame", {fast});
    const SkillDpsResult quickAsh = dps("Test Flame", {fast, "Cannot inflict Critical Strike", "+30% additional Fire Damage"});
    const double quickShare = 1.0 / (1.0 + 1.0 / quick.castsPerSecond);
    CHECK(dps("Test Flame", {fast, ash}).hitDps == Approx((1.0 - quickShare) * quick.hitDps + quickShare * quickAsh.hitDps));
    CHECK(dps("Test Bolt", {ash}).hitDps == Approx(dps("Test Bolt", {}).hitDps));   // not a Fire Skill

    // Realm Beyond Reach: a stack for each purple line. Hercules: -2 Empower Skill Level a stack.
    const char* hercules = "Gains 1 stack of Hercules for each Corrosion affix on equipped Legendary Gear. Gains Hercules Flash when having at least 8 stack(s) of Hercules";
    const char* aquarius = "Gains 1 stack of Aquarius for each Corrosion affix on equipped Legendary Gear. Gains Aquarius Flash when having at least 8 stack(s) of Aquarius";
    const BuildState three = build("Test Strike", {hercules}, 3);
    CHECK(three.config.var("corrosion affixes").value_or(0.0) == 3.0);
    CHECK(three.mods.sum(ModType::Base, {"SkillLevel"}, EvalContext{bit(SkillTag::Empower), 0, &three.config}) == -6.0);
    const BuildState twelve = build("Test Strike", {hercules}, 12);   // up to 10 stacks
    CHECK(twelve.mods.sum(ModType::Base, {"SkillLevel"}, EvalContext{bit(SkillTag::Empower), 0, &twelve.config}) == -20.0);
    // Aquarius Flash at 8 stacks: a Dew lasting 3 s x 1.8 in each 6 s, its Effect at -56%, so +50% x 0.9 x 0.44.
    const double strike = dps("Test Strike", {}).hitDps;
    CHECK(dps("Test Strike", {aquarius}, 7).hitDps == Approx(strike));
    CHECK(dps("Test Strike", {aquarius}, 8).hitDps == Approx(strike * (1.0 + 0.5 * 0.9 * 0.44)));
    // Hercules Flash triggers Empower Skills: Test Aim's buff for Projectile skills.
    const double arrows = dps("Test Arrows", {}).averageHit;
    CHECK(dps("Test Arrows", {hercules}, 7).averageHit == Approx(arrows));
    CHECK(dps("Test Arrows", {hercules}, 8).averageHit > arrows);
}

TEST_CASE("Legendary rulings of 2026-11-05: minions") {
    const GameData& data = gameData();
    auto guardBuild = [](std::initializer_list<const char*> lines) {
        nlohmann::json skill = {{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", "Summon Machine Guard"}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return build;
    };
    auto dps = [&](const nlohmann::json& build) { return calculateMainSkillDps(loadBuild(data, build)).dps; };
    const double guard = dps(guardBuild({}));
    REQUIRE(guard > 0.0);

    // Alloy Covenant: always at Max Bond stacks.
    CHECK(dps(guardBuild({"+25% additional Minion Damage at Max Bond stacks"})) == Approx(guard * 1.25));

    // Contained Mind: 1 minion a troop skill (Machine Guard's 4 become 1), +55% (multiplies) for each troop out.
    const char* contained = "The Max Minion Quantity for each Synthetic Troop Skill is 1, but +55% additional Synthetic Troop Minion "
                            "Damage for each Synthetic Troop Minion (multiplies)";
    CHECK(dps(guardBuild({contained})) == Approx(guard / 4 * 1.55));
    nlohmann::json two = guardBuild({contained});
    two["skills"]["active"].push_back({{"name", "Summon Spider Tank"}, {"level", 20}, {"supports", nlohmann::json::array()}});
    CHECK(dps(two) == Approx(guard / 4 * 1.55 * 1.55));

    // A troop skill that is not the main skill: +65% for each empty Support slot, added up; never the main skill.
    const char* empty = "+65% additional damage for a Non-Main Synthetic Troop Skill for each empty Support Skill slot this skill has";
    auto tankPart = [&](std::initializer_list<const char*> lines, bool support) {
        nlohmann::json both = guardBuild(lines);
        nlohmann::json tank = {{"name", "Summon Spider Tank"}, {"level", 20}, {"supports", nlohmann::json::array()}, {"full_dps", true}};
        if (support) tank["supports"].push_back({{"name", "Defense Form"}, {"level", 20}});
        both["skills"]["active"].push_back(tank);
        return calculateFullDps(data, both).dps - dps(both);
    };
    CHECK(dps(guardBuild({empty})) == Approx(guard));
    CHECK(tankPart({empty}, false) == Approx(tankPart({}, false) * (1.0 + 0.65 * 5)));
    CHECK(tankPart({empty}, true) == Approx(tankPart({}, true) * (1.0 + 0.65 * 4)));

    // Iron and Bloom: an additional increment multiplies the minions' Multistrike increment. Chance 100%: two attacks a
    // chain, the second at (1 + increment) and +20% Attack Speed.
    const char* chance = "+100% Minion Multistrike chance";
    const char* increasing = "Minions' Multistrikes deal 50% increasing damage";
    const char* iron = "The damage of Minion Multistrikes increments by an additional 100%";
    const double time = 1.0 + 1.0 / 1.2;
    CHECK(dps(guardBuild({iron})) == Approx(guard));
    CHECK(dps(guardBuild({chance, increasing})) == Approx(guard * 2.5 / time));
    CHECK(dps(guardBuild({chance, increasing, iron})) == Approx(guard * 3.0 / time));
    CHECK(dps(guardBuild({chance, increasing, iron, "+1 to the initial Multistrike Count for Synthetic Troops"})) ==
          Approx(guard * 4.0 / time));
}

TEST_CASE("Legendary rulings of 2026-11-06: your own lines") {
    const double spark = skillWith("Test Spark", {}).hitDps;

    // Rat King's Escape Show: 0 stacks unless Config sets them, up to 5, and they multiply.
    const char* evasions = "For every 1 Evasion(s) in the last 10s, +10% additional damage (multiplies). Stacks up to 5 times";
    CHECK(skillWith("Test Spark", {evasions}).hitDps == Approx(spark));
    CHECK(skillWith("Test Spark", {evasions}, {{"evasions in the last 10 s", 3}}).hitDps == Approx(spark * std::pow(1.1, 3)));
    CHECK(skillWith("Test Spark", {evasions}, {{"evasions in the last 10 s", 9}}).hitDps == Approx(spark * std::pow(1.1, 5)));

    // Grasp of Truth: the enemy gains the resistance only within reach, by Config "metres from the dummy".
    const char* grasp = "+20% Elemental Resistance for enemies within 12m";
    CHECK(skillWith("Test Spark", {grasp}).hitDps < spark);
    CHECK(skillWith("Test Spark", {grasp}, {{"metres from the dummy", 12}}).hitDps < spark);
    CHECK(skillWith("Test Spark", {grasp}, {{"metres from the dummy", 13}}).hitDps == Approx(spark));

    // Combo Lightning: 10% off the enemy's Lightning Resistance, for attackers, whatever the chance.
    const char* combo = "50% for Attacks chance to trigger Combo Lightning";
    const char* lightning = "Converts 100% of Physical Damage to Lightning Damage";
    CHECK(skillWith("Test Strike", {lightning, combo}).hitDps > skillWith("Test Strike", {lightning}).hitDps);
    CHECK(skillWith("Test Strike", {combo}).hitDps == Approx(skillWith("Test Strike", {}).hitDps));
    CHECK(skillWith("Test Spark", {combo}).hitDps == Approx(spark));

    // Cover the Sun: on the enemy, a cut for each stack while it is Cursed.
    const ParseResult sun = parseModLine("Tenacity Blessing applied gains an additional effect: -8% Fire Resistance, -2% Max Fire Resistance", "test");
    REQUIRE(sun.ok);
    REQUIRE_FALSE(sun.inert);
    CHECK(sun.mods.at(0).stat == "Penetration");
    CHECK(sun.mods.at(0).value == Approx(8.0));
    CHECK(sun.mods.at(0).group == kEnemyDebuffGroup);
    CHECK(sun.mods.at(0).per->var == "tenacity blessing on enemy");

    // Steel Stagnation: every other Restoration Speed line stops counting.
    const char* set = "Demolisher Charge's Restoration Speed is set to 150% of the default value";
    CHECK(skillWith("Savage Charge", {set, "-80% Demolisher Charge Restoration Speed"}).hitDps > skillWith("Savage Charge", {"-80% Demolisher Charge Restoration Speed"}).hitDps);
    CHECK(skillWith("Savage Charge", {set, "+300% Demolisher Charge Restoration Speed"}).hitDps == Approx(skillWith("Savage Charge", {set}).hitDps));

    // Solid River is automation; Evil Heart Armor cuts the Base Ailment Damage lines.
    const ParseResult river = parseModLine("When Burst Charge Recovery Speed is at least (230–250)% of the base value, reaching the Max Spell Burst Charge triggers the Main Skill on the nearest enemy within 25m and attempts to activate the Main Spell Skill's Spell Burst", "test");
    CHECK(river.ok);
    CHECK(river.inert);
    const char* ignite = "Adds 100 - 100 Base Ignite Damage";
    const char* always = "+100% Ignite chance";
    const SkillDpsResult burning = skillWith("Test Spark", {ignite, always});
    const SkillDpsResult cut = skillWith("Test Spark", {ignite, always, "Adds -99% additional Base Ailment Damage"});
    REQUIRE(burning.dps > burning.hitDps);
    CHECK(cut.dps - cut.hitDps == Approx((burning.dps - burning.hitDps) * 0.01));

    // Torturer's Touch: Reaping takes Affliction away, so a low Affliction per second loses DoT and Reaps.
    const char* reap = "Reaps 1.5 s of Damage Over Time from Nearby enemies within 10 m that have full Affliction. The effect has a 1 s Recovery Time against the same target";
    const char* removes = "Reaping removes enemy's Affliction";
    const double slow = skillWith("Test Spark", {ignite, always, reap, removes, "+10 Affliction inflicted per second"}).dps;
    const double fast = skillWith("Test Spark", {ignite, always, reap, removes, "+1000 Affliction inflicted per second"}).dps;
    const double kept = skillWith("Test Spark", {ignite, always, reap, "+10 Affliction inflicted per second"}).dps;
    CHECK(slow < fast);
    CHECK(slow < kept);
    CHECK(skillWith("Test Spark", {ignite, always, reap, "Reaping removes 50% Affliction from enemies", "+10 Affliction inflicted per second"}).dps > slow);
}

TEST_CASE("Legendary rulings of 2026-11-06: gear with a turn, a limit or a cost") {
    // Illusory Chimera: the three buffs share the time; only the ones of the hit's type count.
    const double spark = skillWith("Test Spark", {}).hitDps;
    CHECK(skillWith("Test Spark", {"Gains the following buffs by turns. Each buff lasts for 8 s:", "+50% additional Erosion Damage",
                                   "+50% additional Elemental Damage", "+50% additional Physical Damage"}).hitDps == Approx(spark * (1.0 + 0.5 / 3.0)));

    // One affix: the game's single line, and the Crafter's, read the same.
    CHECK(skillWith("Test Spark", {"Gains the following buffs by turns. Each buff lasts for 8 s: | +50% additional Erosion Damage | "
                                   "+50% additional Elemental Damage | +50% additional Physical Damage"}).hitDps == Approx(spark * (1.0 + 0.5 / 3.0)));
    CHECK(skillWith("Test Spark", {"Gains the following buffs by turns. Each buff lasts for 8 s: +50% additional Erosion Damage "
                                   "+50% additional Elemental Damage +50% additional Physical Damage"}).hitDps == Approx(spark * (1.0 + 0.5 / 3.0)));

    // Illusory Chimera: Lucky for Lightning only, against an Ignited enemy.
    auto luck = [](const char* skill, bool ignited) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"Lightning Damage has Luck effect against Ignited enemies"}}});
        if (ignited) build["config"]["flags"].push_back("ignited");
        return calculateMainSkillDps(loadBuild(attackData(), build)).averageHit;
    };
    CHECK(luck("Test Spark", true) == Approx(luck("Test Spark", false) * 200.0 / 150.0));
    const ParseResult wilt = parseModLine("Damage dealt is guaranteed to inflict Wilt while an Elixir Skill is active", "test");
    REQUIRE(wilt.ok);
    CHECK(wilt.mods.at(0).stat == "AilmentChance");

    // Hekate's Vision: two Curses and an extra slot, cut back to the one that hits hardest.
    auto curses = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Hex"}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    const char* timid = "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 0.2 s";
    CHECK(curses({timid, "You can cast 1 additional Curses"}) == Approx(bolt * 1.39 * 1.20));
    CHECK(curses({timid, "You can cast 1 additional Curses", "You can only cast 1 Curses"}) == Approx(bolt * 1.39));

    // Awakening Skull: from the skill's Life costs, or Config "life consumed recently".
    const char* skull = "+50% Armor DMG Mitigation Penetration for Attack Skills if you have consumed more than 120% of Max Life recently";
    const double strike = skillWith("Test Strike", {}).hitDps;
    CHECK(skillWith("Test Strike", {skull}).hitDps == Approx(strike));
    CHECK(skillWith("Test Strike", {skull}, {{"life consumed recently", 120}}).hitDps == Approx(strike));
    CHECK(skillWith("Test Strike", {skull}, {{"life consumed recently", 121}}).hitDps > strike);
    CHECK(skillWith("Test Strike", {skull, "[Arcane] Converts 100% of Mana Cost to Life Cost", "+100000 Skill Cost"}).hitDps > strike);
    CHECK(skillWith("Test Strike", {skull, "+100000 Skill Cost"}).hitDps == Approx(strike));   // a Mana cost consumes no Life

    // Mana consumed recently (Tyrant's Iron Fist, Compensatory Life): the skill's cost over the last 4 s, or Config; a Life cost is no Mana.
    const char* mana = "+6% Spell Damage for every 100 Mana consumed recently, up to 216%";
    const SkillDpsResult sparks = skillWith("Test Spark", {});
    CHECK(skillWith("Test Spark", {mana}).hitDps == Approx(sparks.hitDps));
    CHECK(skillWith("Test Spark", {mana, "+100 Skill Cost"}).hitDps == Approx(sparks.hitDps * (1.0 + 0.06 * 4.0 * sparks.castsPerSecond)));
    CHECK(skillWith("Test Spark", {mana, "+50 Skill Cost", "+100% Skill Cost"}).hitDps == Approx(sparks.hitDps * (1.0 + 0.06 * 4.0 * sparks.castsPerSecond)));
    CHECK(skillWith("Test Spark", {mana}, {{"mana consumed recently", 500}}).hitDps == Approx(sparks.hitDps * 1.3));
    CHECK(skillWith("Test Spark", {mana}, {{"mana consumed recently", 100000}}).hitDps == Approx(sparks.hitDps * 3.16));
    CHECK(skillWith("Test Spark", {mana, "+100 Skill Cost", "[Arcane] Converts 100% of Mana Cost to Life Cost"}).hitDps == Approx(sparks.hitDps));
    const char* tyrant = "+5% Critical Strike Rating and Critical Strike Damage for every 900 Mana consumed recently";
    CHECK(skillWith("Test Spark", {tyrant}, {{"mana consumed recently", 1800}}).hitDps > skillWith("Test Spark", {tyrant}).hitDps);
    // The card's Mana Cost and a support's multiplier.
    nlohmann::json costly = {{"name", "cost"},
                             {"skills", {{"main", "Aim"}, {"active", {{{"name", "Aim"}, {"level", 20}}}}}},
                             {"items", nlohmann::json::array()}};
    CHECK(loadBuild(gameData(), costly).main.manaCost == Approx(15.0));
    costly["skills"]["active"][0]["level"] = 1;
    CHECK(loadBuild(gameData(), costly).main.manaCost == Approx(15.0));
    costly["skills"]["active"][0]["supports"] = {{{"name", "Multiple Projectiles"}, {"level", 20}}};
    CHECK(loadBuild(gameData(), costly).main.manaCost == Approx(16.5));

    // Wind Chasers: the duration of the skill Aim, and of nothing else.
    const ParseResult chasers = parseModLine("+50% Aiming Skill Duration.", "test");
    REQUIRE(chasers.ok);
    REQUIRE_FALSE(chasers.inert);
    CHECK(chasers.mods.at(0).stat == "SkillEffectDuration");
    CHECK(chasers.mods.at(0).skillScope == "Aim");
    auto aiming = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Aimed Shot";
        build["skills"]["active"] = {{{"name", "Aimed Shot"}, {"level", 20}}, {{"name", "Aim"}, {"level", 20}}};
        for (const char* l : lines) build["items"][0]["lines"].push_back(l);
        return calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    };
    CHECK(aiming({"+50% Aiming Skill Duration."}) > aiming({}));

    // Kragol's Roar: the minimum grows with each different Warcry; none in the build, no change.
    const ParseResult roar = parseModLine("For each different Warcry cast, +6 to the minimum number of enemies affected by Warcry for 8 s", "test");
    REQUIRE(roar.ok);
    CHECK(roar.mods.at(0).stat == "WarcryMinEnemies");
    CHECK(roar.mods.at(0).per->var == "different warcries cast");
    const ParseResult effect = parseModLine("+6% additional Warcry Effect and +15% additional Warcry Cooldown Recovery Speed for each different Warcry cast for 8 s (multiplies)", "test");
    REQUIRE(effect.ok);
    CHECK(effect.mods.at(0).per->var == "different warcries cast");

    // Mad Doctor's Silver-Plated Lung: +30% falling to 0 in 3 s, averaged over a 6 s cooldown, is +7.5%.
    const GameData& data = gameData();
    nlohmann::json doctor = {{"name", "doctor"},
                             {"skills", {{"main", "Frost Shield"}, {"active", {{{"name", "Frost Shield"}, {"level", 20}}}}}},
                             {"items", {{{"slot", "Ring 1"}, {"name", "Test Ring"},
                                         {"lines", {"When casting a Defensive Skill, +30% Empower Skill Effect and Elixir Skill Effect. The effect gradually falls off to 0 within 3 s"}}}}}};
    const BuildState lung = loadBuild(data, doctor);
    const EvalContext character{0, 0, &lung.config, "", nullptr};
    CHECK(lung.mods.sum(ModType::Increased, {"EmpowerEffect"}, character) == Approx(7.5));
    CHECK(lung.mods.sum(ModType::Increased, {"ElixirEffect"}, character) == Approx(7.5));
}

TEST_CASE("Legendary rulings of 2026-11-06: minions") {
    const GameData& data = gameData();
    auto troops = [&](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object()) {
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        nlohmann::json build = {{"name", "troops"},
                                {"skills", {{"main", "Summon Machine Guard"},
                                            {"active", {{{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}}}}}},
                                {"items", {ring}}};
        if (!vars.empty()) build["config"]["vars"] = vars;
        return calculateMainSkillDps(loadBuild(data, build)).dps;
    };
    const double guard = troops({});
    REQUIRE(guard > 0.0);

    // Decayed Mind: added damage now reaches the troops' hits.
    CHECK(troops({"Adds 100% of Physical Damage as Erosion Damage for Minions"}) > guard);

    // Quantum Convergence: the Life consumed makes the steps; Config sets it; the cap holds. Your own skills get none of it.
    const char* lost = "For every 5% Life lost by a Synthetic Troop Minion in the last second, +10% additional damage. Stacks up to 13 time(s)";
    CHECK(troops({lost}) == Approx(guard));
    CHECK(troops({lost, "Consumes 10% of current Life when Synthetic Troop Minions use skills"}) > guard);
    CHECK(troops({lost}, {{"troop life lost", 25}}) == Approx(guard * 1.5));
    CHECK(troops({lost}, {{"troop life lost", 100}}) == Approx(guard * 2.3));
    CHECK(skillWith("Test Spark", {lost}, {{"troop life lost", 25}}).hitDps == Approx(skillWith("Test Spark", {}).hitDps));

    // Warden's Breastpin: more crit from your totals; a restriction removes the other types.
    CHECK(troops({"100% of Critical Strike Rating and Critical Strike Damage are also applied to Minions"}) > guard);
    int none = 0, same = 0;
    for (const char* only : {"Your Minions can only deal Physical Damage", "Your Minions can only deal Elemental Damage", "Your Minions can only deal Erosion Damage"}) {
        const double d = troops({only});
        none += d == 0.0 ? 1 : 0;
        same += d == Approx(guard) ? 1 : 0;
    }
    CHECK(none == 2);
    CHECK(same == 1);

    // Fiend Crown: a crit's roll is Lucky, so only a range of damage gains.
    const char* lucky = "Minions gain Lucky upon a Critical Strike";
    const char* range = "Adds 100 - 900 Physical Damage for Minions summoned by this skill";
    CHECK(troops({lucky}) == Approx(guard));
    CHECK(troops({lucky, range}) > troops({range}));

    // Vortex Heart and Call of Souls.
    const ParseResult vortex = parseModLine("Minions' Area Skills deal up to 32% additional damage to enemies at the center", "test");
    REQUIRE(vortex.ok);
    REQUIRE_FALSE(vortex.inert);
    CHECK(vortex.mods.at(0).value == Approx(32.0));
    CHECK((vortex.mods.at(0).requiredTags & bit(SkillTag::Minion)) != 0);
    const ParseResult souls = parseModLine("Gains 5 Growth for 25s when Minions land a Critical Strike, up to 50.", "test");
    REQUIRE(souls.ok);
    CHECK(souls.mods.at(0).stat == "MagusGrowth");
    CHECK(souls.mods.at(0).value == Approx(50.0));

    // Banishment: Provision: the Elixir's effect leaves you for the minions; its line waits for an Elixir.
    const nlohmann::json empty = nlohmann::json::array();
    const char* progress = "Elixir Skills gain 3 Charging Progress every second";
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    CHECK(elixirWith({progress}, empty).hitDps > bolt);
    CHECK(elixirWith({progress, "Non-Restorative Elixir effects apply to Minions instead of yourself"}, empty).hitDps == Approx(bolt));
    const ParseResult provision = parseModLine("+15% additional damage for Minions affected by Elixir Effect", "test");
    REQUIRE(provision.ok);
    REQUIRE_FALSE(provision.inert);
    CHECK((provision.mods.at(0).requiredTags & bit(SkillTag::Minion)) != 0);
    CHECK(provision.mods.at(0).conditions.size() == 1);
}

TEST_CASE("Legendary lines that read a value nothing set (2026-11-07)") {
    const double spark = skillWith("Test Spark", {}).hitDps;

    // False God's Skin and Royal Cycle: the lowest and highest of the three attributes.
    const char* lowest = "+1% damage per 16 of the lowest stat";
    const char* stats = "+160 to All Stats";
    CHECK(skillWith("Test Spark", {stats, lowest}).hitDps == Approx(skillWith("Test Spark", {stats}).hitDps * 1.10));
    const char* highest = "+1% additional Elemental Damage for every 30 of the highest stat among Strength, Dexterity, and Intelligence, up to +40%";
    CHECK(skillWith("Test Spark", {"+300 Strength", highest}).hitDps == Approx(skillWith("Test Spark", {"+300 Strength"}).hitDps * 1.10));
    CHECK(skillWith("Test Spark", {"+3000 Strength", highest}).hitDps == Approx(skillWith("Test Spark", {"+3000 Strength"}).hitDps * 1.40));

    // Gauze of Phantom Sin: every Blessing held.
    CHECK(skillWith("Test Spark", {"-2% additional damage per stack of Blessing (multiplies)"}, {{"focus blessing", 3}, {"agility blessing", 2}}).hitDps ==
          Approx(skillWith("Test Spark", {}, {{"focus blessing", 3}, {"agility blessing", 2}}).hitDps * std::pow(0.98, 5)));

    // Born in Fire: the character's level.
    CHECK(skillWith("Test Spark", {"+1% Lightning Damage per 1 levels"}, {{"character level", 50}}).hitDps == Approx(spark * 1.5));
    CHECK(skillWith("Test Spark", {"+1% Lightning Damage for every 1 level(s)"}, {{"character level", 50}}).hitDps == Approx(spark * 1.5));

    // Grasp of Truth: the Infiltration Effects the enemy has.
    CHECK(skillWith("Test Spark", {"Upon inflicting damage, +8% additional Elemental Damage for each type of Infiltration Effect the enemy has"},
                    {{"infiltration effects", 2}}).hitDps == Approx(spark * 1.16));

    // Fire Lord's Pyric Stride: Terra Charge Recovery from Fire Resistance, capped.
    const ParseResult stride = parseModLine("+2% Terra Charge Recovery Speed for every +1% Fire Resistance. Stacks up to 200% time(s)", "test");
    REQUIRE(stride.ok);
    REQUIRE_FALSE(stride.inert);
    REQUIRE(stride.mods.at(0).per.has_value());
    CHECK(stride.mods.at(0).per->var == "fire resistance");
    CHECK(*stride.mods.at(0).per->limit == Approx(200.0));

    // Enamor: each skill of the kind beside the main skill.
    nlohmann::json enamor = attackBuild(false, false);
    enamor["skills"]["main"] = "Test Bolt";
    enamor["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Spark"}}};
    const double two = calculateMainSkillDps(loadBuild(attackData(), enamor)).hitDps;
    enamor["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"For every Spell Skill equipped in a non-Main Skill slot, +10% additional damage (multiplies)"}}});
    CHECK(calculateMainSkillDps(loadBuild(attackData(), enamor)).hitDps == Approx(two * 1.10));

    // Necklace of Inverse: the 4 passive slots stand empty, so +4 to the main skill.
    nlohmann::json necklace = attackBuild(false, false);
    const int level = loadBuild(attackData(), necklace).main.level;
    necklace["items"].push_back({{"slot", "Neck"}, {"name", "Test Neck"}, {"lines", {"+1 Main Skill Level for each empty Passive Skill Slot"}}});
    CHECK(loadBuild(attackData(), necklace).main.level == level + 4);

    // Uros's Bond: 3 stacks, on builds that can have Bond.
    const GameData& data = gameData();
    auto troops = [&](std::initializer_list<const char*> lines) {
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        nlohmann::json build = {{"name", "troops"},
                                {"skills", {{"main", "Summon Machine Guard"},
                                            {"active", {{{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}}}}}},
                                {"items", {ring}}};
        return calculateMainSkillDps(loadBuild(data, build)).dps;
    };
    const char* bond = "+16% additional Minion Damage for each stack of Bond";
    CHECK(troops({bond}) == Approx(troops({})));
    CHECK(troops({bond, "Can obtain Bond"}) == Approx(troops({"Can obtain Bond"}) * 1.48));
}

TEST_CASE("Legendary rulings of 2026-11-06, set 6") {
    const double spark = skillWith("Test Spark", {}).hitDps;

    // Double Rainbow: each pair of equal uncapped resistances is a step, so three equal are 3 and two are 1.
    const char* rainbow = "+18% additional damage for every 2 types of Elemental Resistance with identical values (multiplies)";
    CHECK(skillWith("Test Spark", {rainbow, "+72% Fire Resistance", "+72% Cold Resistance", "+72% Lightning Resistance"}).hitDps == Approx(spark * std::pow(1.18, 3)));
    CHECK(skillWith("Test Spark", {rainbow, "+64% Fire Resistance", "+64% Cold Resistance", "+10% Lightning Resistance"}).hitDps == Approx(spark * 1.18));
    CHECK(skillWith("Test Spark", {rainbow, "+10% Fire Resistance", "+20% Cold Resistance", "+30% Lightning Resistance"}).hitDps == Approx(spark));
    const char* all = "+10% additional damage for every 2 types of Resistance with identical values (multiplies)";
    CHECK(skillWith("Test Spark", {all, "+50% Fire Resistance", "+50% Cold Resistance", "+50% Lightning Resistance", "+50% Erosion Resistance"}).hitDps ==
          Approx(spark * std::pow(1.10, 6)));

    // Void Embankment: the three attributes added together.
    const char* embankment = "+1% Elemental Resistance per 40 stats, up to +20%";
    CHECK(skillWith("Test Spark", {"+40 to All Stats", embankment}).defences.fire.total - skillWith("Test Spark", {"+40 to All Stats"}).defences.fire.total == Approx(3.0));

    // Exemption Thunderhell: no cap on the hits.
    CHECK(skillWith("Test Spark", {"+2% Lightning Damage per recent hit with Thunder Focus"}, {{"recent hit with thunder focus", 100}}).hitDps == Approx(spark * 3.0));

    // Shadow Dance: the Wilt is on you.
    const ParseResult dance = parseModLine("Gains 1 stack of Wilt with 30 Base Damage every 0.1s when there is an Elite in Proximity", "test");
    CHECK(dance.ok);
    CHECK(dance.inert);

    // "Recently" lines turn on with the skill they name, and Config can turn them off.
    auto pair = [](std::initializer_list<const char*> lines, bool second, const char* off = nullptr) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Spark";
        build["skills"]["active"] = {{{"name", "Test Spark"}}};
        if (second) build["skills"]["active"].push_back({{"name", "Test Bolt"}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (off) build["config"]["flags_off"].push_back(off);
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const char* cold = "+100% Lightning Damage if you have used a Cold Skill recently";
    CHECK(pair({cold}, false) == Approx(pair({}, false)));
    CHECK(pair({cold}, true) == Approx(pair({}, true) * 2.0));
    CHECK(pair({cold}, true, "used a cold skill recently") == Approx(pair({}, true)));
    CHECK(skillWith("Test Spark", {"+25% additional Lightning Damage if you have dealt Lightning Damage recently"}).hitDps == Approx(spark * 1.25));
    CHECK(skillWith("Test Spark", {"+25% additional Lightning Damage if you have dealt Cold Damage recently"}).hitDps == Approx(spark));
    CHECK(skillWith("Test Spark", {"+50% additional damage if you have dealt a Critical Strike recently"}).hitDps == Approx(spark * 1.5));
    const nlohmann::json none = nlohmann::json::array();
    const char* elixir = "+50% additional damage if you have cast an Elixir Skill recently";
    const char* progress = "Elixir Skills gain 3 Charging Progress every second";
    CHECK(elixirWith({elixir}, none).hitDps == Approx(elixirWith({}, none).hitDps));
    CHECK(elixirWith({elixir, progress}, none).hitDps == Approx(elixirWith({progress}, none).hitDps * 1.5));
    const char* terra = "+80% Spell Damage for 2s after using a Terra Skill.";
    CHECK(skillWith("Test Terra", {terra}).dps > skillWith("Test Terra", {}).dps);
    CHECK(skillWith("Test Spark", {terra}).hitDps == Approx(spark));

    // Bond: its own effect counts on builds with Bond, and Uros's Bond alone gives none.
    const GameData& data = gameData();
    auto troops = [&](std::initializer_list<const char*> lines) {
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        nlohmann::json build = {{"name", "troops"},
                                {"skills", {{"main", "Summon Machine Guard"},
                                            {"active", {{{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}}}}}},
                                {"items", {ring}}};
        return calculateMainSkillDps(loadBuild(data, build)).dps;
    };
    CHECK(troops({"Can obtain Bond"}) > troops({}) * 2.2);
}

TEST_CASE("Legendary rulings of 2026-11-07") {
    // Bladerunner's Dirge: 2 with two weapon types, 1 with two the same, while Dual Wielding.
    auto dual = [](const char* main, const char* off, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(true, false);
        build["items"][0]["type"] = main;
        build["items"][1]["type"] = off;
        build["config"]["flags"].push_back("dual wielding");
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const char* dirge = "+8% additional Attack Damage for each unique type of weapon equipped while Dual Wielding";
    CHECK(dual("One-Handed Sword", "One-Handed Axe", {dirge}) == Approx(dual("One-Handed Sword", "One-Handed Axe", {}) * 1.16));
    CHECK(dual("One-Handed Sword", "One-Handed Sword", {dirge}) == Approx(dual("One-Handed Sword", "One-Handed Sword", {}) * 1.08));

    // Iron and Bloom: a proc gives a strike the last strike's damage. A chain of 1 + 1.5 becomes 1.5 + 1.5 at 100%, half way at 50%.
    const GameData& data = gameData();
    auto troops = [&](std::initializer_list<const char*> lines, double command) {
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        nlohmann::json build = {{"name", "troops"},
                                {"skills", {{"main", "Summon Machine Guard"},
                                            {"active", {{{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}}}}}},
                                {"items", {ring}}};
        build["config"]["vars"]["command"] = command;
        return calculateMainSkillDps(loadBuild(data, build)).dps;
    };
    const char* chance = "+100% Minion Multistrike chance";
    const char* increasing = "Minions' Multistrikes deal 50% increasing damage";
    const char* proc = "Whenever you have 1 Command, +2% chance for that attack of Synthetic Troop Minions to deal damage equal to the Max Multistrike Count";
    CHECK(troops({chance, increasing, proc}, 50.0) == Approx(troops({chance, increasing}, 50.0) * 3.0 / 2.5));
    CHECK(troops({chance, increasing, proc}, 25.0) == Approx(troops({chance, increasing}, 25.0) * 2.75 / 2.5));
    CHECK(troops({chance, increasing, proc}, 90.0) == Approx(troops({chance, increasing}, 90.0) * 3.0 / 2.5));
    CHECK(troops({proc}, 50.0) == Approx(troops({}, 50.0)));   // no chain, no last strike
    const ParseResult growth = parseModLine("+1% chance for this attack to deal damage equal to the Max Multistrike Count for every 5 Growth that Spirit Magi have", "test");
    REQUIRE(growth.ok);
    REQUIRE_FALSE(growth.inert);
    CHECK(growth.mods.at(0).per->var == "spirit magus growth");
    CHECK((growth.mods.at(0).requiredTags & bit(SkillTag::SpiritMagus)) != 0);

    // Beam Length counts as Skill Area only with the skill's own line.
    const char* mist = "25% of the increase/decrease on Skill Area is also applied to Area Damage, up to +125%";
    const char* link = "100% of the bonuses and additional bonuses for the skill's Beam Length is also applied to the skill's Skill Area";
    const double plain = skillWith("Test Terra", {}).dps;
    CHECK(skillWith("Test Terra", {mist, "+40% Beam Length"}).dps == Approx(plain));
    CHECK(skillWith("Test Terra", {mist, "+40% Beam Length", link}).dps == Approx(plain * 1.10));
}

TEST_CASE("Iris's Vigilant Breeze (owner, 2026-11-07)") {
    GameData data = attackData();
    data.minions = gameData().minions;
    for (const char* n : {"Summon Rock Magus", "Shattered Stone", "Rock Blast", "Gold Rush", "Towering Mountains", "Summon Fire Magus",
                          "Blazing Dance", "Blazing Incineration", "Blazing Spin", "Molten Rising"})
        data.skills[n] = *gameData().skill(n);
    auto magus = [&](const char* name, std::vector<const char*> lines, nlohmann::json vars = nlohmann::json::object(),
                     std::vector<const char*> off = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = name;
        build["skills"]["active"][0] = {{"name", name}, {"level", 20}, {"supports", nlohmann::json::array()}};
        for (auto it = vars.begin(); it != vars.end(); ++it) build["config"]["vars"][it.key()] = it.value();
        build["config"]["flags_off"] = nlohmann::json::array();
        for (const char* f : off) build["config"]["flags_off"].push_back(f);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    auto said = [](const SkillDpsResult& r, const std::string& text) {
        return std::ranges::any_of(r.breakdown.sections.at("Troops"), [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    const char* merge = "Merges with Spirit Magi after casting the Trait Skill, entering the Vigilant state. Merged Spirit Magi gain 5 stack(s) of "
                        "Breeze. Casting the Trait Skill again will remove the Vigilant state";
    const char* drain = "During Vigilant, Merged Spirit Magi consume 20% of Max Life per second when not Reconjuring";
    const char* gain = "While in the Vigilant state, Merged Spirit Magi gain 1 stack of Breeze every 1 s when not Reconjuring, up to 10 stack(s)";
    const char* loss = "When Reconjuring or not Merged, Spirit Magi lose 2 stack(s) of Breeze every 1 s";
    const std::vector<const char*> trait{merge, drain, gain, loss};
    const std::vector<const char*> noUltimate{"merged magus uses ultimate"};

    // Breeze: +16% additional damage a stack, adding (Config sets the stacks, and the loop is not run).
    const double plain = magus("Summon Rock Magus", trait, {}, {"in vigilant"}).dps;
    // "Spirit Magus Skill Damage" lines reach the Magi (the Alchemist legendary's -40%, Whirlwind Tango's -60%).
    std::vector<const char*> less = trait;
    less.push_back("-40% additional Spirit Magus Skill Damage");
    CHECK(magus("Summon Rock Magus", less, {}, {"in vigilant"}).dps == Approx(plain * 0.6));
    CHECK(magus("Summon Rock Magus", trait, {{"breeze stacks", 10}}, noUltimate).dps == Approx(plain * 2.6));
    CHECK(magus("Summon Rock Magus", trait, {{"breeze stacks", 3}}, noUltimate).dps == Approx(plain * 1.48));
    // Artificial Moon: +6 Growth a stack, added to the initial Growth: 17 stacks are 202 Growth, Stage 2.
    CHECK(said(magus("Summon Rock Magus", {merge, gain, "+6 Growth for every stack of Breeze"}, {{"breeze stacks", 17}}, noUltimate), "Stage 2"));
    CHECK(said(magus("Summon Rock Magus", {merge, gain, "+6 Growth for every stack of Breeze"}, {{"breeze stacks", 16}}, noUltimate), "Stage 1"));

    // The Life loop: 20% a second less the Magi's 4% regeneration is 6.25 s with skills from full (the owner's clip: 6.2 s), then
    // Reconjuring heals 30% + 4% a second (2.94 s; the clip: about 2.9 s): 32% of the time.
    const SkillDpsResult loop = magus("Summon Rock Magus", trait, {}, noUltimate);
    CHECK(said(loop, "Reconjuring 32% of the time"));
    CHECK(loop.dps > plain * 0.68);
    CHECK(loop.dps < plain * 0.68 * 2.6);
    // Regeneration that outlasts the drain: never Reconjuring, Breeze at its Max of 10.
    const SkillDpsResult held = magus("Summon Rock Magus", trait, {{"merged magus life regeneration", 16}}, noUltimate);
    CHECK(said(held, "Reconjuring 0% of the time"));
    CHECK(held.dps == Approx(plain * 2.6).epsilon(0.01));
    // A "While Reconjuring" line heals faster: less time Reconjuring.
    CHECK(said(magus("Summon Rock Magus", {merge, drain, gain, loss, "While Reconjuring, Spirit Magi regenerate 66% Life per second"}, {}, noUltimate),
               "Reconjuring 14% of the time"));
    // Warmest Vigilance raises the Max with the Life consumed recently: 80% over 4 s at 20% a second, +22 stacks at 3.5%.
    CHECK(magus("Summon Rock Magus", {merge, drain, gain, loss, "+1 to the Max Breeze Stacks for every 3.5% Max Life consumed by Merged Spirit Magi, up to +23"},
                {{"merged magus life regeneration", 16}}, noUltimate).dps > held.dps * 1.5);

    // Happiest Reunion: all Magi Merged, +5% (multiplies) for every Spirit Magus there is.
    const char* two = "Max Summonable Spirit Magi of Spirit Magus Skills +1";
    const char* allMerged = "While in the Vigilant state, all Spirit Magi are considered Merged Spirit Magi";
    const char* reunion = "While in the Vigilant state, for every Spirit Magus there is, +5% additional damage (multiplies) for Merged Spirit Magi. "
                          "+6% to the amount of Max Life they consume per second when not Reconjuring";
    const double both = magus("Summon Rock Magus", {merge, gain, two, allMerged}, {{"breeze stacks", 10}}, noUltimate).dps;
    CHECK(magus("Summon Rock Magus", {merge, gain, two, allMerged, reunion}, {{"breeze stacks", 10}}, noUltimate).dps == Approx(both * 1.05 * 1.05));
    // Without it only one of the two is Merged: the other deals a plain Magus' damage.
    CHECK(magus("Summon Rock Magus", {merge, gain, two}, {{"breeze stacks", 10}}, noUltimate).dps == Approx(both * (2.6 + 1.0) / 2.0 / 2.6));
    // Its +6% Life a second adds to the 20%: 100 / (26 - 4) = 4.55 s with skills, 2.94 Reconjuring.
    CHECK(said(magus("Summon Rock Magus", {merge, drain, gain, loss, allMerged, reunion}, {}, noUltimate), "Reconjuring 39% of the time"));

    // The Ultimate unlocks for a Merged Magus, and you choose whether to use it (and the Empower Skill).
    CHECK(said(magus("Summon Rock Magus", trait, {{"breeze stacks", 0}}), "Towering Mountains whenever ready"));
    CHECK_FALSE(said(magus("Summon Rock Magus", trait, {{"breeze stacks", 0}}, noUltimate), "Towering Mountains"));
    CHECK_FALSE(said(magus("Summon Rock Magus", trait, {{"breeze stacks", 0}}, {"merged magus uses empower", "merged magus uses ultimate"}), "Gold Rush"));
    // Whirlwind Tango: no cooldown, so only the Ultimate is used, with its -60%.
    const char* tango = "The Ultimate of Merged Spirit Magi has no cooldown";
    const SkillDpsResult tangoOnly = magus("Summon Rock Magus", {merge, gain, tango, "-60% additional Spirit Magus Skill Damage"}, {{"breeze stacks", 0}});
    CHECK(said(tangoOnly, "Whirlwind Tango: only the Ultimate"));
    // Its Empower Skill still comes on its cooldown (owner's clip, 2026-11-07: Gold Rush on and off under Tango).
    CHECK(said(tangoOnly, "Gold Rush buff (Damage) up"));
    CHECK_FALSE(said(tangoOnly, "Gold Rush buff (Damage) up 0%"));
    // Towering Mountains takes 4 frames more a use than its card time / speed (owner's clips, 2026-11-07): 1 / 0.67 s is 45 frames,
    // so 49 under Tango, 30 / 49 a second (no Gold Rush).
    CHECK(said(magus("Summon Rock Magus", {merge, gain, tango}, {{"breeze stacks", 0}}, {"merged magus uses empower"}),
               "Towering Mountains: 0.612 a second"));
    // Source: "Spirit Magi +30% additional Empower Skill Effect" scales Gold Rush's Euphoria (owner, 2026-11-07).
    CHECK(said(magus("Summon Rock Magus", {merge, gain, tango, "Spirit Magi +30% additional Empower Skill Effect"}, {{"breeze stacks", 0}}),
               "Empower Skill Effect x1.30"));
    // Towering Mountains: 0.2% additional damage for every +1% Attack Speed, all of it (owner: talents' Minion lines count).
    CHECK(said(magus("Summon Rock Magus", {merge, gain, tango, "+50% Minion Attack and Cast Speed"}, {{"breeze stacks", 0}}),
               "Towering Mountains: +10.0% additional damage for its +50% Attack Speed"));
    const ParseResult sixty = parseModLine("-60% additional Spirit Magus Skill Damage", "test");
    REQUIRE(sixty.ok);
    CHECK((sixty.mods.at(0).requiredTags & bit(SkillTag::SpiritMagus)) != 0);
    // Its Life cost and Breeze: each Ultimate takes 6% and gives 4 stacks, so it Reconjures sooner.
    CHECK(said(magus("Summon Rock Magus", {merge, drain, gain, loss, tango,
                                          "Every time a Merged Spirit Magus casts its Ultimate, it consumes 6% of Max Life and gains 4 stack(s) of Breeze"}),
               "Reconjuring"));
    // Soft Storm: an Ultimate for every 2 Enhanced Skill uses, -45% additional Ultimate Damage; the Magus does not use it itself.
    const SkillDpsResult storm = magus("Summon Rock Magus", {merge, gain, "+100% chance for Spirit Magi to use an Enhanced Skill",
                                                             "[Soft Storm] While in Vigilant, for every 2 use(s) of Enhanced Skills by Spirit Magi, triggers the Ultimate",
                                                             "Spirit Magi cannot use the Ultimate. -45% additional Ultimate Damage"},
                                       {{"breeze stacks", 0}}, noUltimate);
    CHECK(said(storm, "Soft Storm: every 2 Enhanced uses"));
    CHECK(storm.magusUltimatePerSecond == Approx(storm.magusEnhancedPerSecond / 2.0));

    // Merging Stream: the Fire Origin's +115 Crit Rating goes to the Magi, not to you.
    const char* stream = "Iris is not affected by Origin of Spirit Magus Effects, and all basic Origin of Spirit Magus Effects will be applied to all Spirit Magi";
    CHECK(magus("Summon Fire Magus", {merge, gain, stream}, {{"breeze stacks", 0}}, noUltimate).dps >
          magus("Summon Fire Magus", {merge, gain}, {{"breeze stacks", 0}}, noUltimate).dps);

    // Life regeneration (owner, 2026-11-07): your auras reach the Magi; your own regeneration only through Nurturing Breeze; Life
    // Regeneration Speed scales the Magi's 4% too. 8% from Precise: Rejuvenation's line on an aura: (4 + 8) = 12% against 20%.
    const double magusLife = magus("Summon Rock Magus", trait, {}, noUltimate).dps;
    CHECK(said(magus("Summon Rock Magus", {merge, drain, gain, loss, "Regenerates 8% Life per second"}, {}, noUltimate), "Reconjuring 32% of the time"));
    const char* nurturing = "100% of the bonus and additional bonus to Life Regeneration Speed and Life Regeneration Per Second is also applied to Merged Spirit Magi";
    // With Nurturing Breeze at 100%: 4 + 8 = 12% a second, drain 8%: 12.5 s, then Reconjuring at 30% + 12%: 2.38 s.
    CHECK(said(magus("Summon Rock Magus", {merge, drain, gain, loss, nurturing, "Regenerates 8% Life per second"}, {}, noUltimate),
               "Reconjuring 16% of the time"));
    // +100% Life Regeneration Speed through it doubles the 4%: 8% against 20%, 12 s off 20/8; Reconjuring 30 + 8.
    CHECK(said(magus("Summon Rock Magus", {merge, drain, gain, loss, nurturing, "+100% Life Regeneration Speed"}, {}, noUltimate),
               "heals 38% of Max Life a second, drains 12%"));
    // A Minion line needs no Nurturing Breeze.
    CHECK(said(magus("Summon Rock Magus", {merge, drain, gain, loss, "+100% Minion Life Regeneration Speed"}, {}, noUltimate),
               "heals 38% of Max Life a second, drains 12%"));
    CHECK(magus("Summon Rock Magus", {merge, drain, gain, loss, "+100% Minion Life Regeneration Speed"}, {}, noUltimate).dps > magusLife);
    // Precise: Rejuvenation as your aura reaches the Magus without Nurturing Breeze: 4 + 8 = 12% against 20%.
    {
        GameData withAura = data;
        withAura.skills["Precise: Rejuvenation"] = *gameData().skill("Precise: Rejuvenation");
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Summon Rock Magus";
        build["skills"]["active"][0] = {{"name", "Summon Rock Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        build["skills"]["passive"] = {{{"name", "Precise: Rejuvenation"}, {"level", 20}, {"supports", nlohmann::json::array()}}};
        build["config"]["flags_off"] = {"merged magus uses ultimate"};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {merge, drain, gain, loss}}});
        CHECK(said(calculateMainSkillDps(loadBuild(withAura, build)), "drains 8%"));
    }
    for (const char* l : {"Regenerates (2–3)% Life per second", "+227 Life Regeneration per second", "+20% Life Regeneration Speed",
                          "+15% additional Life Regeneration Speed", "-10% Life Regeneration Speed", "+(13–17)% Minion Life Regeneration Speed"}) {
        const ParseResult pr = parseModLine(l, "test");
        CHECK(pr.ok);
        CHECK_FALSE(pr.inert);
    }

    // Savage Growth (owner, 2026-11-07): each Magus counts its own uses; after 8, +150 Growth falling to +60 over 5 s, then 8 more.
    {
        const char* buff = "Gains a buff when Minions summoned by the supported skill cast skills 8 time(s). Lasts 5 s. You will not receive another buff while the buff is active";
        const char* growth = "While a buff is active, Spirit Magi +150 initial Growth. The buff will reduce to +60 in 5s";
        const SkillDpsResult savage = magus("Summon Rock Magus", {buff, growth}, {}, {"in vigilant"});
        CHECK(said(savage, "Savage Growth: its buff up"));
        // Its Growth reaches Stage 2 (+30% Enhanced chance) part of the time: more DPS than without it, less than always at Stage 2.
        CHECK(savage.dps > plain);
        CHECK(savage.dps < magus("Summon Rock Magus", {"+150 initial Growth for Spirit Magi"}, {}, {"in vigilant"}).dps);
        const ParseResult parsed = parseModLine(buff, "test");
        REQUIRE(parsed.ok);
        CHECK(parsed.mods.at(0).stat == "SavageGrowthUses");
    }

    // The Magus you are Merged with: your choice ("merged"), else the first in Skill Slot order. The others are plain Magi.
    auto pair = [&](const char* merged) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Summon Rock Magus";
        build["skills"]["active"][0] = {{"name", "Summon Fire Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        build["skills"]["active"].push_back({{"name", "Summon Rock Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}});
        if (merged) build["skills"]["merged"] = merged;
        build["config"]["vars"]["breeze stacks"] = 10;
        build["config"]["flags_off"] = {"merged magus uses ultimate"};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {merge, gain}}};
        build["items"].push_back(ring);
        return loadBuild(data, build);
    };
    CHECK(pair(nullptr).magi.merged == "Summon Fire Magus");
    CHECK_FALSE(pair(nullptr).magi.vigilant);
    CHECK(calculateMainSkillDps(pair(nullptr)).dps == Approx(plain));
    CHECK(pair("Summon Rock Magus").magi.vigilant);
    CHECK(calculateMainSkillDps(pair("Summon Rock Magus")).dps == Approx(plain * 2.6));
}

TEST_CASE("Spirit Magus Ultimate and Enhanced Skill damage lines (2026-11-07)") {
    for (const auto& [line, type, tag] : {std::tuple{"+81% Spirit Magus Ultimate Damage and Ailment Damage dealt by Ultimate.", ModType::Increased, SkillTag::Ultimate},
                                          {"+(10–13)% additional Spirit Magus Ultimate Damage and Ailment Damage dealt by Ultimate", ModType::Additional, SkillTag::Ultimate},
                                          {"+12% additional Spirit Magus Enhanced Skill Damage and Ailment Damage dealt by Enhanced Skills", ModType::Additional,
                                           SkillTag::EnhancedSkill}}) {
        const ParseResult p = parseModLine(line, "test");
        REQUIRE(p.ok);
        REQUIRE_FALSE(p.inert);
        CHECK(p.mods.at(0).type == type);
        CHECK((p.mods.at(0).requiredTags & bit(tag)) != 0);
        CHECK((p.mods.at(0).requiredTags & bit(SkillTag::Minion)) != 0);
    }
}

TEST_CASE("Attack and Spell lines reach either kind of skill (2026-11-07)") {
    const ParseResult both = parseModLine("+115 Attack and Spell Critical Strike Rating", "test");
    REQUIRE(both.ok);
    CHECK(both.mods.at(0).requiredTags == 0);
    CHECK(both.mods.at(0).anyTags == (bit(SkillTag::Attack) | bit(SkillTag::Spell)));
    CHECK(skillWith("Test Spark", {"+500 Attack and Spell Critical Strike Rating"}).critChance ==
          Approx(skillWith("Test Spark", {"+500 Spell Critical Strike Rating"}).critChance));
}


TEST_CASE("Spirit Magi in the map share one cap (owner, 2026-11-07)") {
    GameData data = attackData();
    data.minions = gameData().minions;
    for (const char* n : {"Summon Rock Magus", "Shattered Stone", "Rock Blast", "Gold Rush", "Summon Erosion Magus", "Scattered Mud",
                          "Bleak Grass", "Withering Payback"})
        data.skills[n] = *gameData().skill(n);
    // Rock in an Active slot, Erosion in a Passive one; both can summon 2.
    auto load = [&](std::vector<const char*> lines, int rockOut = -1, int erosionOut = -1) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Summon Rock Magus";
        build["skills"]["active"][0] = {{"name", "Summon Rock Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        build["skills"]["passive"] = {{{"name", "Summon Erosion Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}}};
        if (rockOut >= 0) build["skills"]["active"][0]["magi_out"] = rockOut;
        if (erosionOut >= 0) build["skills"]["passive"][0]["magi_out"] = erosionOut;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"Max Summonable Spirit Magi of Spirit Magus Skills +1"}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return loadBuild(data, build);
    };
    using Out = std::vector<std::pair<std::string, int>>;
    // 2 in the map: the first skill in slot order takes both.
    const BuildState two = load({});
    CHECK(two.magi.cap == 2);
    CHECK(two.magi.inMap == Out{{"Summon Rock Magus", 2}, {"Summon Erosion Magus", 0}});
    CHECK(two.main.minions.troops == 2);
    CHECK(two.config.var("spirit magi") == Approx(2.0));
    // The Alchemist legendary's +1: the third goes to Erosion.
    const BuildState three = load({"+1 to Max Spirit Magi In Map", "-40% additional Spirit Magus Skill Damage"});
    CHECK(three.magi.cap == 3);
    CHECK(three.magi.inMap == Out{{"Summon Rock Magus", 2}, {"Summon Erosion Magus", 1}});
    CHECK(three.config.var("spirit magi") == Approx(3.0));
    // Your choice: 1 Rock leaves room for an Erosion; more than a skill can summon or than fits stays within both.
    CHECK(load({}, 1).magi.inMap == Out{{"Summon Rock Magus", 1}, {"Summon Erosion Magus", 1}});
    CHECK(load({}, 0, 3).magi.inMap == Out{{"Summon Rock Magus", 0}, {"Summon Erosion Magus", 2}});
    CHECK(calculateMainSkillDps(load({}, 1)).dps == Approx(calculateMainSkillDps(two).dps / 2.0));
    CHECK(calculateMainSkillDps(load({}, 0)).dps == Approx(0.0));
}

TEST_CASE("A Spirit Magus in an Active slot is a Passive skill; your auras reach the Magi (owner, 2026-11-07)") {
    GameData data = attackData();
    data.minions = gameData().minions;
    for (const char* n : {"Summon Rock Magus", "Shattered Stone", "Rock Blast", "Gold Rush", "Towering Mountains", "Weapon Amplification"})
        data.skills[n] = *gameData().skill(n);
    auto load = [&](std::vector<const char*> lines, bool aura = false) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Summon Rock Magus";
        build["skills"]["active"][0] = {{"name", "Summon Rock Magus"}, {"level", 13}, {"supports", nlohmann::json::array()}};
        build["skills"]["passive"] = nlohmann::json::array();
        if (aura) build["skills"]["passive"].push_back({{"name", "Weapon Amplification"}, {"level", 20}, {"supports", nlohmann::json::array()}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return loadBuild(data, build);
    };
    // The game's tooltip: Lv. 13+5 with Lady's Tears' "+1 Passive Skill Level" among the five.
    CHECK(load({"+1 Passive Skill Level"}).main.level == load({}).main.level + 1);
    CHECK(load({"+1 Active Skill Level"}).main.level == load({}).main.level);
    // Weapon Amplification's "you and allies": +35% additional Physical Damage (Lv. 20) on the Rock Magus' Physical hits.
    CHECK(calculateMainSkillDps(load({}, true)).dps == Approx(calculateMainSkillDps(load({})).dps * 1.35));
}




TEST_CASE("Synthetic Troop and Spirit Magus sheets: each minion skill's rows and sources (owner, 2026-11-07)") {
    const GameData& data = gameData();
    auto build = [](const char* main, std::initializer_list<const char*> lines, nlohmann::json vars = nlohmann::json::object()) {
        nlohmann::json b = {{"name", "minion sheet"},
                            {"skills", {{"main", main}, {"active", {{{"name", main}, {"level", 20}, {"supports", nlohmann::json::array()}}}}}},
                            {"items", nlohmann::json::array()},
                            {"config", {{"vars", vars}}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        return b;
    };
    auto row = [](const SkillDpsResult& r, const std::string& group, const std::string& name) -> const SheetStat* {
        for (const SheetStat& s : r.sheet)
            if (s.group == group && s.name == name) return &s;
        return nullptr;
    };
    auto fromRing = [](const SheetStat* s) {
        return s && std::ranges::any_of(s->sources, [](const SheetSource& x) { return x.source.find("Test Ring") != std::string::npos; });
    };

    // Machine Guard: 4 troops using Overpower, the minion table's 500 rating (5%) and x1.5 crit damage.
    const SkillDpsResult guard = calculateMainSkillDps(loadBuild(data, build("Summon Machine Guard",
        {"+20% Minion Damage", "+50% Minion Critical Strike Damage", "+100% damage"})));
    REQUIRE(!guard.sheet.empty());
    CHECK(row(guard, "Overall", "Synthetic Troop DPS"));
    REQUIRE(row(guard, "Overall", "Synthetic Troops"));
    CHECK(row(guard, "Overall", "Synthetic Troops")->value == "4");
    const SheetStat* bonus = row(guard, "Overpower", "Damage Bonus");
    REQUIRE(bonus);
    CHECK(bonus->value == "20%");   // your own "+100% damage" names no Minions: it does not reach them
    CHECK(fromRing(bonus));
    CHECK(bonus->sources.size() == 1);
    const SheetStat* uses = row(guard, "Overpower", "Uses per second");
    REQUIRE(uses);
    CHECK(uses->value == "1.43 /s");
    const auto crit = std::ranges::find_if(guard.sheet, [](const SheetStat& s) { return s.group == "Overpower" && s.name.ends_with("Critical Strike Chance"); });
    REQUIRE(crit != guard.sheet.end());
    CHECK(crit->value == "5.00%");
    const auto critDamage = std::ranges::find_if(guard.sheet, [](const SheetStat& s) { return s.group == "Overpower" && s.name.ends_with("Critical Strike Damage"); });
    REQUIRE(critDamage != guard.sheet.end());
    CHECK(critDamage->value == "200%");
    CHECK(fromRing(&*critDamage));
    // Rows the build has nothing for are left out.
    CHECK_FALSE(row(guard, "Overpower", "Fire Penetration"));

    // A Spirit Magus: Stage 2 from Growth 200, its 30% Enhanced Skill Chance.
    const SkillDpsResult rock = calculateMainSkillDps(loadBuild(data, build("Summon Rock Magus", {}, {{"spirit magus growth", 200.0}})));
    CHECK(row(rock, "Overall", "Spirit Magus DPS"));
    REQUIRE(row(rock, "Overall", "Stage"));
    CHECK(row(rock, "Overall", "Stage")->value == "2");
    REQUIRE(row(rock, "Overall", "Enhanced Skill Chance"));
    CHECK(row(rock, "Overall", "Enhanced Skill Chance")->value == "30%");
    CHECK(row(rock, "Shattered Stone", "Uses per second"));
    CHECK(row(rock, "Shattered Stone", "Average hit"));
}
