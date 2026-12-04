// The Dummy simulator (tob/Dummy.h; docs/review/dummy-simulator-questions.md): a dummy run hit by hit, read as the
// game's damage meter reads it, and many runs averaging the app's long-run DPS.
#include "build_fixtures.h"

#include "tob/Dummy.h"

#include <numeric>

using namespace tob;
using namespace buildtest;
using Catch::Approx;

namespace {

// The mean "Average DPS in a span of time" over long runs.
double longRunMean(const SkillDpsResult& r, double seconds, int runs) {
    DummySettings s;
    s.seconds = seconds;
    s.runs = runs;
    s.seed = 7;
    return simulateDummy({&r}, s).span.mean;
}

} // namespace

TEST_CASE("Dummy meter: counts from the first hit, the 5 s rows divide by 5 (owner's clip, 2026-11-09)") {
    // One 100 hit a second, no crit, no range: hits at 0, 1, ..., 9 s.
    SkillDpsResult r;
    r.dps = r.uncappedDps = r.hitDps = 100.0;
    r.castsPerSecond = 1.0;
    DummySettings s;
    s.seconds = 10.0;
    const DummyRun run = simulateDummyRun({&r}, s, 0);
    REQUIRE(run.rolling5s.size() == 300);
    CHECK(run.total == Approx(1000.0));
    CHECK(run.spanDps == Approx(100.0));            // over the 10 whole seconds
    CHECK(run.rolling5s[0] == Approx(20.0));        // the first hit, over 5 s already
    CHECK(run.rolling5s[149] == Approx(100.0));     // hits at 0-4 s
    CHECK(run.rolling5s[150] == Approx(100.0));     // the 0 s hit has left, the 5 s one come
    CHECK(run.last5s == Approx(100.0));             // hits at 5-9 s
    CHECK(run.highest5s == Approx(100.0));
    // Stopped part way ("Stop recounting"): the meter as it stood then.
    const DummyMeter at = dummyMeterAt(run, 150);   // 5 s: the hits at 0-4 s
    CHECK(at.seconds == Approx(5.0));
    CHECK(at.total == Approx(500.0));
    CHECK(at.spanDps == Approx(100.0));
    CHECK(at.last5s == Approx(100.0));
    const DummyMeter early = dummyMeterAt(run, 45);   // 1.5 s: two hits, over the 1 whole second shown
    CHECK(early.spanDps == Approx(200.0));
    CHECK(early.highest5s == Approx(40.0));
    CHECK(dummyMeterAt(run, 0).total == 0.0);
    // A run shorter than a second still divides the span by 1.
    s.seconds = 0.5;
    CHECK(simulateDummyRun({&r}, s, 0).spanDps == Approx(100.0));
    // Damage over time comes evenly: 50 a second from the steady part.
    SkillDpsResult dot;
    dot.dps = dot.uncappedDps = 50.0;
    s.seconds = 10.0;
    const DummyRun even = simulateDummyRun({&dot}, s, 0);
    CHECK(even.spanDps == Approx(50.0));
    CHECK(even.last5s == Approx(50.0));
    CHECK(even.rolling5s[29] == Approx(10.0));   // 1 s of it, over 5
}

TEST_CASE("Dummy: crits and Double Damage roll, the seed repeats a run") {
    SkillDpsResult r;
    r.dps = r.uncappedDps = r.hitDps = 1000.0;
    r.castsPerSecond = 4.0;
    r.critChance = 0.5;
    r.critHitRatio = 3.0;
    r.doubleDamageChance = 0.3;
    r.hitSpread = 0.2;
    DummySettings s;
    s.seconds = 10.0;
    s.runs = 300;
    const DummyReport a = simulateDummy({&r}, s), b = simulateDummy({&r}, s);
    CHECK(a.span.p50 == b.span.p50);
    CHECK(a.span.p5 < a.span.p50);
    CHECK(a.span.p95 > a.span.p50);
    CHECK(a.highest5s.p50 >= a.last5s.p50);
    CHECK(a.span.mean == Approx(1000.0).epsilon(0.02));
    s.seed = 2;
    CHECK(simulateDummy({&r}, s).first.total != a.first.total);
    // A run stopped early reads as a shorter run of the same rolls.
    DummySettings shorter = s;
    shorter.seconds = 4.0;
    const DummyRun whole = simulateDummyRun({&r}, s, 0), part = simulateDummyRun({&r}, shorter, 0);
    const DummyMeter stopped = dummyMeterAt(whole, part.frames.size());
    CHECK(stopped.total == Approx(part.total));
    CHECK(stopped.spanDps == Approx(part.spanDps));
    CHECK(stopped.highest5s == Approx(part.highest5s));
    CHECK(stopped.last5s == Approx(part.last5s));
    std::vector<double> v{4.0, 1.0, 3.0, 2.0, 5.0};
    CHECK(dummyQuantile(v, 0.5) == Approx(3.0));
    CHECK(dummyQuantile(v, 0.25) == Approx(2.0));
    CHECK(dummyQuantile(v, 0.1) == Approx(1.4));
}

// Thunder Spike's casts in the owner's clip (2026-11-26) spread as each of True Body's and its Shadows' hits rolling its own
// crit and range, not as one hit 2.3x the size.
TEST_CASE("Dummy: each Shadow's hits roll on their own, the first at full damage, the rest at 30%") {
    SkillDpsResult r;
    r.dps = r.uncappedDps = r.hitDps = 2300.0;
    r.castsPerSecond = 1.0;
    r.shadowCount = 2.0;
    DummySettings s;
    s.seconds = 10.0;
    // No crit, no range: each cast lands 1000 + 1000 + 300 together, the cast's whole 2300.
    const DummyRun plain = simulateDummyRun({&r}, s, 0);
    CHECK(plain.frames[0] == Approx(2300.0));
    CHECK(plain.spanDps == Approx(2300.0));
    // A crit lands on one hit, so a cast comes in more sizes than all-crit or none (as one hit it would be two).
    r.critChance = 0.5;
    r.critHitRatio = 2.0;
    s.runs = 200;
    const DummyRun rolled = simulateDummyRun({&r}, s, 3);
    std::set<long> sizes;
    for (double f : rolled.frames)
        if (f > 0.0) sizes.insert(std::lround(f));
    CHECK(sizes.size() > 2);
    CHECK(simulateDummy({&r}, s).span.mean == Approx(2300.0).epsilon(0.02));
    // A fraction of a Shadow rolls one more at its fraction, keeping the average.
    r.shadowCount = 1.5;
    r.dps = r.uncappedDps = r.hitDps = 2150.0;
    CHECK(simulateDummy({&r}, s).span.mean == Approx(2150.0).epsilon(0.02));
}

TEST_CASE("Dummy: many runs average the app's DPS (Mia_Sage_2)") {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
    REQUIRE(in);
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), nlohmann::json::parse(in)));
    REQUIRE(r.dps > 0.0);
    // Nothing pauses her (owner, 2026-11-10): Immolating World's trigger casts True Flame Immolation, and her second trait
    // (Pungent Stimulant Salt) prepares Secret Origin Unleash.
    CHECK_FALSE(r.pausesForCasts);
    CHECK(r.handCasts.empty());
    CHECK(longRunMean(r, 300.0, 20) == Approx(r.dps).epsilon(0.01));
}

TEST_CASE("Dummy: a hit's range is the main hand's flat damage") {
    CHECK(withLines({}).hitSpread == 0.0);   // the Test Axe hits for 100 - 100, its added 20 - 20
    // 20 - 60 added: the range is (max - min) / (max + min) of the hit's flat damage, a small share beside the axe's.
    const SkillDpsResult r = withLines({"Adds 20 - 60 Physical Damage to Attacks"});
    CHECK(r.hitSpread > 0.0);
    CHECK(r.hitSpread < 0.2);
}

TEST_CASE("Dummy: many runs average the app's DPS (Seething Silhouette, Fury's Onslaught)") {
    const GameData data = seethingSilhouetteData();
    nlohmann::json build = attackBuild(false, false);
    build["traits"] = {{"tree", "Seething_Silhouette"},
                       {"nodes", {{{"name", "Seething Silhouette"}, {"level", 1}}, {{"name", "Fury's Onslaught"}, {"level", 1}}}}};
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(r.berserkParts);
    REQUIRE(r.berserkParts->spirit);
    CHECK(r.berserkParts->spiritShare < 1.0);   // the Spirit arrives 0.9 s into Berserk
    CHECK(r.berserkParts->buildUpSeconds == Approx(r.rageBuildUp));
    CHECK(longRunMean(r, 1200.0, 10) == Approx(r.dps).epsilon(0.01));
    // The cycle shows in a short run: the build-up's 5 s windows read below Berserk's.
    DummySettings s;
    s.seconds = 60.0;
    const DummyReport rep = simulateDummy({&r}, s);
    CHECK(rep.highest5s.p50 > rep.span.p50);
    // Ritual of Offering: you are Disarmed while Berserk, the Spirit alone attacks then.
    build["traits"]["nodes"][1]["name"] = "Ritual of Offering";
    const SkillDpsResult ritual = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(ritual.berserkParts);
    CHECK(ritual.berserkParts->armedShare == 0.0);
    CHECK(longRunMean(ritual, 1200.0, 10) == Approx(ritual.dps).epsilon(0.01));
}

TEST_CASE("Dummy: Life over the run follows the Berserk cycle's Life swing") {
    // Ritual of Offering's self-damage (1% of current Life every 0.2 s while Berserk) against Split Form's passive Regain
    // (+30% every 0.2 s): Life falls in Berserk and comes back in the build-up (test_build_heroes.cpp has the swing).
    const GameData data = seethingSilhouetteData();
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+30% Life Regain", "-60% additional Regain Interval"}}});
    nlohmann::json nodes = nlohmann::json::array();
    for (const char* n : {"Seething Silhouette", "Ritual of Offering", "Self-damage", "Hysteria", "Split Form"}) nodes.push_back({{"name", n}, {"level", 1}});
    build["traits"] = {{"tree", "Seething_Silhouette"}, {"nodes", nodes}};
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(r.berserkParts);
    const BerserkParts& c = *r.berserkParts;
    REQUIRE(c.berserkLife);
    REQUIRE(c.uptime > 0.0);
    REQUIRE(c.uptime < 1.0);
    const double seconds = 600.0, top = r.defences.unsealedLife, maxLife = r.defences.maxLife;
    const std::vector<double> life = dummyLife(r, seconds);
    REQUIRE(life.size() == 600 * kDummyFramesPerSecond);
    CHECK(life.front() == Approx(top).epsilon(0.01));   // full at the first hit (the build-up takes none)
    CHECK(*std::ranges::min_element(life) < 0.99 * top);
    CHECK(*std::ranges::max_element(life) <= top + 1e-6);
    // Settled, its average Missing Life is the engine's: each part's average, by its share of the time.
    double missing = 0.0;
    const std::size_t from = life.size() / 2;
    for (std::size_t f = from; f < life.size(); ++f) missing += (maxLife - life[f]) / maxLife * 100.0;
    missing /= static_cast<double>(life.size() - from);
    CHECK(missing == Approx((1.0 - c.uptime) * c.buildUpMissing + c.uptime * c.berserkMissing).margin(0.5));
    // A run carries it, and a build whose Life holds steady has none.
    DummySettings s;
    s.seconds = 10.0;
    CHECK(simulateDummyRun({&r}, s, 0).life.size() == 10 * kDummyFramesPerSecond);
    const SkillDpsResult plain = withLines({});
    CHECK(simulateDummyRun({&plain}, s, 0).life.empty());
}

