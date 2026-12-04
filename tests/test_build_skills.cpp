// Build tests: skill mechanics (spells, channels, projectiles, sentries, Terra, Tangles, Spell Burst and Ripple, triggers, Mobility and Focus skills, Energy).
#include "build_fixtures.h"
#include "tob/Defence.h"
#include <cmath>
#include <optional>

using namespace tob;
using namespace buildtest;
using Catch::Approx;

// GameData::skill's index (2026-11-11, for the hover what-ifs) finds what the card-by-card scan finds: every card by its
// name and by a loose spelling of it, the first card in the map's order where two names are the same loosely. A copy,
// or skills that gained a card, are scanned, and find their own cards.
TEST_CASE("Skill cards are found by name through the index as by the scan") {
    const GameData& data = gameData();
    REQUIRE(data.skillIndexOf != nullptr);
    auto scan = [](const GameData& d, const std::string& name) -> const nlohmann::json* {
        for (auto it = d.skills.begin(); it != d.skills.end(); ++it)
            if (looseKey(it.key()) == looseKey(name)) return &it.value();
        return nullptr;
    };
    for (auto it = data.skills.begin(); it != data.skills.end(); ++it) {
        INFO(it.key());
        CHECK(data.skill(it.key()) == scan(data, it.key()));
        CHECK(data.skill("  " + it.key() + "!") == scan(data, it.key()));
    }
    CHECK(data.skill("Precise Spell Amplification") == data.skill("Precise: Spell Amplification"));
    CHECK(data.skill("No Such Skill Anywhere") == nullptr);
    GameData copy = data;
    const nlohmann::json* own = copy.skill("Biting Cold");
    REQUIRE(own);
    CHECK(own != data.skill("Biting Cold"));
    CHECK(own == &copy.skills["Biting Cold"]);
    copy.skills["Zz Test Card"] = {{"name", "Zz Test Card"}};
    CHECK(copy.skill("zz test card") == &copy.skills["Zz Test Card"]);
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

// Its "-20% additional ... Sealed Mana Compensation" changes nothing here: the boots' aura seals no Mana.
// Electric Overload's card has its buff on two lines ("gains a buff on Critical Strike. The buff lasts 2 s." and "Buffs
// grant +10% additional Lightning Damage to this skill"): read as one buff on Critical Strike for 2 s.
TEST_CASE("Electric Overload: its buff on Critical Strike, written over two card lines, is read") {
    GameData data = attackData();
    data.skills["Test Overload"] = {{"name", "Test Overload"},
                                    {"tags", {"Support", "Lightning"}},
                                    {"levels",
                                     {{{"level", 1},
                                       {"text",
                                        {"Supports skills that deal damage.", "The supported skill gains a buff on Critical Strike. The buff lasts 2 s.",
                                         "Buffs grant +10% additional Lightning Damage to this skill"}}}}}};
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["active"][0]["supports"] = {{{"name", "Test Overload"}, {"level", 1}}};
    const BuildState state = loadBuild(data, build);
    int read = 0;
    for (const LineReport& l : state.lines)
        if (l.source.find("Test Overload") != std::string::npos) {
            CHECK(l.ok);
            read += l.line.find("Lightning Damage") != std::string::npos;
        }
    CHECK(read == 1);
}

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
    // Issue #8 (Corrosive Throw): a card whose projectiles cannot hit the same enemy has no Shotgun Effect of its own,
    // whatever its falloff; one granted by a support uses the support's falloff.
    CHECK(run("Test Throw", {"+2 Projectile Quantity"}).projectiles == 1.0);
    CHECK(run("Test Throw", {"+2 Projectile Quantity"}).hitDps == Approx(arrow));
    CHECK(run("Test Throw", {"+2 Projectile Quantity", "The supported skill has Shotgun Effect. The Shotgun Effect falloff "
                                                      "coefficient is 70%, but it has a shorter range"}).hitDps ==
          Approx(arrow * 1.6));
    // A Shotgun Effect granted with no number (Split Shot: Volley, owner 2026-12-04) takes the card's own falloff: 87%,
    // later hits at 13% (the plain arrow, whose card has none, keeps the tooltip's 36% above).
    CHECK(run("Test Throw", {"+2 Projectile Quantity", "The supported skill has Shotgun Effect"}).projectiles == 3.0);
    CHECK(run("Test Throw", {"+2 Projectile Quantity", "The supported skill has Shotgun Effect"}).hitDps ==
          Approx(arrow * (1.0 + 2.0 * 0.13)));
    // Blitz Strike (owner, 2026-12-03): Shotgun Effect 2 s of every 3, at the card's 87% falloff: 1 + 2 x 0.13 x 2/3.
    constexpr const char* kBlitz = "Every 3 s, the next time the supported skill is cast, Blinks forward by up to 8 m or to "
                                   "the highest rarity enemy within 8 m, then gains a buff that lasts for 2 s";
    constexpr const char* kBlitzShotgun = "While the buff is active, the supported skill has Shotgun Effect";
    CHECK(run("Test Throw", {"+2 Projectile Quantity", kBlitz, kBlitzShotgun}).hitDps ==
          Approx(arrow * (1.0 + 2.0 * 0.13 * 2.0 / 3.0)));
    CHECK(run("Test Throw", {"+2 Projectile Quantity", kBlitz}).hitDps == Approx(arrow));
    // Corrosive Throw's card (owner's clips, 2026-12-03): one more projectile per Multistrike Count, up to 3. At 100%
    // a chain is counts 0, 1: with a 70% Shotgun Effect 3 projectiles (1 + 2 x 0.3 = 1.6 hits), then 4 (1.9).
    constexpr const char* kCard = "Every time this skill Multistrikes, gains 1 stack of buff. +1 Projectile Quantity for each "
                                  "stack of the buff, up to 3 , which is reset when Multistrike ends. The increased "
                                  "Projectile Quantity is affected by the Multistrike Count of the current skill";
    constexpr const char* kShotgun70 = "The supported skill has Shotgun Effect. The Shotgun Effect falloff coefficient is 70%, "
                                       "but it has a shorter range";
    const double chain = run("Test Throw", {"+2 Projectile Quantity", kShotgun70, "+100% Multistrike Chance"}).hitDps;
    CHECK(run("Test Throw", {"+2 Projectile Quantity", kShotgun70, "+100% Multistrike Chance", kCard}).hitDps ==
          Approx(chain * (1.6 + 1.9) / 3.2));
    // Preemptive Strike's +1 initial count: both attacks at count 1, 4 projectiles each.
    CHECK(run("Test Throw", {"+2 Projectile Quantity", kShotgun70, "+100% Multistrike Chance", kCard, "+1 initial Multistrike Count"})
              .hitDps == Approx(run("Test Throw", {"+2 Projectile Quantity", kShotgun70, "+100% Multistrike Chance",
                                                   "+1 initial Multistrike Count"}).hitDps * 1.9 / 1.6));
    // Without a Shotgun Effect one projectile lands whatever the count.
    CHECK(run("Test Throw", {"+2 Projectile Quantity", "+100% Multistrike Chance", kCard}).hitDps ==
          Approx(run("Test Throw", {"+2 Projectile Quantity", "+100% Multistrike Chance"}).hitDps));
    // Swift Strike (owner): +6% additional damage and +10% additional Attack Speed per stack, the stacks the attack's
    // Multistrike Count (ASSUMED). At 100% the extra attack (count 1) takes both; every attack plays in 1/1.2 of an attack
    // outside Multistrike (owner, 2026-12-03).
    const double plainChain = run("Test Throw", {"+100% Multistrike Chance"}).hitDps;
    CHECK(run("Test Throw", {"+100% Multistrike Chance", "Buffs gained from Multistrikes of the supported skill also +6% "
                                                         "additional damage for the supported skill"}).hitDps ==
          Approx(plainChain * 2.06 / 2.0));
    CHECK(run("Test Throw", {"+100% Multistrike Chance", "Buffs gained from Multistrikes of the supported skill also +10% "
                                                         "additional Attack Speed for the supported skill"}).hitDps ==
          Approx(plainChain * 2.0 / (1.0 + 1.0 / 1.1)));
    // Corrosive Throw: Augmentation (owner, 2026-12-04): "+3 buff stack upper limit" raises the card buff's cap of 3 to
    // 6, Swift Strike's stacks with it. At 400% a chain is 5 attacks, counts 0 to 4: stacks 0, 1, 2, 3, 3 at the cap of
    // 3 (+54% over the chain), 0 to 4 with the limit raised (+60%).
    constexpr const char* kSwift6 = "Buffs gained from Multistrikes of the supported skill also +6% additional damage for the supported skill";
    const double capped = run("Test Throw", {"+400% Multistrike Chance", kSwift6}).hitDps;
    CHECK(run("Test Throw", {"+400% Multistrike Chance", kSwift6, "+3 buff stack upper limit for the supported skill"}).hitDps ==
          Approx(capped * 5.60 / 5.54));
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
    // Barrage waves (owner, 2026-11-01): "+1 to Barrage Skill Total Waves" at its chance (no more past 100%). The Barrage
    // rule (owner, 2026-12-02, every Barrage skill): "+60% damage increase per wave" makes the Nth wave x(1 + 0.6 (N - 1)),
    // a multiplier of its own, x2.5 on average over 6 waves, whatever the increased damage beside it.
    CHECK(run("Inexhaustible Barrage", {"+125% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill"}).hitDps ==
          Approx(per100 * 42.0 / 6.0));
    CHECK(run("Inexhaustible Barrage", {"+50% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill"}).hitDps ==
          Approx(per100 * 39.0 / 6.0));
    CHECK(run("Inexhaustible Barrage", {"Barrage Skills +60% damage increase per wave"}).hitDps ==
          Approx(run("Inexhaustible Barrage", {"+150% additional damage"}).hitDps));
    CHECK(run("Inexhaustible Barrage", {"Barrage Skills +60% damage increase per wave", "+100% damage"}).hitDps ==
          Approx(run("Inexhaustible Barrage", {"+100% damage"}).hitDps * 2.5));
    CHECK(run("Test Strike", {"Barrage Skills +60% damage increase per wave"}).hitDps == Approx(per100 * 2.0));
    // Its waves land on the release, every 6 attacks, one by one on the Dummy (owner, 2026-12-02: every Barrage skill).
    const SkillDpsResult barrage = run("Inexhaustible Barrage", {});
    CHECK(barrage.barrageWaves.fixed == Approx(6.0));
    CHECK(barrage.barrageWaves.releaseEvery == Approx(6.0));
    CHECK(barrage.barrageWaves.gap == Approx(0.8));
    // Other Demolisher skills consume a charge on a cast when they have one: casts 0.556 s apart and a 4 s restore
    // put a charge on every 8th cast.
    CHECK(run("Test Strike", {"This skill gains Demolisher Charge once every 4s.",
                              "+100% additional Hit Damage when the skill consumes Demolisher Charge"}).hitDps ==
          Approx(per100 * 2.0 * (1.0 + 1.0 / 8.0)));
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
    // "For each time it was cast recently" (Forking Thunder: Swift Bolt): the casts of the last 4 s, Spell Burst's
    // included (owner, 2026-11-11): 2 casts/s alone, 1.5 + 1.5 with 3 Max Spell Burst.
    const char* recent = "+1% additional damage for each time it was cast recently, up to 20 time(s)";
    CHECK(burst({recent}).hitDps == Approx(plain.hitDps * 1.08));
    CHECK(burst({"+3 Max Spell Burst", recent}).hitDps == Approx(three.hitDps * 1.12));
    CHECK(burst({"+3 Max Spell Burst", "+1% additional damage for each time it was cast recently, up to 8 time(s)"}).hitDps ==
          Approx(three.hitDps * 1.08));
    // Insatiable Greed (Law of Greed, tlidb hover, 2026-11-11): 150% of the increased Attack Speed bonuses join Spell Burst
    // Charge Speed (not the additional ones): +100% -> +150%, a 0.8 s recharge, every 2nd cast bursts.
    const char* greed = "150% of the bonuses to Attack Speed is also applied to Spell Burst Charge Speed";
    CHECK(burst({"+3 Max Spell Burst", greed, "+100% Attack Speed"}).spellBurstsPerSecond == Approx(1.0));
    CHECK(burst({"+3 Max Spell Burst", greed, "+100% additional Attack Speed"}).spellBurstsPerSecond == Approx(0.5));
    REQUIRE(gameData().keystone("Insatiable Greed") != nullptr);   // "Seals 10% Max Mana. Gains Insatiable Greed" names it
    {
        std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Mia_Sage_2.json");
        nlohmann::json mia = nlohmann::json::parse(in);
        mia["items"].push_back({{"slot", "Ring 2"}, {"name", "Test Ring"}, {"lines", {"Seals 10% Max Mana. Gains Insatiable Greed"}}});
        const BuildState st = loadBuild(gameData(), mia);
        CHECK(std::ranges::any_of(st.mods.mods(), [](const Mod& m) { return m.stat == "AttackSpeedToBurstCharge" && m.value == 150.0; }));
        CHECK(std::ranges::any_of(st.mods.mods(), [](const Mod& m) { return m.stat == "GearSealsMana" && m.value == 10.0; }));
    }
    // Squidnova (Squiddle; owner, 2026-11-11): bursting with at least 4 Max Spell Burst grants it, +16% additional Hit
    // Damage for skills cast by Spell Burst for 10 s, scaled by Squidnova Effect; its "when having Squidnova" lines count.
    // +4: 1.5 normal + 2 burst casts a second; the bursts come every 2 s, so it is always up.
    const char* squid = "Consuming Spell Burst with at least 4 stack(s) of Max Spell Burst grants 1 stack of Squidnova";
    const SkillDpsResult fourBurst = burst({"+4 Max Spell Burst"});
    CHECK(burst({"+4 Max Spell Burst", squid}).hitDps == Approx(fourBurst.hitDps * (1.5 + 2 * 1.16) / 3.5));
    CHECK(burst({"+4 Max Spell Burst", squid, "+50% Squidnova Effect"}).hitDps == Approx(fourBurst.hitDps * (1.5 + 2 * 1.24) / 3.5));
    CHECK(burst({"+3 Max Spell Burst", squid}).hitDps == Approx(three.hitDps));   // too few to grant it
    CHECK(burst({"+4 Max Spell Burst", squid, "+1 to Max Spell Burst when having Squidnova"}).spellBurstCasts == 5.0);
    CHECK(burst({"+4 Max Spell Burst", "+1 to Max Spell Burst when having Squidnova"}).spellBurstCasts == 4.0);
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
    // The Sheet's Max Sentry Quantity (owner, 2026-11-22: the Other tab's Battle section): the card's 1 and the bonus.
    REQUIRE(sheetRow(core({"Max Sentry Quantity +1"}), "Max Sentry Quantity"));
    CHECK(sheetRow(core({"Max Sentry Quantity +1"}), "Max Sentry Quantity")->value == "2");
    CHECK(sheetRow(core({"Max Sentry Quantity +1"}), "Max Sentry Quantity")->group == "Other");
    CHECK_FALSE(sheetRow(one, "Max Sentry Quantity"));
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

TEST_CASE("Flame Jet's Fire Bombs, Storm Field's Currents targets, Nether Grasp, Voltaic Ripple, Tidewell's Slow") {
    // Flame Jet (owner): 2 Fire Bombs land with each eruption (the eruption's own hit too, ASSUMED): 10 + 2 x 100,
    // twice a second. Storm Field: the dummy and you are 2 Currents targets (+6%), no Thunderstrike.
    const SkillDpsResult jet = skillWith("Test Jet", {});
    const SkillDpsResult field = skillWith("Test Field", {});
    CHECK(jet.castsPerSecond == Approx(2.0));
    CHECK(field.castsPerSecond == Approx(1.0));
    CHECK(jet.hitDps / field.hitDps == Approx(210.0 * 2 / (100.0 * 1.06)));
    // Flame Jet's supports (owner, 2026-12-02): Eruption Interval x (1 + bonus); Furnace's "+2 erupted Fire Bomb(s)"
    // all hit (10 + 4 x 100); Scorched Earth's interval no longer shortened by Cast Speed.
    CHECK(skillWith("Test Jet", {"+48% Eruption Interval for the supported skill"}).castsPerSecond == Approx(2.0 / 1.48));
    CHECK(skillWith("Test Jet", {"-30% Eruption Interval for the supported skill"}).castsPerSecond == Approx(2.0 / 0.7));
    CHECK(skillWith("Test Jet", {"+2 erupted Fire Bomb(s) for the supported skill"}).hitDps == Approx(jet.hitDps * 410.0 / 210.0));
    CHECK(skillWith("Test Jet", {"+50% Cast Speed"}).castsPerSecond == Approx(3.0));
    CHECK(skillWith("Test Jet", {"+50% Cast Speed", "The supported skill's Eruption Interval is no longer affected by Cast Speed"})
              .castsPerSecond == Approx(2.0));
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

TEST_CASE("Canvas supports carry their card's fixed lines at every star (owner's 1-star Blitz Strike tooltip, 2026-12-03)") {
    // A saved 1-star Blitz Strike holds only its first fixed line and its star's line; the card's other lines (the
    // Shotgun Effect while the buff is up, ...) still apply, and its "+20% additional damage" is the 5-star bonus only.
    auto run = [](nlohmann::json supports) {
        nlohmann::json build = nlohmann::json::object();
        build["skills"]["main"] = "Corrosive Throw";
        build["skills"]["active"] = nlohmann::json::array({{{"name", "Corrosive Throw"}, {"supports", supports}}});
        return loadBuild(gameData(), build);
    };
    const nlohmann::json blitz = {
        {"name", "Corrosive Throw: Blitz Strike (Noble)"}, {"stars", 1}, {"tier", "2"},
        {"lines", {"Every 3 s, the next time the supported skill is cast, Blinks forward by up to 8 m or to the highest "
                   "rarity enemy within 8 m, then gains a buff that lasts for 2 s",
                   "-4% additional damage for the supported skill"}}};
    const BuildState with = run(nlohmann::json::array({blitz}));
    auto count = [&](const std::string& stat) {
        return std::ranges::count_if(with.mods.mods(), [&](const Mod& m) { return m.stat == stat; });
    };
    CHECK(count("ShotgunWhileBlitz") == 1);
    CHECK(count("BlitzInterval") == 1);   // the saved Blink line, not added a second time
    // Only the star line's -4%: no +20% from the card.
    double additional = 0.0;
    for (const Mod& m : with.mods.mods())
        if (m.stat == "Damage" && m.type == ModType::Additional && m.source.find("Blitz Strike") != std::string::npos)
            additional += m.value;
    CHECK(additional == Approx(-4.0));
}

TEST_CASE("Blitz Strike's Blinks are movement: Rushed and 'moved recently' are on (owner, 2026-12-03)") {
    // Rushed ("+30% additional damage if you have recently moved more than 5 m") is off by default (the owner's
    // standing-still runs matched without it); Blitz Strike's Blink every ~3 s turns it on (21.9M run against 22.31M).
    auto load = [](bool blitz) {
        nlohmann::json build = nlohmann::json::object();
        build["skills"]["main"] = "Corrosive Throw";
        nlohmann::json supports = nlohmann::json::array();
        if (blitz)
            supports.push_back({{"name", "Corrosive Throw: Blitz Strike (Noble)"}, {"stars", 1}, {"tier", "2"},
                                {"lines", {"-4% additional damage for the supported skill"}}});
        build["skills"]["active"] = nlohmann::json::array({{{"name", "Corrosive Throw"}, {"supports", supports}}});
        build["items"] = nlohmann::json::array(
            {{{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+30% additional damage if you have recently moved more than 5 m"}}}});
        return loadBuild(gameData(), build);
    };
    CHECK_FALSE(load(false).config.flag("recently moved more than 5 m"));
    const BuildState with = load(true);
    CHECK(with.config.flag("recently moved more than 5 m"));
    CHECK(with.config.flag("moved recently"));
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

TEST_CASE("Hand Cast box off: the main skill only by triggers, a Mobility skill cast by hand all the time (owner, 2026-12-04)") {
    // A Rehan jumping with Groundshaker: Wrathful Vault and Banishment: Shadow Strike casting Frost Spike: the main
    // skill's slot not cast by hand, the Mobility skill cast all the time at its own rate, each cast triggering 2 casts.
    const char* buff = "+5% additional Shadow Strike Skill Damage for 4s after casting an Attack Mobility Skill";
    const char* triggers = "Triggers the Main Shadow Strike Skill 2 time(s) when casting an Attack Mobility Skill";
    auto build = [&](bool byHand, bool leap) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Spike";
        b["skills"]["active"][0]["name"] = "Test Spike";
        if (!byHand) b["skills"]["active"][0]["hand_cast"] = false;
        if (leap) b["skills"]["active"].push_back({{"name", "Test Leap"}});
        b["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {buff, triggers}}});
        return b;
    };
    const SkillDpsResult spike = calculateMainSkillDps(loadBuild(attackData(), build(true, false)));
    nlohmann::json leapMain = build(true, true);
    leapMain["skills"]["main"] = "Test Leap";
    leapMain["skills"]["real_main"] = "Test Spike";
    const SkillDpsResult leap = calculateMainSkillDps(loadBuild(attackData(), leapMain));
    REQUIRE(leap.castsPerSecond > 0.0);
    const BuildState state = loadBuild(attackData(), build(false, true));
    REQUIRE(state.handMobility);
    CHECK(state.main.neverByHand);
    const SkillDpsResult r = calculateMainSkillDps(state);
    CHECK(r.castsPerSecond == Approx(2.0 * leap.castsPerSecond));
    CHECK(r.hitDps == Approx(spike.hitDps / spike.castsPerSecond * 2.0 * leap.castsPerSecond * 1.05));
    CHECK(r.handMobilityDps == Approx(leap.dps));
    CHECK(r.dps == Approx(r.hitDps + leap.dps));
    // With no Mobility skill nothing casts it.
    const BuildState alone = loadBuild(attackData(), build(false, false));
    CHECK_FALSE(alone.handMobility);
    CHECK(calculateMainSkillDps(alone).dps == 0.0);
}

TEST_CASE("Hand Cast box off: a hand-cast Empower's buff is off, one on an Activation Medium stays (owner, 2026-12-04)") {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Shot";
    build["skills"]["active"] = nlohmann::json::array({{{"name", "Test Shot"}}});
    const double plain = calculateMainSkillDps(loadBuild(attackData(), build)).dps;
    build["skills"]["active"].push_back({{"name", "Test Aim"}});
    build["config"]["vars"]["test aim uptime"] = 1.0;
    const double aimed = calculateMainSkillDps(loadBuild(attackData(), build)).dps;
    REQUIRE(aimed != Approx(plain));
    build["skills"]["active"][1]["hand_cast"] = false;
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(plain));
    build["skills"]["active"][1]["supports"] = {{{"name", "Activation Medium: Start"}}};
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(aimed));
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
    // The Sheet's Additional Tangle Attach Quantity (owner, 2026-11-22: after Max Tangle Quantity, as the game's sheet),
    // only with a line that adds to it and while it limits the Tangles.
    {
        const SkillDpsResult attach = tangled({"+2 Max Tangle Quantity", "You can apply 1 additional Tangle(s) to enemies"});
        REQUIRE(sheetRow(attach, "Additional Tangle Attach Quantity"));
        CHECK(sheetRow(attach, "Additional Tangle Attach Quantity")->group == "Damage");
        CHECK(sheetRow(attach, "Additional Tangle Attach Quantity")->value == "1");
        CHECK_FALSE(sheetRow(tangled({"+2 Max Tangle Quantity"}), "Additional Tangle Attach Quantity"));
        CHECK_FALSE(sheetRow(tangled({"You can apply 1 additional Tangle(s) to enemies"}, {}, true), "Additional Tangle Attach Quantity"));
    }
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

TEST_CASE("Rhythm: +N% additional damage a metre moved in its trigger interval, from 6.5 m/s Movement Speed (2026-11-11)") {
    const char* every = "Triggers the supported skill on the closest enemy within 20m every 0.5s";
    const char* rhythm = "The next skill triggered by the supported skill +3% additional damage for every 1m of movement made during "
                         "the trigger interval, up to +20%.";
    auto run = [&](std::initializer_list<const char*> lines, bool still = false) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {every}}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        build["config"]["flags"].push_back("skill triggered");
        // The fixture stands still unless told otherwise.
        if (!still) build["config"]["flags_off"].push_back("standing still while attacking");
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const double plain = run({});
    // 6.5 m/s x 0.5 s = 3.25 m: 3 whole metres, +9%; at +100% Movement Speed 6.5 m: +18%; at +300%, 13 m, the +20% cap.
    CHECK(run({rhythm}) == Approx(plain * 1.09));
    CHECK(run({rhythm, "+100% Movement Speed"}) == Approx(plain * 1.18));
    CHECK(run({rhythm, "+300% Movement Speed"}) == Approx(plain * 1.20));
    CHECK(run({rhythm}, true) == Approx(plain));   // standing still
    // Never cast by hand (owner, 2026-11-11): once an interval, whatever its Attack Speed.
    nlohmann::json build = attackBuild(false, false);
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {every, "+200% Attack Speed"}}});
    const SkillDpsResult fast = calculateMainSkillDps(loadBuild(attackData(), build));
    CHECK(fast.castsPerSecond == Approx(2.0));
    build["items"].back()["lines"][0] = "Triggers the supported skill on the closest enemy within 20m every 1s";
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps == Approx(fast.dps / 2.0));   // the damage follows the rate
}

TEST_CASE("Main skill on a Medium: Wind Rhythm on its cooldown, Track and Root Attack every interval (2026-11-22)") {
    auto rate = [](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).castsPerSecond;
    };
    // Wind Rhythm: 0.6 s / (1 + Cooldown Recovery Speed), which takes 85% of the Cast Speed bonuses too:
    // (1 + 0.20 + 0.85 x 0.50) / 0.6.
    CHECK(rate({"Always attempts to trigger the supported skill on the closest enemy within 25m. Cooldown: 0.6 s",
                "85% of the bonuses and additional bonuses for Cast Speed is also applied to the Cooldown Recovery Speed of this "
                "Support Skill and the supported skill",
                "+20% Cooldown Recovery Speed", "+50% Cast Speed"}) == Approx(1.625 / 0.6));
    // Track: once an interval on the dummy, one enemy.
    CHECK(rate({"Triggers the supported skill once on up to 3 Locked-On enemy(ies) within 20 m every 0.8 s"}) == Approx(1.25));
    // Root Attack: every interval, as Start and Root fire on theirs.
    CHECK(rate({"Automatically attempts to use a supported Attack Skill on the closest enemy when stopping moving. Interval: 0.3 s"}) ==
          Approx(1.0 / 0.3));
}

