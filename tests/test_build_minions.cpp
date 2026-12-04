// Build tests: Synthetic Troops, Modules, Spirit Magi and the follower.
#include "build_fixtures.h"

#include <optional>

using namespace tob;
using namespace buildtest;
using Catch::Approx;

TEST_CASE("Spirit Magus Origin buffs the summoner, scaled by Origin of Spirit Magus effect") {
    nlohmann::json build = attackBuild(false, false);
    const double plain = calculateMainSkillDps(loadBuild(attackData(), build)).dps;
    build["skills"]["passive"] = nlohmann::json::array({{{"name", "Test Magus"}, {"supports", {{{"name", "Test Superpower"}}}}}});
    // x(1 + 8.25% x 1.52) damage and x(1 + 6% x 1.52) attack speed.
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(plain * 1.1254 * 1.0912));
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
    // A troop's use takes whole 1/15 s (owner's clips, 2026-11-10): 1.43 a second is 11 ticks, 15/11 a second.
    REQUIRE(loadBuild(data, troopBuild("Summon Machine Guard")).main.minions.skills.size() == 1);
    const double guard = 4 * (15.0 / 11) * 300 * 0.54 * 0.5 * (0.95 + 0.05 * 1.5);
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
    const double guard = 4 * (15.0 / 11) * 300 * 0.54 * 0.5 * crit;   // 1.43 a second in whole 1/15 s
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
    // Thundercloud Surge's +35% additional Attack Speed, up 6 s of each 11 s cycle, is rounded to whole frames while it is up
    // and while it is down, then the rates averaged (owner, 2026-12-03, as Overload): Lightning Star 18 frames up and 24 down,
    // the Surge's own cast 14 and 18. Rounding the averaged speed gave 21 frames (1.36 hits a second at Lv. 16 against 1.41).
    {
        const double up = 6.0 / 11.0;
        const double star = up * 30.0 / 18.0 + (1.0 - up) * 1.25, surge = up * 30.0 / 14.0 + (1.0 - up) * 30.0 / 18.0;
        CHECK(magus("Summon Thunder Magus", 100.0, {}, nlohmann::json::array(), 16).magusUsesPerSecond ==
              Approx((1.0 - 1.0 / 11.0 / surge) * star + 1.0 / 11.0));
    }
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
    // The Sheet's Empower Skill Effect (owner, 2026-11-22: not on the in-game sheet), for a Magus with an Empower Skill.
    {
        const SkillDpsResult empowered = magus("Summon Rock Magus", 100.0, {"Spirit Magi +30% additional Empower Skill Effect"});
        REQUIRE(sheetRow(empowered, "Additional Empower Skill Effect"));
        CHECK(sheetRow(empowered, "Additional Empower Skill Effect")->value == "30%");
        CHECK(sheetRow(empowered, "Additional Empower Skill Effect")->group == "Not on the in-game sheet");
        CHECK_FALSE(sheetRow(magus("Summon Rock Magus", 100.0), "Additional Empower Skill Effect"));
    }
    // Fire: Blazing Spin's Persistent damage for the 6 s of each cycle.
    CHECK(said(magus("Summon Fire Magus", 100.0), "Blazing Spin: 136% of Base Damage a second"));
    // Double and Triple Casting (owner's clip, 2026-12-04: 3 to 6 hits a use): each back-to-back cast doubles on its chance
    // and a double triples on its own, with no time added: 1 + 0.5 x 1.3 = 1.65 castings, so 1.7 x 1.65 hits a use.
    {
        const SkillDpsResult fire = magus("Summon Fire Magus", 200.0);
        const SkillDpsResult doubled = magus("Summon Fire Magus", 200.0,
            {"+20% double casting chance for Minions summoned by the supported skill",
             "When a Minion summoned by the supported skill casts an Enhanced Skill, +30% chance to trigger double casting, which makes the skill generate 2 consecutive explosions",
             "When triggering double casting, +30% chance to trigger triple casting"});
        CHECK(said(doubled, "1.65 castings an Enhanced cast"));
        CHECK(said(doubled, "2.8 hits a use"));
        CHECK(doubled.castsPerSecond == Approx(fire.castsPerSecond));
        CHECK(doubled.dps > fire.dps);
        // Wicked Spirit, per casting landed (owner, 2026-12-04): 15 x (0.5 x 0.7 x 2 x 2 + 0.5 x 0.3 x 3 x 3) / 1.65 = +25%.
        const SkillDpsResult wicked = magus("Summon Fire Magus", 200.0,
            {"+20% double casting chance for Minions summoned by the supported skill",
             "When a Minion summoned by the supported skill casts an Enhanced Skill, +30% chance to trigger double casting, which makes the skill generate 2 consecutive explosions",
             "When triggering double casting, +30% chance to trigger triple casting",
             "When a Minion summoned by the supported skill triggers double casting, the skill +15% additional Critical Strike Damage for each casting"});
        CHECK(said(wicked, "Wicked Spirit: +25.0% additional Critical Strike Damage"));
        CHECK(wicked.dps > doubled.dps);
    }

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
    CHECK(uses->value == "1.36 /s");   // 1.43 a second in whole 1/15 s: 11 ticks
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

