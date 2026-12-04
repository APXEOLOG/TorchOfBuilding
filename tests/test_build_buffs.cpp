// Build tests: buffs, debuffs, curses, Blessings, Elixirs and the conditions they read (Recently, movement, enemy counts).
#include "build_fixtures.h"

#include <fstream>
#include <functional>
#include <regex>

using namespace tob;
using namespace buildtest;
using Catch::Approx;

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

namespace {
// The Myth build with Biting Cold's slot changed by `edit`, and its uptime line's "lasts X s, renewed every Y s".
struct CurseRun {
    double blended = 0.0, up = 0.0, down = 0.0, lasts = 0.0, renewed = 0.0;
    std::string line;
};
CurseRun curseRun(const std::function<void(nlohmann::json&)>& edit) {
    nlohmann::json build = youga3();
    edit(build);
    CurseRun out;
    const BuildState b = loadBuild(gameData(), build);
    const SkillDpsResult r = calculateMainSkillDps(b);
    out.blended = r.dps;
    BuildState always = b;
    always.config.flags["curse uptime: Biting Cold"] = true;
    out.up = calculateMainSkillDps(always).dps;
    BuildState off = b;
    off.config.vars["biting cold curse up"] = 0.0;
    out.down = calculateMainSkillDps(off).dps;
    static const std::regex kLine(R"(^Biting Cold: lasts ([\d.]+) s, renewed every ([\d.]+|inf) s)");
    for (const std::string& l : r.breakdown.sections.at("Buffs"))
        if (std::smatch m; std::regex_search(l, m, kLine)) {
            out.line = l;
            out.lasts = std::stod(m[1].str());
            out.renewed = std::stod(m[2].str());
        }
    return out;
}
void slotSupport(nlohmann::json& build, const std::string& from, const std::string& to) {
    for (auto& s : build["skills"]["active"])
        if (s.is_object() && s.value("name", "") == "Biting Cold")
            for (auto& sup : s["supports"])
                if (sup.is_object() && sup.value("name", "") == from) {
                    if (to.empty()) sup = nullptr;
                    else sup["name"] = to;
                }
}
} // namespace

TEST_CASE("A curse on an Activation Medium is renewed on its cooldown, up for its duration out of it") {
    // Owner, 2026-11-22: as a Medium's Empower buff is (Bull's Rage): renewed every max(the Medium's interval, the
    // cooldown after Cooldown Recovery Speed). Elite fires on its cooldown on the dummy (owner, 2026-11-22: a boss is an
    // Elite too, and the dummy counts as both). -78% Curse Duration leaves 5 s x 0.5 = 2.5 s of it.
    const CurseRun c = curseRun([](nlohmann::json& build) {
        slotSupport(build, "Preparation", "Activation Medium: Elite");
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"-78% Curse Duration"}}});
    });
    REQUIRE(c.renewed > 0.0);
    CHECK(c.line.find("Activation Medium") != std::string::npos);
    CHECK(c.lasts == Approx(2.5).epsilon(0.01));
    REQUIRE(c.down < c.up);
    const double uptime = c.lasts / c.renewed;
    REQUIRE(uptime < 1.0);
    CHECK(c.blended == Approx(uptime * c.up + (1.0 - uptime) * c.down).epsilon(0.005));
}

TEST_CASE("Event Activation Media cast a curse only on their events: Multistrike with no Multistrike never") {
    // Owner, 2026-11-22: renewed every max(the time between events, the cooldown); Multistrike fires on each chain that
    // reaches its max Multistrike Count. Homing Frost Bolt is a spell: no chains, so Biting Cold never lands.
    const CurseRun c = curseRun([](nlohmann::json& build) { slotSupport(build, "Preparation", "Activation Medium: Multistrike"); });
    CHECK(c.line.find("Activation Medium: Multistrike, 0.00 events/s") != std::string::npos);
    CHECK(c.line.find("up 0% of the time") != std::string::npos);
    REQUIRE(c.down < c.up);
    CHECK(c.blended == Approx(c.down).epsilon(1e-6));
}

namespace {
// The fixture's Timid on `medium`, lasting 1 s with a 1 s cooldown, under `main`: its uptime line.
std::string fixtureCurseLine(const std::string& main, const std::string& medium, std::initializer_list<const char*> lines) {
    GameData d = attackData();
    nlohmann::json& timid = d.skills["Timid"];
    timid["stats"]["Cooldown"] = "1";
    for (auto& level : timid["levels"]) level["text"].push_back("Lasts 1 s");
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = main;
    build["skills"]["active"][0]["name"] = main;
    build["skills"]["active"].push_back({{"name", "Timid"}, {"supports", {{{"name", medium}}}}});
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) ring["lines"].push_back(l);
    build["items"].push_back(ring);
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(d, build));
    for (const std::string& l : r.breakdown.sections.at("Buffs"))
        if (l.starts_with("Timid: lasts")) return l;
    return {};
}
} // namespace

TEST_CASE("Activation Medium: Spell Burst casts the curse on each Spell Burst; Demolisher on each Demolisher Charge") {
    // Owner, 2026-11-22: renewed every max(the time between events, the cooldown). Test Bolt bursts every 2 s (4 casts a
    // second, +3 Max Spell Burst, +100% Cast Speed); Savage Charge gains a Demolisher Charge every 3 s.
    const std::string burst = fixtureCurseLine("Test Bolt", "Activation Medium: Spell Burst", {"+3 Max Spell Burst", "+100% Cast Speed"});
    INFO(burst);
    CHECK(burst.find("renewed every 2.00 s (Activation Medium: Spell Burst, 0.50 events/s") != std::string::npos);
    CHECK(burst.find("up 50% of the time") != std::string::npos);
    const std::string demolisher = fixtureCurseLine("Savage Charge", "Activation Medium: Demolisher", {});
    INFO(demolisher);
    CHECK(demolisher.find("renewed every 3.00 s (Activation Medium: Demolisher, 0.33 events/s") != std::string::npos);
    CHECK(demolisher.find("up 33% of the time") != std::string::npos);
}