TEST_CASE("Motionless: +10% additional damage while standing still; Tangle Medium: +1 Tangle (2026-11-22)") {
    auto run = [](bool still) {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"Auto-used supported skills +10% additional damage"}}});
        if (!still) build["config"]["flags_off"].push_back("standing still while attacking");
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    nlohmann::json plainBuild = attackBuild(false, false);
    plainBuild["config"]["flags_off"].push_back("standing still while attacking");
    CHECK(run(false) == Approx(calculateMainSkillDps(loadBuild(attackData(), plainBuild)).hitDps));
    nlohmann::json stillBuild = attackBuild(false, false);
    CHECK(run(true) == Approx(calculateMainSkillDps(loadBuild(attackData(), stillBuild)).hitDps * 1.1));
    const ParseResult tangle = parseModLine("Creates 1 additional Tangle");
    REQUIRE(tangle.ok);
    REQUIRE(tangle.mods.size() == 1);
    CHECK(tangle.mods[0].stat == "MaxTangle");
    CHECK(tangle.mods[0].value == 1.0);
}

TEST_CASE("Activation Medium: Still Attack supports the skill with Willpower at its tier's level (2026-11-22)") {
    nlohmann::json build = youga3();
    for (auto& s : build["skills"]["active"])
        if (s.is_object() && s.value("name", "") == "Homing Frost Bolt") s["supports"][0] = {{"name", "Activation Medium: Still Attack"}};
    const BuildState b = loadBuild(gameData(), build);
    CHECK(std::ranges::any_of(b.lines, [](const LineReport& l) { return l.source == "Support: Willpower (Homing Frost Bolt)"; }));
    REQUIRE(b.skillLevelMakeup.contains("Homing Frost Bolt|Willpower"));
    CHECK(b.skillLevelMakeup.at("Homing Frost Bolt|Willpower").gem == 30);   // T0 rolls Lv. 20-30
}