TEST_CASE("Synthetic Troops attack in whole 1/15 s steps (owner's Spider Tank clips, 2026-11-10)") {
    // Aimed Shot, 1.43 a second at base, takes 1 / its speed rounded up to whole 1/15 s. The owner's clips: one shot every
    // 8 frames at 164% with Quick Decision, at 164% and at 141% with it; 10 at 141%; 12 at 102%; 6 at 188% with it.
    const GameData& data = gameData();
    auto uses = [&](double increased, bool quickDecision) {
        nlohmann::json skill = {{"name", "Summon Spider Tank"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        if (quickDecision) skill["supports"].push_back({{"name", "Quick Decision"}, {"level", 17}});   // +23% additional
        nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", "Summon Spider Tank"}, {"active", {skill}}}},
                                {"items", nlohmann::json::array()}};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {std::format("+{}% Minion Attack and Cast Speed", increased)}}});
        const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
        for (const SheetStat& s : r.sheet)
            if (s.group == "Aimed Shot" && s.name == "Uses per second") return s.value;
        return std::string("none");
    };
    CHECK(uses(164, true) == "3.75 /s");    // 4.64 a second: 3.2 ticks -> 4, 8 frames
    CHECK(uses(164, false) == "3.75 /s");   // 3.78: 3.97 -> 4
    CHECK(uses(141, false) == "3.00 /s");   // 3.45: 4.35 -> 5, 10 frames
    CHECK(uses(141, true) == "3.75 /s");    // 4.24: 3.54 -> 4
    CHECK(uses(102, false) == "2.50 /s");   // 2.89: 5.19 -> 6, 12 frames
    CHECK(uses(188, true) == "5.00 /s");    // 5.07: 2.96 -> 3, 6 frames
}

TEST_CASE("Overload's speed and damage come together: the troops' average is its uptime's (owner's Moto1 run, 2026-11-10)") {
    // Order Calling with Dark Gate on its 5 s cooldown: Overload up 4 s of every 15, +60% additional damage, and +20%
    // speed while up (1.43 a second is 11 ticks of 1/15 s down, 1.72 is 9 up). The faster uses come with the damage, so
    // the troops deal the uptime's average of up and down, not the average speed times the average damage.
    const GameData& data = gameData();
    auto dps = [&](bool speed, std::optional<double> held) {
        nlohmann::json build = {{"name", "troops"}, {"items", nlohmann::json::array()},
                                {"skills", {{"main", "Summon Machine Guard"}, {"active", nlohmann::json::array()}}}};
        build["skills"]["active"].push_back({{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}});
        build["skills"]["active"].push_back({{"name", "Dark Gate"}, {"level", 20}, {"supports", nlohmann::json::array()}});
        nlohmann::json lines = {"Within 4 s after a Summon Skill is cast, all your Minions will gain Overload. Cooldown: 12 s",
                                "Overload grants +60% additional damage"};
        if (speed) lines.push_back("Minions +20% Attack and Cast Speed when they have Overload");
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", lines}});
        if (held) build["config"]["vars"]["overload up"] = *held;
        return calculateMainSkillDps(loadBuild(data, build)).dps;
    };
    const double up = (dps(false, std::nullopt) / dps(false, 0.0) - 1.0) / 0.6;   // the uptime, from the damage alone
    CHECK(up == Approx(4.0 / 15.0).epsilon(0.02));
    CHECK(dps(true, 1.0) / dps(true, 0.0) == Approx(1.6 * 11 / 9));
    CHECK(dps(true, std::nullopt) == Approx((1.0 - up) * dps(true, 0.0) + up * dps(true, 1.0)));
    // The Sheet's Overload Effect (owner, 2026-11-22: not on the in-game sheet), only with Overload's damage.
    nlohmann::json build = {{"name", "troops"}, {"items", nlohmann::json::array()},
                            {"skills", {{"main", "Summon Machine Guard"}, {"active", nlohmann::json::array()}}}};
    build["skills"]["active"].push_back({{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}});
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+30% Overload Effect"}}});
    CHECK_FALSE(sheetRow(calculateMainSkillDps(loadBuild(data, build)), "Overload Effect"));
    build["items"][0]["lines"].push_back("Overload grants +60% additional damage");
    const SkillDpsResult overload = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(sheetRow(overload, "Overload Effect"));
    CHECK(sheetRow(overload, "Overload Effect")->value == "30%");
}

