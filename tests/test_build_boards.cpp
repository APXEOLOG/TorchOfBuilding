// Build tests: talents, slates, prisms, Activation Mediums, hero traits and memories.
#include "build_fixtures.h"

using namespace tob;
using namespace buildtest;
using Catch::Approx;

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

    // Defaults: the best tier with the Cooldown bonus at the top of its range. tlidb's T0 lists no trigger line: it
    // comes from the trigger's best tier (T1), after the tier's own lines.
    lines.clear();
    for (const LineReport& l : loadBuild(gameData(), youga()).lines)
        if (l.source == "Support: Activation Medium: Preparation (Biting Cold)") lines.push_back(l.line);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "The supported skill +25% additional Cooldown Recovery Speed");
    CHECK(lines[1].starts_with("Prepares the supported skill every "));

    // Rhythm saved with no tier (Legolas_V2's Thunder Spike): T0 has no "every N s" line, so the skill lost its trigger
    // and was counted as attacked by hand at its Attack Speed.
    const nlohmann::json& rhythm = gameData().skills["Activation Medium: Rhythm"];
    const std::vector<std::string> rolled = activationMediumLines(rhythm, {{"name", "Activation Medium: Rhythm"}});
    CHECK(std::ranges::count_if(rolled, [](const std::string& l) {
              return l.starts_with("Triggers the supported skill on the closest enemy within 20m every ");
          }) == 1);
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

TEST_CASE("Blends and core talents: Very Lucky, Transition, Impermanence, two-handed base damage, Play Safe") {
    // Thrice Lucky (tlidb hover: "Roll damage three times and take the most favorable result"): 0-300 averages 225.
    const double spark = skillWith("Test Spark", {}).averageHit;
    CHECK(skillWith("Test Spark", {"[Thrice Lucky] Very Lucky Damage"}).averageHit == Approx(spark * 225.0 / 150.0));
    CHECK(skillWith("Test Spark", {"Very Lucky Damage", "Lucky Damage"}).averageHit == Approx(spark * 225.0 / 150.0));
    // Very Lucky with Unlucky is Lucky (game manual; owner, 2026-12-04): 0-300 averages 200.
    CHECK(skillWith("Test Spark", {"Very Lucky Damage", "Unlucky Damage"}).averageHit == Approx(spark * 200.0 / 150.0));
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
    // Physical converted to Lightning keeps the Min / Max Physical lines (owner's dummy clips, 2026-11-22: on a flat
    // 178-178 weapon the hits repeated within 1-2% without Impermanence and spread from 0.6x to past 1.6x with it,
    // beyond the generic -32% / +32% lines alone).
    const char* convert = "Converts 100% of Physical Damage to Lightning Damage";
    CHECK(skillWith("Test Strike", {imp, convert}).hitDps == Approx(skillWith("Test Strike", {convert}).hitDps * 0.95));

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

TEST_CASE("Prophecy of Revelation swaps the 4th page's Legendary Medium talents for their alternates") {
    // Owner, 2026-11-10: on the 4th talent page (as the Talents tab orders them) each Legendary Medium node with an
    // alternate version (tlidb's tree hovers, talent_boards.json "prophecy_mods") takes it; the rest is as usual, and
    // without the trait, or on other pages, the normal talents count.
    const GameData& data = gameData();
    auto lines = [&](std::size_t page, bool revelation) {
        nlohmann::json build = youga();
        build["talents"][page] = {{"board", "Elementalist"}, {"core", nlohmann::json::array()},
                                  {"nodes", {{6, 2, 1}, {6, 3, 1}, {4, 1, 1}}}};
        if (revelation) build["traits"] = {{"tree", "Wisdom_of_The_Gods"}, {"nodes", {{{"name", "Prophecy of Revelation"}, {"level", 5}}}}};
        std::vector<std::string> out;
        for (const LineReport& l : loadBuild(data, build).lines)
            if (l.source == "Talents: Elementalist") out.push_back(l.line);
        return out;
    };
    auto has = [](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };
    const std::string fire = "If you have dealt Fire Damage recently, 0.6% additional Lightning and Cold Damage for each stack of "
                             "Max Focus Blessing. Stacks up to 18 time(s)";
    const auto swapped = lines(3, true);
    CHECK(has(swapped, "+1 Fire Skill Level"));
    CHECK(has(swapped, fire));
    CHECK(has(swapped, "+1 Lightning Skill Level"));
    CHECK(has(swapped, "+60% damage while standing still"));   // a Medium talent: as usual
    CHECK_FALSE(has(lines(3, false), fire));
    CHECK_FALSE(has(lines(2, true), fire));
    // The trait's own line is the swap, recognised; the alternates are no longer slate lines.
    const LineReport* trait = nullptr;
    nlohmann::json build = youga();
    build["traits"] = {{"tree", "Wisdom_of_The_Gods"}, {"nodes", {{{"name", "Prophecy of Revelation"}, {"level", 1}}}}};
    const BuildState state = loadBuild(data, build);
    for (const LineReport& l : state.lines)
        if (l.line.starts_with("Replaces some Talents on the No. 4")) trait = &l;
    REQUIRE(trait != nullptr);
    CHECK(trait->ok);
}