TEST_CASE("Activation Medium: Instruction adds the Instructions of its interval, from Critical Strike's crits (2026-11-22)") {
    // A Config count: +7% each, up to +63%.
    auto run = [](std::optional<double> count) {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {"Triggers the supported skill on the closest enemy within 20m every 0.5s",
                                             "During the trigger interval, each Instruction adds +7% damage to the next skill "
                                             "triggered by the Supported Skill, up to +63% additional damage"}}});
        if (count) build["config"]["vars"]["instructions per trigger"] = *count;
        return calculateMainSkillDps(loadBuild(attackData(), build)).hitDps;
    };
    const double none = run(0.0);
    CHECK(run(5.0) == Approx(none * 1.35));
    CHECK(run(20.0) == Approx(none * 1.63));
    CHECK(run(std::nullopt) == Approx(none));   // nobody sends any
    // The sender: a skill on Activation Medium: Critical Strike, its crits a second x 3 (at most once per 0.03 s), times
    // the 0.4-1.0 s interval.
    nlohmann::json build = youga3();
    for (auto& s : build["skills"]["active"])
        if (s.is_object() && s.value("name", "") == "Homing Frost Bolt") s["supports"][0] = {{"name", "Activation Medium: Instruction"}, {"tier", "1"}};   // tlidb's T0 has no trigger line
    build["skills"]["active"].push_back({{"name", "Thunder Spike"}, {"supports", {{{"name", "Activation Medium: Critical Strike"}}}}});
    const BuildState b = loadBuild(gameData(), build);
    const auto line = std::ranges::find_if(b.lines, [](const LineReport& l) { return l.source.starts_with("Activation Medium: Instruction ("); });
    REQUIRE(line != b.lines.end());
    CHECK(line->source.find("Thunder Spike") != std::string::npos);
    CHECK(b.config.var("instructions per trigger").value_or(0.0) > 0.0);
}