TEST_CASE("Dummy damage cap: 3T in each fixed block of 6 frames (owner, 2026-11-09; fixed blocks 2026-11-23)") {
    // One 30T hit a second: each lands in one window, which keeps 3T of it.
    SkillDpsResult r;
    r.dps = r.uncappedDps = r.hitDps = 30e12;
    r.castsPerSecond = 1.0;
    DummySettings s;
    s.seconds = 10.0;
    CHECK(simulateDummyRun({&r}, s, 0).spanDps == Approx(30e12));
    s.damageCap = true;
    const DummyRun capped = simulateDummyRun({&r}, s, 0);
    CHECK(capped.spanDps == Approx(3e12));
    CHECK(capped.highest5s == Approx(3e12));
    // A 30T hit every 0.1 s: each fixed block of 6 frames keeps 3T, from a rolled starting frame; the meter never reads
    // over 15T (owner, 2026-11-09).
    SkillDpsResult fast = r;
    fast.dps = fast.uncappedDps = fast.hitDps = 300e12;
    fast.castsPerSecond = 10.0;
    const DummyRun sliding = simulateDummyRun({&fast}, s, 0);
    CHECK(*std::ranges::max_element(sliding.rolling5s) <= 15e12 * (1.0 + 1e-9));
    CHECK(sliding.highest5s == Approx(15e12));
    bool blocksHold = false;   // for one starting frame, every block holds at most 3T
    for (std::size_t phase = 0; phase < 6 && !blocksHold; ++phase) {
        blocksHold = true;
        for (std::size_t f = phase; f + 6 <= sliding.frames.size(); f += 6) {
            double sum = 0.0;
            for (std::size_t g = f; g < f + 6; ++g) sum += sliding.frames[g];
            blocksHold = blocksHold && sum <= 3e12 * (1.0 + 1e-9);
        }
    }
    CHECK(blocksHold);
    // Fixed, not sliding: a 10T hit every 5 frames (6 a second) keeps 3T in every block, 15T a second; a sliding cap
    // would keep every second hit, 9T.
    SkillDpsResult six = r;
    six.dps = six.uncappedDps = six.hitDps = 60e12;
    six.castsPerSecond = 6.0;
    CHECK(simulateDummyRun({&six}, s, 0).spanDps == Approx(15e12).epsilon(0.02));
    // The span row divides by whole seconds: 1.9 s of capped damage (28.5T) over 1 s still reads the cap, 15T.
    CHECK(dummyMeterAt(sliding, 57).spanDps == Approx(15e12));
    CHECK(dummyMeterAt(sliding, 57).total > 15e12);
    // Spread evenly, 6T a second is 0.6T a window: under the cap, untouched.
    SkillDpsResult even;
    even.dps = even.uncappedDps = 6e12;
    CHECK(simulateDummyRun({&even}, s, 0).spanDps == Approx(6e12));
    // A build already capped by its Config is taken uncapped, then capped window by window (not twice).
    SkillDpsResult configCapped = r;
    configCapped.dps = 15e12;   // the average cap, 15T a second
    CHECK(simulateDummyRun({&configCapped}, s, 0).spanDps == Approx(3e12));
}


TEST_CASE("Dummy: Rage starts at 90, and the timeline shows Berserk (owner, 2026-11-09)") {
    const GameData data = seethingSilhouetteData();
    nlohmann::json build = attackBuild(false, false);
    build["traits"] = {{"tree", "Seething_Silhouette"},
                       {"nodes", {{{"name", "Seething Silhouette"}, {"level", 1}}, {{"name", "Fury's Onslaught"}, {"level", 1}}}}};
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(r.berserkParts);
    DummySettings s;
    s.seconds = 600.0;
    const DummyRun run = simulateDummyRun({&r}, s, 0);
    const auto berserk = std::ranges::find_if(run.tracks, [](const DummyTrack& t) { return t.name == "Berserk"; });
    REQUIRE(berserk != run.tracks.end());
    REQUIRE(berserk->steps.size() >= 3);
    // Zoning into town leaves 90 Rage: the first Berserk comes after a tenth of the build-up.
    CHECK(berserk->steps[1].first == Approx(r.rageBuildUp * 0.1));
    CHECK(berserk->steps[1].second == 1.0);
    CHECK(berserk->steps[2].first == Approx(r.rageBuildUp * 0.1 + r.berserkDuration));
    CHECK(berserk->uptime(600.0) == Approx(r.berserkUptime).epsilon(0.01));
    const auto spirit = std::ranges::find_if(run.tracks, [](const DummyTrack& t) { return t.name == "Seething Spirit out"; });
    REQUIRE(spirit != run.tracks.end());
    CHECK(spirit->steps[1].first == Approx(r.rageBuildUp * 0.1 + 0.9));   // it arrives 0.9 s into Berserk
}

TEST_CASE("Dummy Cold Start: Fervor and Blessings build up from town (owner, 2026-11-09)") {
    const GameData data = attackData();
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {"Gains 5 Fervor Rating when this skill hits",
                                         "Gains 1 stack of Focus Blessing upon inflicting damage. Interval: 1 s"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    const auto fervor = std::ranges::find_if(r.coldRamps, [](const ColdRamp& c) { return c.var == "fervor rating"; });
    REQUIRE(fervor != r.coldRamps.end());
    CHECK(fervor->held == 100.0);
    // Pre-buffed: every state at its value from the first hit.
    const DummyPlan pre = preBuffedPlan({r});
    REQUIRE(pre.stages.size() == 1);
    // Cold Start: Fervor from 0 at 5 a hit, Focus Blessing from 0 at one stack a second at most.
    const DummyPlan cold = coldStartPlan(data, build, {r}, 60.0);
    REQUIRE(cold.stages.size() > 2);
    CHECK(cold.stages.front().from == 0.0);
    CHECK(cold.stages.front().skills.at(0).dps < r.dps);
    CHECK(cold.stages.back().skills.at(0).dps == Approx(r.dps));
    const double hits = r.castsPerSecond * std::max(1.0, r.hitsPerCast);
    const auto row = [&](const std::string& name) { return std::ranges::find_if(cold.tracks, [&](const DummyTrack& t) { return t.name == name; }); };
    const auto fervorRow = row("Fervor Rating");
    REQUIRE(fervorRow != cold.tracks.end());
    CHECK(fervorRow->steps.front().second == 0.0);
    CHECK(fervorRow->steps.back().second == 100.0);
    CHECK(fervorRow->steps.back().first == Approx(100.0 / (5.0 * hits)).epsilon(0.01));
    const auto focusRow = row("Focus Blessing");
    REQUIRE(focusRow != cold.tracks.end());
    CHECK(focusRow->steps.front().second == 0.0);
    CHECK(focusRow->steps.back().first >= 4.0 - 1e-6);   // 4 stacks, one a second at most
    // A cold run reads lower over its first seconds, then as Pre-buffed.
    DummySettings s;
    s.seconds = 60.0;
    s.runs = 40;
    const DummyReport coldRep = simulateDummy(cold, s), preRep = simulateDummy(pre, s);
    CHECK(coldRep.span.mean < preRep.span.mean);
    CHECK(coldRep.last5s.mean == Approx(preRep.last5s.mean).epsilon(0.05));
}

namespace {

// Test Cruelty (Cruelty's card): each use 40% for 5 stacks of 4 s, up to 40.
GameData crueltyData() {
    GameData data = attackData();
    data.skills["Test Cruelty"] = {
        {"name", "Test Cruelty"}, {"tags", {"Aura", "Area", "Attack"}}, {"stats", nlohmann::json::object()},
        {"levels", {{{"level", 1},
                     {"text", {"Activates the Aura, you and allies within a certain area gain the following buff:",
                               "+20% additional Attack Damage",
                               "Gains 1 stack(s) of buffs upon defeating an enemy. +40% chance to gain 5 stack(s) of buffs "
                               "when hitting an Elite",
                               "2.5% additional Aura Effect per stack of the buff for 4 s. Stacks up to 40 time(s) (Not "
                               "affected by Aura Effects)"}}}}}};
    return data;
}

nlohmann::json buildWith(const std::string& main, std::initializer_list<const char*> lines, bool cruelty) {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = main;
    build["skills"]["active"][0]["name"] = main;
    if (cruelty) build["skills"]["passive"] = {{{"name", "Test Cruelty"}, {"level", 1}}};
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) ring["lines"].push_back(l);
    build["items"].push_back(ring);
    return build;
}

const ChanceState* chanceOf(const SkillDpsResult& r, const std::string& var) {
    const auto it = std::ranges::find_if(r.chanceStates, [&](const ChanceState& c) { return c.var == var; });
    return it == r.chanceStates.end() ? nullptr : &*it;
}

const DummyTrack* rowOf(const DummyRun& run, const std::string& name) {
    const auto it = std::ranges::find_if(run.tracks, [&](const DummyTrack& t) { return t.name == name; });
    return it == run.tracks.end() ? nullptr : &*it;
}

// A row's average value over the run.
double rowMean(const DummyTrack& t, double seconds) {
    double sum = 0.0;
    for (std::size_t i = 0; i < t.steps.size(); ++i) {
        const double to = i + 1 < t.steps.size() ? t.steps[i + 1].first : seconds;
        sum += (to - t.steps[i].first) * t.steps[i].second;
    }
    return sum / seconds;
}

} // namespace

TEST_CASE("Dummy Cold Start: a skill's buff stacks build up at the card's gain (owner, 2026-11-10)") {
    // Ruling 2: stacks build at their gain. Test Buff Spike (Wilt Spike's card): a stack a hit, up to 5.
    const GameData data = attackData();
    const nlohmann::json build = buildWith("Test Buff Spike", {}, false);
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    const auto buff = std::ranges::find_if(r.coldRamps, [](const ColdRamp& c) { return c.var == "skill buff stacks"; });
    REQUIRE(buff != r.coldRamps.end());
    CHECK(buff->held == 5.0);
    const DummyPlan cold = coldStartPlan(data, build, {r}, 60.0);
    const auto row = std::ranges::find_if(cold.tracks, [](const DummyTrack& t) { return t.name == "Test Buff Spike buff stacks"; });
    REQUIRE(row != cold.tracks.end());
    CHECK(row->steps.front().second == 0.0);
    CHECK(row->steps.back().second == 5.0);
    CHECK(row->steps.back().first == Approx(5.0 / (r.castsPerSecond * std::max(1.0, r.hitsPerCast))).epsilon(0.01));
    CHECK(cold.stages.front().skills.at(0).dps < r.dps);
    CHECK(cold.stages.back().skills.at(0).dps == Approx(r.dps));
}