TEST_CASE("Activation Medium: Resonance casts each time the skill on Resonance Activation is used") {
    // Owner, 2026-11-22. Aim on Resonance Activation is cast on its cycle; Biting Cold follows it.
    nlohmann::json build = youga3();
    slotSupport(build, "Preparation", "Activation Medium: Resonance");
    for (auto& s : build["skills"]["active"])
        if (s.is_object() && s.value("name", "") == "Aim") s["supports"][0] = {{"name", "Activation Medium: Resonance Activation"}};
    const BuildState b = loadBuild(gameData(), build);
    const auto selves = std::ranges::find(b.buffUptimes, std::string("Aim"), &BuildState::BuffUptime::name);
    REQUIRE(selves != b.buffUptimes.end());
    REQUIRE(selves->cooldown > 0.0);
    const SkillDpsResult r = calculateMainSkillDps(b);
    const std::string want = std::format("Activation Medium: Resonance, {:.2f} events/s", 1.0 / selves->cooldown);
    CHECK(std::ranges::any_of(r.breakdown.sections.at("Buffs"), [&](const std::string& l) { return l.find(want) != std::string::npos; }));
}

TEST_CASE("An Empower buff on an event Medium with no events is never up") {
    // Owner, 2026-11-22: Aim on Multistrike, in a build that never Multistrikes, adds nothing; as the Config's "aim
    // uptime" 0 does.
    nlohmann::json build = youga3();
    build["config"]["vars"].erase("aim uptime");   // the build's own setting
    const double before = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    for (auto& s : build["skills"]["active"])
        if (s.is_object() && s.value("name", "") == "Aim") s["supports"][0] = {{"name", "Activation Medium: Multistrike"}};
    const BuildState loaded = loadBuild(gameData(), build);
    const SkillDpsResult r = calculateMainSkillDps(loaded);
    CHECK(std::ranges::any_of(r.breakdown.sections.at("Buffs"), [](const std::string& l) {
        return l.find("Aim: Activation Medium: Multistrike, 0.00 events/s") != std::string::npos;
    }));
    build["config"]["vars"]["aim uptime"] = 0.0;
    const double off = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    CHECK(r.dps == Approx(off).epsilon(1e-6));
    CHECK(r.dps < before);
}

TEST_CASE("A curse a gear line triggers is renewed on that line's cooldown") {
    // Owner, 2026-11-22: every max(the line's "Cooldown: N s", the time between hits).
    const CurseRun c = curseRun([](nlohmann::json& build) {
        for (auto& s : build["skills"]["active"])
            if (s.is_object() && s.value("name", "") == "Biting Cold") s = nullptr;
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {"Triggers Lv. 20 Biting Cold Curse upon dealing damage to enemies. Cooldown: 10 s"}}});
    });
    CHECK(c.line.find("triggered, cooldown 10 s") != std::string::npos);
    CHECK(c.renewed == Approx(10.0));
    REQUIRE(c.down < c.up);
    const double uptime = c.lasts / 10.0;
    REQUIRE(uptime < 1.0);
    CHECK(c.blended == Approx(uptime * c.up + (1.0 - uptime) * c.down).epsilon(0.005));
}

TEST_CASE("A curse cast by hand is up for its duration out of its cooldown") {
    // Owner, 2026-11-22: as a hand-cast Empower buff. -78% Curse Duration leaves 2.5 s of it.
    const CurseRun c = curseRun([](nlohmann::json& build) {
        slotSupport(build, "Preparation", "");
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"-78% Curse Duration"}}});
    });
    CHECK(c.line.find("cast by hand") != std::string::npos);
    CHECK(c.lasts == Approx(2.5).epsilon(0.01));
    REQUIRE(c.renewed > 0.0);
    const double uptime = c.lasts / c.renewed;
    REQUIRE(uptime < 1.0);
    CHECK(c.blended == Approx(uptime * c.up + (1.0 - uptime) * c.down).epsilon(0.005));
    // The Dummy casts it by hand on its cooldown.
    nlohmann::json build = youga3();
    slotSupport(build, "Preparation", "");
    // Terrain of Malice makes it "an instant-cast skill" (owner, 2026-11-25: no cast time).
    const SkillDpsResult instant = calculateMainSkillDps(loadBuild(gameData(), build));
    CHECK(std::ranges::any_of(instant.handCasts, [](const HandCast& h) { return h.name == "Biting Cold" && h.castSeconds == 0.0; }));
    slotSupport(build, "Terrain of Malice", "");
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), build));
    CHECK(std::ranges::any_of(r.handCasts, [](const HandCast& h) { return h.name == "Biting Cold" && h.castSeconds > 0.0; }));
}

// Owner, 2026-12-03 (issue #7): a curse's own cooldown is 0.5 s; Terrain of Malice changes it to 8 s (tlidb's cards list
// the 8 s). Cast by hand without it, a curse that lasts 2.5 s is renewed before it runs out.
TEST_CASE("A curse's cooldown is 0.5 s, 8 s with Terrain of Malice") {
    const CurseRun malice = curseRun([](nlohmann::json& build) {
        slotSupport(build, "Preparation", "");
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"-78% Curse Duration"}}});
    });
    const CurseRun own = curseRun([](nlohmann::json& build) {
        slotSupport(build, "Preparation", "");
        slotSupport(build, "Terrain of Malice", "");
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"-78% Curse Duration"}}});
    });
    INFO(own.line << " / " << malice.line);
    // The build's Cooldown Recovery Speed shortens both alike.
    CHECK(malice.renewed / own.renewed == Approx(16.0).epsilon(0.02));
    CHECK(own.line.find("up 100% of the time") != std::string::npos);
    CHECK(own.blended == Approx(own.up).epsilon(1e-6));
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