TEST_CASE("Tendonslicer's damage taken is the supported skill's only (owner, 2026-11-22)") {
    GameData data = attackData();
    data.skills["Tendonslicer"] = gameData().skills["Tendonslicer"];
    nlohmann::json rows = nlohmann::json::array();
    for (int i = 1; i <= 40; ++i)
        rows.push_back({{"level", i}, {"text", {"Activates the Aura, you and allies within a certain area gain the following buff:",
                                                "+1% Movement Speed"}}});
    data.skills["Test Haste"] = {{"name", "Test Haste"}, {"tags", {"Aura"}}, {"stats", nlohmann::json::object()}, {"levels", rows}};
    const nlohmann::json tendon = {{"name", "Tendonslicer"}, {"level", 20}};
    auto dps = [&](bool onMain, bool onAura) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["passive"] = nlohmann::json::array({{{"name", "Test Haste"}, {"level", 20}}});
        if (onMain) b["skills"]["active"][0]["supports"] = nlohmann::json::array({tendon});
        if (onAura) b["skills"]["passive"][0]["supports"] = nlohmann::json::array({tendon});
        return calculateMainSkillDps(loadBuild(data, b)).dps;
    };
    const double plain = dps(false, false);
    // On a skill that deals no damage it does nothing for the main skill.
    CHECK(dps(false, true) == Approx(plain));
    // On the main skill: its +10% damage taken (and its Physical Damage) reach it.
    CHECK(dps(true, false) > plain * 1.10);
}

