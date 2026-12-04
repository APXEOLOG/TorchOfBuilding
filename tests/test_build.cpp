// Build tests: whole builds against their dummy runs and hand calculations, the character sheet, Full DPS.
// The other areas are in test_build_*.cpp, their helpers in build_fixtures.h. A new test goes in its area's file.
#include "build_fixtures.h"

using namespace tob;
using namespace buildtest;
using Catch::Approx;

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
    // The main stats' factor is on the Additional Damage Bonus row, as the game's sheet (owner, 2026-11-22).
    double expected = 1.0;
    for (const DpsFactor& f : r.factors)
        if (f.name == "Additional damage" || f.name.starts_with("Main stats")) expected *= f.value;
    CHECK(additional == Approx(expected).epsilon(0.001));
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

TEST_CASE("A spell's sheet shows its damage range, whole and by type (2026-11-11)") {
    auto rangeRow = [](const SkillDpsResult& r, const std::string& name) {
        for (const SheetStat& s : r.sheet)
            if (s.name == name) return s.value;
        return std::string("missing");
    };
    const SkillDpsResult plain = skillWith("Test Spark", {});
    const SkillDpsResult doubled = skillWith("Test Spark", {"+100% damage", "-50% additional min damage"});
    CHECK(rangeRow(plain, "Total Spell Damage") == rangeRow(plain, "Lightning Spell Damage"));
    CHECK(rangeRow(plain, "Total Spell Damage") != "missing");
    const DamageRange& a = plain.sheetRanges[index(DamageType::Lightning)];
    const DamageRange& b = doubled.sheetRanges[index(DamageType::Lightning)];
    CHECK(b.min == Approx(a.min));   // x2 increased, x0.5 to the min
    CHECK(b.max == Approx(a.max * 2.0));
    CHECK(rangeRow(plain, "Cold Spell Damage") == "missing");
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

    // A hand-cast rotation (owner, 2026-12-04): 3 casts of the main skill, then 1 of Ice Lances. Each part's share of the
    // time is its casts x its seconds per cast over the round's; one with no rotation casts stays at its full rate.
    {
        nlohmann::json rot = b;
        rot["skills"]["active"][0]["rotation_casts"] = 3;
        rot["skills"]["active"][2]["rotation_casts"] = 1;
        const FullDpsResult r = calculateFullDps(gameData(), rot);
        REQUIRE(r.parts.size() == 2);
        const double t0 = 3.0 / both.parts[0].result.castsPerSecond, t1 = 1.0 / both.parts[1].result.castsPerSecond;
        CHECK(r.parts[0].rotationShare == Approx(t0 / (t0 + t1)));
        CHECK(r.parts[1].rotationShare == Approx(t1 / (t0 + t1)));
        CHECK(r.dps == Approx(main * t0 / (t0 + t1) + other * t1 / (t0 + t1)));
        rot["skills"]["active"][2].erase("rotation_casts");
        CHECK(calculateFullDps(gameData(), rot).dps == Approx(main + other));
    }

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
