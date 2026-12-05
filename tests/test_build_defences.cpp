// Build tests: defences, Sealed Mana and EHP.
#include "build_fixtures.h"

using namespace tob;
using namespace buildtest;
using Catch::Approx;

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

TEST_CASE("Life Regeneration: % of Max Life and flat, times Life Regeneration Speed, Tenacity stacks and a follower's buff") {
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"},
                              {"name", "Test Ring"},
                              {"lines",
                               {"Regenerates 1% Life per second", "+3% Life Regeneration Speed per stack of Tenacity Blessing owned",
                                "Regenerate 25 Life per second per stack of Tenacity Blessing owned",
                                "+15% Life Regeneration Speed for this unit and nearby allies for 3s when this skill is used"}}});
    build["config"]["vars"]["tenacity blessing"] = 4;
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    // 4 Tenacity stacks: +100 Life a second and +12%; the follower's +15% is up the whole time.
    CHECK(r.defences.lifeRegenPerSecond == Approx((0.01 * r.defences.maxLife + 100.0) * (1.0 + 0.12 + 0.15)));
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
    // Born in Fire: "+5 Max Life per 1 levels" counts the character's level (Config's, else the build's) on the sheet too.
    CHECK(run({"+5 Max Life per 1 levels"}, 54).maxLife == Approx(50 + 13 * 53 + 5 * 54));
    nlohmann::json leveled = attackBuild(false, false);
    leveled["character_level"] = 54;
    leveled["items"].push_back({{"slot", "Chest"}, {"name", "Test Chest"}, {"lines", {"+5 Max Life per 1 levels"}}});
    CHECK(calculateDefences(loadBuild(attackData(), leveled)).maxLife == Approx(50 + 13 * 53 + 5 * 54));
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
    data.skills["Test Shield"] = data.skills["Test Ward"];
    data.skills["Test Shield"]["name"] = "Test Shield";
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
    // A seal from gear (Law of Greed, 2026-11-11) adds to the skills' seals, as its own row; compensation does not lower it.
    CHECK(run(bare, {"Seals 10% Max Mana"}).sealedManaPercent == Approx(60));
    CHECK(run(bare, {"Seals 10% Max Mana", "+25% Sealed Mana Compensation"}).sealedManaPercent == Approx(50 / 1.25 + 10));
    CHECK(run(bare, {"Seals 10% Max Life"}).sealedLifePercent == Approx(10));
    CHECK(run(bare, {"Seals 10% Max Mana"}).seals.back().percent == Approx(10));
    // Two seals add up, to at most 100%.
    // (Two different skills: the same one twice is one, owner 2026-11-22.)
    nlohmann::json two = {{{"name", "Test Ward"}, {"supports", {{{"name", "Test Costly"}}}}}, {{"name", "Test Shield"}}};
    CHECK(run(two).sealedManaPercent == Approx(100));
    // More than the game allows. The support's own -20% is Test Ward's only.
    CHECK(run(two).manaSealNeeded == Approx(50 * 1.1 / 0.8 + 50));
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
    // The default Accuracy follows the enemy level (tli-dps-calc's monster table, 2026-12-02): 600 at 80, 130 at 1, 680
    // from 90 on; a set "enemy accuracy" wins.
    auto evadeAgainst = [](double accuracy, double evasion) {
        return 1.0 - accuracy * 1.15 / (accuracy + 0.5 * std::pow(evasion, 0.75));
    };
    const double evasionValue = (2 * 99 + 1000) * 1.5;
    CHECK(run({"+1000 gear Evasion", "+50% Evasion"}, {{"enemy level", 80}}).evadeChance == Approx(evadeAgainst(600, evasionValue)));
    CHECK(run({"+1000 gear Evasion", "+50% Evasion"}, {{"enemy level", 1}}).evadeChance == Approx(evadeAgainst(130, evasionValue)));
    CHECK(run({"+1000 gear Evasion", "+50% Evasion"}, {{"enemy level", 100}}).evadeChance == Approx(evadeAgainst(680, evasionValue)));
    CHECK(run({"+1000 gear Evasion", "+50% Evasion"}, {{"enemy level", 80}, {"enemy accuracy", 400}}).evadeChance ==
          Approx(evadeAgainst(400, evasionValue)));
    // Marksman's "+1% Evasion per 24 Dexterity" reads the Dexterity, and "+39% Defense" raises Armor, Evasion and Energy
    // Shield (owner, 2026-11-10; Killer_Sage_forking's sheet, 2026-11-11: both read nothing before).
    const double plain = run({"+1000 gear Evasion", "+2400 Dexterity"}).evasion;
    CHECK(run({"+1000 gear Evasion", "+2400 Dexterity", "+1% Evasion per 24 Dexterity"}).evasion == Approx(plain * 2.0).epsilon(0.01));
    const Defences defense = run({"+1000 Armor", "+1000 Evasion", "+1000 Max Energy Shield", "+39% Defense"});
    CHECK(defense.armor == Approx(1000 * 1.39));
    CHECK(defense.evasion == Approx((2 * 99 + 1000) * 1.39));
    CHECK(defense.maxEnergyShield == Approx(1000 * 1.39));
    // An Off Hand shield's "+146 gear Energy Shield" counts as any other item's (it was left out in the Off Hand).
    nlohmann::json shielded = attackBuild(false, false);
    shielded["items"].push_back({{"slot", "Off Hand"}, {"name", "Test Shield"}, {"lines", {"+146 gear Energy Shield"}}});
    CHECK(calculateDefences(loadBuild(attackData(), shielded)).maxEnergyShield ==
          Approx(calculateDefences(loadBuild(attackData(), attackBuild(false, false))).maxEnergyShield + 146));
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
    // Shown as the crit chance row: past the max, the lines' total in brackets.
    CHECK(resistanceText(res.fire) == "65% (90%)");
    CHECK(resistanceText(res.cold) == "90%");
    CHECK(resistanceText(res.erosion) == "20%");
    CHECK(resistanceText(run({"-30% Erosion Resistance"}).erosion) == "-30%");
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
    // A skill and its Precise version cannot be on together (owner, 2026-11-22): `precise` slots the Precise one.
    auto run = [&](std::initializer_list<const char*> lines, bool precise = false) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = nlohmann::json::array(
            {{{"name", precise ? "Precise: Steadfast" : "Steadfast"}}, {{"name", "Test Focus"}}});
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
    // An aura's lines cover its Precise version.
    CHECK(seal(run({"+25% Sealed Mana Compensation for Steadfast"}, true), "Precise: Steadfast") == Approx(50 / 1.25));
    const Defences tagged = run({"+25% Sealed Mana Compensation for Focus Skills", "+25% Sealed Mana Compensation for Aura Skills"});
    CHECK(seal(tagged, "Steadfast") == Approx(50 / 1.25));
    CHECK(seal(tagged, "Test Focus") == Approx(20 / 1.25));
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