TEST_CASE("Dummy: Cruelty's stacks are rolled, each use 40% for 5 stacks of 4 s (owner, 2026-11-10)") {
    const GameData data = crueltyData();
    const nlohmann::json build = buildWith("Test Strike", {}, true);
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    const ChanceState* c = chanceOf(r, "test cruelty stacks");
    REQUIRE(c);
    CHECK(c->chance == Approx(0.4));
    CHECK(c->perProc == 5.0);
    CHECK(c->seconds == 4.0);
    CHECK(c->max == 40.0);
    CHECK(c->eventsPerSecond == Approx(r.castsPerSecond));
    CHECK(c->held == Approx(std::min(40.0, 2.0 * r.castsPerSecond * 4.0)));

    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, data, build);
    REQUIRE(pre.chances.size() == 1);
    CHECK(pre.chances[0].at == std::vector<double>{0.0, c->held, 40.0});
    CHECK(pre.chances[0].dps[0][0] < pre.chances[0].dps[2][0]);
    CHECK(std::ranges::none_of(pre.tracks, [](const DummyTrack& t) { return t.name == "Test Cruelty stacks"; }));
    DummySettings s;
    s.seconds = 60.0;
    s.runs = 80;
    s.seed = 3;
    const DummyRun run = simulateDummyRun(pre, s, 0);
    const DummyTrack* row = rowOf(run, "Test Cruelty stacks");
    REQUIRE(row);
    CHECK(row->max == 40.0);
    CHECK(row->steps.size() > 10);   // it moves
    for (const auto& [at, v] : row->steps) CHECK(std::fmod(v, 5.0) == 0.0);
    CHECK(rowMean(*row, 60.0) == Approx(c->held).epsilon(0.2));
    // Many runs still average the app's DPS (the stacks stay well under the cap), with a wider spread than at the average.
    const DummyReport rolled = simulateDummy(pre, s), flat = simulateDummy(preBuffedPlan({r}), s);
    CHECK(rolled.span.mean == Approx(r.dps).epsilon(0.01));
    CHECK(rolled.span.p95 - rolled.span.p5 > flat.span.p95 - flat.span.p5);
    // Pre-buffed starts at the usual count; Cold Start from none.
    DummyPlan cold = coldStartPlan(data, build, {r}, 60.0);
    addChanceStates(cold, data, build);
    CHECK(cold.coldStart);
    double preFirst = 0.0;
    for (int i = 0; i < 40; ++i) {
        const DummyRun preRun = simulateDummyRun(pre, s, i), coldRun = simulateDummyRun(cold, s, i);
        const DummyTrack* first = rowOf(preRun, "Test Cruelty stacks");
        REQUIRE(first);
        preFirst += first->steps.front().second / 40.0;
        const DummyTrack* coldRow = rowOf(coldRun, "Test Cruelty stacks");
        REQUIRE(coldRow);
        CHECK(coldRow->steps.front().second <= 5.0);   // at most the first use's
    }
    CHECK(preFirst == Approx(c->held).epsilon(0.3));
}

TEST_CASE("Dummy: a skill with every damage part excluded still rolls the states on its uses (owner, 2026-11-22)") {
    // Gale Slash Lego 2 kept Thunder Spike as the main skill, excluded, for its Numbed: Cruelty's stacks and the buff
    // on crit barely rolled, since the excluded skill placed no uses.
    const GameData data = crueltyData();
    nlohmann::json build = buildWith("Test Shot", {}, true);
    build["config"]["flags"] = {"exclude lance", "exclude blast"};
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(r.dps == 0.0);
    const ChanceState* c = chanceOf(r, "test cruelty stacks");
    REQUIRE(c);
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, data, build);
    DummySettings s;
    s.seconds = 60.0;
    s.seed = 3;
    const DummyRun run = simulateDummyRun(pre, s, 0);
    CHECK(run.total == 0.0);
    const DummyTrack* row = rowOf(run, "Test Cruelty stacks");
    REQUIRE(row);
    CHECK(row->steps.size() > 10);
    CHECK(rowMean(*row, 60.0) == Approx(c->held).epsilon(0.2));
}

TEST_CASE("Dummy: a buff on Critical Strike is rolled on the crits (owner, 2026-11-10)") {
    const GameData data = attackData();
    const nlohmann::json build = buildWith("Test Strike", {"+40% additional damage on Critical Strike for 2 s"}, false);
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    const ChanceState* c = chanceOf(r, "crit buff up 2");
    REQUIRE(c);
    const double hits = r.castsPerSecond * std::max(1.0, r.hitsPerCast);
    CHECK(c->onOff);
    CHECK(c->stream == "crit");
    CHECK(c->chance == Approx(r.critChance));
    CHECK(c->eventsPerSecond == Approx(hits));
    CHECK(c->held == Approx(1.0 - std::pow(1.0 - r.critChance, hits * 2.0)));
    REQUIRE(c->held > 0.0);
    REQUIRE(c->held < 1.0);
    // The Config's var sets it: the average is the mix of up and down.
    nlohmann::json up = build, down = build;
    up["config"]["vars"]["crit buff up 2"] = 1;
    down["config"]["vars"]["crit buff up 2"] = 0;
    const double on = calculateMainSkillDps(loadBuild(data, up)).dps, off = calculateMainSkillDps(loadBuild(data, down)).dps;
    CHECK(off < r.dps);
    CHECK(r.dps < on);
    CHECK(r.dps == Approx(off + c->held * (on - off)).epsilon(0.001));

    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, data, build);
    REQUIRE(pre.chances.size() == 1);
    DummySettings s;
    s.seconds = 60.0;
    s.runs = 80;
    s.seed = 5;
    const DummyRun run = simulateDummyRun(pre, s, 0);
    const DummyTrack* row = rowOf(run, "On crit (2 s)");
    REQUIRE(row);
    CHECK(row->max == 0.0);
    for (const auto& [at, v] : row->steps) CHECK((v == 0.0 || v == 1.0));
    // The run's own crits start it, and it reaches the whole hits after the crit within its 2 s (owner, 2026-11-10: the
    // Dummy counts whole hits, the app keeps its average): with hits 1/1.8 s apart, the 3 after each crit (the app counts
    // 3.6 hits a 2 s span). ASSUMED until the owner's dummy test: the hit that crits is not buffed by it.
    const double after = std::ceil(2.0 * hits - 1e-9) - 1.0;
    CHECK(simulateDummy(pre, s).span.mean == Approx(off + (1.0 - std::pow(1.0 - r.critChance, after)) * (on - off)).epsilon(0.01));
    // Only the run's crits start it: a Cold Start run whose hits never crit never has it, one whose hits always crit has
    // it from after the first hit.
    for (const double crit : {0.0, 1.0}) {
        SkillDpsResult forced = r;
        forced.critChance = crit;
        DummyPlan plan = preBuffedPlan({forced});
        plan.coldStart = true;
        plan.chances = pre.chances;
        const DummyRun cold = simulateDummyRun(plan, s, 0);
        const DummyTrack* buff = rowOf(cold, "On crit (2 s)");
        REQUIRE(buff);
        // The first hit lands in the first frame, which works out its damage before its own crit's buff (owner,
        // 2026-11-10: once a frame); the buff is up from the next frame on.
        CHECK(buff->steps.front().second == 0.0);
        CHECK(buff->steps.size() == (crit > 0.0 ? 2u : 1u));
        if (crit > 0.0) CHECK(buff->steps.back().first == Approx(1.0 / kDummyFramesPerSecond));
    }
}

TEST_CASE("Crit rolls once a use and damage source: a cast's projectiles share it (owner, 2026-12-04)") {
    const GameData data = attackData();
    const nlohmann::json build =
        buildWith("Test Volley", {"+2 Projectile Quantity", "+40% additional damage on Critical Strike for 2 s"}, false);
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(r.projectiles == 3.0);
    REQUIRE(r.critChance > 0.0);
    // The buff counts one crit roll an attack, not one a projectile.
    const double rolls = r.castsPerSecond;
    CHECK(critRollsPerSecond(r) == Approx(rolls));
    const ChanceState* c = chanceOf(r, "crit buff up 2");
    REQUIRE(c);
    CHECK(c->eventsPerSecond == Approx(rolls));
    CHECK(c->held == Approx(1.0 - std::pow(1.0 - r.critChance, rolls * 2.0)));
    // A Shadow is a source of its own; Spell Tangles each roll their own too.
    SkillDpsResult shadowed = r;
    shadowed.shadowCount = 2.0;
    shadowed.tangles = 2.0;
    CHECK(critRollsPerSecond(shadowed) == Approx(rolls * 3.0 * 2.0));
    // The Dummy rolls once an attack: its projectiles all crit or none do, so the hits' damage comes in whole casts.
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, data, build);
    DummySettings s;
    s.seconds = 60.0;
    s.runs = 40;
    s.seed = 9;
    const DummyRun run = simulateDummyRun(pre, s, 0);
    const DummyTrack* row = rowOf(run, "On crit (2 s)");
    REQUIRE(row);
    CHECK(rowMean(*row, 60.0) == Approx(c->held).epsilon(0.2));
}

TEST_CASE("Dummy: Frantic Shadow and Deterioration publish their rolls (owner, 2026-11-10)") {
    const char* frantic = "30% chance to gain +10% Attack Speed for 3 s when Shadows hit enemies";
    const SkillDpsResult fast = skillWith("Test Spike", {"+1 Shadow Quantity", frantic});
    const ChanceState* state = chanceOf(fast, "frantic shadow up 1");
    REQUIRE(state);
    CHECK(state->onOff);
    CHECK(state->chance == Approx(0.3));
    CHECK(state->seconds == 3.0);
    CHECK(state->held == Approx(1.0 - std::exp(-0.3 * state->eventsPerSecond * 3.0)).epsilon(0.001));
    // The Config's var holds it up or down.
    const double upSpeed = skillWith("Test Spike", {"+1 Shadow Quantity", frantic}, {{"frantic shadow up 1", 1}}).castsPerSecond;
    const double downSpeed = skillWith("Test Spike", {"+1 Shadow Quantity", frantic}, {{"frantic shadow up 1", 0}}).castsPerSecond;
    CHECK(downSpeed < fast.castsPerSecond);
    CHECK(fast.castsPerSecond < upSpeed);

    const SkillDpsResult rot = skillWith("Test Rot", {"+50% Deterioration Chance"});
    const ChanceState* det = chanceOf(rot, "deterioration stacks");
    REQUIRE(det);
    CHECK(det->group == "Enemy debuffs");
    CHECK(det->chance == Approx(0.5));
    CHECK(det->max == 99.0);
    CHECK(det->held == Approx(det->eventsPerSecond * 0.5 * det->seconds));
}

namespace {

// The damage of each frame with a hit, in a 120 s run of the result with crits and Double Damage taken out.
std::vector<double> plainHits(SkillDpsResult r) {
    r.critChance = 0.0;
    for (auto& h : r.hands) h.critChance = 0.0;
    r.doubleDamageChance = r.tripleDamageChance = 0.0;
    DummySettings s;
    s.seconds = 120.0;
    s.seed = 9;
    std::vector<double> out;
    for (double f : simulateDummyRun({&r}, s, 0).frames)
        if (f > 0.0) out.push_back(f);
    return out;
}

} // namespace