TEST_CASE("A skill and its Precise version are one: only one applies (owner, 2026-11-22)") {
    CHECK(skillFamily(gameData().skills, "Precise: Focus Buff") == skillFamily(gameData().skills, "Focus Buff"));
    CHECK(skillFamily(gameData().skills, "Precise Restrain") == skillFamily(gameData().skills, "Restrain"));
    CHECK(skillFamily(gameData().skills, "Precise: Precise Projectiles") == skillFamily(gameData().skills, "Precise Projectiles"));
    CHECK(skillFamily(gameData().skills, "Precise: Cruelty") != skillFamily(gameData().skills, "Precise: Fearless"));

    GameData data = attackData();
    for (const char* name : {"Cruelty", "Precise: Cruelty", "Focus Buff", "Precise: Focus Buff"})
        data.skills[name] = gameData().skills[name];
    auto inactive = [](const BuildState& b, const std::string& source) {
        return std::ranges::any_of(b.lines, [&](const LineReport& l) {
            return l.source.starts_with(source) && l.error.find("only one of the two applies") != std::string::npos;
        });
    };
    auto fromSource = [](const BuildState& b, const std::string& source) {
        return std::ranges::count_if(b.mods.mods(), [&](const Mod& m) { return m.source.starts_with(source); });
    };
    // Two passive slots: the first one counts, the second is listed as inactive.
    nlohmann::json both = attackBuild(false, false);
    both["skills"]["passive"] = nlohmann::json::array({{{"name", "Precise: Cruelty"}, {"level", 20}}, {{"name", "Cruelty"}, {"level", 20}}});
    const BuildState auras = loadBuild(data, both);
    CHECK(fromSource(auras, "Aura: Precise: Cruelty") > 0);
    CHECK(fromSource(auras, "Aura: Cruelty") == 0);
    CHECK(inactive(auras, "Passive: Cruelty"));
    CHECK(auras.config.var("auras").value_or(0) == Approx(1));
    // Two supports on one skill: the higher level applies, the other is listed as inactive.
    nlohmann::json sup = attackBuild(false, false);
    sup["skills"]["active"][0]["supports"] =
        nlohmann::json::array({{{"name", "Focus Buff"}, {"level", 10}}, {{"name", "Precise: Focus Buff"}, {"level", 20}}});
    const BuildState supports = loadBuild(data, sup);
    CHECK(fromSource(supports, "Support: Precise: Focus Buff") > 0);
    CHECK(fromSource(supports, "Support: Focus Buff") == 0);
    CHECK(inactive(supports, "Support: Focus Buff"));
}

namespace {

// attackData() with tlidb's Blizzard and its Hail and Freezing Point supports (owner's stat fixes applied).
GameData blizzardData() {
    GameData data = attackData();
    for (const char* name : {"Blizzard", "Blizzard: Hail (Magnificent)", "Blizzard: Freezing Point (Magnificent)"})
        data.skills[name] = gameData().skills[name];
    data.indexSkills();
    return data;
}

const nlohmann::json kFreezingPoint = {
    {"name", "Blizzard: Freezing Point (Magnificent)"}, {"stars", 1}, {"tier", "1"},
    {"lines", {"The supported skill becomes an Empower Skill and no longer has a casting action\\nDebuffs inflicted when the "
               "supported skill hits are now affected by Empower Effect\\nThe cooldown of the supported skill becomes 2 s, and "
               "the duration of inflicted debuffs becomes 4 s",
               "The supported skill's Barrage wave bonus is fixed at 0", "+300% additional Skill Area for the supported skill",
               "+180% additional Empower Effect for the supported skill"}}};

} // namespace

TEST_CASE("Blizzard: no cooldown, every cast drops all its waves at full damage, its debuff on the enemy (owner, 2026-12-02)") {
    const GameData data = blizzardData();
    // tlidb's card lists a 2 s cooldown; Blizzard has none (skill_stats_owner.json).
    CHECK_FALSE(data.skill("Blizzard")->at("stats").contains("Cooldown"));
    auto run = [&](nlohmann::json supports, std::initializer_list<const char*> ring = {}) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Blizzard";
        b["skills"]["active"] = {{{"name", "Blizzard"}, {"supports", std::move(supports)}}};
        nlohmann::json item = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : ring) item["lines"].push_back(l);
        b["items"].push_back(item);
        const BuildState state = loadBuild(data, b);
        // "+10% additional Cold Damage taken" is the enemy's debuff, not the damage you take.
        CHECK(std::ranges::any_of(state.mods.mods(), [](const Mod& m) { return m.stat == "DamageTaken" && m.value == 10.0; }));
        CHECK(std::ranges::none_of(state.mods.mods(), [](const Mod& m) { return m.stat == "IncomingDamage"; }));
        return calculateMainSkillDps(state);
    };
    const SkillDpsResult three = run(nlohmann::json::array());
    CHECK(three.hitsPerCast == Approx(3.0));   // 1 base wave + 2
    // One crit roll a cast for all its waves (owner's clip): the Dummy tab lands the cast as one use, one roll.
    CHECK(three.projectiles == Approx(1.0));
    // Hail: +1 total waves, one more full hit a cast (its +20% additional damage aside).
    const SkillDpsResult four = run(nlohmann::json::array({{{"name", "Blizzard: Hail (Magnificent)"}, {"stars", 1},
                                                            {"lines", {"+1 total waves for the supported skill"}}}}));
    CHECK(four.hitsPerCast == Approx(4.0));
    CHECK(four.dps == Approx(three.dps * 4.0 / 3.0).epsilon(0.001));
    // Its casts follow Cast Speed, with no cooldown in the way.
    CHECK(three.castsPerSecond > 0.5);
    CHECK(run(nlohmann::json::array(), {"+100% Cast Speed"}).castsPerSecond == Approx(three.castsPerSecond * 2.0).epsilon(0.01));
    // Stellar Vestment (owner's clip, 2026-12-02): +102% chance gives a 4th wave every cast, and "+57% damage increase per
    // wave" makes the Nth wave x(1 + 0.57 (N - 1)): 1, 1.57, 2.14, 2.71, 7.42 hits' worth a cast against 3.
    const SkillDpsResult vestment = run(nlohmann::json::array(), {"Barrage Skills +57% damage increase per wave",
                                                                  "+102% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill"});
    CHECK(vestment.hitsPerCast == Approx(4.0));
    CHECK(vestment.dps == Approx(three.dps * 7.42 / 3.0).epsilon(0.001));
    // At 50%: 3 or 4 waves, (3 + 0.57 x 3) or (4 + 0.57 x 6) hits' worth, averaged.
    const SkillDpsResult half = run(nlohmann::json::array(), {"Barrage Skills +57% damage increase per wave",
                                                              "+50% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill"});
    CHECK(half.hitsPerCast == Approx(3.5));
    CHECK(half.dps == Approx(three.dps * ((3.0 + 0.57 * 3.0) + (4.0 + 0.57 * 6.0)) / 2.0 / 3.0).epsilon(0.001));
    // The waves' timing, for the Dummy (owner's clips: 0.40-0.43 s at +111% Cast Speed, 8 frames with -40% Wave Interval;
    // ASSUMED base 0.8 s, Drop Speed capped at +100%, rounded up to whole frames).
    CHECK(three.barrageWaves.fixed == Approx(3.0));
    CHECK(three.barrageWaves.gap == Approx(0.8));
    CHECK(run(nlohmann::json::array(), {"+111% Cast Speed"}).barrageWaves.gap == Approx(0.4));
    CHECK(run(nlohmann::json::array(), {"+111% Cast Speed", "-40% Barrage Skill Wave Interval"}).barrageWaves.gap == Approx(8.0 / 30.0));
    CHECK(vestment.barrageWaves.bonus == Approx(0.57));
    // Drop Speed only times the waves (above): no DPS effect.
    CHECK(parseModLine("This skill's Drop Speed is affected by Cast Speed, up to +100%, but never slower than base speed", "t").ok);
}