TEST_CASE("A gear slot's Defense scales that item's own Energy Shield, Armor and Evasion (Dual Kismets)") {
    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Helmet"}, {"name", "Test Helmet"},
                                  {"lines", {"+120 gear Energy Shield", "+436 gear Energy Shield", "+50% gear Energy Shield"}}});
        build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", {"+587 gear Energy Shield"}}});
        build["items"].push_back({{"slot", "Chest"}, {"name", "Test Chest"}, {"lines", {"+300 gear Energy Shield", "+1000 gear Armor"}}});
        build["items"].push_back({{"slot", "Boots"}, {"name", "Test Boots"}, {"lines", {"+1615 gear Evasion"}}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+100 Max Energy Shield", "+10% Max Energy Shield"}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateDefences(loadBuild(attackData(), build));
    };
    const Defences plain = run({});
    REQUIRE(plain.maxEnergyShield == Approx((556 * 1.5 + 587 + 300 + 100) * 1.1));
    // Heartless: the chest's Energy Shield and Armor are gone; the helmet, gloves and boots get x1.3. Flat Max Energy
    // Shield lines are not gear Defense.
    const Defences heartless = run({"-100% additional Chest Armor Defense", "+30% additional Helmet, Glove, and Boot Defense"});
    CHECK(heartless.maxEnergyShield == Approx((556 * 1.5 * 1.3 + 587 * 1.3 + 100) * 1.1));
    CHECK(heartless.armor == Approx(plain.armor - 1000));
    CHECK(heartless.evasion == Approx(plain.evasion + 1615 * 0.3));
    // Headless: increased, added to the item's own "+X% gear Energy Shield".
    const Defences headless = run({"-50% Helmet Defense", "+100% Chest Armor Defense"});
    CHECK(headless.maxEnergyShield == Approx((556 * 1.0 + 587 + 300 * 2 + 100) * 1.1));
    CHECK(headless.armor == Approx(plain.armor + 1000));
}

TEST_CASE("Lone Walker's Aura Effect per Sealed Mana Compensation scales an aura's Energy Shield too") {
    // Energy Fortress's buff is Max Energy Shield: the defences read the aura's own compensation as the DPS does.
    GameData data = attackData();
    nlohmann::json rows = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        rows.push_back({{"level", i}, {"text", {"Activates the Aura, you and allies within a certain area gain the following buff:",
                                                "+100 Max Energy Shield"}}});
    data.skills["Test Fortress"] = {{"name", "Test Fortress"}, {"tags", {"Aura", "Area"}},
                                    {"stats", {{"Sealed Mana", "20%"}}}, {"levels", rows}};
    nlohmann::json restrain = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        restrain.push_back({{"level", i}, {"text", {"Supports Passive Skill.", "+30% Sealed Mana Compensation for the supported skill"}}});
    data.skills["Test Restrain"] = {{"name", "Test Restrain"}, {"tags", {"Support"}},
                                    {"stats", {{"Mana Cost Multiplier", "100.0%"}}}, {"levels", restrain}};
    auto shield = [&](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = {{{"name", "Test Fortress"}, {"level", 20}, {"supports", {{{"name", "Test Restrain"}}}}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateDefences(loadBuild(data, build)).maxEnergyShield;
    };
    REQUIRE(shield({}) == Approx(100));
    // Restrain's +30%: +20% Aura Effect at 2% per 3%.
    CHECK(shield({"+2% Aura Effect per +3% Sealed Mana Compensation"}) == Approx(120));
    CHECK(shield({"+2% Aura Effect per +3% Sealed Mana Compensation", "+15% Sealed Mana Compensation for Aura Skills"}) ==
          Approx(130));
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

// No Loose Ends (core talent): "Your Max Energy Shield is fixed at 0" whatever adds to it, and "no energy shield" then holds
// (GRosa2_Mana, 2026-12-05).
TEST_CASE("No Loose Ends fixes Max Energy Shield at 0") {
    auto load = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Chest"}, {"name", "Test Chest"}, {"lines", nlohmann::json(lines)}});
        return loadBuild(attackData(), build);
    };
    const BuildState with = load({"+331 gear Energy Shield", "+10% Max Energy Shield", "Your Max Energy Shield is fixed at 0"});
    CHECK(calculateDefences(load({"+331 gear Energy Shield", "+10% Max Energy Shield"})).maxEnergyShield > 0.0);
    CHECK(calculateDefences(with).maxEnergyShield == 0.0);
    CHECK(with.config.flag("no energy shield"));
}