TEST_CASE("Dummy: each damage type's range after its own multipliers (owner, 2026-11-10)") {
    // The Test Axe's 240 - 240 Physical with 0 - 100 Fire: the Fire part's share of the range grows with Fire bonuses
    // alone. With a = the Fire range over twice the Physical hit, the range is a / (1 + a); +300% Fire Damage makes a 4x.
    const double s0 = withLines({"Adds 0 - 100 Fire Damage to Attacks"}).hitSpread;
    const double s1 = withLines({"Adds 0 - 100 Fire Damage to Attacks", "+300% Fire Damage"}).hitSpread;
    REQUIRE(s0 > 0.0);
    const double a = s0 / (1.0 - s0);
    CHECK(s1 == Approx(4.0 * a / (1.0 + 4.0 * a)));
}

TEST_CASE("Dummy: additional Min / Max Damage widen an attack's range (owner, 2026-11-10)") {
    // 240 - 240 from the axe and 20 - 60 added: 260 - 300; +100% additional Max Damage makes it 260 - 600.
    CHECK(withLines({"Adds 20 - 60 Physical Damage to Attacks"}).hitSpread == Approx(40.0 / 560.0));
    CHECK(withLines({"Adds 20 - 60 Physical Damage to Attacks", "+100% additional Max Damage"}).hitSpread == Approx(340.0 / 860.0));
}

TEST_CASE("Dummy: Lucky hits keep the best of two rolls (owner, 2026-11-10)") {
    const SkillDpsResult plain = withLines({"Adds 0 - 400 Physical Damage to Attacks"});
    const SkillDpsResult lucky = withLines({"Adds 0 - 400 Physical Damage to Attacks", "Lucky Damage"});
    CHECK(plain.hitRollShare == 0.5);
    CHECK(lucky.hitRollShare == Approx(2.0 / 3.0));
    // The share of hits in the upper half of the range: a half, Lucky three quarters (1 - 0.5^2).
    auto upper = [](const std::vector<double>& hits) {
        const auto [lo, hi] = std::ranges::minmax(hits);
        return static_cast<double>(std::ranges::count_if(hits, [&](double h) { return h > (lo + hi) / 2.0; })) / hits.size();
    };
    CHECK(upper(plainHits(plain)) == Approx(0.5).margin(0.07));
    CHECK(upper(plainHits(lucky)) == Approx(0.75).margin(0.07));
    // Many runs still average the app's DPS.
    CHECK(longRunMean(lucky, 300.0, 20) == Approx(lucky.dps).epsilon(0.01));
}

TEST_CASE("Dummy: a dual-wielder's hands attack in turn, each its own size (owner, 2026-11-10)") {
    // The Test Axe (240 Physical) and the Test Dagger (50): one hit per weapon in turn.
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), attackBuild(true, false)));
    REQUIRE(r.hands.size() == 2);
    CHECK(r.hands[0].share / r.hands[1].share == Approx(240.0 / 50.0));
    CHECK(r.hands[0].critChance > r.hands[1].critChance);   // the axe's crit rating is raised by 50%
    const std::vector<double> hits = plainHits(r);
    REQUIRE(hits.size() > 10);
    for (std::size_t i = 0; i + 1 < hits.size(); ++i) CHECK(hits[i] / hits[i + 1] == Approx(i % 2 == 0 ? 4.8 : 1.0 / 4.8));
    CHECK(longRunMean(r, 300.0, 20) == Approx(r.dps).epsilon(0.01));
}

namespace {

// The step value of a row at time t.
double rowAt(const DummyTrack& t, double at) {
    double v = t.steps.empty() ? 0.0 : t.steps.front().second;
    for (const auto& [from, value] : t.steps)
        if (from <= at + 1e-9) v = value;
    return v;
}

} // namespace

TEST_CASE("Dummy: a curse cast by Preparation drops off and comes back on its recasts (owner, 2026-11-10, ruling 4)") {
    // The Myth build's Biting Cold: 6.4 s out of every 8 s (test_build_buffs.cpp).
    const nlohmann::json build = youga3();
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), build));
    const ChanceState* curse = chanceOf(r, "biting cold curse up");
    REQUIRE(curse);
    CHECK(curse->group == "Enemy debuffs");
    CHECK(curse->onOff);
    CHECK(curse->held == Approx(0.8).epsilon(0.002));
    CHECK(curse->eventsPerSecond == Approx(1.0 / 8.0).epsilon(0.002));
    CHECK(curse->seconds == Approx(6.4).epsilon(0.002));
    // The Config's var holds it up or down; the app's average is the mix.
    nlohmann::json up = build, down = build;
    up["config"]["vars"]["biting cold curse up"] = 1;
    down["config"]["vars"]["biting cold curse up"] = 0;
    const double on = calculateMainSkillDps(loadBuild(gameData(), up)).dps, off = calculateMainSkillDps(loadBuild(gameData(), down)).dps;
    CHECK(off < on);
    CHECK(r.dps == Approx(off + 0.8 * (on - off)).epsilon(0.002));
    // A Cold Start run: cast at the first hit, off at 6.4 s, back at 8 s.
    DummyPlan cold = preBuffedPlan({r});
    cold.coldStart = true;
    addChanceStates(cold, gameData(), build);
    DummySettings s;
    s.seconds = 20.0;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* row = rowOf(run, "Biting Cold");
    REQUIRE(row);
    CHECK(row->group == "Enemy debuffs");
    CHECK(rowAt(*row, 1.0) == 1.0);
    CHECK(rowAt(*row, 7.0) == 0.0);
    CHECK(rowAt(*row, 9.0) == 1.0);
    CHECK(row->uptime(16.0) == Approx(0.8).epsilon(0.02));
}

TEST_CASE("Dummy: an Empower buff is up from each cast for its duration (owner, 2026-11-10, ruling 3)") {
    // Test Aim: 6 s of every 10 s cooldown (test_build_buffs.cpp).
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Shot";
    build["skills"]["active"] = nlohmann::json::array({{{"name", "Test Shot"}}});
    build["skills"]["active"].push_back({{"name", "Test Aim"}, {"supports", {{{"name", "Test Mass Effect"}}, {{"name", "Test Battle"}}}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    const ChanceState* aim = chanceOf(r, "test aim uptime");
    REQUIRE(aim);
    CHECK(aim->held == Approx(0.6));
    CHECK(aim->seconds == Approx(6.0));
    CHECK(aim->eventsPerSecond == Approx(0.1));
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, attackData(), build);
    DummySettings s;
    s.seconds = 30.0;
    s.runs = 40;
    // Cold Start: cast at the first hit. Pre-buffed the run starts at a point of its cycle it rolls.
    DummyPlan cold = pre;
    cold.coldStart = true;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* row = rowOf(run, "Test Aim");
    REQUIRE(row);
    CHECK(rowAt(*row, 3.0) == 1.0);
    CHECK(rowAt(*row, 8.0) == 0.0);
    CHECK(rowAt(*row, 11.0) == 1.0);
    const DummyRun settled = simulateDummyRun(pre, s, 0);
    REQUIRE(rowOf(settled, "Test Aim"));
    CHECK(rowOf(settled, "Test Aim")->uptime(30.0) == Approx(0.6).margin(0.1));
    // Many runs still average the app's DPS (the buff's lines count in a straight line with its uptime).
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.02));
}

TEST_CASE("Dummy Cold Start: an ailment's stacks and damage build up from none (owner, 2026-11-10, ruling 5)") {
    nlohmann::json build = buildWith("Test Strike", {"Adds 10 - 30 Base Wilt Damage", "+100% Wilt chance"}, false);
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    const auto wilt = std::ranges::find_if(r.ailments, [](const AilmentDps& a) { return a.name == "wilt"; });
    REQUIRE(wilt != r.ailments.end());
    REQUIRE(wilt->rampSeconds > 0.0);
    // Pre-buffed: its stacks from the first hit; Cold Start: from none over its ramp.
    const DummyPlan pre = preBuffedPlan({r});
    const auto preRow = std::ranges::find_if(pre.tracks, [](const DummyTrack& t) { return t.name == "Wilt"; });
    REQUIRE(preRow != pre.tracks.end());
    CHECK(preRow->group == "Enemy debuffs");
    CHECK(preRow->steps.front().second == Approx(wilt->stacks));
    const DummyPlan cold = coldStartPlan(attackData(), build, {r}, 30.0);
    REQUIRE(cold.coldStart);
    const auto coldRow = std::ranges::find_if(cold.tracks, [](const DummyTrack& t) { return t.name == "Wilt"; });
    REQUIRE(coldRow != cold.tracks.end());
    CHECK(coldRow->steps.front().second == 0.0);
    CHECK(rowAt(*coldRow, wilt->rampSeconds) == Approx(wilt->stacks));
    // Its damage: less in the first second of a cold run, the same once built up.
    DummySettings s;
    s.seconds = 30.0;
    s.runs = 1;
    DummyRun a = simulateDummyRun(pre, s, 0), b = simulateDummyRun(cold, s, 0);
    auto sum = [](const DummyRun& run, double from, double to) {
        double total = 0.0;
        for (auto f = static_cast<std::size_t>(from * 30); f < static_cast<std::size_t>(to * 30); ++f) total += run.frames[f];
        return total;
    };
    CHECK(sum(b, 0.0, 1.0) < sum(a, 0.0, 1.0));
    const double late = wilt->rampSeconds + 1.0;
    CHECK(sum(b, late, late + 10.0) == Approx(sum(a, late, late + 10.0)).epsilon(0.02));
}

TEST_CASE("Dummy: debuffs on the dummy get rows; Frail is up from the first hit (owner, 2026-11-10)") {
    const SkillDpsResult r = skillWith("Test Bolt", {"Inflicts Frail when dealing Spell Damage"});
    const DummyPlan pre = preBuffedPlan({r});
    const auto frail = std::ranges::find_if(pre.tracks, [](const DummyTrack& t) { return t.name == "Frail"; });
    REQUIRE(frail != pre.tracks.end());
    CHECK(frail->group == "Enemy debuffs");
    CHECK(frail->max == 0.0);
    CHECK(frail->steps.front().second == 1.0);
}

TEST_CASE("Dummy Cold Start: a recently amount fills up over the first 4 s (owner, 2026-11-10, ruling 1)") {
    // "Each time they were hit by the supported skill recently": the hits of the last 4 s (test_build_buffs.cpp).
    const char* hits = "Enemies take +4.2% additional damage from the supported skill each time they were hit by the "
                       "supported skill recently. Stacks up to 5 time(s)";
    nlohmann::json build = attackBuild(false, false);
    build["items"][0]["lines"].push_back(hits);
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    const auto ramp = std::ranges::find_if(r.coldRamps, [](const ColdRamp& c) { return c.var == "hits recently"; });
    REQUIRE(ramp != r.coldRamps.end());
    CHECK_FALSE(ramp->row);
    CHECK(ramp->perSecond == Approx(ramp->held / 4.0));
    const DummyPlan cold = coldStartPlan(attackData(), build, {r}, 30.0);
    REQUIRE(cold.stages.size() > 2);
    CHECK(cold.stages.front().skills.at(0).dps < r.dps);
    CHECK(cold.stages.back().from <= 4.0 + 1e-9);
    CHECK(cold.stages.back().skills.at(0).dps == Approx(r.dps));
    CHECK(std::ranges::none_of(cold.tracks, [](const DummyTrack& t) { return t.name == "Hits recently"; }));
}