TEST_CASE("Blizzard: Freezing Point casts on its 2 s cooldown; its debuff takes Empower Effect and reaches other skills (owner, 2026-12-02)") {
    const GameData data = blizzardData();
    // As the main skill: no casting action, once every 2 s whatever the Cast Speed; its hits still deal damage.
    auto mainBlizzard = [&](std::initializer_list<const char*> ring) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Blizzard";
        b["skills"]["active"] = {{{"name", "Blizzard"}, {"supports", nlohmann::json::array({kFreezingPoint})}}};
        nlohmann::json item = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : ring) item["lines"].push_back(l);
        b["items"].push_back(item);
        return calculateMainSkillDps(loadBuild(data, b));
    };
    // tlidb's three lines joined by a literal backslash-n, or by a line break.
    const std::string joined = kFreezingPoint["lines"][0].get<std::string>();
    std::string broken = joined;
    for (std::size_t at; (at = broken.find("\\n")) != std::string::npos;) broken.replace(at, 2, "\n");
    for (const std::string& line : {joined, broken}) {
        const ParseResult pr = parseModLine(line, "Support: Blizzard: Freezing Point (Magnificent) (Blizzard)");
        CHECK(pr.ok);
        CHECK(pr.mods.size() == 3);
    }
    const SkillDpsResult fp = mainBlizzard({});
    CHECK(fp.castsPerSecond == Approx(0.5));
    CHECK(mainBlizzard({"+100% Cast Speed"}).castsPerSecond == Approx(0.5));
    CHECK(fp.hitsPerCast == Approx(3.0));
    CHECK(fp.dps > 0.0);
    // Beside a Cold main skill: the debuff reaches it, +10% additional Cold Damage taken, x(1 + 180%) with Freezing Point.
    auto bolt = [&](int blizzard) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Test Bolt";
        b["skills"]["active"] = {{{"name", "Test Bolt"}}};
        if (blizzard == 1) b["skills"]["active"].push_back({{"name", "Blizzard"}});
        if (blizzard == 2) b["skills"]["active"].push_back({{"name", "Blizzard"}, {"supports", nlohmann::json::array({kFreezingPoint})}});
        return calculateMainSkillDps(loadBuild(data, b)).dps;
    };
    const double alone = bolt(0);
    CHECK(bolt(1) == Approx(alone * 1.10).epsilon(0.001));
    CHECK(bolt(2) == Approx(alone * 1.28).epsilon(0.001));
}

TEST_CASE("Rockfall: a Barrage spell with one volley drops 1 wave, which the Barrage rule adds to (owner, 2026-12-02)") {
    GameData data = attackData();
    data.skills["Rockfall"] = gameData().skills["Rockfall"];
    data.indexSkills();
    auto run = [&](std::initializer_list<const char*> ring) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Rockfall";
        b["skills"]["active"] = {{{"name", "Rockfall"}}};
        nlohmann::json item = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : ring) item["lines"].push_back(l);
        b["items"].push_back(item);
        return calculateMainSkillDps(loadBuild(data, b));
    };
    const SkillDpsResult one = run({});
    CHECK(one.hitsPerCast == Approx(1.0));
    CHECK(one.barrageWaves.fixed == Approx(1.0));
    // +100% chance: a 2nd wave every cast, x1.57 with +57% per wave; no Drop Speed line, so Cast Speed leaves the gap.
    const SkillDpsResult two = run({"+100% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill",
                                    "Barrage Skills +57% damage increase per wave", "+111% Cast Speed"});
    CHECK(two.hitsPerCast == Approx(2.0));
    CHECK(two.barrageWaves.gap == Approx(0.8));
    CHECK(two.dps / two.castsPerSecond == Approx(one.dps / one.castsPerSecond * 2.57).epsilon(0.001));
}

TEST_CASE("Blizzard: Avalanche drops every wave at once, each as the last; the area sets how many land (owner's clips, 2026-12-02)") {
    const GameData data = blizzardData();
    auto run = [&](std::initializer_list<const char*> ring, std::optional<double> landing = std::nullopt) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Blizzard";
        b["skills"]["active"] = {{{"name", "Blizzard"}}};
        nlohmann::json item = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : ring) item["lines"].push_back(l);
        b["items"].push_back(item);
        if (landing) b["config"]["vars"]["barrage waves hitting the dummy"] = *landing;
        return calculateMainSkillDps(loadBuild(data, b));
    };
    const SkillDpsResult three = run({});
    const char* kVestment = "Barrage Skills +57% damage increase per wave";
    const char* kFourth = "+102% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill";
    const char* kAvalanche = "All waves of the supported skill will be released at the same time\nAll waves of the supported skill are considered the last wave";
    // Small area (clip 1): all 4 waves on the dummy at once, each x2.71 (585 a cast, 4 x 148).
    const SkillDpsResult all = run({kVestment, kFourth, kAvalanche});
    CHECK(all.hitsPerCast == Approx(4.0));
    CHECK(all.barrageWaves.gap == 0.0);
    CHECK(all.barrageWaves.lastWave);
    CHECK(all.dps == Approx(three.dps * 4.0 * 2.71 / 3.0).epsilon(0.001));
    // Large area (clip 2): one of them lands, still x2.71 (133-168 a cast).
    const SkillDpsResult one = run({kVestment, kFourth, kAvalanche}, 1.0);
    CHECK(one.hitsPerCast == Approx(1.0));
    CHECK(one.dps == Approx(three.dps * 2.71 / 3.0).epsilon(0.001));
}