TEST_CASE("Command through the fight: the troops' DPS is the average at each moment's Command (owner, 2026-11-10)") {
    // 21 Command a second averages 18.3, moving above and below it (its 0.1 s ticks). +0.55% speed for every whole 2
    // Command lifts Overpower (1.43 a second) past 1.5 from 18 (+4.95%): 10 ticks of 1/15 s in place of 11. Held at the
    // average the troops always have it; through the fight they lose it whenever Command is under 18.
    const GameData& data = gameData();
    auto make = [](std::initializer_list<const char*> lines, std::optional<double> command) {
        nlohmann::json skill = {{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        nlohmann::json build = {{"name", "troops"}, {"items", nlohmann::json::array()},
                                {"skills", {{"main", "Summon Machine Guard"}, {"active", {skill}}}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (command) build["config"]["vars"]["command"] = *command;
        return build;
    };
    auto dps = [&](std::initializer_list<const char*> lines, std::optional<double> command) {
        return calculateMainSkillDps(loadBuild(data, make(lines, command))).dps;
    };
    const char* gains = "+ 21 Command per second";
    const char* speed = "+0.55% Minion Attack and Cast Speed for every 2 Command owned";
    const double average = loadBuild(data, make({gains}, std::nullopt)).config.var("command").value_or(0.0);
    REQUIRE(average == Approx(18.3).epsilon(0.005));
    // Without a step, Command's damage is a straight line: the fight's average is the build at the average Command.
    CHECK(dps({gains}, std::nullopt) == Approx(dps({gains}, average)).epsilon(0.002));
    // With the step: less than at the average, more than just under 18 the whole time.
    const double fight = dps({gains, speed}, std::nullopt);
    CHECK(dps({gains, speed}, average) / dps({gains, speed}, 17.99) == Approx(11.0 / 10 * (1 + 0.03 * 18.3) / (1 + 0.03 * 17.99)));
    CHECK(fight < dps({gains, speed}, average) * 0.99);
    CHECK(fight > dps({gains, speed}, 17.99));
}

TEST_CASE("Spirit Magi cast in whole frames, rounded up (owner's Fire Magus clips, 2026-11-10)") {
    // Blazing Dance, 1.25 a second at base: one every 13 frames at 96%, 15 at 69%, 16 at 57%, 17 at 48% and 10 at 108% with
    // Quick Decision (12.2, 14.2, 15.3, 16.2 and 9.4 frames unrounded): its time rounded up to whole 1/30 s.
    const GameData& data = gameData();
    auto speed = [&](double increased, bool quickDecision) {
        nlohmann::json skill = {{"name", "Summon Fire Magus"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        if (quickDecision) skill["supports"].push_back({{"name", "Quick Decision"}, {"level", 17}});   // +23% additional
        nlohmann::json build = {{"name", "magus"}, {"skills", {{"main", "Summon Fire Magus"}, {"active", {skill}}}},
                                {"items", nlohmann::json::array()}};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {std::format("+{}% Minion Cast Speed", increased)}}});
        const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
        for (const SheetStat& s : r.sheet)
            if (s.group == "Blazing Dance" && s.name == "Uses per second")
                for (const SheetSource& x : s.sources)
                    if (x.source.ends_with("Speed with its bonuses")) return x.value;
        return std::string("none");
    };
    CHECK(speed(96, false) == "2.31 /s");   // 30 / 13
    CHECK(speed(69, false) == "2.00 /s");   // 30 / 15
    CHECK(speed(57, false) == "1.88 /s");   // 30 / 16
    CHECK(speed(48, false) == "1.76 /s");   // 30 / 17
    CHECK(speed(108, true) == "3.00 /s");   // 30 / 10
}

// Moto's Charge Calling (owner, 2026-11-10; docs/review/moto-charge-calling-questions.md 1-8): troops only explode, once
// each per summon, 115% of Base Damage as one Physical hit; new troops come with the troop skill's casts (Fuel War with
// War: every 0.1 s), each cast filling its "at a time" count, +1 with Charge Calling.
TEST_CASE("Charge Calling: Self-Destruct, one explosion per troop summoned, Fuel War with War") {
    const GameData& data = gameData();
    const char* calling = "Allows you to click the Trait Skill to gain Charge Calling for 6 s. Cooldown: 6 s";
    const char* atATime = "During Charge Calling, Synthetic Troop Minions summoned at a time +1 . All Synthetic Troop Minions will "
                          "activate Self-Destruct Protocol and Charge at the enemy in the next 1 s, self-destructing upon colliding "
                          "with an enemy or being defeated to deal Physical Attack Damage to enemies within the area";
    const char* fuel = "Triggers the Main Summon Skill on the closest enemy within 20m every 0.1 s";
    auto troopBuild = [](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object()) {
        nlohmann::json skill = {{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}};
        nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", "Summon Machine Guard"}, {"active", {skill}}}},
                                {"items", nlohmann::json::array()}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["vars"] = vars;
        return build;
    };
    const double crit = 0.95 + 0.05 * 1.5;
    const BuildState guards = loadBuild(data, troopBuild({calling, atATime, fuel}));
    REQUIRE(guards.main.minions.skills.size() == 1);
    CHECK(guards.main.minions.skills[0].name == "Self-Destruct");
    const double troops = guards.main.minions.troops;
    // Troops explode at once (owner, 2026-11-10): Fuel War's 10 casts a second x 2 at a time = 20 explosions a second,
    // each 115% of 300, half taken by the dummy's armor.
    const double each = 300 * 1.15 * 0.5 * crit;
    CHECK(calculateMainSkillDps(guards).dps == Approx(20.0 * each));
    // The Dummy's Cold Start: nothing explodes until those seconds after the first cast (none by default).
    auto started = [&](const nlohmann::json& vars) {
        for (const ColdRamp& c : calculateMainSkillDps(loadBuild(data, troopBuild({calling, atATime, fuel}, vars))).coldRamps)
            if (c.var == "self-destruct started") return c.perSecond;
        return 0.0;
    };
    CHECK(started({}) == 0.0);
    CHECK(started({{"self-destruct seconds", 0.5}}) == Approx(2.0));
    // 1 s to explode: each troop once a second at most.
    CHECK(calculateMainSkillDps(loadBuild(data, troopBuild({calling, atATime, fuel}, {{"self-destruct seconds", 1.0}}))).dps ==
          Approx(troops * std::min(1.0, 20.0 / troops) * each));
    CHECK(calculateMainSkillDps(loadBuild(data, troopBuild({calling, atATime, fuel, "+44% additional Self-Destruct Damage triggered by "
                                                                                    "Self-Destruct Protocol"}))).dps ==
          Approx(20.0 * each * 1.44));
    // 0.45 s to explode: Fuel War's next trigger at 0.5 s, each troop twice a second at most.
    CHECK(calculateMainSkillDps(loadBuild(data, troopBuild({calling, atATime, fuel}, {{"self-destruct seconds", 0.45}}))).dps ==
          Approx(troops * std::min(2.0, 20.0 / troops) * each));
    // Without Fuel War, troops come back only with casts: 0.25 a second, 2 at a time.
    CHECK(calculateMainSkillDps(loadBuild(data, troopBuild({calling, atATime}, {{"troop skill casts per second", 0.25}}))).dps ==
          Approx(0.25 * 2.0 * each));
    // No recasts: the troops explode once and never come back.
    CHECK(calculateMainSkillDps(loadBuild(data, troopBuild({calling, atATime}))).dps == Approx(0.0));

    // Mechanical Parts (answers 9-11): 30% of explosions drop one, each counted for 4 s: 0.3 x troops x 4 held, whole
    // stacks. Unstoppable Wave +5% each (up to 10), Guerilla Tactics +3% each on Self-Destruct (up to 20), Artificial
    // Moon +12% for the share of time one came in the last 4 s.
    const char* drop = "+30% chance for a Synthetic Troop Minion to drop 1 Mechanical Part When it initiates Self-Destruct Protocol. "
                       "Mechanical Parts last 1 s";
    const char* wave = "+5% additional Minion Damage for each Mechanical Part picked up recently. Stacks up to 10 time(s)";
    const char* guerilla = "+2% additional Self-Destruct Protocol Charge Speed and +3% additional Self-Destruct Protocol Damage for each "
                           "Mechanical Part collected recently. Stacks up to 20 time(s)";
    const char* moon = "+12% additional Minion Damage if any Mechanical Part is picked up recently. +40% Skill Area for Self-Destruct Protocol";
    const double held = std::floor(0.3 * 20.0 * 4.0);
    const double base = calculateMainSkillDps(guards).dps;
    auto with = [&](std::initializer_list<const char*> extra, const nlohmann::json& vars = nlohmann::json::object()) {
        std::vector<const char*> lines{calling, atATime, fuel};
        lines.insert(lines.end(), extra.begin(), extra.end());
        nlohmann::json b = troopBuild({}, vars);
        for (const char* l : lines) b["items"][0]["lines"].push_back(l);
        return calculateMainSkillDps(loadBuild(data, b)).dps;
    };
    CHECK(with({wave}) == Approx(base));   // no drop chance, no parts
    CHECK(with({drop, wave}) == Approx(base * (1.0 + 0.05 * std::min(10.0, held))));
    CHECK(with({drop, guerilla}) == Approx(base * (1.0 + 0.03 * std::min(20.0, held))));
    CHECK(with({drop, moon}) == Approx(base * (1.0 + 0.12 * (1.0 - std::pow(0.7, 20.0 * 4.0)))));
    CHECK(with({drop, wave}, {{"mechanical parts picked up recently", 30.0}}) == Approx(base * 1.5));   // capped at 10

    // Heroic Sacrifice (answer 12): +1% additional Self-Destruct Damage for every whole 40 Max Life and Energy Shield.
    const char* heroic = "For every 40 Max Life and Max Energy Shield a Synthetic Troop Minion has, +1% additional damage for the "
                         "Self-Destruct triggered by Self-Destruct Protocol";
    CHECK(with({heroic}, {{"synthetic troop max life and energy shield", 4030.0}}) == Approx(base * 2.0));
    const double life = loadBuild(data, troopBuild({calling})).config.var("synthetic troop max life").value_or(0.0);
    CHECK(life > 0.0);
    CHECK(with({heroic}) == Approx(base * (1.0 + std::floor(life / 40.0) / 100.0)));
    // Essential Speed (answer 13): 45% of the troop's plain Attack Speed as plain Self-Destruct Damage, each additional one
    // as its own multiplier; the explosions do not come faster.
    const char* essential = "45% of the bonus and additional bonus to Minion Attack Speed is also applied to the bonus and additional "
                            "bonus of Self-Destruct Protocol Damage";
    CHECK(with({"+100% Minion Attack Speed"}) == Approx(base));
    CHECK(with({essential, "+100% Minion Attack Speed"}) == Approx(base * 1.45));
    CHECK(with({essential, "+20% additional Minion Attack Speed"}) == Approx(base * 1.09));
}

TEST_CASE("Troop and Magus skills are marked so the hero's skill slots leave them out (owner, 2026-12-04)") {
    // The Magi's skills are named on their Summon cards ("Base Skill: Blazing Dance"; "Rising Molten" is Molten Rising).
    for (const char* name : {"Overpower", "Onslaught Punch", "Aimed Shot", "Earthshatter", "Blazing Dance", "Blazing Spin",
                             "Blazing Incineration", "Molten Rising", "Bleak Grass", "Frost Release", "Towering Mountains",
                             "Thunderlight Arrow"}) {
        INFO(name);
        const nlohmann::json* card = gameData().skill(name);
        REQUIRE(card);
        CHECK(card->value("minion_skill", false));
    }
    // Aember Rain is no minion's, but the hero cannot slot it either (owner, 2026-12-04).
    REQUIRE(gameData().skill("Aember Rain"));
    CHECK(gameData().skill("Aember Rain")->value("not_slotted", false));
    for (const char* name : {"Corrosive Throw", "Summon Fire Magus", "Module: Goblin Priest"}) {
        const nlohmann::json* card = gameData().skill(name);
        REQUIRE(card);
        CHECK_FALSE(card->value("minion_skill", false));
    }
}