TEST_CASE("Dummy: Command steps tick by tick, its combat gains from the first hit (owner, 2026-11-10)") {
    // Machine Guards with 19 Command a second from gear (always up) and Maniacal Army's 15 (only while the troops hit).
    nlohmann::json skill = {{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", {{{"name", "Maniacal Army"}, {"level", 20}}}}};
    nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", "Summon Machine Guard"}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+ 19 Command per second"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), build));
    REQUIRE(r.command);
    CHECK(r.command->idle == Approx(19.0));
    CHECK(r.command->combat == Approx(15.0));
    CHECK(r.command->average > 20.0);
    const auto rowOfRun = [](const DummyRun& run) {
        const auto it = std::ranges::find_if(run.tracks, [](const DummyTrack& t) { return t.name == "Command"; });
        return it == run.tracks.end() ? std::optional<DummyTrack>{} : std::optional<DummyTrack>{*it};
    };
    DummySettings s;
    s.seconds = 30.0;
    s.runs = 1;
    for (bool cold : {false, true}) {
        DummyPlan plan = preBuffedPlan({r});
        plan.coldStart = cold;
        addChanceStates(plan, gameData(), build);
        const std::optional<DummyTrack> row = rowOfRun(simulateDummyRun(plan, s, 0));
        REQUIRE(row);
        // Settled on the gear's 19 before the first hit (it hovers about 10), then up to the 34's band (about 30).
        CHECK(rowAt(*row, 0.0) < 15.0);
        CHECK(rowAt(*row, 10.0) > 25.0);
        CHECK(row->max == Approx(100.0));
    }
    // Pre-buffed, many runs still come near the app's DPS.
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, gameData(), build);
    s.seconds = 60.0;
    s.runs = 5;
    const double mean = simulateDummy(pre, s).span.mean;
    CHECK(mean == Approx(r.dps).epsilon(0.03));
    // Set in the Config, Command stays put: no row.
    nlohmann::json pinned = build;
    pinned["config"]["vars"]["command"] = 30;
    const SkillDpsResult fixed = calculateMainSkillDps(loadBuild(gameData(), pinned));
    CHECK_FALSE(fixed.command);
}

TEST_CASE("Dummy: damage is worked out once a frame; a success counts from the next frame (owner, 2026-11-10)") {
    // Cruelty-like stacks on every use: two uses in one frame both see the stacks the frame started with.
    SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), attackBuild(false, false)));
    r.critChance = 0.0;
    r.chanceStates.clear();
    DummyPlan plan = preBuffedPlan({r});
    plan.coldStart = true;
    ChanceState c{"test stacks", "Test stacks", "Buffs", "", 1.0, 0.0, 1.0, 1.0, 1.0, 100.0, 0.0, false, "use"};
    plan.chances.push_back({c, {0.0, 1.0}, {{r.dps}, {r.dps * 2.0}}, std::nullopt});
    DummySettings s;
    s.seconds = 2.0;
    s.runs = 1;
    const DummyRun run = simulateDummyRun(plan, s, 0);
    const DummyTrack* row = rowOf(run, "Test stacks");
    REQUIRE(row);
    // Every row step sits on a frame's start.
    for (const auto& [at, v] : row->steps) CHECK(std::abs(at * kDummyFramesPerSecond - std::round(at * kDummyFramesPerSecond)) < 1e-6);
    CHECK(row->steps.front().second == 0.0);   // the first frame's hits see none
}

namespace {

// The attack test data with the Spirit Magi's cards (test_build_minions.cpp).
GameData magusData() {
    GameData data = attackData();
    data.minions = gameData().minions;
    for (const char* n : {"Summon Frost Magus", "Glacier Ripples", "Permafrost Cast", "Frost Release", "Summon Rock Magus", "Shattered Stone",
                          "Rock Blast", "Gold Rush", "Nourishment of Life", "Ice Earthshaker", "Towering Mountains"})
        data.skills[n] = *gameData().skill(n);
    return data;
}

nlohmann::json magusBuild(const char* name, std::initializer_list<const char*> lines) {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = name;
    build["skills"]["active"][0] = {{"name", name}, {"level", 20}, {"supports", nlohmann::json::array()}};
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) ring["lines"].push_back(l);
    build["items"].push_back(ring);
    return build;
}

} // namespace

TEST_CASE("Dummy: an Empower Skill's Growth is on the Growth row with its casts (owner, 2026-11-10)") {
    // Nourishment of Life's 107.5 Growth for its 6 s of each 10 s (test_build_minions.cpp): Stage 2, then Stage 1.
    const GameData data = magusData();
    nlohmann::json build = magusBuild("Summon Frost Magus", {});
    build["skills"]["active"][1] = {{"name", "Nourishment of Life"}, {"level", 20}, {"supports", nlohmann::json::array()}};
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(r.magusGrowth);
    CHECK(r.magusGrowth->base == Approx(100.0));
    CHECK(r.magusGrowth->empower == Approx(107.5));
    CHECK(r.magusGrowth->empowerSeconds == Approx(6.0));
    CHECK(r.magusGrowth->empowerCooldown == Approx(10.0));
    CHECK(r.magusGrowth->steps.empty());   // its damage goes by Nourishment of Life's own on/off state
    REQUIRE(chanceOf(r, "nourishment of life uptime"));
    for (bool cold : {false, true}) {
        DummyPlan plan = preBuffedPlan({r});
        plan.coldStart = cold;
        addChanceStates(plan, data, build);
        DummySettings s;
        s.seconds = 30.0;
        s.runs = 1;
        const DummyRun run = simulateDummyRun(plan, s, 0);
        const DummyTrack* row = rowOf(run, "Growth");
        REQUIRE(row);
        if (cold) {   // cast by hand at the first hit, up from the cast's end (Pre-buffed: a point of the cycle the run rolls)
            REQUIRE(r.handCasts.size() == 1);
            const double cast = r.handCasts[0].castSeconds;
            CHECK(cast > 0.0);
            CHECK(rowAt(*row, cast + 0.05) == Approx(207.5));
            CHECK(rowAt(*row, cast + 6.1) == Approx(100.0));
            CHECK(rowAt(*row, 2.0 * cast + 10.0 - 0.05) == Approx(100.0));   // its cooldown from the cast's end
            CHECK(rowAt(*row, 2.0 * cast + 10.0 + 0.05) == Approx(207.5));
        }
        // The buff's row and the Growth go up and down together.
        const DummyTrack* buff = rowOf(run, "Nourishment of Life");
        REQUIRE(buff);
        for (const auto& [t, v] : buff->steps)
            if (t > 0.0 && t < 29.0) {
                CHECK((rowAt(*buff, t + 0.05) > 0.0) == (rowAt(*row, t + 0.05) > 150.0));
                CHECK((rowAt(*buff, t - 0.05) > 0.0) == (rowAt(*row, t - 0.05) > 150.0));
            }
    }
}

TEST_CASE("Dummy: Savage Growth's buff steps the Growth and the damage (owner, 2026-11-10)") {
    const GameData data = magusData();
    const char* buff = "Gains a buff when Minions summoned by the supported skill cast skills 8 time(s). Lasts 5 s. You will not receive another buff while the buff is active";
    const char* growth = "While a buff is active, Spirit Magi +150 initial Growth. The buff will reduce to +60 in 5s";
    nlohmann::json build = magusBuild("Summon Rock Magus", {buff, growth});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(r.magusGrowth);
    const MagusGrowthCycle& g = *r.magusGrowth;
    CHECK(g.base == Approx(100.0));
    CHECK(g.savageUses == 8.0);
    CHECK(g.savageSeconds == Approx(5.0));
    REQUIRE(g.savageUsesPerSecond > 0.0);
    // The DPS is worked out at its extra Growth: either side of Stage 2 (at +100), and every 10 from +60 to +150.
    CHECK(std::ranges::find(g.steps, 100.0) != g.steps.end());
    CHECK(std::ranges::find(g.steps, 99.99) != g.steps.end());
    // Config "savage growth extra" holds it: up at +150 is more than none.
    nlohmann::json up = build, none = build;
    up["config"]["vars"]["savage growth extra"] = 150;
    none["config"]["vars"]["savage growth extra"] = 0;
    const double high = calculateMainSkillDps(loadBuild(data, up)).dps, low = calculateMainSkillDps(loadBuild(data, none)).dps;
    CHECK(low < r.dps);
    CHECK(r.dps < high);
    CHECK_FALSE(calculateMainSkillDps(loadBuild(data, up)).magusGrowth);
    const double earn = 8.0 / g.savageUsesPerSecond;
    DummySettings s;
    s.seconds = 60.0;
    s.runs = 1;
    // Pre-buffed: the buff from the first hit, +150 falling to +60; Cold Start: earned by the first 8 uses.
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, data, build);
    const DummyRun a = simulateDummyRun(pre, s, 0);
    const DummyTrack* row = rowOf(a, "Growth");
    REQUIRE(row);
    CHECK(rowAt(*row, 0.0) == Approx(250.0));
    CHECK(rowAt(*row, 2.5) == Approx(205.0).margin(1.0));
    CHECK(rowAt(*row, 5.0 + earn / 2.0) == Approx(100.0));
    DummyPlan cold = preBuffedPlan({r});
    cold.coldStart = true;
    addChanceStates(cold, data, build);
    const DummyRun b = simulateDummyRun(cold, s, 0);
    const DummyTrack* coldRow = rowOf(b, "Growth");
    REQUIRE(coldRow);
    CHECK(rowAt(*coldRow, earn / 2.0) == Approx(100.0));
    CHECK(rowAt(*coldRow, earn + 0.1) == Approx(250.0).margin(4.0));
    // Many runs average the app's DPS.
    s.runs = 10;
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.02));
    CHECK(simulateDummy(cold, s).span.mean == Approx(r.dps).epsilon(0.02));
}