TEST_CASE("Blizzard: Numbing Cold's penetration counts every wave the cast drops (owner's clips, 2026-12-02)") {
    const GameData data = blizzardData();
    auto run = [&](std::initializer_list<const char*> ring) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Blizzard";
        b["skills"]["active"] = {{{"name", "Blizzard"}}};
        nlohmann::json item = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : ring) item["lines"].push_back(l);
        b["items"].push_back(item);
        return calculateMainSkillDps(loadBuild(data, b));
    };
    // 3 waves: 18% Cold Penetration on every wave against the dummy's 30%: x0.88 / 0.70 (the clips: x1.43 with its
    // +17.1% additional damage, 1.171 x 1.257 = 1.47).
    const double plain = run({}).dps;
    CHECK(run({"+6% Cold Penetration for the supported skill for every Barrage wave"}).dps == Approx(plain * 0.88 / 0.70).epsilon(0.001));
    // A 4th wave: 24%.
    const char* kFourth = "+100% chance to +1 to Barrage Skill Total Waves when casting a Barrage Skill";
    CHECK(run({"+6% Cold Penetration for the supported skill for every Barrage wave", kFourth}).dps ==
          Approx(run({kFourth}).dps * 0.94 / 0.70).epsilon(0.001));
}

TEST_CASE("A support makes the main skill a Triggered Skill only when it triggers the skill (owner, 2026-12-04)") {
    // Multistrike's "chance for the supported skill to trigger Multistrike" does not trigger the skill (Rehan2
    // Spectral Slash had Config "skill triggered" on); an Activation Medium that triggers it does.
    auto triggered = [](const char* support) {
        nlohmann::json build = {{"skills", {{"main", "Corrosive Throw"},
                                            {"active", {{{"name", "Corrosive Throw"}, {"supports", {{{"name", support}}}}}}}}}};
        return loadBuild(gameData(), build).config.flag("skill triggered");
    };
    CHECK_FALSE(triggered("Multistrike"));
    CHECK(triggered("Activation Medium: Severe Injury"));
}

TEST_CASE("A support that gives or takes a tag changes the skill's tags and its supports (owner, 2026-12-04)") {
    // Whirling Blade: "The supported skill now has the Projectile tag": Whirlwind can take Wind Projectiles only with it
    // on. Behead: "Removes the Area tag from the supported skill".
    const nlohmann::json& skills = gameData().skills;
    CHECK(supportFits(skills, "Whirlwind", "Wind Projectiles") == SupportFit::DoesNotFit);
    CHECK(supportFits(skills, "Whirlwind", "Wind Projectiles", nullptr, {"Whirlwind: Whirling Blade (Noble)"}) == SupportFit::Fits);
    const TagChange blade = supportTagChange(skills["Whirlwind: Whirling Blade (Noble)"]);
    CHECK(blade.add == bit(SkillTag::Projectile));
    CHECK(supportTagChange(skills["Focused Slash: Behead (Noble)"]).remove == bit(SkillTag::Area));
    CHECK(supportTagChange(skills["Sparkle: Magnetic Field (Magnificent)"]).add == bit(SkillTag::Chain));
    CHECK(supportTagChange(skills["Shadow Shot: Eradicate (Magnificent)"]).add == bit(SkillTag::Empower));
    CHECK(supportTagChange(skills["Wind Projectiles"]).add == 0);

    auto mainTags = [](const char* skill, const char* support) {
        nlohmann::json build = {{"skills", {{"main", skill}, {"active", {{{"name", skill}, {"supports", {{{"name", support}}}}}}}}}};
        return loadBuild(gameData(), build).main.tags;
    };
    CHECK((mainTags("Whirlwind", "Whirlwind: Whirling Blade (Noble)") & bit(SkillTag::Projectile)) != 0);
    CHECK((mainTags("Whirlwind", "Wind Projectiles") & bit(SkillTag::Projectile)) == 0);
    CHECK((mainTags("Focused Slash", "Focused Slash: Behead (Noble)") & bit(SkillTag::Area)) == 0);
    CHECK(parseModLine("The supported skill now has the Projectile tag. Wind Blade Quantity is not affected by Projectile Quantity bonuses").inert);
    CHECK(parseModLine("Removes the Area tag from the supported skill").inert);
    CHECK(parseModLine("The supported skill becomes an Empower Skill").inert);
    CHECK_FALSE(parseModLine("The supported skill now has the Hit, Persistent, and Damage Over Time tags").ok);
}

// BuildState::filled (2026-12-04, for tools that show the engine's numbers): a skill or support with no level is worked
// out at 20 exactly as "level": 20, so the report says which were filled in ("absent") and which the build marks as a
// guess ("level_guessed": the game-log import's cut-off levels). Read levels and empty slots are not listed; the
// numbers do not change.
TEST_CASE("Filled-in skill levels are reported apart from read ones") {
    auto build = [](const nlohmann::json& mainExtra, const nlohmann::json& support) {
        nlohmann::json skill = {{"name", "Chain Lightning"}, {"supports", {support, nullptr, nullptr, nullptr, nullptr}}};
        skill.update(mainExtra);
        return nlohmann::json{{"skills", {{"main", "Chain Lightning"}, {"active", {skill, nullptr, {{"name", "Frost Spike"}, {"level", 21}}}}}}};
    };
    const nlohmann::json added = {{"name", "Added Lightning Damage"}};
    const BuildState read = loadBuild(gameData(), build({{"level", 20}}, {{"name", "Added Lightning Damage"}, {"level", 20}}));
    CHECK(read.filled.empty());

    const BuildState absent = loadBuild(gameData(), build(nlohmann::json::object(), added));
    REQUIRE(absent.filled.size() == 2);
    CHECK(absent.filled[0].field == "skills.active[0].level");
    CHECK(absent.filled[0].name == "Chain Lightning");
    CHECK(absent.filled[0].used == "20");
    CHECK(absent.filled[0].reason == "absent");
    CHECK(absent.filled[1].field == "skills.active[0].supports[0].level");
    CHECK(absent.filled[1].name == "Added Lightning Damage");

    const BuildState guessed = loadBuild(gameData(), build({{"level_guessed", true}}, {{"name", "Added Lightning Damage"}, {"level", 20}, {"level_guessed", true}}));
    REQUIRE(guessed.filled.size() == 2);
    CHECK(guessed.filled[0].reason == "guessed");
    CHECK(guessed.filled[1].reason == "guessed");
    CHECK(guessed.filled[1].used == "20");

    const double dps = calculateMainSkillDps(read).dps;
    CHECK(calculateMainSkillDps(absent).dps == Approx(dps));
    CHECK(calculateMainSkillDps(guessed).dps == Approx(dps));
}