TEST_CASE("Curses worded \"... taken by Cursed enemies\" and gear that supports the main skill") {
    // Scorch, Timid, Electrocute, Vulnerability: the same as Biting Cold's "Cursed enemies +39% ... taken".
    for (const char* line : {"+39% additional Fire Damage taken by Cursed enemies", "+39% additional Hit Damage taken by Cursed enemies",
                             "+39% additional Physical Damage taken by Cursed enemies"}) {
        const ParseResult r = parseModLine(line, "test");
        REQUIRE(r.ok);
        CHECK_FALSE(r.inert);
        CHECK(r.mods.at(0).stat.ends_with("DamageTaken"));
    }
    // Entangled Pain: the enemy's DoT taken while cursed (owner, 2026-12-04).
    const ParseResult dot = parseModLine("+39% additional Damage Over Time taken by Cursed enemies", "test");
    REQUIRE(dot.ok);
    CHECK(dot.mods.at(0).stat == "DotDamageTaken");
    // "Hit" damage taken counts for hits only.
    CHECK(parseModLine("+39% additional Hit Damage taken by Cursed enemies", "test").mods.at(0).stat == "HitDamageTaken");
    const ParseResult sup = parseModLine("Main Skill is supported by Lv. 39 Cataclysm", "test");
    REQUIRE(sup.ok);
    CHECK(sup.mods.at(0).stat == "SupportMainSkill");
    CHECK(sup.mods.at(0).value == 39);
    CHECK(sup.mods.at(0).group == "cataclysm");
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

TEST_CASE("Mana Boil's Euphoria (\"Gains Euphoria upon casting the skill:\") buffs the build's other Spells") {
    // BMlegolas, 2026-11-21: its +Spell Damage reached no other skill (Unsullied Blade carries it to attacks).
    GameData data = attackData();
    nlohmann::json boil = nlohmann::json::array();
    for (int i = 1; i <= 30; ++i)
        boil.push_back({{"level", i},
                        {"text", {"Gains Euphoria upon casting the skill:", "16.65% additional Spell Damage while the skill lasts",
                                  "Loses the Euphoria effect when Mana drops to 0."}}});
    data.skills["Test Boil"] = {{"name", "Test Boil"}, {"tags", {"Spell", "Empower"}}, {"levels", boil}};
    auto run = [&](bool withBoil) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Bolt";
        b["skills"]["active"] = nlohmann::json::array({{{"name", "Test Bolt"}}});
        if (withBoil) b["skills"]["active"].push_back({{"name", "Test Boil"}});
        return calculateMainSkillDps(loadBuild(data, b)).hitDps;
    };
    CHECK(run(true) == Approx(run(false) * 1.1665));
    // The same for the other wordings (owner, 2026-11-21): Thunderlight Bond's, Archery Bond's and Star Stalker's.
    for (const char* label : {"The Thunderlight Sentry grants Euphoria to allies:", "Sentry grants Euphoria to Nearby allies within 4m:",
                              "While inside the area, the character gains Euphoria:"}) {
        nlohmann::json levels = nlohmann::json::array();
        for (int i = 1; i <= 30; ++i) levels.push_back({{"level", i}, {"text", {label, "16.65% additional Spell Damage"}}});
        data.skills["Test Boil"]["levels"] = levels;
        CHECK(run(true) == Approx(run(false) * 1.1665));
    }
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
    // The Sheet's Empower Effect for the skill (owner, 2026-11-22: not on the in-game sheet): its supports' +50%.
    {
        const SkillDpsResult aimed = calculateMainSkillDps(loadBuild(attackData(), build));
        const SheetStat* row = sheetRow(aimed, "Empower Effect: Test Aim");
        REQUIRE(row);
        CHECK(row->group == "Not on the in-game sheet");
        CHECK(row->value == "50%");
        CHECK(row->sources.size() == 2);
        nlohmann::json bare = build;
        bare["skills"]["active"][1]["supports"] = nlohmann::json::array();
        CHECK_FALSE(sheetRow(calculateMainSkillDps(loadBuild(attackData(), bare)), "Empower Effect: Test Aim"));
    }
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
    // Elixir Fairies' "When casting an Elixir Skill, gains 4 stacks of a random Blessing" is a source of every type, held
    // at max as the other random Blessing sources (owner), with an Elixir in the build (Killer_Sage_forking, 2026-11-11).
    const char* fairies = "When casting an Elixir Skill, gains 4 stacks of a random Blessing";
    // Medicinal Buildup (owner, 2026-11-11): each cast gives back 20% of a charge, so the Elixir is cast 1.25 times as often.
    const char* recent = "+1% additional damage for every Elixir Skill cast recently, up to 1000 time(s)";
    const SkillDpsResult slow = elixirWith({recent}, nlohmann::json::array());
    const SkillDpsResult fast =
        elixirWith({recent, "When casting the supported skill, gains 20% of the skill's Charging Progress"}, nlohmann::json::array());
    const SkillDpsResult none = elixirWith({}, nlohmann::json::array());
    CHECK(fast.hitDps / none.hitDps - 1.0 == Approx((slow.hitDps / none.hitDps - 1.0) * 1.25));
    const SkillDpsResult elixir = elixirWith({grace, fixed}, nlohmann::json::array());
    CHECK(elixirWith({grace, fixed, fairies}, nlohmann::json::array()).hitDps == Approx(elixir.hitDps * std::pow(1.16, 3)));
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
    // Two lines triggering the same curse (a Vorax Neck's Timid on your damage and on your Minions'): one Timid on the
    // enemy (2026-11-11: it counted twice).
    CHECK(run({timid, "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 1 s", "You can cast 1 additional Curses"}) ==
          Approx(bolt * 1.39 * 1.20));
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

TEST_CASE("Cruelty's stacks come from its chance to gain them and the attack rate") {
    // Owner, 2026-11-09: the game shows no count. Test Strike uses 1.8 a second (attackBuild); "+40% chance to gain 5
    // stack(s) of buffs when hitting an Elite" (the dummy) is 2 stacks a use, each held for the card's seconds, up to 40.
    // Each stack is +2.5% additional Aura Effect on the aura's own +20%.
    GameData data = attackData();
    auto card = [&](const std::string& seconds) {
        data.skills["Test Cruelty"] = {
            {"name", "Test Cruelty"}, {"tags", {"Aura", "Area", "Attack"}}, {"stats", nlohmann::json::object()},
            {"levels", {{{"level", 1},
                         {"text", {"Activates the Aura, you and allies within a certain area gain the following buff:",
                                   "+20% additional Attack Damage",
                                   "Gains 1 stack(s) of buffs upon defeating an enemy. +40% chance to gain 5 stack(s) of buffs "
                                   "when hitting an Elite",
                                   "2.5% additional Aura Effect per stack of the buff for " + seconds +
                                       " s. Stacks up to 40 time(s) (Not affected by Aura Effects)"}}}}}};
    };
    auto run = [&](const std::string& seconds, std::optional<double> stacks = {}) {
        card(seconds);
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["passive"] = {{{"name", "Test Cruelty"}, {"level", 1}}};
        if (stacks) build["config"]["vars"]["test cruelty stacks"] = *stacks;
        return calculateMainSkillDps(loadBuild(data, build)).hitDps;
    };
    const double none = run("4", 0.0) / 1.2;   // no stacks: the aura's +20% alone
    CHECK(run("1") == Approx(none * (1.0 + 0.2 * (1.0 + 0.025 * 2.0 * 1.8 * 1.0))));   // 3.6 stacks
    CHECK(run("4") == Approx(none * (1.0 + 0.2 * (1.0 + 0.025 * 2.0 * 1.8 * 4.0))));   // 14.4 stacks
    CHECK(run("100") == Approx(none * (1.0 + 0.2 * 2.0)));                               // capped at 40
    CHECK(run("4", 10.0) == Approx(none * (1.0 + 0.2 * 1.25)));                         // Config sets them
}

// Thea's Blasphemer (owner, 2026-11-10; docs/review/thea-traits-questions.md 1-6): Sacrificial Pawn on the lone Desecrated
// dummy (+10% additional Erosion Damage taken, a crowd control effect), Mountain of Sins (-20% Erosion Resistance while
// it is under crowd control), Tarnished Sage's speed up all fight, Onset of Depravity's True Damage predicted only, and
// Desecration's build-up on the Dummy's Cold Start.
TEST_CASE("Blasphemer: Sacrificial Pawn, Mountain of Sins, Tarnished Sage, Onset of Depravity, Desecration's build-up") {
    const char* desecrate = "Click the Trait Skill to inflict Desecration on the enemy with the highest rarity within 15m. "
                            "Cooldown: 5s. Inflicts one-third of the max stacks each time (rounded up)";
    const char* erosion = "Converts 100% of Cold Damage to Erosion Damage";
    const char* pawn = "When there are no other enemies within 6m of the Desecrated target, the target gains Sacrificial Pawn";
    const char* mountain = "When a Desecrated target is under a crowd control effect, the target gains Mountain of Sins";
    const char* sage = "+ 60% Attack and Cast Speed when dealing damage to a Desecrated target. Lasts 5s. This effect cannot stack";
    const char* onset = "When inflicting Desecration on an Elite for the first time, deals True Damage equal to 15% of Max Life";
    auto run = [](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object(),
                  std::initializer_list<const char*> flags = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["vars"] = vars;
        build["config"]["flags"] = nlohmann::json::array();
        for (const char* f : flags) build["config"]["flags"].push_back(f);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    for (const char* line : {pawn, mountain, sage, onset}) {
        INFO(line);
        CHECK(parseModLine(line).ok);
        CHECK_FALSE(parseModLine(line).inert);
    }
    const double desecrated = run({erosion, desecrate}).hitDps;
    CHECK(run({erosion, desecrate, pawn}).hitDps == Approx(desecrated * 1.1));
    // Mountain of Sins needs a crowd control effect: none without Sacrificial Pawn here; with it, a 20% cut.
    CHECK(run({erosion, desecrate, mountain}).hitDps == Approx(desecrated));
    CHECK(run({erosion, desecrate, pawn, mountain}).hitDps ==
          Approx(run({erosion, desecrate, pawn, "Damage Penetrates 20% Erosion Resistance"}).hitDps));
    CHECK(run({erosion, desecrate, mountain}, {}, {"slowed"}).hitDps ==
          Approx(run({erosion, desecrate, "Damage Penetrates 20% Erosion Resistance"}, {}, {"slowed"}).hitDps));
    // Tarnished Sage: +60% Cast Speed while the dummy is Desecrated.
    CHECK(run({desecrate, sage}).castsPerSecond == Approx(run({desecrate}).castsPerSecond * 1.6));
    CHECK(run({sage}).castsPerSecond == Approx(run({}).castsPerSecond));
    // Onset of Depravity: 15% of an Elite's Life once, worth dps x 15 / 85, counted only with its Config switch.
    const SkillDpsResult predicted = run({erosion, desecrate, onset});
    CHECK(predicted.dps == Approx(run({erosion, desecrate}).dps));
    CHECK(predicted.depravityDps == Approx(predicted.dps * 15.0 / 85.0));
    CHECK(run({erosion, desecrate, onset}, {}, {"onset of depravity"}).dps == Approx(predicted.dps * 100.0 / 85.0));
    // Desecration's Cold Start: a third of the max (rounded up) every 5 s; Config "desecration stacks" sets it.
    auto ramp = [](const SkillDpsResult& r) {
        for (const ColdRamp& c : r.coldRamps)
            if (c.var == "desecration stacks") return c.perSecond;
        return 0.0;
    };
    CHECK(ramp(run({erosion, desecrate})) == Approx(1.0 / 5.0));
    CHECK(run({erosion, desecrate}, {{"desecration stacks", 1.0}}).hitDps == Approx(desecrated / std::pow(1.15, 2)));
}

// Thea's Incarnation of the Gods and Wisdom of The Gods (owner, 2026-11-10; thea-traits-questions.md 7-13).
TEST_CASE("Tenacious Divinity, Agile Godhood, Incarnation's Low Life uptime, Prophecy of Shelter") {
    auto run = [](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object(),
                  std::initializer_list<const char*> flags = {}) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"][0]["name"] = "Test Bolt";
        // Room for the Config's stacks (the counts are capped at the max).
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"},
                               {"lines", {"+20 to Max Tenacity Blessing Stacks", "+20 to Max Agility Blessing Stacks"}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["vars"] = vars;
        build["config"]["flags"] = nlohmann::json::array();
        for (const char* f : flags) build["config"]["flags"].push_back(f);
        return loadBuild(attackData(), build);
    };
    auto dps = [&](std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object(),
                   std::initializer_list<const char*> flags = {}) { return calculateMainSkillDps(run(lines, vars, flags)); };
    const char* tenacious = "When Tenacity Blessing is at least at 6 stack(s), +38% additional damage. When Tenacity Blessing is at least "
                            "at 10 stack(s), this effect becomes: Deals +11% additional damage to enemies at Low Life for every stack of "
                            "Tenacity Blessing. Stacks up to 17 time(s)";
    const char* agile = "When Agility Blessing is at least at 6 stack(s), +34% additional Attack and Cast Speed. When Agility Blessing is "
                        "at least at 10 stack(s), this effect becomes: When at Low Life, +4% additional damage for every stack of Agility "
                        "Blessing. Stacks up to 17 time(s)";
    const char* incarnation = "Upon inflicting damage, deem this enemy to be at Low Life for 6.5 s. This effect's Cooldown for the same "
                              "enemy: 10 s";
    for (const char* line : {tenacious, agile, incarnation}) {
        INFO(line);
        CHECK(parseModLine(line).ok);
        CHECK_FALSE(parseModLine(line).inert);
    }
    // Tenacious Divinity: +38% at 6-9 Tenacity; from 10, +11% a stack (one multiplier, up to 17) on a Low Life enemy only.
    for (double t : {4.0, 7.0, 10.0, 20.0}) {
        INFO(t);
        const nlohmann::json v = {{"tenacity blessing", t}};
        const double plain = dps({}, v).hitDps;
        CHECK(dps({tenacious}, v).hitDps == Approx(plain * (t >= 6.0 && t < 10.0 ? 1.38 : 1.0)));
        CHECK(dps({tenacious}, v, {"enemy at low life"}).hitDps ==
              Approx(plain * (t >= 10.0 ? 1.0 + 0.11 * std::min(t, 17.0) : t >= 6.0 ? 1.38 : 1.0)));
    }
    // Incarnation: Low Life 6.5 s of every 10 s; Skill Effect Duration lengthens it, Cooldown Recovery Speed shortens the wait.
    const nlohmann::json ten = {{"tenacity blessing", 10.0}};
    const double plain10 = dps({}, ten).hitDps;
    CHECK(dps({tenacious, incarnation}, ten).hitDps == Approx(plain10 * (1.0 + 1.1 * 0.65)));
    CHECK(dps({tenacious, incarnation, "+20% Skill Effect Duration"}, ten).hitDps == Approx(plain10 * (1.0 + 1.1 * 0.78)));
    CHECK(dps({tenacious, incarnation, "+25% Cooldown Recovery Speed"}, ten).hitDps == Approx(plain10 * (1.0 + 1.1 * 0.8125)));
    // Agile Godhood: +34% additional Attack and Cast Speed at 6-9 Agility; from 10, +4% a stack while you are at Low Life.
    const nlohmann::json seven = {{"agility blessing", 7.0}}, twelve = {{"agility blessing", 12.0}};
    CHECK(dps({agile}, seven).castsPerSecond == Approx(dps({}, seven).castsPerSecond * 1.34));
    CHECK(dps({agile}, twelve).castsPerSecond == Approx(dps({}, twelve).castsPerSecond));
    CHECK(dps({agile}, twelve).hitDps == Approx(dps({}, twelve).hitDps));
    CHECK(dps({agile}, twelve, {"low life"}).hitDps == Approx(dps({}, twelve, {"low life"}).hitDps * 1.48));
    // Prophecy of Shelter: +5% additional Defense a Tenacity stack while Tenacity equals Focus (Defences).
    const char* shelter = "+5% additional Defense per stack of Tenacity Blessing when the number of Tenacity Blessing stacks equals the "
                          "number of Focus Blessing stacks";
    const nlohmann::json four = {{"tenacity blessing", 4.0}};
    const double armor = calculateDefences(run({"+1000 Armor"}, four, {"tenacity equals focus blessing"})).armor;
    CHECK(calculateDefences(run({"+1000 Armor", shelter}, four, {"tenacity equals focus blessing"})).armor == Approx(armor * 1.2));
    CHECK(calculateDefences(run({"+1000 Armor", shelter}, four)).armor == Approx(armor));

    // Prophecy of Revelation: +24% additional damage while you have all three Blessings.
    const char* revelation = "+24% additional damage while having Tenacity Blessing, Agility Blessing, and Focus Blessing";
    const ParseResult rev = parseModLine(revelation);
    REQUIRE(rev.ok);
    CHECK(rev.mods.at(0).conditions.size() == 3);
    const nlohmann::json all = {{"tenacity blessing", 2.0}, {"agility blessing", 2.0}, {"focus blessing", 2.0}};
    const nlohmann::json two = {{"tenacity blessing", 2.0}, {"agility blessing", 2.0}, {"focus blessing", 0.0}};
    CHECK(dps({revelation}, all).hitDps == Approx(dps({}, all).hitDps * 1.24));
    CHECK(dps({revelation}, two).hitDps == Approx(dps({}, two).hitDps));
    const nlohmann::json focusOnly = {{"tenacity blessing", 0.0}, {"agility blessing", 0.0}, {"focus blessing", 2.0}};
    CHECK(dps({revelation}, focusOnly).hitDps == Approx(dps({}, focusOnly).hitDps));   // read only Focus before 2026-11-10
}

TEST_CASE("Prophecy of Revelation's Blessing talents: max stacks, thresholds, spends, gains on ailing enemies") {
    // Owner, 2026-11-10 (docs/review/thea-prophecy-of-revelation-questions.md 8): "Max Focus Blessing" stacks are the
    // max; gains on hits sit at max on the dummy, their rate kept for the Cold Start; a spend takes one stack, back at
    // the build's gain; Bladerunner's burst follows the Multistrike chain; Onslaughter reads the main skill's tags.
    auto run = [](const std::string& skill, std::initializer_list<const char*> lines, const nlohmann::json& vars = nlohmann::json::object(),
                  std::initializer_list<const char*> flags = {}, GameData data = attackData()) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+20 to Max Tenacity Blessing Stacks"}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["vars"] = vars;
        build["config"]["flags"] = nlohmann::json::array();
        for (const char* f : flags) build["config"]["flags"].push_back(f);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    for (const char* line : {"If you have dealt Fire Damage recently, 0.6% additional Lightning and Cold Damage for each stack of Max Focus "
                             "Blessing. Stacks up to 18 time(s)",
                             "There is a 50% chance to consume 1 stack of Agility Blessing when casting a Projectile Skill",
                             "+140% Critical Strike Rating when a Projectile Skill consumes Agility Blessing",
                             "90% of Multistrike Chance also applies to Attack Damage bonuses when an Attack Skill consumes Agility Blessing",
                             "Gains max stacks of Agility Blessing and +6% additional Attack Speed for 4s upon reaching Max Multistrike Count",
                             "While having Lucky Damage, consumes 1 stack of Agility Blessing every 4s, making Hit Damage Very Lucky for the next 4s",
                             "Gains 1 stack of Tenacity Blessing when dealing damage to Ignited enemies. Interval: 0.1s",
                             "Gains 1 stack of Agility Blessing upon Regaining",
                             "+12% Strength when the Main Skill has the Strength tag, but lacks both Dexterity and Intelligence tags",
                             "+5 Critical Strike Rating against Frostbitten enemies for each stack of Max Focus Blessing. Stacks up to 18 time(s)",
                             "+4 Max Frostbite Rating per stack of Max Focus Blessing. Stacks up to 18 time(s)",
                             "+1 to Max Ignite Stacks while having at least 10 stack(s) of Tenacity Blessing"}) {
        INFO(line);
        const ParseResult p = parseModLine(line);
        CHECK(p.ok);
        CHECK_FALSE(p.inert);
    }
    // Max Focus Blessing: the max (4 + 3), however many are held.
    const char* elementalist = "If you have dealt Fire Damage recently, 0.6% additional Lightning and Cold Damage for each stack of Max "
                               "Focus Blessing. Stacks up to 18 time(s)";
    for (double held : {0.0, 2.0}) {
        const nlohmann::json v = {{"focus blessing", held}};
        const double plain = run("Test Bolt", {"+3 to Max Focus Blessing Stacks"}, v, {"dealt fire damage recently"}).hitDps;
        CHECK(run("Test Bolt", {"+3 to Max Focus Blessing Stacks", elementalist}, v, {"dealt fire damage recently"}).hitDps ==
              Approx(plain * (1.0 + 0.006 * 7.0)));
    }
    // "while having at least 10 stack(s)" is a threshold, not "while active".
    const char* warrior = "+60% additional damage against enemies at Low Life or Full Life while having at least 10 stack(s) of Tenacity Blessing";
    for (double t : {9.0, 10.0}) {
        const nlohmann::json v = {{"tenacity blessing", t}};
        CHECK(run("Test Strike", {warrior}, v, {"enemy at full life"}).hitDps ==
              Approx(run("Test Strike", {}, v, {"enemy at full life"}).hitDps * (t >= 10.0 ? 1.6 : 1.0)));
    }
    // Marksman: half the Projectile casts spend a stack (the hits bring them back), and those get +140% Crit Rating.
    const char* onHit = "Gains 1 stack of Agility Blessing on hit";
    const char* spend = "There is a 50% chance to consume 1 stack of Agility Blessing when casting a Projectile Skill";
    CHECK(run("Test Arrows", {onHit, spend, "+140% Critical Strike Rating when a Projectile Skill consumes Agility Blessing"}).critChance ==
          Approx(run("Test Arrows", {onHit, spend, "+70% Critical Strike Rating"}).critChance));
    // No gain: nothing to spend.
    CHECK(run("Test Arrows", {spend, "+140% Critical Strike Rating when a Projectile Skill consumes Agility Blessing"}).critChance ==
          Approx(run("Test Arrows", {spend}).critChance));
    // Assassin: Very Lucky all the time while the gain brings a stack every 4 s.
    const char* assassin = "While having Lucky Damage, consumes 1 stack of Agility Blessing every 4s, making Hit Damage Very Lucky for the next 4s";
    CHECK(run("Test Strike", {"Deals Lucky Damage", onHit, assassin}).hitDps ==
          Approx(run("Test Strike", {"Deals Lucky Damage", onHit, "Very Lucky Damage"}).hitDps));
    CHECK(run("Test Strike", {"Deals Lucky Damage", assassin}).hitDps == Approx(run("Test Strike", {"Deals Lucky Damage"}).hitDps));
    // Bladerunner: chains come well within 4 s, so the +6% additional Attack Speed is always up; none without Multistrike.
    const char* burst = "Gains max stacks of Agility Blessing and +6% additional Attack Speed for 4s upon reaching Max Multistrike Count";
    const char* multistrike = "+100% chance to Multistrike";
    CHECK(run("Test Strike", {multistrike, burst}, {}, {"standing still while attacking"}).castsPerSecond ==
          Approx(run("Test Strike", {multistrike, "+6% additional Attack Speed", onHit}, {}, {"standing still while attacking"}).castsPerSecond));
    CHECK(run("Test Strike", {burst}).castsPerSecond == Approx(run("Test Strike", {}).castsPerSecond));
    // Onslaughter: from the main skill's tags as written.
    const char* onslaught = "+40% additional damage when the Main Skill has the Strength tag, but lacks both Dexterity and Intelligence tags";
    CHECK(run("Test Strike", {onslaught}).hitDps == Approx(run("Test Strike", {}).hitDps));
    GameData strength = attackData();
    strength.skills["Test Strike"]["tags"].push_back("Strength");
    CHECK(run("Test Strike", {onslaught}, {}, {}, strength).hitDps == Approx(run("Test Strike", {}, {}, {}, strength).hitDps * 1.4));
    strength.skills["Test Strike"]["tags"].push_back("Dexterity");
    CHECK(run("Test Strike", {onslaught}, {}, {}, strength).hitDps == Approx(run("Test Strike", {}, {}, {}, strength).hitDps));
    // Warlord: Tenacity on an Ignited enemy only; held at max then.
    const char* ignited = "Gains 1 stack of Tenacity Blessing when dealing damage to Ignited enemies. Interval: 0.1s";
    const char* tenacityDamage = "+10% additional damage while Tenacity Blessing is active";
    CHECK(run("Test Strike", {ignited, tenacityDamage}).hitDps == Approx(run("Test Strike", {}).hitDps));
    CHECK(run("Test Strike", {ignited, tenacityDamage}, {}, {"ignited"}).hitDps ==
          Approx(run("Test Strike", {}, {}, {"ignited"}).hitDps * 1.1));
    // Druid: Agility on Regain, a hit at most once a Regain Interval (0.5 s): the Cold Start's rate.
    const SkillDpsResult regain = run("Test Strike", {"Gains 1 stack of Agility Blessing upon Regaining"});
    const auto ramp = std::ranges::find_if(regain.coldRamps, [](const ColdRamp& c) { return c.var == "agility blessing"; });
    REQUIRE(ramp != regain.coldRamps.end());
    CHECK(ramp->perSecond == Approx(std::min(regain.castsPerSecond * regain.hitsPerCast, 2.0)));
}

TEST_CASE("Regained in the last 8s: on whenever Regain fires, its count from the hits or Split Form's interval") {
    // Owner, 2026-12-04: the Druid's "if you have Regained in the last 8s" lines are on whenever Regain fires: on a hit,
    // at most once a Regain Interval (0.5 s: 16 times in 8 s), or every interval with no hit ("Life Regain no longer
    // requires a hit to activate"). No Regain, none.
    auto run = [](std::initializer_list<const char*> lines, std::initializer_list<const char*> flags = {}) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["flags"] = nlohmann::json::array();
        for (const char* f : flags) build["config"]["flags"].push_back(f);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const char* damage = "+24% Attack Damage if you have Regained in the last 8s";
    const char* speed = "+2% additional Attack Speed for each time you have Regained in the last 8s. Stacks up to 4 time(s)";
    const char* regain = "+10% Life Regain";
    const SkillDpsResult plain = run({regain});
    CHECK(run({regain, damage}).hitDps > plain.hitDps * 1.01);
    CHECK(run({regain, speed}).castsPerSecond == Approx(plain.castsPerSecond * 1.08));
    // No Regain: neither.
    const SkillDpsResult none = run({});
    CHECK(run({damage, speed}).hitDps == Approx(none.hitDps));
    // The Config's own switch wins.
    nlohmann::json off = attackBuild(false, false);
    off["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {regain, damage}}});
    off["config"]["flags_off"] = {"regained in the last 8s"};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), off)).hitDps == Approx(plain.hitDps));
    // The count: hits a second, at most once an interval; 8 s of them.
    const char* slow = "+1% additional Attack Speed for each time you have Regained in the last 8s. Stacks up to 100 time(s)";
    const SkillDpsResult counted = run({regain, slow, "+300% additional Regain Interval"});   // 2 s: 4 times
    const SkillDpsResult base = run({regain, "+300% additional Regain Interval"});
    CHECK(counted.castsPerSecond == Approx(base.castsPerSecond * 1.04));
}

