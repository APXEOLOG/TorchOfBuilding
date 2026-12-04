// Build tests: the damage sum (crit and luck, conversions, damage caps, skill and support levels, which skills a line reaches).
#include "build_fixtures.h"

using namespace tob;
using namespace buildtest;
using Catch::Approx;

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

TEST_CASE("Lucky damage and min/max damage change the average roll") {
    const double plain = skillWith("Test Spark", {}).averageHit;   // 0-300 rolls 150 on average
    CHECK(skillWith("Test Spark", {"Lucky Damage"}).averageHit == Approx(plain * 200.0 / 150.0));
    CHECK(skillWith("Test Spark", {"+50% additional Max Damage"}).averageHit == Approx(plain * 225.0 / 150.0));
    CHECK(skillWith("Test Spark", {"Lucky Damage", "+50% additional Max Damage"}).averageHit == Approx(plain * 2.0));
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

TEST_CASE("Ralph's Journey: its per-Dexterity Lightning multiplier reaches converted Physical (owner, 2026-11-23)") {
    // Legolas_V2: Assassin converts all Physical to Lightning, so "+8% additional Lightning Damage per 10 Dexterity"
    // multiplies the whole hit; the boots' drawback takes away the main stat's whole damage bonus (owner: both right).
    const char* convert = "Converts 100% of Physical Damage to Lightning Damage";
    const char* noMain = "The base main stat no longer additionally increases damage. -99% additional Strength and Intelligence";
    const double base = withLines({convert, noMain, "+100 Dexterity"}).hitDps;
    CHECK(withLines({convert, noMain, "+100 Dexterity", "+8% additional Lightning Damage per 10 Dexterity"}).hitDps ==
          Approx(withLines({convert, noMain, "+100 Dexterity", "+80% additional Lightning Damage"}).hitDps));
    CHECK(withLines({convert, noMain, "+100 Dexterity", "+80% additional Lightning Damage"}).hitDps == Approx(base * 1.8));
    // Its steps count their fractions (the game's sheet: 25.988 steps, owner, 2026-11-24): 105 Dexterity is 10.5 of them.
    CHECK(withLines({convert, noMain, "+105 Dexterity", "+8% additional Lightning Damage per 10 Dexterity"}).hitDps ==
          Approx(withLines({convert, noMain, "+105 Dexterity", "+84% additional Lightning Damage"}).hitDps));
}

TEST_CASE("Magnus' Scar: its Fire Damage per 10 Strength counts fractions (owner, 2026-11-24)") {
    const char* convert = "Converts 100% of Physical Damage to Fire Damage";
    const double base = withLines({convert, "+105 Strength"}).hitDps;
    CHECK(withLines({convert, "+105 Strength", "+8% additional Fire Damage for every 10 Strength"}).hitDps == Approx(base * 1.84));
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
    // The window cap needs no "damage cap" with it (owner, 2026-11-23).
    CHECK(capped({"+100000% additional damage", "+100000% additional damage", "+100000% additional damage", "+100000% additional damage", "+100000% additional damage"}, {{"damage cap per window", true}}).dps ==
          Approx(big.dps));
    // The flat cap alone keeps 15T.
    CHECK(capped({"+100000% additional damage", "+100000% additional damage", "+100000% additional damage", "+100000% additional damage", "+100000% additional damage"}, {{"damage cap", true}}).dps ==
          Approx(constants::kDamageCapPerSecond));
    // Far under the cap nothing changes.
    const SkillDpsResult small = capped({}, on);
    CHECK(small.dps == Approx(small.uncappedDps));
    CHECK(small.cappedWindows == 0.0);
}

TEST_CASE("Damage cap per window: a Combo skill's stages at their own sizes (owner, 2026-11-23)") {
    // Test Combo: Starters of 2.0 per100 each, a Finisher of 4.8, one attack every 0.56 s, so a window holds one attack
    // at most. Scaled so an attack averages 2.3T: the Finisher (3.8T) goes over 3T, the Starters (1.6T) stay under.
    // Even-sized attacks of 2.3T would keep nearly everything.
    auto combo = [](double factor, bool cap) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Combo";
        build["skills"]["active"][0]["name"] = "Test Combo";
        const std::string line = std::format("+{:.0f}% additional damage",(factor - 1.0) * 100.0);
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {line}}});
        BuildState b = loadBuild(attackData(), build);
        b.config.flags["damage cap per window"] = cap;
        return calculateMainSkillDps(b);
    };
    const SkillDpsResult plain = combo(1.0, false);
    REQUIRE(plain.combo.stages.size() == 3);
    const double perAttack = plain.dps / plain.castsPerSecond;
    const double factor = 2.3e12 / perAttack;
    const SkillDpsResult capped = combo(factor, true);
    const SkillDpsResult uncapped = combo(factor, false);
    REQUIRE(capped.combo.stages[2].damage > constants::kDamageCapPerWindow);
    REQUIRE(capped.combo.stages[0].damage < constants::kDamageCapPerWindow);
    // Each attack keeps its non-crit and crit hit up to 3T (no Double Damage here).
    const double c = capped.critChance, ratio = capped.critHitRatio;
    auto kept = [&](double average) {
        const double plainHit = average / ((1.0 - c) + c * ratio);
        return (1.0 - c) * std::min(plainHit, constants::kDamageCapPerWindow) +
               c * std::min(plainHit * ratio, constants::kDamageCapPerWindow);
    };
    double total = 0.0, keptTotal = 0.0;
    for (const auto& st : capped.combo.stages) {
        total += st.damage;
        keptTotal += kept(st.damage);
    }
    CHECK(capped.dps == Approx(uncapped.dps * keptTotal / total).epsilon(0.02));
    CHECK(capped.dps < 0.95 * uncapped.dps);
    // Far under the cap the combo keeps everything.
    const SkillDpsResult small = combo(1.0, true);
    CHECK(small.dps == Approx(small.uncappedDps));
}

