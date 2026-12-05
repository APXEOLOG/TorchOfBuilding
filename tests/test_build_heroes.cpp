// Build tests: hero traits (Escapist, Divineshot, Vendetta's Sting, Anger, Selena, Gemma, Youga, Rosa, Moto, Iris).
#include "build_fixtures.h"

#include <optional>
#include <regex>

using namespace tob;
using namespace buildtest;
using Catch::Approx;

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

TEST_CASE("Seething Silhouette: the Berserk cycle and the Seething Spirit (owner, 2026-11-09)") {
    GameData data = seethingSilhouetteData();
    auto rehan = [&](std::vector<std::string> nodes, std::vector<const char*> lines = {}, bool always = false, bool offHand = false) {
        nlohmann::json build = attackBuild(offHand, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        nlohmann::json picked = nlohmann::json::array();
        for (const std::string& n : nodes) picked.push_back({{"name", n}, {"level", 1}});
        build["traits"] = {{"tree", "Seething_Silhouette"}, {"nodes", picked}};
        if (always) build["config"]["flags"] = {"always berserk"};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const double hit = 240 * 1.0375;   // Test Strike's cast (attackBuild), 1.8 a second
    // Build-up at 50 Rage: +10% Attack Speed (1.98 uses a second, 10 Rage each) and +10% Double Damage chance. Berserk at
    // 200 Rage: +40% Attack Speed (2.52 uses a second), +40% Double Damage, +34% additional damage; it drains 10 a second
    // and 10 for each use.
    const double building = 1.98 * hit * 1.1, berserk = 2.52 * hit * 1.34 * 1.4, buildUp = 100.0 / (10.0 * 1.98);
    {
        const SkillDpsResult r = rehan({"Seething Silhouette"});
        const double lasts = 100.0 / (10.0 + 10.0 * 2.52), up = lasts / (lasts + buildUp);
        CHECK(r.rageBuildUp == Approx(buildUp));
        CHECK(r.berserkDuration == Approx(lasts));
        CHECK(r.berserkUptime == Approx(up));
        CHECK(r.burstDps == 0.0);
        CHECK(!r.burst);
        CHECK(!r.seethingSpirit);
        CHECK(r.dps == Approx((1.0 - up) * building + up * berserk));
        CHECK(rehan({"Seething Silhouette"}, {}, true).dps == Approx(berserk));
        bool burstRows = false;
        for (const auto& row : r.sheet) burstRows = burstRows || row.name.starts_with("Burst");
        CHECK(!burstRows);
    }
    // Ritual of Offering: you are Disarmed while Berserk, so only the Spirit attacks then (+40%). The natural 10 a second
    // drains, and 10 for each Spirit cast (2.52 a second; owner's dummy run, 2026-11-09: its casts cost Rage as yours do).
    const double ritualDrain = 10.0 + 10.0 * 2.52;
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Ritual of Offering"});
        const double lasts = 100.0 / ritualDrain, up = lasts / (lasts + buildUp);
        CHECK(r.berserkDuration == Approx(lasts));
        REQUIRE(r.seethingSpirit);
        CHECK(r.seethingSpiritDps == Approx(up * berserk * 1.4));
        CHECK(r.dps == Approx((1.0 - up) * building + up * berserk * 1.4));
    }
    // Disarmed: no Dual Wielding for the Spirit either (Fury's Onslaught leaves you armed, so the line counts there).
    {
        const char* dual = "+50% additional damage while Dual Wielding";
        CHECK(rehan({"Seething Silhouette", "Ritual of Offering"}, {dual}, true, true).seethingSpiritDps ==
              Approx(rehan({"Seething Silhouette", "Ritual of Offering"}, {}, true, true).seethingSpiritDps));
        CHECK(rehan({"Seething Silhouette", "Fury's Onslaught"}, {dual}, true, true).seethingSpiritDps ==
              Approx(rehan({"Seething Silhouette", "Fury's Onslaught"}, {}, true, true).seethingSpiritDps * 1.5));
    }
    // Fury's Onslaught: you and the Spirit (-30% additional Attack Speed: 1.764 casts a second) both attack; +68% on your
    // hits alone and only while Berserk (owner's sheet recording, 2026-11-09); no natural drain, and each of your uses
    // and the Spirit's casts costs 5 (half of 10). The Spirit comes 0.9 s into each Berserk (owner's recordings,
    // 2026-11-09, the Rage number frame by frame; a fixed animation): until then only your uses drain Rage, and it attacks
    // in the rest of Berserk.
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Fury's Onslaught"});
        const double alone = 5.0 * 2.52, both = alone * 1.7;
        const double lasts = 0.9 + (100.0 - 0.9 * alone) / both, up = lasts / (lasts + buildUp);
        const double spirit = 2.52 * 0.7 * hit * 1.34 * 1.4 * (lasts - 0.9) / lasts;
        CHECK(r.berserkDuration == Approx(lasts));
        CHECK(r.seethingSpiritDps == Approx(up * spirit));
        CHECK(r.dps == Approx((1.0 - up) * building + up * (berserk * 1.68 + spirit)));
    }
    // Growing Anger with Ritual of Offering: 13 Rage for each Spirit cast (2.52 a second), twice on Double Damage (40%):
    // 45.9 a second against the 35.2 drained, so Berserk never ends.
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Ritual of Offering", "Growing Anger"});
        CHECK(r.berserkUptime == Approx(1.0));
        CHECK(r.dps == Approx(berserk * 1.4));
    }
    // Hysteria with Ritual of Offering and Split Form's passive Regain (+30%, every 0.2 s with -60% additional Regain
    // Interval): every 0.2 s the self-damage takes 1% of current Life and Regain gives back 30% of the missing, so Life
    // settles at 0.3 / 0.307 of its top. 1 Rage for each 3% of Max Life + Max Energy Shield taken (Split Form's Rage gained
    // too); 0.7% additional Attack Damage for every 1% Missing Life, in fractions
    // (owner, 2026-10-31: "per X%" steps count fractions).
    {
        const std::vector<std::string> nodes{"Seething Silhouette", "Ritual of Offering", "Self-damage", "Hysteria", "Split Form"};
        const std::vector<const char*> regain{"+30% Life Regain", "-60% additional Regain Interval"};
        const SkillDpsResult r = rehan(nodes, regain);
        const Defences& d = r.defences;
        REQUIRE(d.maxLife > 0.0);
        const double life = 0.3 / 0.307 * d.unsealedLife;
        const double rage = 0.05 * life / (0.03 * (d.maxLife + d.maxEnergyShield)) * (1.0 + 0.02 * std::floor(d.maxLife / 40.0));
        CHECK(r.berserkDuration == Approx(100.0 / (ritualDrain - rage)).epsilon(0.005));
        const double missing = (d.maxLife - life) / d.maxLife * 100.0;
        std::vector<std::string> withLine = nodes;
        withLine.push_back("Missing Life");
        CHECK(rehan(withLine, regain).seethingSpiritDps == Approx(r.seethingSpiritDps * (1.0 + 0.007 * missing)).epsilon(0.002));
        bool rows = false;
        for (const auto& row : r.sheet) rows = rows || row.name == "Missing Life (Berserk)";
        CHECK(rows);
    }
    // The Life is one swing across the cycle (owner's recording, 2026-11-09: Ritual of Offering, Life 1332-1439 of 1491):
    // Berserk takes it down, the build-up gives it back. Hysteria's Rage comes from what Berserk takes: 1 for each 3% of
    // Max Life + Max Energy Shield, the self-damage 5% of current Life a second at Berserk's average Life.
    auto missingIn = [](const SkillDpsResult& r, const std::string& part) {
        for (const auto& row : r.sheet)
            if (row.name == "Missing Life (" + part + ")") return std::stod(row.value);
        return -1.0;
    };
    auto selfDamageRage = [&](const SkillDpsResult& r) {
        const Defences& d = r.defences;
        const double life = d.maxLife * (1.0 - missingIn(r, "Berserk") / 100.0);
        return 0.05 * life / (0.03 * (d.maxLife + d.maxEnergyShield));
    };
    // Without Split Form, Regain needs a hit, and the Spirit's hits give it while you are Disarmed (owner, 2026-11-09):
    // every 0.2 s the self-damage takes 1% of current Life and Regain gives back 30% of the missing, so Berserk's Life
    // stays near the top, as with Split Form's passive Regain (0.3 / 0.307 of it: 2.3% missing).
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Ritual of Offering", "Self-damage", "Hysteria"},
                                       {"+30% Life Regain", "-60% additional Regain Interval"});
        const double berserkMissing = missingIn(r, "Berserk");
        CHECK(berserkMissing > 0.0);
        CHECK(berserkMissing < 2.5);
        CHECK(r.berserkDuration == Approx(100.0 / (ritualDrain - selfDamageRage(r))).epsilon(0.01));
    }
    // Life Regeneration: 1% of Max Life a second, +100% Life Regeneration Speed: 2% of Max Life a second, all the time,
    // against Ritual of Offering's self-damage (5% of current Life a second) while Berserk: Life dips in Berserk and the
    // Regeneration fills it back in the build-up.
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Ritual of Offering", "Self-damage", "Hysteria"},
                                       {"Regenerates 1% Life per second", "+100% Life Regeneration Speed"});
        const Defences& d = r.defences;
        CHECK(d.lifeRegenPerSecond == Approx(0.02 * d.maxLife));
        const double berserkMissing = missingIn(r, "Berserk");
        CHECK(berserkMissing > missingIn(r, "build-up"));
        CHECK(berserkMissing > 1.0);
        CHECK(berserkMissing < 14.0);
        CHECK(r.berserkDuration == Approx(100.0 / (ritualDrain - selfDamageRage(r))).epsilon(0.01));
    }
    // The Spirit's casts cost your Life (owner's recordings, 2026-11-09). Ritual of Offering, Warrior's 2% of current Life
    // for each Attack use, 2% of Max Life regenerated a second: while Disarmed the Spirit's 2.52 casts a second and the
    // self-damage take Life. Hysteria's 1 Rage for every 3% of Max Life consumed: 0.0504 x Berserk's average Life a second.
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Ritual of Offering", "Self-damage", "Life Rage"},
                                       {"Consumes 2% of current Life when you use Attack Skills", "Regenerates 2% Life per second"});
        const double life = 1.0 - missingIn(r, "Berserk") / 100.0;
        CHECK(missingIn(r, "Berserk") > 1.0);
        CHECK(r.berserkDuration == Approx(100.0 / (ritualDrain - 0.0504 * life / 0.03)).epsilon(0.01));
        const double withoutCost = rehan({"Seething Silhouette", "Ritual of Offering", "Self-damage", "Life Rage"},
                                         {"Regenerates 2% Life per second"}).berserkDuration;
        CHECK(withoutCost == Approx(100.0 / ritualDrain));
    }
    // "Lost Life recently" comes from the Life swing (owner, 2026-11-09): Ritual of Offering's self-damage keeps it up
    // while Berserk, so "+8% additional damage if you have lost Life recently" reaches the Spirit (2% of Max Life
    // regenerated a second keeps Life off 1, where the self-damage would take nothing). The build-up (5.05 s) is longer
    // than "recently" (4 s), so your own build-up hits do not have it. The Config's own setting wins.
    {
        const std::vector<std::string> nodes{"Seething Silhouette", "Ritual of Offering", "Self-damage"};
        const char* regen = "Regenerates 2% Life per second";
        const char* line = "+8% additional damage if you have lost Life recently";
        const SkillDpsResult without = rehan(nodes, {regen});
        const SkillDpsResult with = rehan(nodes, {regen, line});
        CHECK(with.seethingSpiritDps == Approx(without.seethingSpiritDps * 1.08));
        CHECK(with.dps - with.seethingSpiritDps == Approx(without.dps - without.seethingSpiritDps));
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {regen, line}}});
        nlohmann::json picked = nlohmann::json::array();
        for (const std::string& n : nodes) picked.push_back({{"name", n}, {"level", 1}});
        build["traits"] = {{"tree", "Seething_Silhouette"}, {"nodes", picked}};
        build["config"]["flags_off"] = {"lost life recently"};
        CHECK(calculateMainSkillDps(loadBuild(data, build)).seethingSpiritDps == Approx(without.seethingSpiritDps));
    }
    // Low Life and Full Life from the Life swing (owner, 2026-11-09): always Berserk, Ritual of Offering's self-damage (5% of
    // current Life a second) against 2% of Max Life regenerated a second settles Life at 40%: neither Low (under 35%) nor
    // Full. "Non-Full Life state will be considered as Low Life" (Tide of the Styx) makes it Low Life. The Config's own
    // switch wins.
    {
        const std::vector<std::string> nodes{"Seething Silhouette", "Ritual of Offering", "Self-damage"};
        const std::vector<const char*> regen{"Regenerates 1% Life per second", "+100% Life Regeneration Speed"};
        auto spiritWith = [&](std::vector<const char*> extra) {
            std::vector<const char*> lines = regen;
            lines.insert(lines.end(), extra.begin(), extra.end());
            return rehan(nodes, lines, true).seethingSpiritDps;
        };
        const double plain = spiritWith({});
        const char* low = "+20% additional damage while at Low Life";
        const char* tide = "Non-Full Life state will be considered as Low Life";
        CHECK(spiritWith({low}) == Approx(plain));
        CHECK(spiritWith({"+20% additional damage at Full Life"}) == Approx(plain));
        CHECK(spiritWith({low, tide}) == Approx(plain * 1.2));
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {regen[0], regen[1], low, tide}}});
        nlohmann::json picked = nlohmann::json::array();
        for (const std::string& n : nodes) picked.push_back({{"name", n}, {"level", 1}});
        build["traits"] = {{"tree", "Seething_Silhouette"}, {"nodes", picked}};
        build["config"]["flags"] = {"always berserk"};
        build["config"]["flags_off"] = {"low life"};
        CHECK(calculateMainSkillDps(loadBuild(data, build)).seethingSpiritDps == Approx(plain));
    }
    // The Life consumed "recently" (4 s) reaches back across the cycle's parts (owner, 2026-11-09): Fury's Onslaught, 10%
    // of current Life consumed on each use. In Berserk's first 4 s the window holds the Berserk so far and the end of
    // the build-up before it, which consumes less, so the Berserk's own rate x 4 s overstates it. A line
    // whose threshold sits between the two is off.
    {
        const std::vector<std::string> nodes{"Seething Silhouette", "Fury's Onslaught"};
        const std::vector<const char*> lines{"Consumes 10% of current Life on skill use", "Regenerates 5% Life per second"};
        const SkillDpsResult r = rehan(nodes, lines);
        auto consumed = [&](const std::string& part) {
            for (const auto& row : r.sheet)
                if (row.name == "Missing Life (" + part + ")")
                    for (const auto& src : row.sources)
                        if (src.source == "Life consumed a second") return std::stod(src.value);
            return -1.0;
        };
        const double berserkRate = consumed("Berserk"), buildingRate = consumed("build-up");
        REQUIRE(berserkRate > buildingRate);
        REQUIRE(buildingRate > 0.0);
        const double lasts = r.berserkDuration, buildUpTime = r.rageBuildUp, maxLife = r.defences.maxLife;
        double window = 0.0;   // the window's Life at moments spread over Berserk, averaged
        constexpr int kSamples = 64;
        for (int i = 0; i < kSamples; ++i) {
            const double now = std::min(4.0, (i + 0.5) / kSamples * lasts);
            double left = 4.0 - now, amount = now * berserkRate;
            for (bool other = true; left > 0.0; other = !other) {
                const double take = std::min(left, other ? buildUpTime : lasts);
                amount += take * (other ? buildingRate : berserkRate);
                left -= take;
            }
            window += amount / kSamples;
        }
        const double own = berserkRate * 4.0;
        REQUIRE(own > window * 1.02);
        const std::string threshold = std::format("{:.2f}", (own + window) / 2.0 / maxLife * 100.0);
        const std::string line = "+20% additional damage if you have consumed more than " + threshold + "% of Max Life recently";
        std::vector<const char*> withLine = lines;
        withLine.push_back(line.c_str());
        CHECK(rehan(nodes, withLine).seethingSpiritDps == Approx(r.seethingSpiritDps).epsilon(0.002));
    }
    // Cruelty's stacks while Berserk (owner, 2026-11-09: from the chance and the attack rate): your 2.52 uses and the
    // Spirit's 1.764 casts a second each gain 2 on average, held 1 s here: 8.57 stacks, for you and the Spirit alike.
    {
        data.skills["Test Cruelty"] = {
            {"name", "Test Cruelty"}, {"tags", {"Aura", "Area", "Attack"}}, {"stats", nlohmann::json::object()},
            {"levels", {{{"level", 1},
                         {"text", {"Activates the Aura, you and allies within a certain area gain the following buff:",
                                   "+20% additional Attack Damage",
                                   "Gains 1 stack(s) of buffs upon defeating an enemy. +40% chance to gain 5 stack(s) of buffs "
                                   "when hitting an Elite",
                                   "2.5% additional Aura Effect per stack of the buff for 1 s. Stacks up to 40 time(s) (Not "
                                   "affected by Aura Effects)"}}}}}};
        auto withCruelty = [&](std::optional<double> stacks) {
            nlohmann::json build = attackBuild(false, false);
            build["skills"]["passive"] = {{{"name", "Test Cruelty"}, {"level", 1}}};
            build["traits"] = {{"tree", "Seething_Silhouette"},
                               {"nodes", {{{"name", "Seething Silhouette"}, {"level", 1}}, {{"name", "Fury's Onslaught"}, {"level", 1}}}}};
            build["config"]["flags"] = {"always berserk"};
            if (stacks) build["config"]["vars"]["test cruelty stacks"] = *stacks;
            return calculateMainSkillDps(loadBuild(data, build));
        };
        const SkillDpsResult computed = withCruelty({}), set = withCruelty(2.0 * (2.52 + 2.52 * 0.7));
        CHECK(computed.seethingSpiritDps == Approx(set.seethingSpiritDps));
        CHECK(computed.dps == Approx(set.dps));
        CHECK(computed.dps < withCruelty(40.0).dps);
    }
    // Lines whose group is not a number (a conversion, "physical>fire") are left alone by the Life swing's readers.
    CHECK_NOTHROW(rehan({"Seething Silhouette", "Ritual of Offering", "Self-damage", "Hysteria", "Life Rage"},
                        {"Converts 50% of Physical Damage to Fire Damage"}));
    // Hysteria's Rage for Life consumed (a Life cost of 10% of current Life on each use, Regain while you hit): it adds to
    // the build-up's Rage, so the build-up is shorter.
    {
        const std::vector<const char*> lines{"Consumes 10% of current Life on skill use", "+30% Life Regain"};
        const double plain = rehan({"Seething Silhouette"}, lines).rageBuildUp;
        const double faster = rehan({"Seething Silhouette", "Life Rage"}, lines).rageBuildUp;
        CHECK(faster < plain * 0.99);
    }
    // Warrior's "0.3% Attack Speed for every 1% of Life lost" reads the Life swing, and its speed reaches the Rage cycle
    // too: a second round runs the passes with the first round's Life, so the build-up is shorter than without it.
    {
        const char* speed = "0.3% Attack Speed for every 1% of Life lost";
        CHECK(parseModLine(speed).mods.at(0).per->var == "life lost");
        const std::vector<const char*> lines{"Consumes 10% of current Life on skill use", "+30% Life Regain"};
        std::vector<const char*> withSpeed = lines;
        withSpeed.push_back(speed);
        const double plain = rehan({"Seething Silhouette"}, lines).rageBuildUp;
        CHECK(rehan({"Seething Silhouette"}, withSpeed).rageBuildUp < plain * 0.97);
    }
    // Split Form: +2% Rage gained for every whole 40 of the Sheet's Max Life.
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Split Form"});
        const double steps = std::floor(r.defences.maxLife / 40.0);
        CHECK(r.rageBuildUp == Approx(100.0 / (19.8 * (1.0 + 0.02 * steps))));
    }
    // Rage Infusion with Ritual of Offering: +40% Rage gained (27.72 a second: 110.9 in 4 s, 4 whole stacks of 25, +20%
    // in the build-up; none while Berserk, which gains none). Disarmed only for Berserk's first 5 s, but the Spirit's casts
    // end it sooner (100 / 35.2 = 2.84 s), so you never attack in it.
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Ritual of Offering", "Rage Infusion"});
        const double up5 = 100.0 / (19.8 * 1.4), lasts = 100.0 / ritualDrain, up = lasts / (lasts + up5);
        CHECK(r.rageBuildUp == Approx(up5));
        CHECK(r.berserkDuration == Approx(lasts));
        CHECK(r.seethingSpiritDps == Approx(up * berserk * 1.4));
        CHECK(r.dps == Approx((1.0 - up) * building * 1.2 + up * berserk * 1.4));
    }
    // Disarmed for 5 s and then armed: Growing Anger (13 for each of the Spirit's 2.52 casts, twice on 40% Double Damage,
    // +40% Rage gained: 64.2 a second) outlasts the Spirit's 35.2 for the first 5 s; then your uses cost 10 each too
    // (25.2 a second more), 60.4 in all, and Berserk still never ends.
    CHECK(rehan({"Seething Silhouette", "Ritual of Offering", "Rage Infusion", "Growing Anger"}).berserkUptime == Approx(1.0));
    // Only the main skill (tlidb: "Main Melee Attack Skills"; owner): a Mobility main skill, or a Spell main skill with a
    // Melee Attack ticked for Full DPS, gives no Spirit.
    {
        auto withMain = [&](const char* main, const char* other) {
            nlohmann::json build = attackBuild(false, false);
            build["skills"]["main"] = main;
            build["skills"]["active"] = nlohmann::json::array({{{"name", main}}, {{"name", other}, {"full_dps", true}}});
            build["traits"] = {{"tree", "Seething_Silhouette"},
                               {"nodes", {{{"name", "Seething Silhouette"}, {"level", 1}}, {{"name", "Ritual of Offering"}, {"level", 1}}}}};
            return calculateMainSkillDps(loadBuild(data, build));
        };
        CHECK(!withMain("Test Leap", "Test Strike").seethingSpirit);
        CHECK(!withMain("Test Rot", "Test Strike").seethingSpirit);
        CHECK(withMain("Test Strike", "Test Leap").seethingSpiritSkill == "Test Strike");
    }
    // The Spirit's own Sheet starts with its group: the skill it casts.
    {
        const SkillDpsResult r = rehan({"Seething Silhouette", "Ritual of Offering"});
        REQUIRE(r.seethingSpirit);
        CHECK(r.seethingSpiritSkill == "Test Strike");
        REQUIRE(!r.seethingSpirit->sheet.empty());
        CHECK(r.seethingSpirit->sheet.front().name == "Skill cast");
        CHECK(r.seethingSpirit->sheet.front().value == "Test Strike");
    }
}