TEST_CASE("Licorice Tincture Blend: the third slot is the Special Scent Bottle, its Ingredient unscaled by Elixir Skill Effect") {
    // "Obtain a Special Scent Bottle ... The third Active Skill slot is treated as the Special Scent Bottle" with "1
    // Ingredient": Mia's Tenacity Dew in the third slot takes Thunder Dragon Scale (Lv. 3: +10% additional damage for you
    // and your Minions, "not affected by the effects of Elixir Skills"), up with the Elixir Effect.
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
    nlohmann::json build = nlohmann::json::parse(in);
    for (auto& n : build["traits"]["nodes"])
        if (n["name"] == "Everlasting Nectar") n = {{"name", "Licorice Tincture Blend"}, {"level", 3}};
    build["traits"]["picks"][2] = "Licorice Tincture Blend";
    REQUIRE(build["skills"]["active"][2]["name"] == "Tenacity Dew");
    const double plain = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    build["skills"]["active"][2]["ingredients"] = {"Thunder Dragon Scale"};
    const BuildState state = loadBuild(gameData(), build);
    const auto dew = std::ranges::find_if(state.elixirs, [](const auto& e) { return e.name == "Tenacity Dew"; });
    REQUIRE(dew != state.elixirs.end());
    CHECK(dew->specialBottle);
    CHECK_FALSE(dew->scentBottle);
    REQUIRE(dew->fixedEffects.size() >= 1);
    for (const LineReport& l : state.lines)
        if (l.source.find("Thunder Dragon Scale") != std::string::npos) {
            INFO(l.line << " -> " << l.error);
            CHECK(l.ok);
        }
    // The Basic Scent Bottle in the second slot keeps its Ingredients.
    const auto stinger = std::ranges::find_if(state.elixirs, [](const auto& e) { return e.name == "Scorpion Stinger Distillate"; });
    REQUIRE(stinger != state.elixirs.end());
    CHECK(stinger->scentBottle);
    CHECK(calculateMainSkillDps(state).dps > plain);
}