TEST_CASE("Dummy: Vigilant Breeze's stacks and Reconjuring are stepped from the Life loop (owner, 2026-11-10)") {
    // The loop of test_build_heroes.cpp: 20% a second less the Magi's 4% regeneration empties the Merged Magus in 6.25 s,
    // then Reconjuring heals 34% a second (2.94 s). Breeze: 5 on merging, +1 a second, -2 a second Reconjuring, up to 10.
    const GameData data = magusData();
    nlohmann::json build = magusBuild("Summon Rock Magus",
                                      {"Merges with Spirit Magi after casting the Trait Skill, entering the Vigilant state. Merged Spirit Magi gain 5 "
                                       "stack(s) of Breeze. Casting the Trait Skill again will remove the Vigilant state",
                                       "During Vigilant, Merged Spirit Magi consume 20% of Max Life per second when not Reconjuring",
                                       "While in the Vigilant state, Merged Spirit Magi gain 1 stack of Breeze every 1 s when not Reconjuring, up to 10 stack(s)",
                                       "When Reconjuring or not Merged, Spirit Magi lose 2 stack(s) of Breeze every 1 s"});
    build["config"]["flags_off"] = {"merged magus uses ultimate"};
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    REQUIRE(r.vigilant);
    CHECK(r.vigilant->plainDps == 0.0);   // one Magus, Merged
    DummySettings s;
    s.seconds = 60.0;
    s.runs = 1;
    // Cold Start: merged at the first hit with 5 stacks, Reconjuring from 6.25 s to 9.2 s; no damage while it lasts.
    DummyPlan cold = preBuffedPlan({r});
    cold.coldStart = true;
    addChanceStates(cold, data, build);
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* breeze = rowOf(run, "Breeze");
    const DummyTrack* reconjuring = rowOf(run, "Reconjuring");
    REQUIRE(breeze);
    REQUIRE(reconjuring);
    CHECK(rowAt(*breeze, 0.0) == 5.0);
    CHECK(rowAt(*breeze, 3.5) == 8.0);
    CHECK(rowAt(*breeze, 6.0) == 10.0);
    CHECK(rowAt(*reconjuring, 6.0) == 0.0);
    CHECK(rowAt(*reconjuring, 6.5) == 1.0);
    CHECK(rowAt(*reconjuring, 9.0) == 1.0);
    CHECK(rowAt(*reconjuring, 9.5) == 0.0);
    CHECK(rowAt(*breeze, 9.0) < 10.0);
    for (std::size_t f = 7 * 30; f < 9 * 30; ++f) CHECK(run.frames[f] == 0.0);
    CHECK(std::accumulate(run.frames.begin() + 4 * 30, run.frames.begin() + 6 * 30, 0.0) > 0.0);
    // Pre-buffed: the settled loop, Reconjuring its 32% of the time; many runs average the app's DPS.
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, data, build);
    const DummyRun settled = simulateDummyRun(pre, s, 0);
    REQUIRE(rowOf(settled, "Reconjuring"));
    CHECK(rowOf(settled, "Reconjuring")->uptime(60.0) == Approx(0.32).margin(0.05));   // a random point of its cycle
    s.runs = 20;
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.03));
    // A Cold Start run starts with 6.25 s of skills: over 60 s it Reconjures 6 times, 29% of the time, so it reads over.
    CHECK(reconjuring->uptime(60.0) == Approx(6.0 * 2.94 / 60.0).margin(0.01));
    CHECK(simulateDummy(cold, s).span.mean > r.dps);
}

TEST_CASE("Dummy: Overload comes only from the casts that give it, stepped (owner, 2026-11-10)") {
    // Order Calling with Dark Gate on its 5 s cooldown (test_build_heroes.cpp): the first cast after its 12 s cooldown is
    // the one at 15 s, so Overload is up 4 s of every 15 from the first hit; +60% additional damage while up.
    nlohmann::json skill = {{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}};
    nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", "Summon Machine Guard"}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
    build["skills"]["active"].push_back({{"name", "Dark Gate"}, {"level", 20}, {"supports", nlohmann::json::array()}});
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {"Within 4 s after a Summon Skill is cast, all your Minions will gain Overload. Cooldown: 12 s",
                                         "Overload grants +60% additional damage"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), build));
    REQUIRE(r.overload);
    CHECK(r.overload->casts == std::vector{5.0});
    CHECK(r.overload->cooldown == Approx(12.0));
    CHECK(r.overload->seconds == Approx(4.0));
    CHECK_FALSE(r.overload->firstDiffers);
    // Config "overload up" holds it: up is x1.6 on the troops, down x1.
    nlohmann::json up = build, down = build;
    up["config"]["vars"]["overload up"] = 1;
    down["config"]["vars"]["overload up"] = 0;
    const SkillDpsResult on = calculateMainSkillDps(loadBuild(gameData(), up)), off = calculateMainSkillDps(loadBuild(gameData(), down));
    CHECK_FALSE(on.overload);
    CHECK(on.dps == Approx(off.dps * 1.6));
    DummySettings s;
    s.seconds = 60.0;
    s.runs = 1;
    DummyPlan cold = preBuffedPlan({r});
    cold.coldStart = true;
    addChanceStates(cold, gameData(), build);
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* row = rowOf(run, "Overload");
    REQUIRE(row);
    CHECK(row->max == 0.0);
    for (const auto& [t, v] : std::initializer_list<std::pair<double, double>>{{0.0, 1.0}, {3.9, 1.0}, {4.1, 0.0}, {14.9, 0.0}, {15.1, 1.0}, {19.1, 0.0}, {30.1, 1.0}})
        CHECK(rowAt(*row, t) == v);
    // Pre-buffed, any point of its cycle: many runs average the app's DPS.
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, gameData(), build);
    s.runs = 30;
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.02));
}

TEST_CASE("Dummy: hand-cast buffs are cast one at a time, each its cast animation (owner, 2026-11-10)") {
    // Dark Gate (5 s, no cast animation) and Machine Army (10 s, Cast Speed 1.25: 0.8 s to cast), both by hand.
    nlohmann::json skill = {{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}};
    nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", "Summon Machine Guard"}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
    for (const char* n : {"Dark Gate", "Machine Army"})
        build["skills"]["active"].push_back({{"name", n}, {"level", 20}, {"supports", nlohmann::json::array()}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), build));
    REQUIRE(r.handCasts.size() == 2);
    CHECK(r.handCasts[0].name == "Dark Gate");
    CHECK(r.handCasts[0].castSeconds == 0.0);
    CHECK(r.handCasts[1].name == "Machine Army");
    CHECK(r.handCasts[1].castSeconds == Approx(0.8));
    // An Activation Medium or Preparation casts it: not by hand.
    nlohmann::json triggered = build;
    triggered["skills"]["active"][2]["supports"].push_back({{"name", "Activation Medium: Rhythm"}, {"level", 20}});
    const SkillDpsResult t = calculateMainSkillDps(loadBuild(gameData(), triggered));
    CHECK(t.handCasts.size() == 1);
    // Bull's Rage has no cast animation (owner, 2026-11-25).
    nlohmann::json bull = build;
    bull["skills"]["active"].push_back({{"name", "Bull's Rage"}, {"level", 20}, {"supports", nlohmann::json::array()}});
    const SkillDpsResult rage = calculateMainSkillDps(loadBuild(gameData(), bull));
    CHECK(std::ranges::any_of(rage.handCasts, [](const HandCast& h) { return h.name == "Bull's Rage" && h.castSeconds == 0.0; }));
    // Cold Start: Dark Gate at 0, 5, 10 (its cooldown from each cast's end); Machine Army's cast ends at 0.8, then 11.6,
    // 22.4, ... (10 s after each end, 0.8 s to cast). At 65 s Dark Gate is ready while Machine Army is being cast (64.8 to
    // 65.6): it waits for the cast, so it is cast at 65.6, not 65.
    DummyPlan cold = preBuffedPlan({r});
    cold.coldStart = true;
    addChanceStates(cold, gameData(), build);
    DummySettings s;
    s.seconds = 70.0;
    s.runs = 1;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* gate = rowOf(run, "Dark Gate");
    const DummyTrack* army = rowOf(run, "Machine Army");
    REQUIRE(gate);
    REQUIRE(army);
    CHECK(rowAt(*army, 0.5) == 0.0);
    CHECK(rowAt(*army, 0.85) == 1.0);
    std::vector<double> gateCasts;
    for (std::size_t i = 1; i < gate->steps.size(); ++i)
        if (gate->steps[i].second == 1.0 && gate->steps[i - 1].second == 0.0) gateCasts.push_back(gate->steps[i].first);
    REQUIRE_FALSE(gateCasts.empty());
    CHECK(gateCasts.front() == Approx(5.0).margin(0.04));
    CHECK(gateCasts.back() == Approx(65.6).margin(0.04));
}

TEST_CASE("Dummy: a hand cast's animation pauses the skill you use yourself (owner, 2026-11-10)") {
    SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), attackBuild(false, false)));
    REQUIRE(r.pausesForCasts);
    REQUIRE(r.castsPerSecond < 25.0);   // at most one use a frame: frames with damage count the uses
    r.chanceStates.clear();
    auto uses = [](const SkillDpsResult& with) {
        DummyPlan plan = preBuffedPlan({with});
        plan.coldStart = true;
        DummySettings s;
        s.seconds = 30.0;
        s.runs = 1;
        const DummyRun run = simulateDummyRun(plan, s, 0);
        std::vector<double> at;
        for (std::size_t f = 0; f < run.frames.size(); ++f)
            if (run.frames[f] > 0.0) at.push_back(static_cast<double>(f) / kDummyFramesPerSecond);
        return at;
    };
    const std::vector<double> plain = uses(r);
    // A buff cast by hand, 1 s to cast, 10 s cooldown from the cast's end: cast at 0-1 s, 11-12 s, 22-23 s.
    SkillDpsResult cast = r;
    cast.handCasts = {{"Test Cast", 10.0, 1.0}};
    const std::vector<double> paused = uses(cast);
    REQUIRE_FALSE(paused.empty());
    CHECK(paused.front() >= 1.0 - 1e-9);   // nothing while casting at the start
    CHECK(std::ranges::none_of(paused, [](double t) { return (t > 11.0 + 1e-6 && t < 12.0 - 1e-6) || (t > 22.0 + 1e-6 && t < 23.0 - 1e-6); }));
    CHECK(static_cast<double>(paused.size()) == Approx(plain.size() * 27.0 / 30.0).margin(2.0));
    // Troops and Spirit Magi attack on through your casts.
    cast.pausesForCasts = false;
    CHECK(uses(cast).size() == plain.size());
}

TEST_CASE("Dummy: a recorded run's hand casts replace the Dummy's own (owner, 2026-11-10)") {
    nlohmann::json skill = {{"name", "Summon Machine Guard"}, {"level", 20}, {"supports", nlohmann::json::array()}};
    nlohmann::json build = {{"name", "troops"}, {"skills", {{"main", "Summon Machine Guard"}, {"active", {skill}}}}, {"items", nlohmann::json::array()}};
    build["skills"]["active"].push_back({{"name", "Dark Gate"}, {"level", 20}, {"supports", nlohmann::json::array()}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), build));
    DummyPlan cold = preBuffedPlan({r});
    cold.coldStart = true;
    addChanceStates(cold, gameData(), build);
    cold.recordedCasts = {{"Dark Gate", {2.0, 9.0}}};   // pressed late: at 2 s and 9 s
    DummySettings s;
    s.seconds = 15.0;
    s.runs = 1;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* gate = rowOf(run, "Dark Gate");
    REQUIRE(gate);
    CHECK(rowAt(*gate, 1.0) == 0.0);
    CHECK(rowAt(*gate, 2.1) == 1.0);
    CHECK(rowAt(*gate, 8.0) == 0.0);   // no cast at 5 s
    CHECK(rowAt(*gate, 9.1) == 1.0);
}