// The Seething Spirit cannot cast Gale Slash: it needs movement, so only you cast it (owner, 2026-12-04). Its card has no
// Mobility tag, so the same Melee Attack card under another name has a Spirit and under Gale Slash's has none.
TEST_CASE("Seething Silhouette: the Seething Spirit never casts Gale Slash (owner, 2026-12-04)") {
    GameData data = seethingSilhouetteData();
    nlohmann::json gale = data.skills["Test Strike"];
    gale["name"] = "Gale Slash";
    data.skills["Gale Slash"] = gale;
    auto rehan = [&](const char* main) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = main;
        build["skills"]["active"][0]["name"] = main;
        build["traits"] = {{"tree", "Seething_Silhouette"},
                           {"nodes", {{{"name", "Seething Silhouette"}, {"level", 1}}, {{"name", "Fury's Onslaught"}, {"level", 1}}}}};
        build["config"]["flags"] = {"always berserk"};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const SkillDpsResult strike = rehan("Test Strike");
    REQUIRE(strike.seethingSpirit);
    CHECK(strike.seethingSpiritDps > 0.0);
    const SkillDpsResult r = rehan("Gale Slash");
    CHECK(!r.seethingSpirit);
    CHECK(r.seethingSpiritDps == 0.0);
    CHECK(r.dps > 0.0);
}