TEST_CASE("Full DPS pools the parts' events: an attack part's Multistrike keeps up a buff for every part") {
    // Owner, 2026-11-22: Aim on Multistrike is cast by whichever skill Multistrikes; the spell main skill alone has none.
    nlohmann::json build = youga3();
    build["config"]["vars"].erase("aim uptime");   // the build's own setting
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+100% Multistrike Chance"}}});
    for (auto& s : build["skills"]["active"])
        if (s.is_object() && s.value("name", "") == "Aim") s["supports"][0] = {{"name", "Activation Medium: Multistrike"}};
    const double alone = calculateMainSkillDps(loadBuild(gameData(), build)).dps;
    nlohmann::json onCooldown = build;
    onCooldown["config"]["vars"]["medium events per second: Activation Medium: Multistrike"] = 1e9;
    const double cast = calculateMainSkillDps(loadBuild(gameData(), onCooldown)).dps;
    REQUIRE(alone < cast);   // Homing Frost Bolt never Multistrikes
    build["skills"]["active"].push_back({{"name", "Thunder Spike"}, {"full_dps", true}});
    const FullDpsResult full = calculateFullDps(gameData(), build);
    REQUIRE(full.parts.size() == 2);
    REQUIRE(full.parts[1].result.mediumEventRates.contains("Activation Medium: Multistrike"));
    CHECK(full.parts[1].result.mediumEventRates.at("Activation Medium: Multistrike") > 0.0);
    CHECK(full.parts[0].dps == Approx(cast).epsilon(1e-6));   // its chains are far more often than Aim's cooldown
    CHECK(full.dps == Approx(full.parts[0].dps + full.parts[1].dps));
}