TEST_CASE("Dummy: Blur's Rating is stepped along its cycle, 100 down to 0 (owner, 2026-11-10)") {
    // "Has Blur" keeps giving it: 100 on gain, -10 a second, gained again at once when it ends (50 on average).
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {"Has Blur", "Blur gains an additional effect: +1% additional damage for each Blur Rating"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    CHECK(r.blurDecay == Approx(10.0));
    CHECK(r.blurCycle == Approx(10.0));
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, attackData(), build);
    DummySettings s;
    s.seconds = 30.0;
    s.runs = 40;
    // Cold Start: gained at the first hit.
    DummyPlan cold = pre;
    cold.coldStart = true;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* row = rowOf(run, "Blur");
    REQUIRE(row);
    CHECK(rowAt(*row, 0.0) == Approx(100.0));
    CHECK(rowAt(*row, 5.0) == Approx(50.0).margin(0.5));
    CHECK(rowAt(*row, 10.05) == Approx(100.0).margin(1.0));
    // Many runs average the app's DPS (the line counts in a straight line with the Rating); the first 5 s of a Cold
    // Start read high (75 on average there).
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.02));
    s.seconds = 5.0;
    CHECK(simulateDummy(cold, s).span.mean == Approx(r.dps * 1.75 / 1.5).epsilon(0.03));
    // A Rating the Config sets is held.
    build["config"]["vars"]["blur rating"] = 60;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).blurDecay == 0.0);
}

TEST_CASE("Dummy: Spell Burst's casts land 0.15 s apart (ASSUMED), every castsPerBurst-th cast (owner, 2026-11-10, 2026-12-04)") {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+3 Max Spell Burst", "+100% Cast Speed"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    REQUIRE(r.castsPerBurst >= 2.0);
    CHECK(r.spellBurstCasts == 3.0);
    CHECK(r.actionsPerSecond > r.castsPerSecond);
    DummySettings s;
    s.seconds = 30.0;
    s.runs = 60;
    // Every cast lands in a frame of its own, a burst's two extra casts 0.15 s (4.5 frames) after each other: about
    // as many frames with damage as casts of every kind, and none holds a whole burst (about 3x a cast).
    const DummyRun run = simulateDummyRun(preBuffedPlan({r}), s, 0);
    std::vector<double> hit;
    for (double v : run.frames)
        if (v > 0.0) hit.push_back(v);
    CHECK(static_cast<double>(hit.size()) == Approx(r.actionsPerSecond * s.seconds).epsilon(0.1));
    std::vector<double> sorted = hit;
    const double median = dummyQuantile(sorted, 0.5);
    const auto whole = std::ranges::count_if(hit, [&](double v) { return v > 2.7 * median; });
    CHECK(static_cast<double>(whole) < r.spellBurstsPerSecond * s.seconds / 4.0);
    // Many runs still average the app's DPS.
    CHECK(simulateDummy(preBuffedPlan({r}), s).span.mean == Approx(r.dps).epsilon(0.02));
    // Cold Start: the charge is full from town, so the first cast bursts: one cast's damage in its frame, then the
    // burst's other two 4 and 9 frames later (0.15 and 0.3 s).
    DummyPlan cold = preBuffedPlan({r});
    cold.coldStart = true;
    const DummyRun first = simulateDummyRun(cold, s, 0);
    const auto f0 = std::ranges::find_if(first.frames, [](double v) { return v > 0.0; });
    REQUIRE(f0 != first.frames.end());
    const auto at = static_cast<std::size_t>(f0 - first.frames.begin());
    CHECK(*f0 < 2.0 * median);
    REQUIRE(at + 9 < first.frames.size());
    CHECK(first.frames[at + 4] > 0.0);
    CHECK(first.frames[at + 9] > 0.0);
}

TEST_CASE("Dummy: Frostfire Rampage on its cycle, Ice-Fire Radiance falling off after each end (owner, 2026-11-10)") {
    nlohmann::json build = youga();
    build["traits"] = {{"tree", "Ice-Fire_Fusion"},
                       {"nodes", {{{"name", "Ice-Fire Fusion"}, {"level", 5}}, {{"name", "Ice-Fire Radiance"}, {"level", 5}}}}};
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), build));
    const auto rampage = std::ranges::find_if(r.chanceStates, [](const ChanceState& c) { return c.var == "frostfire rampage up"; });
    REQUIRE(rampage != r.chanceStates.end());
    const double lasts = rampage->seconds, cycle = 1.0 / rampage->eventsPerSecond;
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, gameData(), build);
    DummySettings s;
    s.seconds = 30.0;
    s.runs = 40;
    // Cold Start: Rampage from the first hit, Radiance full at its end and gone 3 s later.
    DummyPlan cold = pre;
    cold.coldStart = true;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* up = rowOf(run, "Frostfire Rampage");
    const DummyTrack* radiance = rowOf(run, "Ice-Fire Radiance");
    REQUIRE(up);
    REQUIRE(radiance);
    CHECK(rowAt(*up, 0.05) == 1.0);
    CHECK(rowAt(*up, lasts + 0.05) == 0.0);
    CHECK(rowAt(*up, cycle + 0.05) == 1.0);
    CHECK(rowAt(*radiance, 0.5) == 0.0);
    CHECK(rowAt(*radiance, lasts + 0.04) == Approx(100.0).margin(2.0));
    CHECK(rowAt(*radiance, lasts + 1.5) == Approx(50.0).margin(2.0));
    CHECK(rowAt(*radiance, lasts + 3.1) == 0.0);
    // Many runs average the app's DPS.
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.03));
}

TEST_CASE("Dummy: Rosa's Mercury Pts are stepped along the Mystic and Realm cycle (owner, 2026-11-11)") {
    // "0.1% additional Elemental Damage for every Mercury Pt you have": on a Cold Start the Pts start at 0 and climb
    // attack by attack to the max, then Realm drains them; many Pre-buffed runs average the app's DPS.
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {"Adds 50 - 50 Lightning Damage", "Converts 100% of Physical Damage to Lightning Damage",
                                         "Gains Mystic Mercury",
                                         "Upon reaching max Mercury Pts, Mystic Mercury becomes Realm of Mercury. Realm of Mercury consumes "
                                         "30 Mercury Pts every second. When Mercury Pt is 0, Realm of Mercury becomes Mystic Mercury again",
                                         "0.1% additional Elemental Damage for every Mercury Pt you have"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    REQUIRE_FALSE(r.mercuryCycle.empty());
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, attackData(), build);
    DummySettings s;
    s.seconds = 30.0;
    s.runs = 40;
    DummyPlan cold = pre;
    cold.coldStart = true;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* row = rowOf(run, "Mercury Pts");
    REQUIRE(row);
    CHECK(rowAt(*row, 0.0) == Approx(0.0));
    CHECK(rowAt(*row, 2.0) > 0.0);
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.02));
    // The Mana hexagon follows the same cycle (owner, 2026-12-04): full from town, emptied by the Mystic phase's attacks,
    // and in step with the Pts row when Pre-buffed.
    REQUIRE(run.mana.size() == run.frames.size());
    CHECK(run.mana.front() == Approx(r.manaCycle.front()));
    CHECK(*std::ranges::min_element(run.mana) < 0.2 * r.manaCycle.front());
    const DummyRun buffed = simulateDummyRun(pre, s, 0);
    const DummyTrack* pts = rowOf(buffed, "Mercury Pts");
    REQUIRE(pts);
    REQUIRE(buffed.mana.size() == buffed.frames.size());
    for (std::size_t f = 0; f + 1 < buffed.mana.size(); ++f)
        if (rowAt(*pts, (f + 0.5) / 30.0) == 0.0 && rowAt(*pts, (f + 1.5) / 30.0) == 0.0) {   // a Mystic phase's start: full
            CHECK(buffed.mana[f] == Approx(r.manaCycle.front()));
            break;
        }
    // Pts the Config sets are held: no row.
    build["config"]["vars"]["mercury pts"] = 60;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).mercuryCycle.empty());
}

TEST_CASE("Dummy: a Realm of Mercury that never ends holds Max Mercury Pts (owner, 2026-12-05)") {
    // GRosa2_Mana: Utmost Devotion's Pts from Mana consumed outpace the drain, so Realm never ends. The Pts row climbs in
    // the Mystic phase and then holds the max; it used to be left out, and only Realm's uptime row (100) showed.
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {"Adds 50 - 50 Lightning Damage", "Converts 100% of Physical Damage to Lightning Damage",
                                         "Gains Mystic Mercury",
                                         "Upon reaching max Mercury Pts, Mystic Mercury becomes Realm of Mercury. Realm of Mercury consumes "
                                         "0 Mercury Pts every second. When Mercury Pt is 0, Realm of Mercury becomes Mystic Mercury again",
                                         "0.1% additional Elemental Damage for every Mercury Pt you have"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    REQUIRE_FALSE(r.mercuryCycle.empty());
    CHECK_FALSE(r.manaCycleRepeats);
    CHECK(r.mercuryCycle.front() == Approx(0.0));
    CHECK(r.mercuryCycle.back() == Approx(r.mercuryPtsMax));
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, attackData(), build);
    DummySettings s;
    s.seconds = 20.0;
    const DummyRun buffed = simulateDummyRun(pre, s, 0);
    const DummyTrack* pts = rowOf(buffed, "Mercury Pts");
    REQUIRE(pts);
    CHECK(pts->max == Approx(r.mercuryPtsMax));
    CHECK(rowAt(*pts, 0.05) == Approx(r.mercuryPtsMax));   // Pre-buffed: already in Realm, held for the whole run
    CHECK(rowAt(*pts, 19.9) == Approx(r.mercuryPtsMax));
    DummyPlan cold = pre;
    cold.coldStart = true;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* climb = rowOf(run, "Mercury Pts");
    REQUIRE(climb);
    CHECK(rowAt(*climb, 0.0) == Approx(0.0));
    CHECK(rowAt(*climb, 19.9) == Approx(r.mercuryPtsMax));   // no wrap back to a Mystic phase
    // With Utmost Devotion and Fallen Starlight's 4% the Mana globe dips on each cast and refills a frame later (owner,
    // 2026-12-05), for the whole run: the settled second repeats.
    build["items"].back()["lines"].push_back("Mana can be consumed via methods other than Mystic Mercury. Gains 10% Mercury Pts "
                                             "for every 3000 Mana consumed");
    build["items"].back()["lines"].push_back("Consumes 4% of current Mana when casting a Main Skill. Interval: 0.03s");
    build["config"]["vars"]["max mana"] = 2500.0;
    const SkillDpsResult dev = calculateMainSkillDps(loadBuild(attackData(), build));
    REQUIRE_FALSE(dev.manaCycleRepeats);
    CHECK(dev.manaCycleTail == 30);
    const DummyRun dips = simulateDummyRun(preBuffedPlan({dev}), s, 0);
    REQUIRE(dips.mana.size() == 600);
    const auto late = std::vector<double>(dips.mana.begin() + 450, dips.mana.end());
    CHECK(*std::ranges::max_element(late) == Approx(2500.0));
    CHECK(*std::ranges::min_element(late) < 0.97 * 2500.0);   // the 4% and Mystic's retained take, on each cast
}