TEST_CASE("Attack and cast speed stop at 30 per second") {
    CHECK(skillWith("Test Bolt", {"+4000% Cast Speed"}).castsPerSecond == Approx(constants::kMaxActionsPerSecond));
    CHECK(skillWith("Test Strike", {"+4000% Attack Speed"}).castsPerSecond == Approx(constants::kMaxActionsPerSecond));
    CHECK(skillWith("Test Bolt", {}).castsPerSecond < constants::kMaxActionsPerSecond);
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
    CHECK(grantedValue(build({"You have a Lv. 25 Test Wrath"})) == Approx(25));
    CHECK(grantedValue(build({"You have a Lv. 30 Test Wrath", "+2 Skill Level", "+2 Aura Skill Level", "+2 Passive Skill Level"})) ==
          Approx(30));
    // The same aura slotted and granted counts once, the stronger copy (owner, 2026-11-22): the higher level, the
    // slotted one on a tie. Its line is in once; the other copy is listed as inactive.
    auto copies = [](const BuildState& b) {
        int n = 0;
        for (const Mod& m : b.mods.mods())
            if ((m.source == "Aura: Test Wrath" || m.source.starts_with("Granted: ")) && m.stat == "Damage") ++n;
        return n;
    };
    const BuildState weaker = build({"You have a Lv. 15 Test Wrath"});
    CHECK(copies(weaker) == 1);
    CHECK(auraValue(weaker) == Approx(20));
    CHECK(weaker.config.var("auras").value_or(0) == Approx(1));
    const BuildState stronger = build({"You have a Lv. 25 Test Wrath"});
    CHECK(copies(stronger) == 1);
    CHECK(auraValue(stronger) == Approx(-1));
    const BuildState tie = build({"You have a Lv. 20 Test Wrath"});
    CHECK(copies(tie) == 1);
    CHECK(auraValue(tie) == Approx(20));
    CHECK(copies(build({"You have a Lv. 15 Test Wrath", "You have a Lv. 25 Test Wrath"})) == 1);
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
    // A negative attribute does not reduce damage (owner, 2026-11-22); each main stat counts from 0.
    CHECK(run({"-30 Strength"}) == Approx(plain));
    CHECK(run({"-30 Strength", "+100 Intelligence"}) == Approx(plain * 1.5));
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

TEST_CASE("Attack and Spell lines reach either kind of skill (2026-11-07)") {
    const ParseResult both = parseModLine("+115 Attack and Spell Critical Strike Rating", "test");
    REQUIRE(both.ok);
    CHECK(both.mods.at(0).requiredTags == 0);
    CHECK(both.mods.at(0).anyTags == (bit(SkillTag::Attack) | bit(SkillTag::Spell)));
    CHECK(skillWith("Test Spark", {"+500 Attack and Spell Critical Strike Rating"}).critChance ==
          Approx(skillWith("Test Spark", {"+500 Spell Critical Strike Rating"}).critChance));
}

TEST_CASE("Coverage Set 3 (owner, 2026-12-04): random Elemental, Erosion Penetration from Elemental, Weapons, main hand for Spells") {
    // "Adds 5% of Physical Damage as random Elemental Damage": a third each as Fire, Cold and Lightning.
    const ParseResult random = parseModLine("Adds 6% of Physical Damage as random Elemental Damage");
    REQUIRE(random.mods.size() == 3);
    for (const Mod& m : random.mods) CHECK(m.value == Approx(2.0));
    CHECK(withLines({"Adds 6% of Physical Damage as random Elemental Damage"}).hitDps ==
          Approx(withLines({"Adds 2% of Physical Damage as Fire Damage", "Adds 2% of Physical Damage as Cold Damage",
                            "Adds 2% of Physical Damage as Lightning Damage"}).hitDps));
    // "-20% additional damage for Weapons": weapon (attack) hits only.
    CHECK(withLines({"-20% additional damage for Weapons"}).hitDps == Approx(withLines({}).hitDps * 0.8));
    CHECK(skillWith("Test Bolt", {"-20% additional damage for Weapons"}).hitDps == Approx(skillWith("Test Bolt", {}).hitDps));
    // "21% of the Elemental Resistance Penetration of the supported skill is also applied to Erosion Resistance
    // Penetration": that share of the Elemental Penetration, as Erosion Penetration.
    const char* share = "50% of the Elemental Resistance Penetration of the supported skill is also applied to Erosion Resistance Penetration";
    CHECK(withLines({"Converts 100% of Physical Damage to Erosion Damage", "+20% Elemental Resistance Penetration", share}).hitDps ==
          Approx(withLines({"Converts 100% of Physical Damage to Erosion Damage", "+10% Erosion Resistance Penetration"}).hitDps));
    // The main-hand weapon for Spells: Test Axe deals (100 + 20) x 2 = 240 Physical, with 500 x 1.5 = 750 Crit Rating.
    CHECK(skillWith("Test Bolt", {"Adds 100% of the Main-Hand Weapon damage to Spells"}).hitDps ==
          Approx(skillWith("Test Bolt", {"Adds 240 - 240 Physical Damage to Spells"}).hitDps));
    CHECK(skillWith("Test Bolt", {"Adds 75% of Main-Hand Weapon's Critical Strike Rating to the Base Critical Strike Rating of Spell Skills"}).critChance ==
          Approx(skillWith("Test Bolt", {"+562.5 Critical Strike Rating"}).critChance));
    CHECK(withLines({"Adds 100% of the Main-Hand Weapon damage to Spells"}).hitDps == Approx(withLines({}).hitDps));
}

TEST_CASE("Coverage Set 4: support stacks, distance, damage types and cooldowns (owner, 2026-12-04)") {
    const SkillDpsResult plain = skillWith("Test Spark", {});
    // J2: in-Terra stacks at max; per-use stacks min(max, uses a second x seconds).
    CHECK(skillWith("Test Spark", {"+23% additional damage for the supported skill every 0.6 s while within the supported skill's Terra. Stacks up to 3 time(s)"})
              .averageHit == Approx(plain.averageHit * 1.69));
    const SkillDpsResult relentless =
        skillWith("Test Spark", {"For 2s, +3% additional damage for the supported skill every time it is used. Stacks up to 10 time(s)"});
    CHECK(relentless.averageHit == Approx(plain.averageHit * (1.0 + 0.03 * std::min(10.0, plain.castsPerSecond * 2.0))));
    // J3: the dummy is at the center.
    CHECK(skillWith("Test Spark", {"The supported skill deals up to +32% additional damage to enemies at the Center"}).averageHit ==
          Approx(plain.averageHit * 1.32));
    // J4: Test Spark deals Lightning only: Elemental Impact needs all three; the corresponding type takes its -3%.
    const char* impact = "+27% additional Elemental Damage for the supported skill if it has dealt all types of Elemental Damage recently";
    CHECK(skillWith("Test Spark", {impact}).averageHit == Approx(plain.averageHit));
    CHECK(skillWith("Test Spark", {impact}, {{"elemental damage types dealt", 3}}).averageHit == Approx(plain.averageHit * 1.27));
    CHECK(skillWith("Test Spark", {"-3% additional damage of the corresponding type for the supported skill for each type of Non-Physical Damage dealt recently"})
              .averageHit == Approx(plain.averageHit * 0.97));
    // J5: a cooldown caps the uses; "+2 s to the cooldown" of a skill with none is 2 s.
    CHECK(skillWith("Test Spark", {"The supported skill now has a 2 s cooldown"}).castsPerSecond ==
          Approx(std::min(plain.castsPerSecond, 0.5)));
    CHECK(skillWith("Test Spark", {"+2 s to the cooldown of the supported skill"}).castsPerSecond ==
          Approx(std::min(plain.castsPerSecond, 0.5)));
}

TEST_CASE("Coverage Set 4: debuffs, Max Affliction, stacks and caps read as ruled (owner, 2026-12-04)") {
    auto only = [](const char* line) {
        const ParseResult pr = parseModLine(line);
        REQUIRE(pr.ok);
        return pr.mods;
    };
    auto weaken = only("When the supported skill deals damage, inflict Weaken on the enemy and +15% additional Erosion Damage taken by the enemy");
    REQUIRE(weaken.size() == 2);
    CHECK(weaken[1].stat == "DamageTaken");
    CHECK(weaken[1].value == Approx(15.0));
    auto prison = only("Focus energy to create an ice prison Near yourself and the Pact Holder, which debuffs Frostbitten enemies inside "
                       "every second and makes them take +13% additional Cold Damage, up to 4 stacks, for 6s.");
    CHECK(prison.at(0).value == Approx(52.0));
    auto claw = only("Every 8s, if there are enemies within 10m of you, inflicts Claw Mark on enemies within 6m, causing them to take "
                     "+25% additional Physical Damage for 5s");
    CHECK(claw.at(0).value == Approx(25.0 * 5.0 / 8.0));
    auto quagmire = only("Terra skills deal +6% additional damage to an enemy for every Curse Effect on the enemy");
    CHECK(quagmire.at(0).per->var == "curses on enemy");
    CHECK(only("+30% additional Damage Over Time against enemies with Max Affliction for the supported skill").at(0).stat ==
          "MaxAfflictionDotDamage");
    CHECK(parseModLine("+20% additional Damage Over Time against enemies with Max Affliction. Lasts for 4 s. Only takes effect once on each enemy").inert);
    CHECK(only("+1% additional Erosion Damage on Hit. Stacks up to 12 time(s). Lasts 3 s").at(0).value == Approx(12.0));
    CHECK(only("Upon reaching Max Valkyrie's Hymn Stacks, +10% Elemental Resistance Penetration").at(0).stat == "Penetration");
    CHECK(only("Projectile Quantity Upper limit: 5").at(0).stat == "ProjectileQuantityCap");
    CHECK(only("The supported skill's Attack Speed is fixed at 3").at(0).stat == "AttackSpeedFixed");
}

TEST_CASE("Coverage Set 4 J7: repeats on crit and Double Damage chance (owner, 2026-12-04)") {
    // Violent Blast: one more cast for each cast that crits, at the first pass's crit chance.
    const char* rating = "+1000 Critical Strike Rating";
    const SkillDpsResult plain = skillWith("Test Spark", {rating});
    REQUIRE(plain.critChance > 0.0);
    const SkillDpsResult blast = skillWith("Test Spark", {rating, "When the supported skill lands a Critical Strike, triggers the supported skill on the target once"});
    CHECK(blast.castsPerSecond == Approx(plain.castsPerSecond * (1.0 + plain.critChance)));
    CHECK(parseModLine("The skill triggered by this effect won't trigger this effect again").inert);
    // Multishot: +1% chance to double the projectiles per +1% Double Damage chance; Threads of Arrows: the crit chance.
    auto projectileLines = [](const SkillDpsResult& r) {
        const auto it = r.breakdown.sections.find("Projectiles");
        return it == r.breakdown.sections.end() ? std::string() : it->second.empty() ? std::string() : it->second.front();
    };
    const SkillDpsResult multishot = skillWith("Test Arrows", {"+30% chance to deal Double Damage",
        "For every +1% Double Damage Chance the supported skill has, +1% chance to double Projectile Quantity"});
    CHECK(projectileLines(multishot).find("30.0% chance to double the projectiles") != std::string::npos);
    CHECK(parseModLine("When using the supported skill, there is a chance to double the Projectile Quantity. This chance is equal to the Critical Strike Chance of the supported skill")
              .mods.at(0).stat == "CritDoublesProjectiles");
}

TEST_CASE("Prism cores read line by line: Hare's Agility and Dark Advance (owner, 2026-12-04)") {
    // A prism's core_add holds Hare's Agility as two lines; the second carries the bonus at the 5 stacks.
    const ParseResult first = parseModLine("When exiting Stand Still, gains 1 stack of buff that lasts for 2s, up to 5 times");
    CHECK(first.ok);
    const ParseResult second = parseModLine("+14% additional damage dealt to enemies in proximity for each stack of buff. +8% Attack Speed");
    REQUIRE(second.ok);
    CHECK(second.mods.at(0).value == Approx(70.0));
    CHECK(second.mods.at(0).conditions.at(0).flag == "moving while attacking");
    // Dark Advance: Dark Gate's own Cooldown Recovery Speed.
    const ParseResult gate = parseModLine("+50% additional Cooldown Recovery Speed to Dark Gate");
    REQUIRE(gate.ok);
    CHECK(gate.mods.at(0).skillScope == "Dark Gate");
}

TEST_CASE("Sweeping Fury: a ring cast a cast at -60% additional damage (owner, 2026-12-04)") {
    const char* fury = "On hit, Main Ranged Horizontal Projectile Skills have a 100% chance to cast an additional Main Skill, whose "
                       "projectiles fire in a ring and deal -60% additional damage. Interval: 0.03s. Does not affect Sentry Skills, "
                       "Vertical Skills, and Channeled Skills.";
    // No Shotgun Effect: one ring projectile on the dummy, 0.4 of a hit more a cast.
    const SkillDpsResult plain = skillWith("Test Ranged Arrow", {});
    const SkillDpsResult ring = skillWith("Test Ranged Arrow", {fury});
    CHECK(ring.hitsPerCast == Approx(plain.hitsPerCast + 0.4));
    CHECK(ring.dps == Approx(plain.dps * (plain.hitsPerCast + 0.4) / plain.hitsPerCast));
    // A skill that is not Ranged takes none of it.
    CHECK(skillWith("Test Arrow", {fury}).dps == Approx(skillWith("Test Arrow", {}).dps));
    // With a Shotgun Effect, Config sets the ring projectiles on the dummy: the first full, later ones at the falloff.
    const SkillDpsResult three = skillWith("Test Ranged Arrow", {fury, "The supported skill has Shotgun Effect. The Shotgun Effect falloff coefficient is 70%"},
                                           {{"sweeping fury projectiles hitting dummy", 3}});
    const SkillDpsResult shotgunOnly = skillWith("Test Ranged Arrow", {"The supported skill has Shotgun Effect. The Shotgun Effect falloff coefficient is 70%"});
    CHECK(three.hitsPerCast == Approx(shotgunOnly.hitsPerCast + 0.4 * (1.0 + 2.0 * 0.3)));
    CHECK(parseModLine("Gains 1 Lv. 1 random curse for 5 s after casting a Curse Skill").inert);
}

TEST_CASE("Miraculous Touch: Miraculous Gain on each Elixir cast (owner, 2026-12-04)") {
    // 1 Elixir cast a second (4 recently): a quarter of the Gains cast the main skill 10 times, +2.5 casts a second; the
    // max Blessings are up 1 - 0.75^6 of the time.
    const char* touch = "Triggers Miraculous Gain when casting an Elixir Skill";
    const SkillDpsResult plain = skillWith("Test Spark", {}, {{"elixir skills cast recently", 4}});
    const SkillDpsResult gain = skillWith("Test Spark", {touch}, {{"elixir skills cast recently", 4}});
    // (The fixtures' one Empower card, Test Aim, is also picked and slows casting, so the cast line is read instead.)
    const auto& speed = gain.breakdown.sections.at("Speed");
    CHECK(std::ranges::any_of(speed, [](const std::string& l) { return l.find("Miraculous Gain: 1 a second, a quarter of them 10 casts: +2.5") != std::string::npos; }));
    CHECK(gain.castsPerSecond > plain.castsPerSecond);
    const auto& lines = gain.breakdown.sections.at("Blessings");
    CHECK(std::ranges::any_of(lines, [](const std::string& l) { return l.find("max Blessings 82% of the time") != std::string::npos; }));
    // God of War's Blessing's 5 stacks, up as long: +50% Skill Area and Movement Speed, +2.5 Projectile Quantity (2 whole).
    CHECK(std::ranges::any_of(lines, [](const std::string& l) { return l.find("5 stacks of God of War's Blessing 82% of the time") != std::string::npos; }));
    const SkillDpsResult volley = skillWith("Test Volley", {touch}, {{"elixir skills cast recently", 4}});
    CHECK(volley.projectiles == Approx(1.0 + 2.0 * (1.0 - std::pow(0.75, 6.0))));
    // Vorax Limb: Neck holds 2 stacks: +20% Movement Speed and Skill Area, +1 Projectile Quantity.
    const ParseResult neck = parseModLine("Gains 2 stack(s) of God of War's Blessing");
    REQUIRE(neck.mods.size() == 3);
    CHECK(neck.mods[0].value == Approx(20.0));
    CHECK(neck.mods[2].stat == "ProjectileQuantity");
    CHECK(neck.mods[2].value == Approx(1.0));
    // No Elixir cast, no Gain.
    CHECK(skillWith("Test Spark", {touch}).castsPerSecond == Approx(skillWith("Test Spark", {}).castsPerSecond));
}