TEST_CASE("Coverage Set 3 (owner, 2026-12-04): Blessing Effect, additional Curse Effect, followers' curses") {
    // Blessing Effect scales each stack's bonuses; "additional" multiplies; -100% additional turns them off.
    const char* focus = "Gains 1 stack of Focus Blessing upon inflicting damage. Interval: 1 s";
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    REQUIRE(skillWith("Test Bolt", {focus}).hitDps == Approx(bolt * 1.20));
    CHECK(skillWith("Test Bolt", {focus, "+50% Focus Blessing Effect"}).hitDps == Approx(bolt * 1.30));
    CHECK(skillWith("Test Bolt", {focus, "+50% Agility Blessing Effect"}).hitDps == Approx(bolt * 1.20));
    CHECK(skillWith("Test Bolt", {focus, "-100% additional Tenacity Blessing, Agility Blessing, and Focus Blessing Effect"}).hitDps ==
          Approx(bolt));

    auto run = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Bolt";
        build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Hex"}}};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    // Shackles of Malice: Defile: "+X% additional Curse Effect for the target": its own multiplier on the curse.
    const char* defile = "When the supported skill hits a target, +50% additional Curse Effect for the target for 4s";
    CHECK(run({defile}) == Approx(bolt * 1.30));
    CHECK(run({defile, "+50% Curse Effect"}) == Approx(bolt * 1.45));
    // Followers' curses take slots in the one shared curse limit: Brand of Agony's curse (here Timid, +39%) and its
    // extra slot keep both; "Followers can inflict N additional Curse(s)" raises the shared limit (ASSUMED).
    const char* brand = "Brand of Agony : Can inflict 1 additional Curse(s), and units within the Safeguard Ring summoned by "
                        "this skill are cursed by Lv. 20 Timid";
    CHECK(run({brand}) == Approx(bolt * 1.39 * 1.20));
    const char* timid = "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 0.2 s";
    CHECK(run({timid}) == Approx(bolt * 1.39));
    CHECK(run({timid, "Followers can inflict 4 additional Curse(s)"}) == Approx(bolt * 1.39 * 1.20));
}