TEST_CASE("Seething Silhouette's Life swing: restores on inflicting Numbed, the Spirit's Life costs from its arrival (owner, 2026-12-04)") {
    GameData data = seethingSilhouetteData();
    auto rehan = [&](std::vector<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["traits"] = {{"tree", "Seething_Silhouette"},
                           {"nodes", {{{"name", "Seething Silhouette"}, {"level", 1}}, {{"name", "Fury's Onslaught"}, {"level", 1}}}}};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    auto row = [](const SkillDpsResult& r, const std::string& part, const char* source) {
        for (const auto& row : r.sheet)
            if (row.name == "Missing Life (" + part + ")") {
                if (!source) return std::stod(row.value);
                for (const auto& src : row.sources)
                    if (src.source == source) return std::stod(src.value);
            }
        return -1.0;
    };
    const char* consume = "Consumes 10% of current Life on skill use";
    const char* regen = "Regenerates 5% Life per second";
    const char* lightning = "Converts 100% of Physical Damage to Lightning Damage";
    const char* numb = "Inflicts Numbed when dealing Hit Lightning Damage";
    const char* restore = "When inflicting Numbed, restores 3% Missing Life and Energy Shield. Interval: 0.2 s";
    // Backup Power's restore: 3% of the missing Life at each hit that inflicts Numbed, at most once every 0.2 s. Less Life
    // missing in both parts; nothing without Numbed.
    REQUIRE(parseModLine(restore).ok);
    CHECK_FALSE(parseModLine(restore).inert);
    const SkillDpsResult numbing = rehan({consume, regen, lightning, numb});
    const SkillDpsResult restored = rehan({consume, regen, lightning, numb, restore});
    REQUIRE(row(numbing, "Berserk", nullptr) > 1.0);
    CHECK(row(restored, "Berserk", nullptr) < row(numbing, "Berserk", nullptr) * 0.95);
    CHECK(row(restored, "build-up", nullptr) < row(numbing, "build-up", nullptr) * 0.95);
    const SkillDpsResult noNumb = rehan({consume, regen, lightning});
    CHECK(row(rehan({consume, regen, lightning, restore}), "Berserk", nullptr) == Approx(row(noNumb, "Berserk", nullptr)));
    // Fury's Onslaught's Spirit arrives 0.9 s into Berserk: its casts take Life from then, as they cost Rage. Berserk's
    // Life consumed a second, over 10% of its average Life, is your uses and the Spirit's casts for the share of
    // Berserk it is out.
    const SkillDpsResult r = rehan({consume, regen});
    REQUIRE(r.seethingSpirit);
    REQUIRE(r.berserkDuration > 0.9);
    REQUIRE(r.berserkParts);
    const double uses = r.berserkParts->berserk->castsPerSecond, spirit = r.berserkParts->spirit->castsPerSecond;
    const double life = r.defences.maxLife * (1.0 - row(r, "Berserk", nullptr) / 100.0);
    const double share = (r.berserkDuration - 0.9) / r.berserkDuration;
    CHECK(row(r, "Berserk", "Life consumed a second") / (0.1 * life) == Approx(uses + spirit * share).epsilon(0.04));
}

TEST_CASE("Seething Silhouette: the Seething Spirit continues your combo (owner's clip, 2026-12-04)") {
    const GameData data = seethingSilhouetteData();
    auto rehan = [&](const char* main) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = main;
        build["skills"]["active"][0]["name"] = main;
        build["traits"] = {{"tree", "Seething_Silhouette"},
                           {"nodes", {{{"name", "Seething Silhouette"}, {"level", 1}}, {{"name", "Fury's Onslaught"}, {"level", 1}}}}};
        build["config"]["flags"] = {"always berserk"};
        return calculateMainSkillDps(loadBuild(data, build));
    };
    auto shared = [](const SkillDpsResult& r) -> std::optional<std::pair<double, double>> {
        const auto it = r.breakdown.sections.find("Combo");
        if (it == r.breakdown.sections.end()) return std::nullopt;
        static const std::regex kLine(R"(your combo damage x([\d.]+), its x([\d.]+))");
        for (const std::string& line : it->second)
            if (std::smatch m; std::regex_search(line, m, kLine)) return std::pair{std::stod(m[1].str()), std::stod(m[2].str())};
        return std::nullopt;
    };
    // One sequence for both: the Spirit takes some of your stages, so your combo deals less and its more. Fury's Onslaught's
    // "+X% additional damage dealt by the player" stays on your hits, so the Spirit's gain is not your loss.
    const SkillDpsResult combo = rehan("Test Combo");
    REQUIRE(combo.seethingSpirit);
    const auto f = shared(combo);
    REQUIRE(f);
    CHECK(f->first < 1.0);
    CHECK(f->second > 1.0);
    CHECK(combo.dps > 0.0);
    // A skill with no combo is as before.
    CHECK(!shared(rehan("Test Strike")));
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
    // Config "feline stimulant stacks" sets them (owner, 2026-12-05: 0 with no way to trigger the main skill).
    CHECK(skillWith("Test Strike", {feline}, {{"feline stimulant stacks", 0}}).dps == Approx(plain));
    CHECK(skillWith("Test Strike", {feline, "+8% additional Attack Damage when having Feline Stimulant"},
                    {{"feline stimulant stacks", 0}}).dps == Approx(plain));
    CHECK(skillWith("Test Strike", {feline}, {{"feline stimulant stacks", 2}}).dps == Approx(plain * std::pow(1.05, 2)));
    // Pure Heart: 5 stacks.
    CHECK(skillWith("Test Strike", {"Gains 1 stack of Pure Heart when using an Attack Mobility Skill"}).dps ==
          Approx(plain * std::pow(1.05, 5)));
    // Config "pure heart stacks" sets them (owner, 2026-12-04), up to the max; unset is the max.
    const char* pure = "Gains 1 stack of Pure Heart when using an Attack Mobility Skill";
    CHECK(skillWith("Test Strike", {pure}, {{"pure heart stacks", 2}}).dps == Approx(plain * std::pow(1.05, 2)));
    CHECK(skillWith("Test Strike", {pure}, {{"pure heart stacks", 0}}).dps == Approx(plain));
    CHECK(skillWith("Test Strike", {pure, "+1 Max Pure Heart Stacks"}, {{"pure heart stacks", 9}}).dps == Approx(plain * std::pow(1.05, 6)));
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

// Owner, 2026-11-26 (Thunder Spike on Rhythm beside Thunder Slash): a skill only a trigger casts fills no Mercury Pts but
// is affected by Realm: with Full DPS it takes the uptime the attack you use keeps up; on its own Realm never comes.
TEST_CASE("Rosa's Realm of Mercury: a triggered skill fills no Pts but takes the others' uptime") {
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {"Adds 50 - 50 Lightning Damage", "Gains Mystic Mercury",
                                         "Upon reaching max Mercury Pts, Mystic Mercury becomes Realm of Mercury. Realm of Mercury "
                                         "consumes 30 Mercury Pts every second. When Mercury Pt is 0, Realm of Mercury becomes Mystic "
                                         "Mercury again"}}});
    build["skills"]["active"].push_back(
        {{"name", "Test Shot"}, {"full_dps", true},
         {"supports", {{{"name", "Test Canvas (Noble)"}, {"stars", 1},
                        {"lines", {"Triggers the supported skill on the closest enemy within 20m every 0.25s."}}}}}});
    const FullDpsResult full = calculateFullDps(attackData(), build);
    REQUIRE(full.parts.size() == 2);
    const SkillDpsResult& strike = full.parts[0].result;
    const SkillDpsResult& shot = full.parts[1].result;
    REQUIRE(strike.realmUptime > 0.0);
    CHECK(!strike.realmByTrigger);
    CHECK(shot.realmByTrigger);
    CHECK(shot.castsPerSecond == Approx(4.0));   // faster than the Strike: alone it would keep Realm up longer
    CHECK(shot.realmUptime == Approx(strike.realmUptime));
    CHECK(shot.mercuryPtsHeld == Approx(strike.mercuryPtsHeld));
    // As the main skill, with nothing used by hand: no Pts, no Realm.
    nlohmann::json alone = build;
    alone["skills"]["main"] = "Test Shot";
    alone["skills"]["active"].erase(0);
    const SkillDpsResult solo = calculateMainSkillDps(loadBuild(attackData(), alone));
    CHECK(solo.realmByTrigger);
    CHECK(solo.realmUptime == 0.0);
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
    // Born to Cleanse (owner, 2026-11-22): Mystic Mercury stays inside Realm at 40% effect, so each attack still grants
    // 4 Pts there: Realm drains 20 - 4 x attacks/s, and never ends once that reaches 0.
    const char* retain = "Mystic Mercury still exists when it becomes Realm of Mercury and retains 40% effect";
    const auto [l0, l1, l2, l3] = std::array{*rosa.begin(), *(rosa.begin() + 1), *(rosa.begin() + 2), *(rosa.begin() + 3)};
    const SkillDpsResult retained = skillWith("Test Strike", {l0, l1, l2, l3, retain});
    REQUIRE(retained.castsPerSecond < 5.0);
    const double realmSeconds = 100.0 / (20.0 - 4.0 * retained.castsPerSecond);
    CHECK(retained.realmUptime == Approx(realmSeconds / (realmSeconds + 10.0 / retained.castsPerSecond)).epsilon(0.05));
    CHECK(skillWith("Test Strike", {l0, l1, l2, l3, retain, "+500% Attack Speed"}).realmUptime == Approx(1.0));
    // Inside Realm its effects keep 40%, but a "While Mystic Mercury is active" line is not one of them: it counts in
    // full while Mystic Mercury exists, all of Realm with Born to Cleanse, none of it without (owner, 2026-11-22).
    const nlohmann::json inRealm = {{"realm of mercury uptime", 100.0}};
    const char* gains = "Mystic Mercury gains an additional effect: +25% additional Elemental Damage";
    const char* whileActive = "While Mystic Mercury is active, +20% additional Elemental Damage";
    CHECK(skillWith("Test Strike", {l0, l1, retain, gains}, inRealm).dps ==
          Approx(skillWith("Test Strike", {l0, l1, retain, "+10% additional Elemental Damage"}, inRealm).dps));
    CHECK(skillWith("Test Strike", {l0, l1, retain, whileActive}, inRealm).dps ==
          Approx(skillWith("Test Strike", {l0, l1, retain, "+20% additional Elemental Damage"}, inRealm).dps));
    const double gone = skillWith("Test Strike", {l0, l1}, inRealm).dps;
    CHECK(skillWith("Test Strike", {l0, l1, whileActive}, inRealm).dps == Approx(gone));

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

    // Without Trinity it is the Elemental type the skill deals most of, after conversion: a Physical weapon attack all
    // converted to Cold (Frost Spike; GRosa2's clip, 2026-11-24) takes Cold Infiltration, not Lightning.
    const char* infiltration = "Mercury Baptism inflicts an Infiltration Effect of the same type as the highest recorded damage. If the "
                               "highest recorded damage type is Fire, it inflicts Fire Infiltration. If the highest recorded damage "
                               "type is Lightning, it inflicts Lightning Infiltration. If the highest recorded damage type is Cold, "
                               "it inflicts Cold Infiltration";
    const char* cold = "Converts 100% of Physical Damage to Cold Damage";
    const double coldWithout = skillWith("Test Strike", {cold, "Gains Mystic Mercury", realm, baptism}, fullRealm).dps;
    const SkillDpsResult coldWith = skillWith("Test Strike", {cold, "Gains Mystic Mercury", realm, baptism, infiltration}, fullRealm);
    CHECK(coldWith.dps == Approx(coldWithout * 1.13));
    // Unconverted Physical deals no Elemental damage: Lightning Infiltration, which its hits do not take.
    CHECK(skillWith("Test Strike", {"Gains Mystic Mercury", realm, baptism, infiltration}, fullRealm).dps ==
          Approx(skillWith("Test Strike", {"Gains Mystic Mercury", realm, baptism}, fullRealm).dps));
}