TEST_CASE("Still Attack and Motionless attack for you while you stand still, Hand Cast off too (owner, 2026-12-04)") {
    for (const char* medium : {"Activation Medium: Still Attack", "Activation Medium: Motionless"}) {
        INFO(medium);
        nlohmann::json b = {{"skills", {{"main", "Frost Spike"},
                                         {"active", {{{"name", "Frost Spike"}, {"supports", {{{"name", medium}, {"line_tiers", {"1", "1"}}}}}}}}}},
                            {"items", {{{"slot", "Main Hand"}, {"name", "Test Claw"},
                                        {"lines", {"100 - 100 Physical Damage", "1.5 Attack Speed"}}}}}};
        const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), b));
        CHECK(r.dps > 0.0);
        // Hand Cast off (you never press the button): the Medium keeps attacking while you stand still, still cast by you.
        b["skills"]["active"][0]["hand_cast"] = false;
        const BuildState held = loadBuild(gameData(), b);
        CHECK_FALSE(held.main.autoCast);
        CHECK_FALSE(held.main.neverByHand);
        const SkillDpsResult medium = calculateMainSkillDps(held);
        CHECK(medium.castsPerSecond == Approx(r.castsPerSecond));
        CHECK(medium.dps == Approx(r.dps));
    }
    // Motionless casts spells too; Still Attack only attacks (on a spell, the box off leaves it uncast).
    auto spell = [](const char* medium, bool hand) {
        nlohmann::json b = {{"skills", {{"main", "Fire Burst"}, {"active", {{{"name", "Fire Burst"}, {"supports", {{{"name", medium}, {"line_tiers", {"1", "1"}}}}}}}}}}};
        if (!hand) b["skills"]["active"][0]["hand_cast"] = false;
        return calculateMainSkillDps(loadBuild(gameData(), b));
    };
    const SkillDpsResult burst = spell("Activation Medium: Motionless", true);
    CHECK(burst.castsPerSecond > 0.0);
    CHECK(spell("Activation Medium: Motionless", false).castsPerSecond == Approx(burst.castsPerSecond));
    CHECK(spell("Activation Medium: Still Attack", false).castsPerSecond == 0.0);
    // Any other Medium (here none) with the box off: you never attack, so nothing does.
    nlohmann::json none = {{"skills", {{"main", "Frost Spike"}, {"active", {{{"name", "Frost Spike"}, {"hand_cast", false}}}}}},
                           {"items", {{{"slot", "Main Hand"}, {"name", "Test Claw"}, {"lines", {"100 - 100 Physical Damage", "1.5 Attack Speed"}}}}}};
    CHECK(calculateMainSkillDps(loadBuild(gameData(), none)).castsPerSecond == 0.0);
}

// GRosa2_Mana (2026-12-04): Phantom's "Lv. 20 Spell Amplification when at Full Mana" and Compensatory Life's "Lv. 28 Spell
// Amplification when not at Full Mana" are each one copy under its own condition; the aura counts once.
TEST_CASE("Granted copies of one aura under different conditions each apply under theirs") {
    auto build = [](std::initializer_list<const char*> lines, bool full) {
        nlohmann::json b = {{"skills", {{"main", "Fire Burst"}, {"active", {{{"name", "Fire Burst"}}}}}},
                            {"items", {{{"slot", "Amulet"}, {"name", "Test Amulet"}, {"lines", nlohmann::json(lines)}}}},
                            {"config", {{"flags", nlohmann::json::array()}}}};
        b["config"][full ? "flags" : "flags_off"] = {"full mana"};
        return loadBuild(gameData(), b);
    };
    const char* twenty = "You have a Lv. 20 Spell Amplification when at Full Mana";
    const char* twentyEight = "You have a Lv. 28 Spell Amplification when not at Full Mana";
    for (const bool full : {true, false}) {
        INFO("full mana " << full);
        const BuildState both = build({twenty, twentyEight}, full);
        const double dps = calculateMainSkillDps(both).dps;
        CHECK(dps == Approx(calculateMainSkillDps(build({full ? twenty : twentyEight}, full)).dps));
        CHECK(dps > calculateMainSkillDps(build({}, full)).dps);
        CHECK(both.config.var("auras").value_or(0) == Approx(1));
    }
}

// Phantom: "For every 16% Life Sealed when at Full Mana, Main Skill's level +1" (GRosa2_Mana, 2026-12-04). The levels are
// read at load: Config "life sealed" sets the share, else loadBuild works it out from the seals and loads again.
TEST_CASE("Main Skill levels for every share of Life Sealed at Full Mana") {
    auto build = [](bool full, std::optional<double> sealed, bool convert) {
        nlohmann::json b = {{"skills", {{"main", "Frost Spike"}, {"active", {{{"name", "Frost Spike"}}}}}},
                            {"items", {{{"slot", "Main Hand"}, {"name", "Test Claw"},
                                        {"lines", {"100 - 100 Physical Damage", "1.5 Attack Speed"}}},
                                       {{"slot", "Amulet"}, {"name", "Test Amulet"},
                                        {"lines", {"For every 16% Life Sealed when at Full Mana, Main Skill's level +1"}}}}},
                            {"config", {{"flags", nlohmann::json::array()}, {"vars", nlohmann::json::object()}}}};
        b["config"][full ? "flags" : "flags_off"] = {"full mana"};
        if (sealed) b["config"]["vars"]["life sealed"] = *sealed;
        if (convert)
            b["skills"]["passive"] = {{{"name", "Precise: Fearless"}, {"supports", {{{"name", "Precise: Seal Conversion"}}}}},
                                      {{"name", "Precise: Frigid Domain"}, {"supports", {{{"name", "Precise: Seal Conversion"}}}}}};
        return loadBuild(gameData(), b);
    };
    const int plain = build(false, 50.0, false).main.level;
    CHECK(build(true, 50.0, false).main.level == plain + 3);   // 50 / 16 = 3.125: whole levels
    CHECK(build(true, 15.0, false).main.level == plain);
    // Worked out from the seals: the converted auras seal Life.
    const BuildState worked = build(true, std::nullopt, true);
    const double sealed = calculateDefences(worked).sealedLifePercent;
    REQUIRE(sealed > 16.0);
    CHECK(worked.main.level == plain + static_cast<int>(sealed / 16.0));
}

// Keen Intellect: "For every Active Defensive Skill equipped, +13% additional Max Mana (multiplies)" counts the enabled
// active skills tagged Defensive (GRosa2_Mana's three Energy Shield Media skills: the game's 168% Additional Max Mana).
TEST_CASE("Keen Intellect counts the active skills of each kind") {
    auto build = [](bool line) {
        nlohmann::json b = {{"skills", {{"main", "Frost Spike"},
                                        {"active", {{{"name", "Frost Spike"}}, {{"name", "Delayed Pain"}}, {{"name", "Frost Shield"}},
                                                    {{"name", "Defensive Buffer"}}, {{"name", "Spiral Strike"}}}}}},
                            {"items", {{{"slot", "Main Hand"}, {"name", "Test Claw"},
                                        {"lines", {"100 - 100 Physical Damage", "1.5 Attack Speed", "+1000 Max Mana"}}}}}};
        if (line) b["extra_lines"] = {"For every Active Defensive Skill equipped, +13% additional Max Mana (multiplies)"};
        return loadBuild(gameData(), b);
    };
    const BuildState with = build(true);
    CHECK(with.config.var("active defensive skill equipped").value_or(0) == Approx(3));
    CHECK(with.config.var("active mobility skill equipped").value_or(0) == Approx(1));
    CHECK(calculateDefences(with).maxMana == Approx(calculateDefences(build(false)).maxMana * std::pow(1.13, 3)));
}

// The Nether King slate's "Precise: Fearless gains an additional base effect: +3.5% chance to deal Double Damage": a line
// of the aura, scaled by Aura Effect, only while it is slotted (ASSUMED that the base effect scales like its lines).
TEST_CASE("A slate's additional base effect for an Aura joins the Aura's lines") {
    auto run = [](bool fearless) {
        nlohmann::json b = {{"skills", {{"main", "Frost Spike"}, {"active", {{{"name", "Frost Spike"}}}}}},
                            {"items", {{{"slot", "Main Hand"}, {"name", "Test Claw"},
                                        {"lines", {"100 - 100 Physical Damage", "1.5 Attack Speed"}}}}},
                            {"slates", {{{"name", "Test"}, {"cell", {2, 2}},
                                         {"lines", {"Precise: Fearless gains an additional base effect: +3.5% chance to deal Double Damage",
                                                    "+100% Aura Effect"}}}}}};
        if (fearless) b["skills"]["passive"] = {{{"name", "Precise: Fearless"}}};
        return calculateMainSkillDps(loadBuild(gameData(), b));
    };
    CHECK(run(true).doubleDamageChance == Approx(0.07));   // 3.5% x (1 + 100% Aura Effect)
    CHECK(run(false).doubleDamageChance == Approx(0.0));
}