TEST_CASE("Dummy: Numbed's dips on a trigger's beat are stepped along their cycle (owner, 2026-11-25)") {
    // Test Spark on a 0.8 s Rhythm (test_build_ailments.cpp): 10 stacks, 5 for the last 0.4 s of every 2.4 s.
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["skills"]["active"].push_back(
        {{"name", "Test Spark"}, {"full_dps", true},
         {"supports", {{{"name", "Test Canvas (Noble)"}, {"stars", 1},
                        {"lines", {"Triggers the supported skill on the closest enemy within 20m every 0.8s.",
                                   "When the skill's Shadow Strike True Body hits an enemy, it inflicts 1 stack of Numbed on enemies within "
                                   "1000 m of the enemy hit. Interval: 1 s"}}}}}});
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                              {"lines", {"Inflicts Numbed when dealing Hit Lightning Damage", "Inflicts 4 additional stack(s) of Numbed",
                                         "+16% additional damage to Numbed enemies. For every stack of Numbed the enemy has, +1% additional damage"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
    REQUIRE_FALSE(r.numbedCycle.steps.empty());
    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, attackData(), build);
    DummySettings s;
    s.seconds = 30.0;
    s.runs = 40;
    DummyPlan cold = pre;
    cold.coldStart = true;
    const DummyRun run = simulateDummyRun(cold, s, 0);
    const DummyTrack* row = rowOf(run, "Numbed");
    REQUIRE(row);
    for (double t : {1.0, 2.6, 4.2}) CHECK(rowAt(*row, t) == Approx(10.0));
    for (double t : {2.2, 4.6, 7.0}) CHECK(rowAt(*row, t) == Approx(5.0));
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.02));
    // A count the Config sets is held: no cycle.
    build["config"]["vars"]["numbed stacks"] = 8;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).numbedCycle.steps.empty());
}

TEST_CASE("Dummy: a Combo skill's attacks come stage by stage at their own sizes (owner, 2026-11-23)") {
    // Test Combo: Starters of 2.0 per100, a Finisher of 4.8, one attack every 0.56 s.
    const SkillDpsResult plain = skillWith("Test Combo", {});
    REQUIRE(plain.combo.stages.size() == 3);
    CHECK(longRunMean(plain, 60.0, 20) == Approx(plain.dps).epsilon(0.01));
    // Scaled so an attack averages 2.3T: with the Dummy's cap the Finisher (3.8T) keeps 3T, the Starters all of theirs;
    // even-sized attacks would keep nearly everything.
    const double factor = 2.3e12 / (plain.dps / plain.castsPerSecond);
    const std::string line = std::format("+{:.0f}% additional damage", (factor - 1.0) * 100.0);
    const SkillDpsResult big = skillWith("Test Combo", {line.c_str()});
    const double c = big.critChance, ratio = big.critHitRatio;
    double total = 0.0, kept = 0.0;
    for (const auto& st : big.combo.stages) {
        const double plainHit = st.damage / ((1.0 - c) + c * ratio);
        total += st.damage;
        kept += (1.0 - c) * std::min(plainHit, 3e12) + c * std::min(plainHit * ratio, 3e12);
    }
    DummySettings s;
    s.seconds = 60.0;
    s.runs = 20;
    s.seed = 7;
    s.damageCap = true;
    CHECK(simulateDummy({&big}, s).span.mean == Approx(big.dps * kept / total).epsilon(0.03));
}

TEST_CASE("Dummy: a Barrage spell's waves land one by one, each its own size, one crit roll a cast (owner's clips, 2026-12-02)") {
    // Blizzard with Stellar Vestment: 3 waves + a 4th at +102%, +57% per wave, 8 frames apart; a cast every 2 s.
    SkillDpsResult r;
    r.castsPerSecond = 0.5;
    r.dps = r.uncappedDps = r.hitDps = 0.5 * 742.0;   // a cast: 100 x (1 + 1.57 + 2.14 + 2.71)
    r.projectiles = 1.0;
    r.hitsPerCast = 4.0;
    r.barrageWaves.fixed = 3.0;
    r.barrageWaves.bonus = 0.57;
    r.barrageWaves.gap = 8.0 / 30.0;
    r.barrageWaves.chances = {{1.0, 1.0}};
    DummySettings s;
    s.seconds = 10.0;
    const DummyRun run = simulateDummyRun({&r}, s, 0);
    CHECK(run.frames[0] == Approx(100.0));
    CHECK(run.frames[8] == Approx(157.0));
    CHECK(run.frames[16] == Approx(214.0));
    CHECK(run.frames[24] == Approx(271.0));
    CHECK(run.frames[4] == 0.0);
    CHECK(run.frames[60] == Approx(100.0));   // the next cast
    CHECK(run.total == Approx(5.0 * 742.0));
    // Every cast crits or none of its waves do.
    r.critChance = 0.5;
    r.critHitRatio = 2.0;
    r.dps = r.uncappedDps = r.hitDps = 0.5 * 742.0 * 1.5;
    for (int seed = 0; seed < 20; ++seed) {
        const DummyRun crits = simulateDummyRun({&r}, s, seed);
        for (std::size_t c = 0; c + 24 < crits.frames.size(); c += 60)
            CHECK(crits.frames[c + 24] / crits.frames[c] == Approx(2.71));
    }
}

TEST_CASE("Dummy: a channelled Barrage drops its waves on the release (owner, 2026-12-02)") {
    // 6 attacks a cycle at 3 a second: a release every 2 s of 2 waves, 0.4 s apart.
    SkillDpsResult r;
    r.castsPerSecond = 3.0;
    r.dps = r.uncappedDps = r.hitDps = 100.0;   // 200 a release
    r.projectiles = 1.0;
    r.barrageWaves.fixed = 2.0;
    r.barrageWaves.gap = 0.4;
    r.barrageWaves.releaseEvery = 6.0;
    DummySettings s;
    s.seconds = 10.0;
    const DummyRun run = simulateDummyRun({&r}, s, 0);
    CHECK(run.frames[0] == Approx(100.0));
    CHECK(run.frames[12] == Approx(100.0));
    CHECK(run.frames[10] == 0.0);
    CHECK(run.frames[60] == Approx(100.0));
    CHECK(run.total == Approx(1000.0));
}

TEST_CASE("Dummy: Avalanche lands its waves together, each the last wave's size, as many as land (owner's clips, 2026-12-02)") {
    SkillDpsResult r;
    r.castsPerSecond = 0.5;
    r.dps = r.uncappedDps = r.hitDps = 0.5 * 4.0 * 271.0;
    r.projectiles = 1.0;
    r.barrageWaves.fixed = 4.0;
    r.barrageWaves.bonus = 0.57;
    r.barrageWaves.lastWave = true;
    DummySettings s;
    s.seconds = 10.0;
    CHECK(simulateDummyRun({&r}, s, 0).frames[0] == Approx(4.0 * 271.0));
    r.barrageWaves.landing = 1.0;
    r.dps = r.uncappedDps = r.hitDps = 0.5 * 271.0;
    const DummyRun one = simulateDummyRun({&r}, s, 0);
    CHECK(one.frames[0] == Approx(271.0));
    CHECK(one.total == Approx(5.0 * 271.0));
}

TEST_CASE("Dummy: Miraculous Gain picks one of its four effects each Gain, rolled (owner, 2026-12-04)") {
    // 1 Elixir cast a second (4 recently): a Gain a second, each picking the Empower or Defensive pool (the fixtures' one
    // card, Test Aim), max Blessings, God of War's Blessing or 10 casts, a quarter each.
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Spark";
    build["skills"]["active"] = nlohmann::json::array({{{"name", "Test Spark"}}});
    build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", {"Triggers Miraculous Gain when casting an Elixir Skill"}}});
    build["config"]["vars"]["elixir skills cast recently"] = 4;
    const GameData data = attackData();
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(data, build));
    const double up = 1.0 - std::pow(0.75, 6.0);
    const ChanceState* blessings = chanceOf(r, "miraculous gain blessings up");
    const ChanceState* godOfWar = chanceOf(r, "miraculous gain god of war up");
    const ChanceState* casts = chanceOf(r, "miraculous gain casts");
    const ChanceState* aim = chanceOf(r, "Miraculous Gain: Test Aim up");
    REQUIRE(blessings);
    REQUIRE(godOfWar);
    REQUIRE(casts);
    REQUIRE(aim);
    CHECK(blessings->held == Approx(up));
    CHECK(blessings->seconds == 6.0);
    CHECK(casts->held == Approx(0.5));   // trains of 10 casts going on: a quarter of a Gain a second, 2 s each
    CHECK(casts->seconds == 2.0);
    CHECK(aim->chance == Approx(0.25));
    for (const ChanceState* c : {blessings, godOfWar, casts, aim}) {
        CHECK(c->event == "pick");
        CHECK(c->stream == "miraculous gain");
        CHECK(c->eventsPerSecond == Approx(1.0));
    }
    // Setting a pick's var sets it: no trains, no extra casts; one train, 5 casts a second more.
    nlohmann::json none = build, one = build;
    none["config"]["vars"]["miraculous gain casts"] = 0;
    one["config"]["vars"]["miraculous gain casts"] = 1;
    const double own = calculateMainSkillDps(loadBuild(data, none)).castsPerSecond;
    CHECK(calculateMainSkillDps(loadBuild(data, one)).castsPerSecond == Approx(own + 5.0));
    CHECK(r.castsPerSecond == Approx(own + 2.5));

    DummyPlan pre = preBuffedPlan({r});
    addChanceStates(pre, data, build);
    double shares = 0.0;
    for (const DummyChance& d : pre.chances)
        if (d.state.event == "pick") shares += d.state.chance;
    CHECK(shares == Approx(1.0));   // every Gain gives one pick
    DummySettings s;
    s.seconds = 120.0;
    s.runs = 60;
    s.seed = 5;
    const DummyRun run = simulateDummyRun(pre, s, 0);
    const DummyTrack* row = rowOf(run, "Miraculous Gain: max Blessings");
    REQUIRE(row);
    CHECK(row->steps.size() > 4);   // it comes and goes
    CHECK(rowMean(*row, 120.0) == Approx(up).margin(0.15));
    const DummyTrack* trains = rowOf(run, "Miraculous Gain: 10 casts");
    REQUIRE(trains);
    CHECK(rowMean(*trains, 120.0) == Approx(0.5).margin(0.2));
    REQUIRE(rowOf(run, "Miraculous Gain: God of War's Blessing"));
    REQUIRE(rowOf(run, "Miraculous Gain: Test Aim"));
    // Many runs still average the app's DPS.
    CHECK(simulateDummy(pre, s).span.mean == Approx(r.dps).epsilon(0.03));
}