TEST_CASE("Rosa's Realm of Mercury: +2% per 10% Unsealed Max Mana follows the Mana held (owner, 2026-11-24)") {
    const char* realm = "Upon reaching max Mercury Pts, Mystic Mercury becomes Realm of Mercury. Realm of Mercury consumes 30 Mercury Pts "
                        "every second. When Mercury Pt is 0, Realm of Mercury becomes Mystic Mercury again";
    const char* retain = "Mystic Mercury still exists when it becomes Realm of Mercury and retains 40% effect";
    const char* slower = "- 30% additional Mana restoration for Realm of Mercury";
    CHECK_FALSE(parseModLine(slower).inert);
    auto held = [](const SkillDpsResult& r) {
        for (const std::string& l : r.breakdown.sections.at("Realm of Mercury"))
            if (const auto at = l.find("% of Unsealed Max Mana held in Realm"); at != std::string::npos)
                return std::stod(l.substr(l.rfind(' ', at) + 1));
        return -1.0;
    };
    // Mystic's 10 attacks take all the Mana; Realm's attacks restore 15% each: 15, 30, ... 90%, then full.
    const SkillDpsResult plain = skillWith("Test Strike", {"Adds 50 - 50 Lightning Damage", "Gains Mystic Mercury", realm});
    const double attacks = 100.0 / 30.0 * plain.castsPerSecond;
    double sum = 0.0;
    for (double k = 1.0, left = attacks; left > 0.0; k += 1.0, left -= 1.0) sum += std::min(100.0, 15.0 * k) * std::min(1.0, left);
    CHECK(held(plain) == Approx(sum / attacks).epsilon(0.03));
    // Born to Cleanse: 15% x 0.7 less Mystic's retained 4% of Mana is 6.5% an attack (the clip's 16 of 246).
    const SkillDpsResult slow = skillWith("Test Strike", {"Adds 50 - 50 Lightning Damage", "Gains Mystic Mercury", realm, retain, slower});
    CHECK(held(slow) < held(plain));
    // Never out of Realm: full Mana, 10 steps of 2% whatever share of Max Mana is sealed (the sheet at 50% and 70%).
    const nlohmann::json inRealm = {{"realm of mercury uptime", 100.0}};
    CHECK(held(skillWith("Test Strike", {"Adds 50 - 50 Lightning Damage", "Gains Mystic Mercury", realm, slower}, inRealm)) == Approx(100.0));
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

    // Charge Forward: +18% Overload Effect for every whole 5 Command; 21 Command a second averages 18.3, three steps,
    // and through the fight (its 0.1 s ticks) it now and then reaches 20, a fourth (2026-11-10): a little over three.
    const char* command = "+ 21 Command per second";
    const double chargeForward = dps(with({program, defeated, command, "+18% Overload Effect for every 5 Command owned, up to +180%"}));
    const double withoutIt = dps(with({program, defeated, command})) / 1.6;
    CHECK(chargeForward > withoutIt * (1 + 0.6 * 1.54));
    CHECK(chargeForward == Approx(withoutIt * (1 + 0.6 * 1.54)).epsilon(0.005));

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
    CHECK(supported("Summon Spider Tank", "Quick Decision") == Approx(tank * 11 / 9));   // 1.43 x 1.245 = 1.78 a second: 9 ticks of 1/15 s, not 11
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
    CHECK(dps(troopBuild("Summon Machine Guard", veteran)) == Approx(dps(troopBuild("Summon Machine Guard", overloaded)) * 11 / 9));   // 1.72 a second: 9 ticks, not 11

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
          Approx(guard4 * 2 * 11 / 9));   // 1.72 a second: 9 ticks of 1/15 s, not 11
    // Summon Spider Tank's own "+3% additional Spider Tank Damage for every Spider Tank summoned by this skill": 4 tanks.
    nlohmann::json noTanks = troopBuild("Summon Spider Tank");
    noTanks["config"]["vars"]["troops summoned"] = 0;
    CHECK(dps(troopBuild("Summon Spider Tank")) == Approx(dps(noTanks) * 1.12));

    // Radiation Field: +8% additional damage for every Aura affecting you, and your minions for those affecting them.
    nlohmann::json guard = troopBuild("Summon Machine Guard", {"+8% additional damage for every Aura affecting you and your Minions"});
    guard["config"]["vars"]["auras"] = 2;
    CHECK(dps(guard) == Approx(dps(troopBuild("Summon Machine Guard")) * 1.16));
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
    // Towering Mountains at speed multiplier m takes round(1.2 / m) + round(11.8 / m) + ceil(26 / m) + 7 frames (owner adopted
    // 2026-11-12, ASSUMED fit of the Rock Magus clips): 1 + 12 + 26 + 7 = 46 frames with no bonus, 30 / 46 a second under
    // Tango (no Gold Rush).
    CHECK(said(magus("Summon Rock Magus", {merge, gain, tango}, {{"breeze stacks", 0}}, {"merged magus uses empower"}),
               "Towering Mountains: 0.652 a second"));
    // The clips it matches (2026-11-10 and 2026-11-12): Attack Speed bonus, additional Attack Speed, measured frames.
    // Not here: +263% with +24% additional (x4.50) measured 17 frames; the fit gives 16, its one miss of 20.
    struct Clip { int bonus, additional, frames; };
    const Clip clips[] = {{48, 0, 34},   {58, 0, 32},   {100, 0, 27},  {106, 0, 27},  {112, 0, 27}, {118, 0, 25},  {122, 0, 25},
                          {163, 0, 21},  {6, 0, 44},    {25, 0, 38},   {35, 0, 37},   {141, 24, 20}, {148, 24, 20}, {148, 33, 19},
                          {169, 24, 19}, {183, 24, 18}, {226, 24, 17}, {248, 24, 17}, {307, 24, 15}};
    for (const Clip& c : clips) {
        CAPTURE(c.bonus, c.additional, c.frames);
        const std::string speedLine = std::format("+{}% Minion Attack Speed", c.bonus);
        const std::string moreLine = std::format("+{}% additional Minion Attack Speed", c.additional);
        std::vector<const char*> lines{merge, gain, tango, speedLine.c_str()};
        if (c.additional > 0) lines.push_back(moreLine.c_str());
        CHECK(said(magus("Summon Rock Magus", lines, {{"breeze stacks", 0}}, {"merged magus uses empower"}),
                   std::format("Towering Mountains: {:.3g} a second", 30.0 / c.frames)));
    }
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