TEST_CASE("Coverage Set 3 (owner, 2026-12-04): Ronin, Hare's Agility, Demolisher Paralysis, Bitter Thunder, Warcry lines") {
    // Ronin: "Every 1 s, +10% additional Melee Damage for the next Main Skill used": one use a second gets it.
    const SkillDpsResult strike = withLines({});
    REQUIRE(strike.castsPerSecond > 1.0);
    CHECK(withLines({"Every 1 s, +10% additional Melee Damage for the next Main Skill used"}).hitDps ==
          Approx(strike.hitDps * (1.0 + 0.10 / strike.castsPerSecond)));
    CHECK(skillWith("Test Bolt", {"Every 1 s, +10% additional Melee Damage for the next Main Skill used"}).hitDps ==
          Approx(skillWith("Test Bolt", {}).hitDps));

    // Hare's Agility: never up standing still; moving while attacking, at its 5 stacks (ASSUMED).
    const char* hare = "When exiting Stand Still, gains 1 stack of buff that lasts for 2s, up to 5 times. +14% additional damage "
                       "dealt to enemies in proximity for each stack of buff. +8% Attack Speed";
    CHECK(withLines({hare}).hitDps == Approx(strike.hitDps));
    auto moving = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json gloves = {{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) gloves["lines"].push_back(l);
        build["items"].push_back(gloves);
        build["config"]["flags_off"] = nlohmann::json::array({"standing still while attacking"});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult still = moving({}), hared = moving({hare});
    CHECK(hared.hitDps / hared.castsPerSecond == Approx(still.hitDps / still.castsPerSecond * 1.70));
    CHECK(hared.castsPerSecond > still.castsPerSecond);

    // Demolisher slates: Paralysis while casting a Demolisher skill (+15% damage taken), and +10% additional damage
    // scaled by Paralysis Effect as Paralysis is.
    const char* inflict = "Inflicts Paralysis on enemies within 15m when casting a Demolisher Skill";
    const char* bonus = "Demolisher Skills deal +10% additional damage to Paralysis enemies. Bonuses to Paralysis are also applied to this bonus";
    const double charge = skillWith("Savage Charge", {}).hitDps;
    CHECK(skillWith("Savage Charge", {inflict}).hitDps == Approx(charge * 1.15));
    CHECK(skillWith("Savage Charge", {inflict, bonus, "+100% Paralysis Effect"}).hitDps == Approx(charge * 1.30 * 1.20));
    CHECK(skillWith("Test Strike", {inflict}).hitDps == Approx(strike.hitDps));

    // Bitter Thunder (owner): up 5 s of a 10 s cooldown; Cooldown Recovery does not shorten it, Skill Duration lengthens it.
    const char* thunder = "Bestows the surging power of lightning to the pact holder, granting +19% additional Lightning Damage "
                          "and +20% additional Max Damage for 5s. Cooldown: 10s.";
    const ParseResult bt = parseModLine(thunder);
    REQUIRE(bt.ok);
    CHECK(bt.mods.at(0).timedSeconds == 5.0);
    CHECK(bt.mods.at(0).timedCooldown == 10.0);
    const double spark = skillWith("Test Spark", {}).hitDps;
    const double half = skillWith("Test Spark", {thunder}).hitDps;
    CHECK(half > spark);
    CHECK(skillWith("Test Spark", {thunder, "+100% Cooldown Recovery Speed"}).hitDps == Approx(half));
    CHECK(skillWith("Test Spark", {thunder, "+100% Skill Duration"}).hitDps > half);

    // Raging Warcry counts the Warcry's enemies; "Warcry is cast immediately" skips its cast animation.
    const ParseResult raging = parseModLine("+4% Demolisher Charge Recovery Speed for each enemy affected, stacking up to 8 times");
    REQUIRE(raging.mods.at(0).per);
    CHECK(raging.mods.at(0).per->var == "enemies affected by warcry");
    CHECK(parseModLine("Warcry is cast immediately").mods.at(0).stat == "WarcryInstant");
    const ParseResult kitty = parseModLine("Immediately casts Warcry. +25% additional Warcry Skill Effect");
    REQUIRE(kitty.mods.size() == 2);
    CHECK(kitty.mods.at(1).stat == "WarcryEffect");
    // "+1 Projectile Jump": the Jumps skills read, for Projectile skills (Horizontal ones for the Horizontal line).
    const ParseResult jump = parseModLine("+1 Horizontal Projectile Jump");
    CHECK(jump.mods.at(0).stat == "Jumps");
    CHECK(jump.mods.at(0).requiredTags == (bit(SkillTag::Projectile) | bit(SkillTag::Horizontal)));
}

TEST_CASE("Miraculous Gain's Empower or Defensive pick draws from every such card (owner, 2026-12-04)") {
    // "Triggers a Lv. 20 Empower Skill or Defensive Skill that might be useful": any Empower or Defensive skill with a card.
    auto build = [](bool touch) {
        nlohmann::json b = {{"skills", {{"main", "Fire Burst"}, {"active", {{{"name", "Fire Burst"}}}}}},
                            {"config", {{"vars", {{"elixir skills cast recently", 4}}}}}};
        if (touch) b["extra_lines"] = {"Triggers Miraculous Gain when casting an Elixir Skill"};
        return loadBuild(gameData(), b);
    };
    const BuildState with = build(true);
    const auto picked = std::ranges::count_if(with.mods.mods(), [](const Mod& m) { return m.source.starts_with("Miraculous Gain: "); });
    CHECK(picked > 10);
    CHECK(std::ranges::none_of(build(false).mods.mods(), [](const Mod& m) { return m.source.starts_with("Miraculous Gain: "); }));
    CHECK(calculateMainSkillDps(with).dps > calculateMainSkillDps(build(false)).dps);
}