// Youga, The Ultimate One's Stasis Vault branch (owner, 2026-11-10): while Stasis Vault is up, a Clockwork Core skill's
// Projectiles Recall once at its edge (+1 a Jump with I Will Hunt You Down) and hit the dummy again on the way back.
TEST_CASE("Stasis Vault: Recalled Projectiles hit again; Recall count, Penetration bonus, Cast Speed and Centralization") {
    const GameData& data = gameData();
    auto run = [&](std::initializer_list<const char*> picks, bool vault, const nlohmann::json& vars = nlohmann::json::object()) {
        nlohmann::json build = youga();
        build["traits"]["nodes"] = {{{"name", "I Am the Ultimate One"}, {"level", 1}}};
        for (const char* p : picks) build["traits"]["nodes"].push_back({{"name", p}, {"level", 5}});
        auto& flags = build["config"]["flags"];
        if (vault) flags.push_back("stasis vault active");
        for (const auto& [k, v] : vars.items()) build["config"]["vars"][k] = v;
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const char* grasp = "I Hold All in My Grasp";
    const char* hunt = "I Will Hunt You Down";
    const char* claim = "I Come to Claim My Due";

    // One Recall, at +28% additional damage for Recalled Projectiles; nothing while the vault is down.
    const SkillDpsResult down = run({grasp}, false), up = run({grasp}, true);
    CHECK(up.hitsPerCast == Approx(down.hitsPerCast * (1.0 + 1.28)));
    CHECK(run({}, true).hitsPerCast == Approx(down.hitsPerCast));   // no Spacetime Dictator, no Stasis Vault

    // I Will Hunt You Down: +1 Recall a Jump (up to +2), +45% a Penetration (up to +180%), -50% Cast Speed while up.
    const SkillDpsResult huntDown = run({grasp, hunt}, false, {{"jumps", 1}, {"projectile penetrations", 2}});
    const SkillDpsResult huntUp = run({grasp, hunt}, true, {{"jumps", 1}, {"projectile penetrations", 2}});
    CHECK(huntUp.hitsPerCast == Approx(huntDown.hitsPerCast * (1.0 + 2.0 * 1.28 * 1.9)));
    CHECK(huntUp.castsPerSecond < huntDown.castsPerSecond);
    CHECK(run({grasp, hunt}, true, {{"jumps", 5}, {"projectile penetrations", 9}}).hitsPerCast ==
          Approx(huntDown.hitsPerCast * (1.0 + 3.0 * 1.28 * 2.8)));

    // I Come to Claim My Due: +1% additional Clockwork Core Damage a Centralization stack (and +0.5% Projectile Speed,
    // which this build's per-Projectile-Speed lines read too); a busy build holds all 54.
    const double none = run({grasp, claim}, true, {{"centralization stacks", 0}}).hitDps;
    CHECK(run({grasp, claim}, true, {{"centralization stacks", 10}}).hitDps >= Approx(none * 1.10));
    CHECK(run({grasp, claim}, true).hitDps == Approx(run({grasp, claim}, true, {{"centralization stacks", 54}}).hitDps));
    CHECK(run({grasp, claim}, true, {{"centralization stacks", 54}}).hitDps > run({grasp, claim}, true, {{"centralization stacks", 53}}).hitDps);

    // Only "+N Penetration(s)" lines count as Penetrations; Psionic Missile's card rules out Recall.
    const ParseResult pen = parseModLine("+2 Penetration for this skill", "test");
    REQUIRE(pen.ok);
    CHECK(pen.mods.at(0).stat == "ProjectilePenetrations");
    CHECK(loadBuild(data, [&] {
              nlohmann::json b = youga();
              b["skills"]["main"] = "Psionic Missile";
              b["skills"]["active"][0]["name"] = "Psionic Missile";
              return b;
          }()).main.projectiles.cannotRecall);
}

// The Ultimate One's Chains of Enslavement branch (owner, 2026-11-10): on one linked dummy the transferred share of the
// damage is dealt to it again; +100% transferred damage a link below the max (6 with Threads), so one link gets +500%;
// the dummy is an Elite, so every hit on it gives Governance.
TEST_CASE("Chains of Enslavement: transferred damage on one dummy, Threads of Causality and Governance") {
    const GameData& data = gameData();
    auto run = [&](std::initializer_list<const char*> picks, bool linked, const nlohmann::json& vars = nlohmann::json::object()) {
        nlohmann::json build = youga();
        build["traits"]["nodes"] = {{{"name", "I Am the Ultimate One"}, {"level", 1}}};
        for (const char* p : picks) build["traits"]["nodes"].push_back({{"name", p}, {"level", 5}});
        if (linked) build["config"]["flags"].push_back("chains of enslavement linked");
        for (const auto& [k, v] : vars.items()) build["config"]["vars"][k] = v;
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const char* destiny = "I Arrive Alongside Destiny";
    const char* threads = "I Gather the Threads of Causality";
    const char* command = "I Command All";

    // Spacetime Conqueror alone: 12% transferred, so +12%; nothing while the dummy is not linked.
    const double free = run({destiny}, false).hitDps;
    CHECK(run({destiny}, true).hitDps == Approx(free * 1.12));
    // Threads: 18%, +100% a link below 6: one link x(1 + 0.18 x 6), three x(1 + 0.18 x 4), all six x1.18.
    CHECK(run({destiny, threads}, true).hitDps == Approx(free * (1.0 + 0.18 * 6.0)));
    CHECK(run({destiny, threads}, true, {{"chains linked enemies", 3}}).hitDps == Approx(free * (1.0 + 0.18 * 4.0)));
    CHECK(run({destiny, threads}, true, {{"chains linked enemies", 6}}).hitDps == Approx(free * 1.18));
    // I Command All: +1% additional Clockwork Core Damage a Governance stack; a busy build holds all 36.
    const double none = run({destiny, command}, true, {{"governance stacks", 0}}).hitDps;
    CHECK(run({destiny, command}, true, {{"governance stacks", 10}}).hitDps == Approx(none * 1.10));
    CHECK(run({destiny, command}, true).hitDps == Approx(none * 1.36));
}

// Gemma's Flame of Pleasure (owner, 2026-11-10; docs/review/gemma-traits-questions.md): Purgatory follows you, so the
// dummy is in it while it is up; a pass inside and one outside are blended by its uptime.
TEST_CASE("Purgatory: damage taken inside it, its uptime, Infernal Damnation, Banquet of Bliss and its Scorch") {
    const GameData& data = gameData();
    auto build = [&](std::initializer_list<const char*> picks, const nlohmann::json& vars) {
        nlohmann::json b = youga();
        b["traits"] = {{"tree", "Flame_of_Pleasure"}, {"nodes", {{{"name", "Flame of Pleasure"}, {"level", 5}}}}};
        for (const char* p : picks) b["traits"]["nodes"].push_back({{"name", p}, {"level", 5}});
        for (const auto& [k, v] : vars.items()) b["config"]["vars"][k] = v;
        return b;
    };
    auto run = [&](std::initializer_list<const char*> picks, const nlohmann::json& vars = nlohmann::json::object()) {
        return calculateMainSkillDps(loadBuild(data, build(picks, vars)));
    };
    // +76% additional damage taken inside; the default uptime blends the two passes.
    const double in = run({}, {{"purgatory uptime", 100}}).hitDps, out = run({}, {{"purgatory uptime", 0}}).hitDps;
    CHECK(in == Approx(out * 1.76));
    CHECK(run({}, {{"purgatory uptime", 50}}).hitDps == Approx((in + out) / 2.0));
    const double alone = run({}).hitDps;
    CHECK(alone >= out);
    CHECK(alone <= in);
    // Groaning Echo: a second charge and +2 s, so it is up longer.
    CHECK(run({"Groaning Echo"}).hitDps >= alone);
    // Infernal Damnation: +10% a whole second inside it (time-weighted).
    const double ramp0 = run({"Infernal Damnation"}, {{"purgatory uptime", 100}, {"purgatory seconds", 0}}).hitDps;
    CHECK(run({"Infernal Damnation"}, {{"purgatory uptime", 100}, {"purgatory seconds", 2}}).hitDps == Approx(ramp0 * 1.2));
    // Banquet of Bliss: -30% only within 1 m of the dummy (Config, 4 m unless set), and the dummy Scorched inside it.
    const double far = run({"Banquet of Bliss"}, {{"purgatory uptime", 100}}).hitDps;
    CHECK(run({"Banquet of Bliss"}, {{"purgatory uptime", 100}, {"metres from the dummy", 0.5}}).hitDps == Approx(far * 0.7));
    const BuildState banquet = loadBuild(data, build({"Banquet of Bliss"}, nlohmann::json::object()));
    CHECK(std::ranges::find(banquet.curses, "Scorch") != banquet.curses.end());
    // Dress Licker: Physical taken as Fire inside it.
    const ParseResult licker = parseModLine("Converts 100% of Physical Damage taken by enemies within the range of Purgatory to Fire Damage", "test");
    REQUIRE(licker.ok);
    CHECK(licker.mods.at(0).stat == "PhysicalTakenAsFire");
}

// Gemma's Ice-Fire Fusion (owner, 2026-11-10; docs/review/gemma-traits-questions.md 8-12): Frostfire Rampage's pass and
// the one outside it are blended by its uptime (duration over a cycle of max(cooldown, duration + 5 casts) and half a
// cast); Ice-Fire Radiance falls off to 0 over 3 s after each end; Ice to Blaze fixes a Frostbitten enemy's Fire
// Resistance, which only your Penetration lowers.
TEST_CASE("Frostfire Rampage: its uptime, Restless Ice-Fire, Ice-Fire Radiance's falloff and Ice to Blaze") {
    const GameData& data = gameData();
    auto build = [&](std::initializer_list<const char*> picks, const nlohmann::json& vars) {
        nlohmann::json b = youga();
        b["traits"] = {{"tree", "Ice-Fire_Fusion"}, {"nodes", {{{"name", "Ice-Fire Fusion"}, {"level", 5}}}}};
        for (const char* p : picks) b["traits"]["nodes"].push_back({{"name", p}, {"level", 5}});
        for (const auto& [k, v] : vars.items()) b["config"]["vars"][k] = v;
        return b;
    };
    auto run = [&](std::initializer_list<const char*> picks, const nlohmann::json& vars = nlohmann::json::object()) {
        return calculateMainSkillDps(loadBuild(data, build(picks, vars)));
    };
    // +33% additional Fire and Cold Damage during it (the build deals Cold).
    const double in = run({}, {{"frostfire rampage uptime", 100}}).hitDps, out = run({}, {{"frostfire rampage uptime", 0}}).hitDps;
    CHECK(in == Approx(out * 1.33));
    CHECK(run({}, {{"frostfire rampage uptime", 25}}).hitDps == Approx(out + (in - out) * 0.25));
    // Worked out: the Artificial Moon halves the 10 s cooldown, so the 5 casts after each end set the cycle.
    const SkillDpsResult alone = run({});
    CHECK(alone.hitDps > out);
    CHECK(alone.hitDps < in);
    const auto rampage = std::ranges::find_if(alone.chanceStates, [](const ChanceState& c) { return c.var == "frostfire rampage up"; });
    REQUIRE(rampage != alone.chanceStates.end());
    const double cycle = 1.0 / rampage->eventsPerSecond;
    CHECK(cycle == Approx(rampage->seconds + 5.5 / alone.castsPerSecond));
    CHECK(rampage->held == Approx(rampage->seconds / cycle));
    CHECK(alone.hitDps == Approx(out + (in - out) * rampage->held));
    // Restless Ice-Fire: +24% Elemental Penetration during it.
    CHECK(run({"Restless Ice-Fire"}, {{"frostfire rampage uptime", 100}}).hitDps > in);
    CHECK(run({"Restless Ice-Fire"}, {{"frostfire rampage uptime", 0}}).hitDps == Approx(out));
    // Ice-Fire Radiance: +100% at the end, the share left as "frostfire radiance" (%); -50% duration shortens Rampage.
    CHECK(run({"Ice-Fire Radiance"}, {{"frostfire rampage uptime", 0}, {"frostfire radiance", 50}}).hitDps == Approx(out * 1.5));
    const SkillDpsResult radiance = run({"Ice-Fire Radiance"});
    CHECK(radiance.hitDps > run({"Ice-Fire Radiance"}, {{"frostfire radiance", 0}}).hitDps);
    const auto falling = std::ranges::find_if(radiance.chanceStates, [](const ChanceState& c) { return c.var == "frostfire radiance"; });
    REQUIRE(falling != radiance.chanceStates.end());
    CHECK(falling->interval == Approx(3.0));
    const auto shorter = std::ranges::find_if(radiance.chanceStates, [](const ChanceState& c) { return c.var == "frostfire rampage up"; });
    REQUIRE(shorter != radiance.chanceStates.end());
    CHECK(shorter->seconds == Approx(rampage->seconds - 2.5));   // 5 s x (1 + Skill Effect Duration - 50%), added
    // Ice to Blaze: a Frostbitten enemy's Fire Resistance is -5% whatever its own (Mia's Sage build deals Fire; the
    // Youga fixture can only deal Cold); without Frostbite its own counts.
    std::ifstream file(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
    const nlohmann::json mia = nlohmann::json::parse(file);
    auto blaze = [&](double res, bool frostbitten) {
        nlohmann::json b = mia;
        b["traits"] = {{"tree", "Ice-Fire_Fusion"}, {"nodes", {{{"name", "Ice-Fire Fusion"}, {"level", 5}}, {{"name", "Ice to Blaze"}, {"level", 5}}}}};
        b["config"]["vars"]["frostfire rampage uptime"] = 0;
        b["config"]["enemy"]["resistance"] = res;
        if (frostbitten) b["config"]["flags"].push_back("frostbitten");
        return calculateMainSkillDps(loadBuild(data, b)).dps;
    };
    CHECK(blaze(60, true) == Approx(blaze(30, true)));
    CHECK(blaze(60, false) < blaze(30, false) * 0.8);
    CHECK(blaze(30, true) > blaze(30, false));
}

// Gemma's Frostbitten Heart (owner, 2026-11-10; docs/review/gemma-frostbitten-heart-questions.md): Glacial Night's
// Condensed Frost, +0.35% additional Cold Damage taken a point of the dummy's actual Frostbite Rating past 120, up to
// +28%, doubled with its +100% effect; the Artificial Moon's +10 Max Frostbite Rating.
TEST_CASE("Condensed Frost: Cold Damage taken past 120 Frostbite Rating, its effect, and the +10 rating") {
    const GameData& data = gameData();
    auto run = [&](std::initializer_list<const char*> picks, std::initializer_list<const char*> lines) {
        nlohmann::json b = youga();
        b["traits"] = {{"tree", "Frostbitten_Heart"}, {"nodes", {{{"name", "Frostbitten Heart"}, {"level", 5}}}}};
        for (const char* p : picks) b["traits"]["nodes"].push_back({{"name", p}, {"level", 5}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        b["config"]["flags"].push_back("frostbitten");
        return calculateMainSkillDps(loadBuild(data, b));
    };
    const ParseResult moon = parseModLine("+10 Max Frostbite Rating and +50% additional Cold Pulse Skill Area", "test");
    REQUIRE(moon.ok);
    CHECK(moon.mods.at(0).stat == "FrostbiteRating");
    CHECK(moon.mods.at(0).value == 10.0);
    // A rating past 120 (Deepfreeze lets it reach 200): 0.35% a point, x2.
    const SkillDpsResult plain = run({"Deepfreeze"}, {"+30 to Max Frostbite Rating"});
    const SkillDpsResult condensed = run({"Deepfreeze", "Glacial Night"}, {"+30 to Max Frostbite Rating"});
    REQUIRE(plain.frostbiteRating > 120.0);
    REQUIRE(plain.frostbiteRating < 200.0);
    const double expected = std::min(28.0, 0.35 * (plain.frostbiteRating - 120.0)) * 2.0;
    CHECK(condensed.hitDps == Approx(plain.hitDps * (1.0 + expected / 100.0)));
    // Capped at +28% before the effect: +56%.
    const SkillDpsResult most = run({"Deepfreeze", "Glacial Night"}, {"+200 to Max Frostbite Rating"});
    CHECK(most.frostbiteRating == Approx(200.0));
    CHECK(most.hitDps == Approx(run({"Deepfreeze"}, {"+200 to Max Frostbite Rating"}).hitDps * 1.56));
    // At 120 or less, nothing.
    CHECK(run({"Glacial Night"}, {}).hitDps == Approx(run({}, {}).hitDps));
}

// Selena's Sing with the Tide (owner, 2026-11-10; docs/review/selena-sing-with-the-tide-questions.md 1-5): Bard unless
// Config "loud song". In Bard a non-Channeled Spell is cast by Bard Song: a stack every 0.8 s over your Cast Speed
// bonuses, a bubble (the whole skill) at 4 stacks; Channeled skills cast as normal and lose 20%. Loud Song casts as
// normal, 20% slower.
TEST_CASE("Bard and Loud Song: Bard Song's cast rate, Channeled skills, Loud Song's speed") {
    const char* bard = "In the Bard state, all non-instant and non-Mobility Skills will channel Bard Song instead. Bard Song loses all "
                       "channeled stacks after reaching max stacks and casts a bubble. This bubble bursts upon making contact with an "
                       "enemy or reaching the maximum distance, using the corresponding skill once at the location.";
    const char* channel = "In the Bard state, it is possible to move while casting Spell Channeled Skills, and -20% additional Channeled Skill Damage";
    const char* loud = "In Loud Song form, -20% additional Attack and Cast Speed, -20% additional Movement Speed, and +80% additional Tide Effect";
    auto run = [&](const char* skill, std::initializer_list<const char*> lines, bool loudSong) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+25% Cast Speed"}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (loudSong) build["config"]["flags"].push_back("loud song");
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    for (const char* l : {bard, channel, loud}) CHECK(parseModLine(l, "test").ok);
    // Test Bolt casts 2 a second before bonuses: Bard Song's bubbles come at the bonuses over 3.2 s, whatever that.
    const SkillDpsResult plain = run("Test Bolt", {}, false);
    const SkillDpsResult inBard = run("Test Bolt", {bard, channel, loud}, false);
    CHECK(inBard.castsPerSecond == Approx(plain.castsPerSecond / 2.0 / 3.2));
    CHECK(inBard.averageHit == Approx(plain.averageHit));   // one bubble is the whole skill, and it is not Channeled
    // Loud Song: cast as normal, -20% additional Cast Speed.
    CHECK(run("Test Bolt", {bard, channel, loud}, true).castsPerSecond == Approx(plain.castsPerSecond * 0.8));
    // A Channeled skill is cast as normal in Bard, and loses 20%.
    const SkillDpsResult channelPlain = run("Test Channel", {}, false);
    const SkillDpsResult channelBard = run("Test Channel", {bard, channel, loud}, false);
    CHECK(channelBard.castsPerSecond == Approx(channelPlain.castsPerSecond));
    CHECK(channelBard.hitDps == Approx(channelPlain.hitDps * 0.8));
    CHECK(run("Test Channel", {bard, channel, loud}, true).averageHit == Approx(channelPlain.averageHit));
    // An Attack ticks at its weapons' attack rate (answer 18): a bubble every 4 x 0.8 s over its attacks a second.
    const SkillDpsResult strike = run("Test Strike", {}, false);
    const SkillDpsResult strikeBard = run("Test Strike", {bard}, false);
    CHECK(strikeBard.castsPerSecond == Approx(strike.castsPerSecond / 3.2));
    CHECK(strikeBard.averageHit == Approx(strike.averageHit));
    CHECK(run("Test Strike", {bard}, true).castsPerSecond == Approx(strike.castsPerSecond));
}

// Selena's Tides (owner, 2026-11-10; answers 6-9): you and the dummy are on one unless the Config says not; Tide Effect
// scales the Tide's +15%, Wave Aria and Idyll of the Tide ("additional" Tide Effect lines multiply, others add), not the
// base trait's +20% damage taken.
TEST_CASE("Tides: always on by default, Tide Effect, Wave Aria, Idyll of the Tide") {
    const char* base = "When contacting a Tide, gains the following Tide Effect: Ignore physical collisions with enemies and +15% additional damage for 4 s";
    const char* loud = "In Loud Song form, -20% additional Attack and Cast Speed, -20% additional Movement Speed, and +80% additional Tide Effect";
    const char* murmurs = "In the Bard state, -40% Tide Duration and +100% additional Tide Effect";
    const char* wave = "Tide grants an additional effect: +22% additional damage against enemies on the Tide";
    const char* idyll = "Tide grants the following additional effects: For every 1 m moved in the Tide, 2.2% additional damage while in the Tide. "
                        "Stacks up to 15 time(s) and lasts until Tide is completely lost";
    const char* taken = "+20% additional damage taken by enemies on the Tide";
    auto hit = [&](std::initializer_list<const char*> lines, std::initializer_list<const char*> on, std::initializer_list<const char*> off = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        for (const char* f : on) build["config"]["flags"].push_back(f);
        for (const char* f : off) build["config"]["flags_off"].push_back(f);
        return calculateMainSkillDps(loadBuild(attackData(), build)).averageHit;
    };
    const double none = hit({}, {});
    CHECK(hit({base}, {}) == Approx(none * 1.15));
    CHECK(hit({base}, {}, {"on the tide"}) == Approx(none));
    // Loud Song's +80% additional, Murmurs' +100% additional in Bard.
    CHECK(hit({base, loud, murmurs}, {"loud song"}) == Approx(none * 1.27));
    CHECK(hit({base, loud, murmurs}, {}) == Approx(none * 1.30));
    // Wave Aria needs the dummy on the Tide too; Idyll of the Tide at its 15 stacks.
    CHECK(hit({base, wave, loud}, {"loud song"}) == Approx(none * 1.27 * (1.0 + 0.22 * 1.8)));
    CHECK(hit({base, wave, loud}, {"loud song"}, {"enemy on the tide"}) == Approx(none * 1.27));
    CHECK(hit({idyll, loud}, {"loud song", "on the tide"}) == Approx(none * (1.0 + 0.33 * 1.8)));
    // The +20% damage taken: the dummy on the Tide, not scaled by Tide Effect.
    CHECK(hit({taken, loud}, {"loud song", "enemy on the tide"}) == Approx(none * 1.2));
    CHECK(hit({taken, base}, {}, {"enemy on the tide"}) == Approx(none * 1.15));
}

// Selena's talents (owner, 2026-11-10; answers 10-16): Sea Foam Nocturne (+24% additional Tide Effect a "+1 max or min
// Channeled Stacks" line; Bard Song's max raised, its min counted twice), Chantey of Sinking (2 stacks of +75% held in
// Loud Song), Undersea Ballad (Skill Area as Tide Effect, up to +130%).
TEST_CASE("Sea Foam Nocturne, Chantey of Sinking and Undersea Ballad") {
    const char* base = "When contacting a Tide, gains the following Tide Effect: Ignore physical collisions with enemies and +15% additional damage for 4 s";
    const char* bard = "In the Bard state, all non-instant and non-Mobility Skills will channel Bard Song instead. Bard Song loses all "
                       "channeled stacks after reaching max stacks and casts a bubble. This bubble bursts upon making contact with an "
                       "enemy or reaching the maximum distance, using the corresponding skill once at the location.";
    const char* loud = "In Loud Song form, -20% additional Attack and Cast Speed, -20% additional Movement Speed, and +80% additional Tide Effect";
    const char* foam = "For every +1 max or min Channeled Stacks, +20% bubble flying speed and +24% additional Tide Effect. Stacks up to 5 time(s)";
    const char* twice = "Min Channeled Stacks takes effect twice on Bard Song";
    const char* chantey = "For every 1 s in the Loud Song state, +75% Tide Area and +75% Tide Effect. Stacks up to 2 time(s) and lasts until "
                          "you exit the Loud Song state";
    const char* ballad = "100% of the increase/decrease on Skill Area is also applied to Tide Effect, up to +130%";
    auto run = [&](std::initializer_list<const char*> lines, bool loudSong) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (loudSong) build["config"]["flags"].push_back("loud song");
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const double none = run({}, false).averageHit;
    // Sea Foam: two lines, +48% additional.
    CHECK(run({base, foam, "+1 Max Channeled Stacks", "+1 Min Channeled Stacks"}, false).averageHit == Approx(none * (1.0 + 0.15 * 1.48)));
    // Bard Song: 4 + 1 max - 1 min ticks; with Sea Foam's "twice", 4 + 1 - 2.
    const double four = run({bard, "+1 Max Channeled Stacks", "+1 Min Channeled Stacks"}, false).castsPerSecond;
    CHECK(four == Approx(run({bard}, false).castsPerSecond));
    CHECK(run({bard, twice, "+1 Max Channeled Stacks", "+1 Min Channeled Stacks"}, false).castsPerSecond == Approx(four * 4.0 / 3.0));
    // Chantey: +150% Tide Effect in Loud Song, adding; Loud Song's +80% additional multiplies.
    CHECK(run({base, loud, chantey}, true).averageHit == Approx(none * (1.0 + 0.15 * 1.8 * 2.5)));
    CHECK(run({base, chantey}, false).averageHit == Approx(none * 1.15));
    // Undersea Ballad: +50% Skill Area is +50% Tide Effect; +200% stops at +130%.
    CHECK(run({base, ballad, "+50% Skill Area"}, false).averageHit == Approx(none * (1.0 + 0.15 * 1.5)));
    CHECK(run({base, ballad, "+200% Skill Area"}, false).averageHit == Approx(none * (1.0 + 0.15 * 2.3)));
}

// Erika's Lightning Shadow (owner, 2026-11-10; docs/review/erika-lightning-shadow-questions.md): Electrify held at its
// max (3, +4 with Dazzling Lightning). Feline Figure fires once a fight unless Charging Equation retriggers it off another
// skill's Numb, so the dummy is held Numbed only when a skill Numbs. Charging Equation: +5% additional Numbed Effect a
// stack, all your Numbed. Wild Lightning reads the sheet's Movement Speed (no additional lines).
TEST_CASE("Lightning Shadow: Electrify at max, Feline Figure, Charging Equation, Wild Lightning") {
    const char* electrify = "Start moving or click a Trait Skill to gain 1 Electrify stack for every 3 m of movement made within the next 1 s, "
                            "up to 3 stack(s). Lasts for 10 s. Electrify is affected by Skill Effect Duration";
    const char* feline = "For every 1 stack(s) of Electrify, Feline Figure inflicts 1 stack(s) of Numbed on enemies within the area";
    const char* numb = "Inflicts Numbed when dealing Hit Lightning Damage";
    const char* charging = "When Feline Figure inflicts Numbed, for every stack of Numbed enemies have, +5% additional Numbed Effect for "
                           "Erika. Stacks up to 10 time(s). This is refreshed when Feline Figure is cast again";
    const char* dazzling = "+4 to Max Electrify Stacks";
    const char* speed = "+7% Movement Speed for every stack of Electrify";
    const char* wild = "0.4% additional Numbed Effect for every +1% Movement Speed, up to +120%";
    auto hit = [](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object()) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Spark";
        build["skills"]["active"][0]["name"] = "Test Spark";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["vars"] = vars;
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const double plain = hit({electrify});
    // Feline Figure alone: one burst a fight, nothing held.
    CHECK(hit({electrify, feline}) == Approx(plain));
    CHECK(hit({electrify, feline, numb}) == Approx(plain * 1.05));   // the skill's one stack (no Charging Equation)
    // Charging Equation's +5% additional Numbed Effect a stack (here 1).
    CHECK(hit({electrify, feline, numb, charging}) == Approx(plain * (1.0 + 0.05 * 1.05)));
    CHECK(hit({electrify, feline, numb, charging}, {{"numbed stacks", 4}}) == Approx(plain * (1.0 + 0.2 * 1.2)));
    // Charging Equation alone keeps Feline Figure firing every 1 s: 3 Electrify x 2 s = 6 stacks; 7 x 2 s past the cap.
    const char* trigger = "Feline Figure is triggered when inflicting Numbed on enemies. Cooldown for each enemy: 1 s";
    CHECK(hit({electrify, feline, trigger, charging}) == Approx(plain * (1.0 + 0.3 * 1.3)));
    CHECK(hit({electrify, feline, trigger, charging, "The Duration of the Numbed inflicted by Feline Figure is doubled"}) ==
          Approx(plain * (1.0 + 0.5 * 1.5)));
    CHECK(hit({electrify, feline, trigger, charging, dazzling}) == Approx(plain * (1.0 + 0.5 * 1.5)));
    // Charging Tail: Feline Figure's crit (the Spell, Lightning chance, as Test Spark's) makes its own stacks +50% more
    // effective for 10 s; it fires every 1 s, so 1 - (1 - c)^10 of the time. Alone, all 6 stacks are its own.
    {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Spark";
        build["skills"]["active"][0]["name"] = "Test Spark";
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {electrify}}});
        const double crit = calculateMainSkillDps(loadBuild(attackData(), build)).critChance;
        REQUIRE(crit > 0.0);
        const double tail = 1.0 + 0.5 * (1.0 - std::pow(1.0 - crit, 10.0));
        CHECK(hit({electrify, feline, trigger, charging, "Feline Figure can now land Critical Strikes",
                   "When Feline Figure lands a Critical Strike, the effect of Numbed inflicted within 10s by it is additionally increased by 50%"}) ==
              Approx(plain * (1.0 + 0.3 * 1.3 * tail)));
    }
    // Numbed Duration, Ailment Duration and Skill Effect Duration add: 2 s x 1.5 = 3 s, 9 stacks.
    CHECK(hit({electrify, feline, trigger, charging, "+30% Numbed Duration", "+20% Ailment Duration"}) == Approx(plain * (1.0 + 0.45 * 1.45)));
    // "Inflicts N additional stack(s) of Numbed" adds to each firing: (3 + 1) x 2 s = 8 stacks.
    CHECK(hit({electrify, feline, trigger, charging, "Inflicts 1 additional stack(s) of Numbed"}) == Approx(plain * (1.0 + 0.4 * 1.4)));
    // Feline Figure's stacks add to the skill's: 1 + 6.
    CHECK(hit({electrify, feline, trigger, charging, numb}) == Approx(plain * (1.0 + 0.35 * 1.35)));
    // Electrify at 7 stacks: +49% Movement Speed, Wild Lightning +19.6% additional Numbed Effect; additional Movement
    // Speed lines do not count.
    CHECK(hit({electrify, numb, dazzling, speed, wild}) == Approx(plain * (1.0 + 0.05 * 1.196)));
    CHECK(hit({electrify, numb, dazzling, speed, wild, "+50% additional Movement Speed"}) == Approx(plain * (1.0 + 0.05 * 1.196)));
    CHECK(hit({electrify, numb, dazzling, speed, wild}, {{"electrify stacks", 0}}) == Approx(plain * 1.05));
}

// Rosa, High Court Chariot (owner, 2026-11-10; docs/review/rosa-high-court-chariot-questions.md 1-6): the Holy Domain
// up all fight, Murderous Intent at its max 100, the dummy 5 enemies; on the Cold Start both come from none.
TEST_CASE("Holy Domain: up by default, Murderous Intent at max, Unbreakable Stand, Divine Intervention, Cold Start") {
    const char* domain = "When having at least 15 Murderous Intent, you can cast the Trait Skill and consume 15 Murderous Intent to "
                         "create a Holy Domain centered around you and pull enemies within 8 m inside";
    const char* regen = "Restores 4 Murderous Intent per second";
    const char* inside = "While inside the Holy Domain, +44% additional damage";
    const char* stand = "+10% additional damage for each enemy in the Holy Domain, up to +90% additional damage";
    const char* divine = "For every 1 Murderous Intent you currently have, 0.58% additional damage dealt to enemies in the Holy Domain "
                         "and +1% Murderous Intent restoration";
    const char* invuln = "+2% Murderous Intent restoration for every 1% Block Ratio";
    auto run = [](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object(), bool off = false) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["vars"] = vars;
        if (off) build["config"]["flags_off"] = {"inside the holy domain"};
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    for (const char* line : {domain, regen, inside, stand, divine, invuln}) {
        INFO(line);
        const ParseResult p = parseModLine(line);
        CHECK(p.ok);
        CHECK_FALSE(p.inert);
    }
    const double plain = run({domain, regen}).hitDps;
    CHECK(run({domain, regen, inside}).hitDps == Approx(plain * 1.44));
    CHECK(run({domain, regen, inside}, {}, true).hitDps == Approx(plain));   // Config: not inside
    CHECK(run({inside}).hitDps == Approx(run({}).hitDps));                    // no Domain without the Trait Skill
    CHECK(run({domain, regen, stand}).hitDps == Approx(plain * 1.5));         // the dummy is 5 enemies
    CHECK(run({domain, regen, divine}).hitDps == Approx(plain * 1.58));       // 100 Murderous Intent
    CHECK(run({domain, regen, divine}, {{"murderous intent", 50.0}}).hitDps == Approx(plain * 1.29));
    // Cold Start: 15 at 4 a second casts the Domain at 3.75 s.
    auto ramp = [](const SkillDpsResult& r, const std::string& var) {
        for (const ColdRamp& c : r.coldRamps)
            if (c.var == var) return c.perSecond;
        return 0.0;
    };
    CHECK(ramp(run({domain, regen}), "holy domain up") == Approx(1.0 / 3.75));
    CHECK(ramp(run({domain, regen}), "murderous intent") == Approx(100.0 / (3.75 + 25.0)));   // then 100 more
    // Divine Intervention's +1% a Murderous Intent: b = 4, k = 0.04; ln(1.15) / 0.04 to cast, ln(2) / 0.04 to refill.
    const SkillDpsResult cold = run({domain, regen, divine});
    CHECK(ramp(cold, "holy domain up") == Approx(0.04 / std::log(1.15)));
    CHECK(ramp(cold, "murderous intent") == Approx(100.0 / (std::log(1.15) / 0.04 + std::log(2.0) / 0.04)));
    // Improvision (owner: some self damage can be blocked): Config "improvision stacks", 0 unless set, +20% each up to 4.
    const char* improvision = "When Blocking in the Holy Domain, +20% additional damage for 10s, up to +80%";
    CHECK(run({domain, regen, improvision}).hitDps == Approx(plain));
    CHECK(run({domain, regen, improvision}, {{"improvision stacks", 2.0}}).hitDps == Approx(plain * 1.4));
    CHECK(run({domain, regen, improvision}, {{"improvision stacks", 9.0}}).hitDps == Approx(plain * 1.8));
    // Whirlwind Advance: Movement Speed, tracked while the Config says you entered or left the Domain recently.
    const ParseResult whirl = parseModLine("+50% Movement Speed for 8 s after entering or leaving the Holy Domain");
    REQUIRE(whirl.ok);
    CHECK(whirl.mods.at(0).stat == "MovementSpeed");
    CHECK(whirl.mods.at(0).conditions.at(0).flag == "entered or left the holy domain recently");
    // Invulnerability at the base 30% Block Ratio: +60% restoration, 6.4 a second.
    CHECK(ramp(run({domain, regen, invuln}), "holy domain up") == Approx(6.4 / 15.0));
}

// Desperation's No Guard (owner, 2026-11-10; rosa-high-court-chariot-questions.md 7-10): +10% additional damage taken a
// channeled stack lost (2, more with Max Channeled Stacks), x (1 + 2.8% a 1% Block Ratio) on the sheet; on you it counts
// for Defences only.
TEST_CASE("Desperation: No Guard on the dummy from the channeled stacks lost and your Block Ratio, and on you") {
    const char* domain = "When having at least 15 Murderous Intent, you can cast the Trait Skill and consume 15 Murderous Intent to "
                         "create a Holy Domain centered around you and pull enemies within 8 m inside";
    const char* channel = "Trait Skills can be continuously channeled. During this time, the Holy Domain moves with the player, and no "
                          "Murderous Intent is consumed while channeling. Max channeled stacks: 2";
    const char* noGuard = "At max channeled stacks, loses all channeled stacks and casts Holy Domain again. Inflicts No Guard on all "
                          "units in the Holy Domain. No Guard lasts for 8s";
    const char* ratio = "For every 1% Block Ratio, 2.8% additional No Guard Effect for enemies and -1.2% additional No Guard Effect on you";
    auto build = [](std::initializer_list<const char*> lines) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Bolt";
        b["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        return loadBuild(attackData(), b);
    };
    for (const char* line : {channel, noGuard, ratio}) {
        INFO(line);
        CHECK(parseModLine(line).ok);
        CHECK_FALSE(parseModLine(line).inert);
    }
    const double plain = calculateMainSkillDps(build({domain, channel})).hitDps;
    // Test Bolt is cast by hand: the channel (0.165 s a stack lost) every 8 s takes its time (owner, 2026-11-10).
    const double two = 1.0 - 2.0 * 0.165 / 8.0, three = 1.0 - 3.0 * 0.165 / 8.0;
    CHECK(calculateMainSkillDps(build({domain, channel, noGuard})).dps / calculateMainSkillDps(build({domain, channel})).dps ==
          Approx(1.2 * two));
    CHECK(calculateMainSkillDps(build({domain, channel, noGuard})).hitDps == Approx(plain * 1.2 * two));
    // Block Ratio 30% (base): x (1 + 84%).
    CHECK(calculateMainSkillDps(build({domain, channel, noGuard, ratio})).hitDps == Approx(plain * (1.0 + 0.2 * 1.84) * two));
    CHECK(calculateMainSkillDps(build({domain, channel, noGuard, ratio, "+15% Block Ratio"})).hitDps ==
          Approx(plain * (1.0 + 0.2 * (1.0 + 0.028 * 45.0)) * two));
    // A third stack lost: 30%, and a longer channel.
    const char* more = "+1 Max Channeled Stacks";
    CHECK(calculateMainSkillDps(build({domain, channel, noGuard, more})).hitDps == Approx(plain * 1.3 * three));
    CHECK(calculateMainSkillDps(build({domain, channel, noGuard, more})).dps / calculateMainSkillDps(build({domain, channel, more})).dps ==
          Approx(1.3 * three));
    // A triggered main skill keeps going while you channel.
    const char* trigger = "Triggers a Main Skill once every 0.5 s while having at least 20 Max Blessing Stack(s). The interval is "
                          "affected by Cast Speed";
    CHECK(calculateMainSkillDps(build({domain, channel, noGuard, trigger})).dps /
              calculateMainSkillDps(build({domain, channel, trigger})).dps == Approx(1.2));
    // On you: Defences only, +20% x (1 - 36%) at 30% Block Ratio.
    const Defences without = calculateDefences(build({domain, channel}));
    const Defences with = calculateDefences(build({domain, channel, noGuard, ratio}));
    CHECK(with.fireEhp.taken == Approx(without.fireEhp.taken * (1.0 + 0.2 * (1.0 - 0.012 * 30.0))));
}

TEST_CASE("Dance of the Deep: a Terra skill other than the Main Terra Skill deals no damage") {
    // "Non-Main Terra Skill cannot deal damage": a second Terra skill ticked for Full DPS adds nothing; other skills still do.
    auto full = [](std::initializer_list<const char*> lines, const std::string& second) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Terra";
        build["skills"]["active"] = {{{"name", "Test Terra"}}, {{"name", second}, {"full_dps", true}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateFullDps(attackData(), build);
    };
    const char* line = "Non-Main Terra Skill cannot deal damage";
    REQUIRE(parseModLine(line).ok);
    CHECK_FALSE(parseModLine(line).inert);
    const FullDpsResult without = full({}, "Test Star"), with = full({line}, "Test Star");
    REQUIRE(without.parts.size() == 2);
    CHECK(without.parts[1].dps > 0.0);
    CHECK(with.parts[1].dps == 0.0);
    CHECK(with.parts[0].dps == Approx(without.parts[0].dps));
    CHECK(full({line}, "Test Bolt").parts[1].dps > 0.0);
}

TEST_CASE("Unsullied Blade: Dreamweaver's \"dealt by Spell Skills\" line reaches Attacks (owner, 2026-11-24)") {
    // Frost Spike with a 7 - 7 Physical weapon, all converted to Cold: x1.63 on the dummy with Dreamweaver at full penetration
    // stacks against Poisoned Omen; x1.66 here with the line, x1.40 without it.
    const char* blade = "Bonus and additional bonus to Spell Damage and also apply to Attack Damage";
    const char* line = "+19% additional Elemental Damage dealt by Spell Skills";
    const char* cold = "Converts 100% of Physical Damage to Cold Damage";
    const double base = withLines({blade, cold}).hitDps;
    CHECK(withLines({blade, cold, line}).hitDps == Approx(base * 1.19));
    // Without Unsullied Blade it is a Spell's line; Physical that stays Physical is not Elemental.
    CHECK(withLines({cold, line}).hitDps == Approx(base));
    CHECK(withLines({blade, line}).hitDps == Approx(withLines({blade}).hitDps));
}

TEST_CASE("Rosa's Utmost Devotion: Max Mercury Pts, Pts from Mana spent, costs, the per-Pt damage; Baptism's Attack Speed") {
    // Owner, 2026-11-11 (docs/review/rosa-unsullied-blade-questions.md): +10% Max Mercury Pts for each whole 1000 Unsealed
    // Max Mana; filling as without it (10 Pts for 10% Mana, then 5); 10% of Max Pts for each whole 3000 Mana spent
    // (Mystic's and the costs); the costs eat into Mystic's Mana; the per-Pt damage is one multiplier by the Pts held.
    const char* realm = "Upon reaching max Mercury Pts, Mystic Mercury becomes Realm of Mercury. Realm of Mercury consumes 30 Mercury "
                        "Pts every second. When Mercury Pt is 0, Realm of Mercury becomes Mystic Mercury again";
    const char* baptism = "Inside Realm of Mercury, selects the enemy with the highest rarity that took damage from you recently and "
                          "records 20% of the non-Channeled Attack Elemental Hit Damage dealt to this enemy. Every 0.5 s, it casts "
                          "Mercury Baptism on all enemies within it and gains 5 Mercury Pts";
    const char* maxPts = "For every 1000 Max Mana you have, +10% Max Mercury Pts, up to +200%";
    const char* fromMana = "Mana can be consumed via methods other than Mystic Mercury. Gains 10% Mercury Pts for every 3000 Mana consumed";
    const char* perPt = "0.1% additional Elemental Damage for every Mercury Pt you have";
    for (const char* line : {maxPts, fromMana, perPt, "The cost is fixed at 0 when Mana is lower than 10%",
                             "While Realm of Mercury exists, +2% additional Attack Speed for every Mercury Baptism cast, lasts for 8 s, up "
                             "to 4 stack(s) (multiplies)"}) {
        INFO(line);
        CHECK(parseModLine(line).ok);
        CHECK_FALSE(parseModLine(line).inert);
    }
    auto rosa = [&](std::initializer_list<const char*> more, const nlohmann::json& vars) {
        std::vector<const char*> lines = {"Adds 50 - 50 Lightning Damage", "Gains Mystic Mercury", realm, baptism};
        lines.insert(lines.end(), more);
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", lines}};
        build["items"].push_back(ring);
        build["config"]["vars"] = vars;
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // 2500 Unsealed Max Mana: +20%, 120 Pts: 10 attacks at 10 Pts and 4 at 5; Realm drains 30 - 2 x 5 = 20 a second, 6 s.
    const SkillDpsResult a = rosa({maxPts, perPt}, {{"max mana", 2500.0}});
    CHECK(a.mercuryPtsMax == Approx(120.0));
    CHECK(a.realmUptime == Approx(6.0 / (6.0 + 14.0 / a.castsPerSecond)).epsilon(0.05));
    // 6000: +60%, 160 Pts; each whole 3000 spent gives 16: 10 attacks (100 + 32), then 6 at 5. Realm 8 s.
    const SkillDpsResult b = rosa({maxPts, fromMana}, {{"max mana", 6000.0}});
    CHECK(b.mercuryPtsMax == Approx(160.0));
    CHECK(b.realmUptime == Approx(8.0 / (8.0 + 16.0 / b.castsPerSecond)).epsilon(0.05));
    // Without the Mana's Pts: 10 + 12 attacks.
    const SkillDpsResult c = rosa({maxPts}, {{"max mana", 6000.0}});
    CHECK(c.realmUptime == Approx(8.0 / (8.0 + 22.0 / c.castsPerSecond)).epsilon(0.05));
    // The Pts row for the Dummy: one cycle from a Mystic phase's start, 0 at first and at the max when Realm begins; its
    // average is what the calculation used.
    REQUIRE_FALSE(a.mercuryCycle.empty());
    CHECK(a.mercuryCycle.front() == 0.0f);
    CHECK(*std::ranges::max_element(a.mercuryCycle) == Approx(120.0).epsilon(0.01));   // the frame after Realm begins
    double mean = 0.0;
    for (float v : a.mercuryCycle) mean += v;
    CHECK(a.mercuryPtsHeld == Approx(mean / static_cast<double>(a.mercuryCycle.size())).epsilon(0.03));
    // Per Pt: one multiplier on Elemental damage, from the Pts held (set here).
    const char* lightning = "Converts 100% of Physical Damage to Lightning Damage";
    const nlohmann::json held = {{"mercury pts", 100.0}, {"realm of mercury uptime", 30.0}};
    CHECK(rosa({lightning, perPt}, held).hitDps == Approx(rosa({lightning}, held).hitDps * 1.1));
    // Cold Start: Realm's uptime ramps from 0 over the first Mystic fill.
    const auto ramp = std::ranges::find_if(a.coldRamps, [](const ColdRamp& r) { return r.var == "realm of mercury uptime"; });
    REQUIRE(ramp != a.coldRamps.end());
    CHECK(ramp->held == Approx(a.realmUptime * 100.0));
    CHECK(ramp->perSecond > 0.0);
    // Unsullied Blade at level 5: Baptism's stacks raise Attack Speed over the cycle, none with Realm never up.
    const char* speed = "While Realm of Mercury exists, +2% additional Attack Speed for every Mercury Baptism cast, lasts for 8 s, up to 4 "
                        "stack(s) (multiplies)";
    CHECK(rosa({speed}, {}).castsPerSecond > rosa({}, {}).castsPerSecond);
    CHECK(rosa({speed}, {}).castsPerSecond < rosa({"+8.3% additional Attack Speed"}, {}).castsPerSecond);
    CHECK(rosa({speed}, {{"realm of mercury uptime", 0.0}}).castsPerSecond ==
          Approx(rosa({}, {{"realm of mercury uptime", 0.0}}).castsPerSecond));
}

TEST_CASE("Rosa's Mana cycle: Mana consumed recently counts Mystic Mercury, and the costs with Utmost Devotion (owner, 2026-12-04)") {
    const char* realm = "Upon reaching max Mercury Pts, Mystic Mercury becomes Realm of Mercury. Realm of Mercury consumes 30 Mercury "
                        "Pts every second. When Mercury Pt is 0, Realm of Mercury becomes Mystic Mercury again";
    const char* baptism = "Inside Realm of Mercury, selects the enemy with the highest rarity that took damage from you recently and "
                          "records 20% of the non-Channeled Attack Elemental Hit Damage dealt to this enemy. Every 0.5 s, it casts "
                          "Mercury Baptism on all enemies within it and gains 5 Mercury Pts";
    const char* fromMana = "Mana can be consumed via methods other than Mystic Mercury. Gains 10% Mercury Pts for every 3000 Mana consumed";
    const char* starlight = "Consumes 4% of current Mana when casting a Main Skill. Interval: 0.03s";
    const ParseResult parsed = parseModLine(starlight);
    REQUIRE(parsed.ok);
    REQUIRE_FALSE(parsed.inert);
    CHECK(parsed.mods[0].stat == "ManaConsumedPerCast");
    CHECK(parsed.mods[0].value == 4.0);
    CHECK(parsed.mods[0].group == "0.03");
    auto rosa = [&](std::initializer_list<const char*> more) {
        std::vector<const char*> lines = {"Adds 50 - 50 Lightning Damage", "Gains Mystic Mercury", realm, baptism,
                                          "+5% Critical Strike Rating for every 900 Mana consumed recently"};
        lines.insert(lines.end(), more);
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", lines}});
        build["config"]["vars"] = {{"max mana", 2500.0}};
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // Mystic Mercury alone (Unsullied Blade: nothing else consumes Mana): 10 attacks take the 2500 for the 100 Pts; Realm
    // drains them at 20 a second.
    const SkillDpsResult plain = rosa({});
    const double cycle = 10.0 / plain.castsPerSecond + 5.0;
    CHECK(plain.manaConsumedPerSecond == Approx(2500.0 / cycle).epsilon(0.03));
    CHECK(rosa({starlight}).manaConsumedPerSecond == Approx(plain.manaConsumedPerSecond).epsilon(0.03));   // not without Utmost Devotion
    // With Utmost Devotion the 4% of current Mana counts too, inside Realm as well (Realm restores 15% an attack).
    const SkillDpsResult devoted = rosa({fromMana, starlight});
    CHECK(devoted.manaConsumedPerSecond > 0.04 * 2500.0 * devoted.castsPerSecond * 0.9);
    CHECK(devoted.critChance > plain.critChance);
    // The Mana cycle for the Dummy: full at a Mystic phase's start, emptied by its attacks.
    REQUIRE_FALSE(plain.manaCycle.empty());
    CHECK(plain.manaCycle.front() == Approx(2500.0));
    CHECK(*std::ranges::min_element(plain.manaCycle) < 100.0f);
    CHECK(static_cast<double>(plain.manaCycle.size()) == Approx(cycle * 30.0).margin(2.0));
    CHECK(plain.manaCycleRepeats);
}
