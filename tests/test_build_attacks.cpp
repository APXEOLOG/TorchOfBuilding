// Build tests: attacks and weapons (dual wielding, multi-part attacks, Slash-Strike, Multistrike, Combo, Shadows, attack speed).
#include "build_fixtures.h"

using namespace tob;
using namespace buildtest;
using Catch::Approx;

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

TEST_CASE("Main-Hand damage lines multiply only the weapon's own damage (owner, 2026-11-24)") {
    // GRosa2's sheet: Oathkeeper x 1.16, the ring's flat Lightning and 60% of Thunder Branch without it, to every digit.
    nlohmann::json build = attackBuild(true, false);
    build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"},
                              {"lines", {"Joined Forces", "Adds 40 - 40 Physical Damage to Attacks",
                                         "+50% additional damage for Main-Hand Weapons"}}});
    // Main hand 240 at 100% (200% weapon damage x 0.5 armor), off hand 50, flat 40.
    CHECK(calculateMainSkillDps(loadBuild(attackData(), build)).dps ==
          Approx((240 * 1.5 + 0.6 * 50 + 40) * 1.0375 * 1.8 * 1.1));
}

TEST_CASE("Min / Max Damage lines of a type reach only damage that started as it, not converted damage (owner, 2026-11-26)") {
    // GRosa2_Bettergear's dummy runs: Thunder Manipulator's Max Lightning did nothing on Gale Slash (Physical converted to
    // Lightning by Assassin) and worked on Chain Lightning; Impermanence's Max Physical still reached Gale Slash.
    // Test Axe rolls 240-240: +50% additional Max Damage makes it 240-360, x1.25 on average.
    const char* convert = "Converts 100% of Physical Damage to Lightning Damage";
    const double physical = withLines({}).hitDps, converted = withLines({convert}).hitDps;
    CHECK(withLines({"+50% additional Max Physical Damage"}).hitDps == Approx(physical * 1.25));
    CHECK(withLines({"+50% additional Max Lightning Damage"}).hitDps == Approx(physical));
    CHECK(withLines({convert, "+50% additional Max Physical Damage"}).hitDps == Approx(converted * 1.25));
    CHECK(withLines({convert, "+50% additional Max Lightning Damage"}).hitDps == Approx(converted));
    CHECK(withLines({convert, "+50% additional Max Damage"}).hitDps == Approx(converted * 1.25));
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

TEST_CASE("Dual wielding: the weapons' average speed, the main hand's own with Joined Force (owner, 2026-11-25)") {
    auto run = [](std::initializer_list<const char*> lines, bool leap = false) {
        nlohmann::json build = attackBuild(true, false);   // 1.8 and 1.0 a second, +10% for dual wielding
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (leap) {
            build["skills"]["active"].push_back({{"name", "Test Leap"}});
            build["config"]["flags"].push_back("used mobility skill recently");
        }
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const char* joined = "Adds 60% of the damage of the Off-Hand Weapon to the final damage of the Main-Hand Weapon";
    CHECK(run({}).castsPerSecond == Approx(1.4 * 1.1));
    CHECK(run({joined}).castsPerSecond == Approx(1.8 * 1.1));
    // Under the Mobility falloff too.
    const char* falloff = "This skill's Attack Speed bonus falls off at a rate equal to that of a normal Mobility Skill";
    auto speed = [](double weapon) { return 1.1 / (0.1 + (1.0 / weapon - 0.1) / 2.0); };
    CHECK(run({"+100% Attack Speed", falloff}).castsPerSecond == Approx(speed(1.4)));
    CHECK(run({"+100% Attack Speed", falloff, joined}).castsPerSecond == Approx(speed(1.8)));
    // And for the Mobility Skill woven in, one cast every 4 s.
    CHECK(run({}, true).hitDps == Approx(run({}).hitDps * (1.0 - 1.0 / (1.4 * 1.1) / 4.0)));
    CHECK(run({joined}, true).hitDps == Approx(run({joined}).hitDps * (1.0 - 1.0 / (1.8 * 1.1) / 4.0)));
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
    // Thunder Slash (owner, 2026-11-26): a Steep Strike after every 2 Sweep Slashes in a Multistrike chain, the cast
    // counting: at 200% every chain is Sweep, Sweep, Steep (1 + 1 + 3 against 3 Sweeps), in the same time.
    const char* noChance = "This skill cannot obtain Steep Strike attempts with Steep Strike Chance";
    const double sweeps = slash("Test Slash", {noChance, "+200% Multistrike Chance"}).hitDps;
    CHECK(slash("Test Slash", {noChance, "+200% Multistrike Chance", "Gains a Steep Strike for every 2 Multistrikes performed during Sweep Slash"})
              .hitDps == Approx(sweeps * 5.0 / 3.0));
    // At 100% chains are two long; the attempt from a chain's last attack makes the next cast a Steep Strike, and the
    // count carries over (ASSUMED): S S | T S | S T, still a third of the attacks.
    const double sweeps2 = slash("Test Slash", {noChance, "+100% Multistrike Chance"}).hitDps;
    CHECK(slash("Test Slash", {noChance, "+100% Multistrike Chance", "Gains a Steep Strike for every 2 Multistrikes performed during Sweep Slash"})
              .hitDps == Approx(sweeps2 * 10.0 / 6.0));
    // No Multistrike: no Steep Strikes.
    CHECK(slash("Test Slash", {noChance, "Gains a Steep Strike for every 2 Multistrikes performed during Sweep Slash"}).hitDps ==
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

TEST_CASE("Multistrike: extra attacks with adding increment and faster follow-ups") {
    const SkillDpsResult plain = withLines({});
    CHECK(plain.multistrikeAttacks == 1.0);

    // 100%: one guaranteed extra attack. Attacking without pause the chains run back to back and every attack takes the
    // +20% increased attack speed, the chain's first too (owner, 2026-12-03, Clean_Iris2 clips: 30 frames between every
    // throw, none at the 36 of an attack outside Multistrike). No global attack speed here.
    const SkillDpsResult one = withLines({"+100% Multistrike Chance for this skill"});
    CHECK(one.multistrikeAttacks == Approx(2.0));
    CHECK(one.hitDps == Approx(plain.hitDps * 2.0 / (2.0 / 1.2)));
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
    // A skill only a trigger casts cannot Multistrike (owner, 2026-11-26: Thunder Spike on Activation Medium: Rhythm).
    {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", {"+100% Multistrike Chance for this skill"}}});
        build["skills"]["active"][0]["supports"] = {{{"name", "Test Canvas (Noble)"}, {"stars", 1},
                                                     {"lines", {"Triggers the supported skill on the closest enemy within 20m every 0.5s."}}}};
        const SkillDpsResult triggered = calculateMainSkillDps(loadBuild(attackData(), build));
        CHECK(triggered.castsPerSecond == Approx(2.0));
        CHECK(triggered.multistrikeAttacks == 1.0);
    }

    // 150% with 10% increment: attacks deal 1, 1.1 and (half the time) 1.2 (increments add: 1 + 2 x 10%).
    const double time = 2.5 / 1.2;
    CHECK(withLines({"+150% chance to Multistrike", "Multistrikes deal 10% increasing damage"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 1.1 + 0.5 * 1.2) / time));
    // Additional increment multiplies the increment: 10% x 1.5 = 15%.
    CHECK(withLines({"+150% chance to Multistrike", "Multistrikes deal 10% increasing damage",
                     "+50% additional Multistrike damage increment"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 1.15 + 0.5 * 1.3) / time));
    // Thunder Slash: +2% additional increment for every +1% Steep Strike chance: 25% chance makes it x1.5, 15% again.
    CHECK(withLines({"+150% chance to Multistrike", "Multistrikes deal 10% increasing damage", "+25% Steep Strike chance.",
                     "The skill's Multistrikes gain 2% additional damage increment for every +1% Steep Strike chance"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 1.15 + 0.5 * 1.3) / time));
    // Increments from several sources add (owner's sheet: talent +16 and slate +32 = 48%): 10% + 10% = 20%.
    CHECK(withLines({"+150% chance to Multistrike", "Multistrikes deal 10% increasing damage",
                     "Multistrikes deal 10% increasing damage"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 1.2 + 0.5 * 1.4) / time));
    // The increments add, 1 + count x increment (owner, 2026-11-22: the game's manual, "the second attack receives the
    // bonus once, the third twice", and a dummy clip at 209%: a chain's hits read 1 : 3.1 : 5.3 : 7.4).
    CHECK(withLines({"+400% chance to Multistrike", "Multistrikes deal 209% increasing damage"}).hitDps ==
          Approx(plain.hitDps * (1.0 + 3.09 + 5.18 + 7.27 + 9.36) / (5.0 / 1.2)));
    // Extra speed during Multistrike is one flat bonus, not growing per strike (confirmed).
    CHECK(withLines({"+200% Multistrike Chance", "+10% Attack Speed for this skill for every attack made during Multistrike"}).hitDps ==
          Approx(plain.hitDps * 3.0 / (3.0 / 1.3)));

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
    // Frost Spike: the Icy Blades do not hit the thrust's target, so on the dummy only the thrust lands (owner,
    // 2026-12-04, replacing "count them all"). 30 Frostbite Rating: +10%; 60: a third blade (not landing), and +8% for it.
    CHECK(skillWith("Test Frost Spike", {}).hitDps == Approx(plain));
    CHECK(skillWith("Test Frost Spike", {"+2 Projectile Quantity"}).hitDps == Approx(plain));
    CHECK(skillWith("Test Frost Spike", {}, {{"frostbite rating", 30}}).hitDps == Approx(plain * 1.1));
    CHECK(skillWith("Test Frost Spike", {}, {{"frostbite rating", 60}}).hitDps == Approx(plain * 1.1 * 1.08));
    // Config sets how many land (a pack): each a full hit.
    CHECK(skillWith("Test Frost Spike", {}, {{"icy blades hitting the dummy", 1}}).hitDps == Approx(plain * 2.0));
    CHECK(skillWith("Test Frost Spike", {}, {{"icy blades hitting the dummy", 2}}).hitDps == Approx(plain * 3.0));
    CHECK(skillWith("Test Frost Spike", {}, {{"frostbite rating", 60}, {"icy blades hitting the dummy", 3}}).hitDps ==
          Approx(plain * 4.0 * 1.1 * 1.08));
    // Glaciate's Shotgun Effect: the second blade at 70%.
    CHECK(skillWith("Test Frost Spike", {"Icy Blades launched by the supported skill also deal damage to enemies hit by "
                                         "Thrust, and the Icy Blades have a 30% Shotgun Effect"}).hitDps ==
          Approx(plain * 2.7));
    // Glaciate: all of them land, with Config at none only when set so.
    CHECK(skillWith("Test Frost Spike", {"Icy Blades launched by the supported skill also deal damage to enemies hit by "
                                         "Thrust, and the Icy Blades have a 30% Shotgun Effect"},
                    {{"icy blades hitting the dummy", 0}}).hitDps == Approx(plain));
    // Shadows repeat the whole cast, blades included.
    CHECK(skillWith("Test Frost Spike", {"+1 Shadow Quantity"}).hitDps == Approx(plain * 2.0));
    CHECK(skillWith("Test Frost Spike", {"+1 Shadow Quantity"}, {{"icy blades hitting the dummy", 2}}).hitDps == Approx(plain * 6.0));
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
    // Shadow hits a second (Thunder Spike: Numb rolls on them): each cast's Shadows, plus a Haunt/Mirage attack's every
    // interval (owner's clip, 2026-11-10: 2 Shadows every 0.5 s, 4 hits a second).
    const char* mirage = "Triggers the supported skill every 0.5s. Skills triggered by this effect can only generate Shadows that attack "
                         "enemies. The number of Shadows generated is equal to the Shadow Quantity of this skill.";
    const SkillDpsResult haunt = skillWith("Test Spike", {"+2 Shadow Quantity", mirage});
    CHECK(haunt.shadowHitsPerSecond == Approx(2.0 * haunt.castsPerSecond + 2.0 / 0.5));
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

TEST_CASE("Wind Stalker: Stalker at max, Cat's Vision, Scratch, Punches and Dive, Interest") {
    // Owner, 2026-10-30: Stalker sits at max stacks; the max Multistrike Count is wherever a chain ends.
    const SkillDpsResult plain = withLines({});
    constexpr const char* kStalker = "Gains 1 stack of Stalker for every 1 m of movement";
    // A chain's time: every attack at the Multistrike speed, the first too (owner, 2026-12-03).
    const double two = 2.0 / 1.2;
    const double three = 3.0 / 1.2;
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
          Approx((1.0 + 1.39 * (1.5 + 2.0)) / three));
    CHECK(chain({"+200% Multistrike Chance", "Multistrikes deal 50% increasing damage", kStalker,
                 "+1 to the initial Multistrike Count for every 3 stack(s) of Stalker"}) ==
          Approx(1.39 * (1.5 + 2.0 + 2.0) / three));
    // Bladerunner's Preemptive Strike: "+1 initial Multistrike Count" works the same way (counts 1, 2, 2).
    CHECK(chain({"+200% Multistrike Chance", "Multistrikes deal 50% increasing damage", "+1 initial Multistrike Count"}) ==
          Approx((1.5 + 2.0 + 2.0) / three));
    // "+10% additional Attack Speed when performing Multistrikes" multiplies every attack's speed in the chain.
    CHECK(chain({"+200% Multistrike Chance", "+10% additional Attack Speed when performing Multistrikes"}) ==
          Approx(3.0 / (3.0 / (1.2 * 1.1))));
    // Cat Dive with +100% Movement Speed: a 36% chance for a Multistrike attack below the max to deal the max count's.
    CHECK(chain({"+200% Multistrike Chance", "Multistrikes deal 50% increasing damage", "+100% Movement Speed",
                 "During Multistrike, there is a 0.36% chance for this attack to deal damage equal to the Max Multistrike "
                 "Count for every +1% Movement Speed you have"}) ==
          Approx((1.0 + 0.64 * 1.5 + 0.36 * 2.0 + 2.0) / three));
    // Interest: 36% of the sheet's Movement Speed as additional Attack Damage, up to +54%.
    constexpr const char* kInterest = "36% of the increase/decrease on Movement Speed is also applied to additional Attack "
                                      "Damage, up to +54% additional Attack Damage";
    CHECK(chain({kInterest, "+100% Movement Speed"}) == Approx(1.36));
    CHECK(chain({kInterest, "+100% Movement Speed", "+50% additional Movement Speed"}) == Approx(1.54));
    CHECK(chain({kInterest, "+50% Movement Speed", "+20% additional Movement Speed"}) == Approx(1.0 + 0.36 * 0.8));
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
    // Neither does Focus Damage Enhancement (Focus skills only), nor Ailment Damage Enhancement for a hit (ailment
    // damage only; owner, 2026-11-21: both multiplied the Gale Slash build's hits).
    CHECK(skillWith("Test Strike", {"+60% Focus Damage Enhancement"}).dps == Approx(skillWith("Test Strike", {}).dps));
    CHECK(skillWith("Test Strike", {"+60% Ailment Damage Enhancement"}).dps == Approx(skillWith("Test Strike", {}).dps));
    // Tangle and Terra Damage Enhancement: tangled and Terra skills only (owner, 2026-11-21).
    CHECK(skillWith("Test Strike", {"+60% Tangle Damage Enhancement"}).dps == Approx(skillWith("Test Strike", {}).dps));
    CHECK(skillWith("Test Strike", {"+60% Terra Damage Enhancement"}).dps == Approx(skillWith("Test Strike", {}).dps));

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

TEST_CASE("Combo: Mercury Baptism records a Combo skill's Elemental hits too (owner, 2026-11-23)") {
    const std::initializer_list<const char*> lines = {
        "Adds 50 - 50 Lightning Damage", "Gains Mystic Mercury",
        "Upon reaching max Mercury Pts, Mystic Mercury becomes Realm of Mercury. Realm of Mercury consumes 30 Mercury Pts every "
        "second. When Mercury Pt is 0, Realm of Mercury becomes Mystic Mercury again",
        "Inside Realm of Mercury, selects the enemy with the highest rarity that took damage from you recently and records 20% of "
        "the non-Channeled Attack Elemental Hit Damage dealt to this enemy. Every 0.5 s, it casts Mercury Baptism on all enemies "
        "within it and gains 5 Mercury Pts"};
    const SkillDpsResult r = skillWith("Test Combo", lines, {{"realm of mercury uptime", 100.0}});
    REQUIRE(r.baptismDps > 0.0);
    CHECK(r.dps == Approx(r.hitDps + r.baptismDps));
    CHECK(r.baptismDps < 0.2 * r.hitDps);   // the weapon's Physical part is not recorded
}

TEST_CASE("Combo: a Combo skill has a Sheet as other attacks do") {
    const SkillDpsResult r = skillWith("Test Combo", {});
    REQUIRE_FALSE(r.sheet.empty());
    CHECK(std::ranges::any_of(r.sheet, [](const SheetStat& s) { return s.group == "Overall" && s.name == "Attack DPS"; }));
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

TEST_CASE("Combo: a Finisher's own Double Damage Chance counts on the Finisher only (Knight of Pale Blue, 2026-11-22)") {
    const double s1 = 2.0, s2 = 2.0, fin = 3.0 * 1.6;
    const double plain = skillWith("Test Combo", {}).dps;
    REQUIRE(plain > 0.0);
    CHECK(skillWith("Test Combo", {"+10% Double Damage Chance for Combo Finishers"}).dps ==
          Approx(plain * (s1 + s2 + fin * 1.1) / (s1 + s2 + fin)));
}

TEST_CASE("Combo: Multistrike's extra attacks are the next stages") {
    const double per100 = 120 * 1.0375, t = 1.0 / 1.8, e = 1.0 / 1.2;
    const double s1 = 2.0, s2 = 2.0, fin = 3.0 * 1.6;
    // 200%: every chain is Starter 1, Starter 2, Finisher, with 10% increment, adding and faster follow-ups.
    CHECK(skillWith("Test Combo", {"+200% Multistrike Chance", "Multistrikes deal 10% increasing damage"}).dps ==
          Approx(per100 * (s1 + s2 * 1.1 + fin * 1.2) / (t + 2 * t * e + t * e)));
    // An initial Multistrike Count (Preemptive Strike) moves the counts up to the chain's last, as for other attacks:
    // 1, 2, 2 (owner, 2026-10-30; BMlegolas 2026-11-21: Gale Slash took only Preemptive Strike's Attack Speed cost).
    CHECK(skillWith("Test Combo", {"+200% Multistrike Chance", "Multistrikes deal 10% increasing damage",
                                   "+1 initial Multistrike Count"}).dps ==
          Approx(per100 * (s1 * 1.1 + s2 * 1.2 + fin * 1.2) / (t + 2 * t * e + t * e)));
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
    // Inexhaustible Barrage's "when using a gun / a cannon" (coverage pass, 2026-11-11): Pistols and Muskets, the Fire Cannon.
    for (const auto& [type, gun, cannon] : {std::tuple{"Pistol", true, false}, {"Musket", true, false}, {"Fire Cannon", false, true},
                                            {"Bow", false, false}}) {
        nlohmann::json shooter = attackBuild(false, false);
        shooter["items"][0]["craft"] = {{"type", type}};
        const BuildState s = loadBuild(attackData(), shooter);
        INFO(type);
        CHECK(s.config.flag("wielding a gun") == gun);
        CHECK(s.config.flag("wielding a cannon") == cannon);
    }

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

TEST_CASE("Gale Slash: Mobility falloff, damage per Attack Speed, Wind Wake and its supports (owner, 2026-11-20)") {
    const double t = 1.0 / 1.8;
    const char* falloff = "This skill's Attack Speed bonus falls off at a rate equal to that of a normal Mobility Skill";
    const char* perSpeed = "0.2% additional damage for this skill for every +1% Attack Speed";
    // The first 0.1 s of an attack is not shortened by the increased bonus (owner, 2026-11-25). Test Combo's second
    // Starter is at -50% additional speed: a combo takes 4 attacks' time.
    auto time = [&](double inc) { return 0.1 + (t - 0.1) / (1.0 + inc / 100.0); };
    const SkillDpsResult plain = skillWith("Test Combo", {"+100% Attack Speed"});
    const SkillDpsResult slowed = skillWith("Test Combo", {"+100% Attack Speed", falloff});
    CHECK(slowed.castsPerSecond == Approx(3.0 / (4 * time(100.0))));
    CHECK(skillWith("Test Combo", {"+100% Attack Speed", falloff, "The Attack Speed bonus provided by the supported skill no longer falls off"})
              .castsPerSecond == Approx(plain.castsPerSecond));
    // Multistrike's +20% goes into the same bonus.
    CHECK(skillWith("Test Combo", {"+100% Attack Speed", falloff, "+100% Multistrike Chance"}).castsPerSecond ==
          Approx(6.0 / (4 * time(100.0) + 4 * time(120.0))));
    // 0.2% a +1% of the bonus before the falloff: +100% gives x1.2; Soaring turns it off.
    CHECK(skillWith("Test Combo", {"+100% Attack Speed", falloff, perSpeed}).dps == Approx(slowed.dps * 1.2));
    CHECK(skillWith("Test Combo", {"+100% Attack Speed", falloff, perSpeed,
                                   "The supported skill no longer deals additional damage based on Attack Speed bonus"})
              .dps == Approx(slowed.dps));

    // Wind Wake: 20 stacks kept, 1.5% additional Critical Strike Rating each; Config sets fewer.
    const char* wake = "After casting this skill's Starter, gains 1 stack of Wind Wake for every 1 Combo Point(s) gained from the Starter";
    const double crit = skillWith("Test Combo", {}).critChance;
    CHECK(skillWith("Test Combo", {wake}).critChance == Approx(crit * 1.30));
    CHECK(skillWith("Test Combo", {wake}, {{"wind wake stacks", 10}}).critChance == Approx(crit * 1.15));

    // Test Combo: Starters 200% and 4 x 50% (the second at -50% speed), Finisher 100% x (1 + points) hits, +30%
    // Amplification a point; a combo takes 4t.
    const double per100 = 120 * 1.0375;
    // Soaring: the Finisher's hit lands again.
    CHECK(skillWith("Test Combo", {"The supported skill's Combo Finisher now deals an instance of damage again after a brief delay"}).dps ==
          Approx(per100 * (2.0 + 2.0 + 2.0 * 3.0 * 1.6) / (4 * t)));
    // Brutality: +3 points on 4t / 4 s of the combos.
    const double share = 4 * t / 4.0, points = 2.0 + 3.0 * share;
    CHECK(skillWith("Test Combo", {"Gains 3 Combo Point(s) after casting the Combo Starter 1 of the supported skill. Cooldown: 4 s"}).dps ==
          Approx(per100 * (2.0 + 2.0 + (1.0 + points) * (1.0 + 0.3 * points)) / (4 * t)));
    // Dominance: +2 points for each Starter that crits.
    const char* sure = "This skill is guaranteed to land Critical Strikes";
    const SkillDpsResult always = skillWith("Test Combo", {sure});
    const SkillDpsResult dominant = skillWith("Test Combo", {sure, "Gains 2 Combo Point(s) on Critical Strikes from the Combo Starter of the "
                                                                   "supported skill. Each skill cast can only trigger this effect once"});
    CHECK(dominant.dps / always.dps == Approx((2.0 + 2.0 + 5.0 * (1 + 0.3 * 6)) / (2.0 + 2.0 + 3.0 * 1.6)));
}

TEST_CASE("Mobility falloff: the speeds the game logged and the owner's sheet shots (owner, 2026-11-25)") {
    auto speed = [](double weapon, double inc, double more) {
        nlohmann::json build = attackBuild(false, false);
        build["items"][0]["lines"] = {"100 - 100 Physical Damage", "500 Critical Strike Rating", std::format("{} Attack Speed", weapon)};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {"This skill's Attack Speed bonus falls off at a rate equal to that of a normal Mobility Skill",
                                             std::format("{:+}% Attack Speed", inc), std::format("{:+}% additional Attack Speed", more)}}});
        return calculateMainSkillDps(loadBuild(attackData(), build)).castsPerSecond;
    };
    CHECK(speed(1.5, 140, 0) == Approx(2.9752066).epsilon(1e-6));
    CHECK(speed(1.5, 246, 39.6656) == Approx(5.2948463).epsilon(1e-6));
    CHECK(speed(1.5, 242, 49.74951) == Approx(5.6362048).epsilon(1e-6));
    CHECK(speed(1.5, 239, 67.59872) == Approx(6.273386).epsilon(1e-6));
    CHECK(speed(1.5, 246, 67.59872) == Approx(6.3538156).epsilon(1e-6));
    CHECK(speed(1.5, 204, 39.6656) == Approx(4.8765324).epsilon(1e-6));
    CHECK(speed(1.5, 5, 8) == Approx(1.6883375).epsilon(1e-6));
    CHECK(speed(1.5, -2, 8) == Approx(1.5923771).epsilon(1e-6));   // a bonus below 0 too
    CHECK(speed(1.665, 140, 0) == Approx(3.2406).epsilon(2e-5));
    // The sheet shots show two decimals.
    const std::array<std::array<double, 3>, 5> shots{{{24, 0, 1.62}, {59, 0, 1.99}, {86, 0, 2.25}, {140, 0, 2.72}, {170, 8, 3.20}}};
    for (const auto& [inc, more, shown] : shots) CHECK(std::abs(speed(1.35, inc, more) - shown) <= 0.00501);
    // The sixth shows +32% additional as a whole number: exactly +32% reads 3.694, +32.5% reads 3.708, the shot 3.70.
    CHECK(speed(1.35, 149, 31.5) < 3.70);
    CHECK(speed(1.35, 149, 32.5) > 3.70);
}

TEST_CASE("Mobility falloff: every Attack Mobility Skill falls off, as cast and woven in (owner, 2026-12-04)") {
    // Groundshaker with Wrathful Vault's Mobility tag, Thunder Spike with Rumbling Thunder's ("since it's a mobility
    // skill"): Test Leap is an Attack Mobility Skill on the 1.8 /s sword, +10% from the fixture.
    auto run = [](const std::string& main, std::initializer_list<const char*> lines, bool leap = false) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = main;
        build["skills"]["active"][0]["name"] = main;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (leap) {
            build["skills"]["active"].push_back({{"name", "Test Leap"}});
            build["config"]["flags"].push_back("used mobility skill recently");
        }
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    auto fallen = [](double weapon, double factor) { return 1.0 / (0.1 + (1.0 / weapon - 0.1) / factor); };
    const double plain = run("Test Strike", {"+100% Attack Speed"}).castsPerSecond;
    const double leap = run("Test Leap", {"+100% Attack Speed"}).castsPerSecond;
    CHECK(leap == Approx(plain / (1.8 * 2.0) * fallen(1.8, 2.0)));
    CHECK(leap < plain);
    // Soaring's line still stops it.
    CHECK(run("Test Leap", {"+100% Attack Speed", "The Attack Speed bonus provided by the supported skill no longer falls off"})
              .castsPerSecond == Approx(plain));
    // Woven in once every 4 s: its cast takes the fallen-off time from the main skill.
    const double alone = run("Test Strike", {"+100% Attack Speed"}).hitDps;
    const double cast = 1.0 / (fallen(1.8, 2.0) * plain / (1.8 * 2.0));
    CHECK(run("Test Strike", {"+100% Attack Speed"}, true).hitDps == Approx(alone * (1.0 - cast / 4.0)));
}

TEST_CASE("Mobility falloff: Wrathful Vault's jump and Rumbling Thunder's charge against sheet readings (owner, 2026-12-04)") {
    const char* vault = "The supported skill is now cast when jumping forward and creates fissures upon landing. The supported "
                        "skill can no longer be triggered";
    const char* charge = "This skill gains the Mobility tag. Charges forward when casting this skill";
    // Test Leap (an Attack Mobility Skill) with one weapon of `weapon` /s, the increased and additional bonuses as read.
    auto cast = [](const char* line, double weapon, double inc, double more) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Leap";
        build["skills"]["active"][0]["name"] = "Test Leap";
        build["items"][0]["lines"] = {"100 - 100 Physical Damage", "500 Critical Strike Rating", std::format("{} Attack Speed", weapon)};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {line, std::format("{:+}% Attack Speed", inc), std::format("{:+}% additional Attack Speed", more)}}});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    // The Sheet's attacks a second (Wrathful Vault's jumps themselves take whole frames, below).
    auto sheetRate = [](const SkillDpsResult& r) {
        for (const auto& row : r.sheet)
            if (row.name == "Attacks per second") return std::stod(row.value);
        return 0.0;
    };
    auto speed = [&](const char* line, double weapon, double inc, double more) { return sheetRate(cast(line, weapon, inc, more)); };
    // The curve: (u + (1 / weapon - u) / I) / A + fixed seconds.
    auto model = [](double u, double fixed, double weapon, double inc, double more) {
        return 1.0 / ((u + (1.0 / weapon - u) / (1.0 + inc / 100.0)) / (1.0 + more / 100.0) + fixed);
    };
    CHECK(std::abs(speed(vault, 1.83, 175, 40) - model(0.135, 0.020, 1.83, 175, 40)) < 0.006);
    CHECK(cast(charge, 1.83, 175, 40).castsPerSecond == Approx(model(0.251, 0.015, 1.83, 175, 40)));
    struct Reading {
        double weapon, inc, more, shown;
    };
    // Wrathful Vault: the owner's one-weapon sheets (Wrathful Vault's 75% of 17% Movement Speed as 12.75% additional)
    // and a player's panel readings (2.04 /s weapon, additional up to 201.5%). Within 2% (the slowest sheets 1.2-1.8%).
    const Reading vaultReadings[] = {{1.59, 4, 4, 1.68},       {1.59, 52, 12.75, 2.37},   {1.59, 82, 12.75, 2.66},
                                     {1.59, 106, 26, 3.16},    {1.59, 175, 30, 3.83},     {1.83, 175, 40, 4.49},
                                     {1.83, 220, 40, 4.82},    {2.04, 413, 201.5, 11.45}, {2.04, 371, 195.6, 10.97},
                                     {2.04, 371, 151.3, 9.61}, {2.04, 371, 97.5, 7.91}};
    for (const auto& [weapon, inc, more, shown] : vaultReadings) {
        CAPTURE(weapon, inc, more);
        CHECK(std::abs(speed(vault, weapon, inc, more) / shown - 1.0) < 0.02);
    }
    // Rumbling Thunder: the owner's sheets on a 1.83 /s weapon, within 0.6%.
    const Reading chargeReadings[] = {{1.83, 220, 40, 3.85}, {1.83, 189, 40, 3.74}, {1.83, 171, 40, 3.67},
                                      {1.83, 129, 36, 3.39}, {1.83, 102, 36, 3.24}, {1.83, 54, 26, 2.73}};
    for (const auto& [weapon, inc, more, shown] : chargeReadings) {
        CAPTURE(weapon, inc, more);
        CHECK(std::abs(cast(charge, weapon, inc, more).castsPerSecond / shown - 1.0) < 0.006);
    }
    // Without either line, the ruled 0.1 s and nothing fixed.
    CHECK(cast("+0% Attack Speed", 1.83, 175, 40).castsPerSecond == Approx(model(0.1, 0.0, 1.83, 175, 40)));
}

TEST_CASE("Wrathful Vault's jumps take whole frames in bands of the sheet's rate (owner's clips, 2026-12-05)") {
    const char* vault = "The supported skill is now cast when jumping forward and creates fissures upon landing. The supported "
                        "skill can no longer be triggered";
    // Test Leap on a 2.04 /s weapon with +371% increased and the additional bonus that gives the sheet's rate.
    auto jumps = [&](double more) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Leap";
        build["skills"]["active"][0]["name"] = "Test Leap";
        build["items"][0]["lines"] = {"100 - 100 Physical Damage", "500 Critical Strike Rating", "2.04 Attack Speed"};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                  {"lines", {vault, "+371% Attack Speed", std::format("{:+}% additional Attack Speed", more)}}});
        const SkillDpsResult r = calculateMainSkillDps(loadBuild(attackData(), build));
        double sheet = 0.0;
        for (const auto& row : r.sheet)
            if (row.name == "Attacks per second") sheet = std::stod(row.value);
        return std::pair{sheet, 30.0 / r.castsPerSecond};   // the sheet's rate, frames a jump
    };
    // The clips' frames: 11 at 3.1 /s, 9 at 3.8-4.0, 8 at 5.2-5.4, 7 at 6.0-6.85, 6 at 7.0-7.12, 5 at 7.18-10.53, 4 at
    // 10.92; the player's table's 3 from 16.4 /s.
    struct Band {
        double sheet, frames;
    };
    for (const auto [sheet, frames] : {Band{3.09, 11}, Band{3.85, 9}, Band{5.31, 8}, Band{6.25, 7}, Band{7.06, 6},
                                       Band{7.3, 5}, Band{9.66, 5}, Band{10.53, 5}, Band{10.92, 4}, Band{17.0, 3}}) {
        CAPTURE(sheet);
        // The additional bonus that puts the sheet at `sheet` (bisection on the sheet's rate).
        double lo = -90.0, hi = 900.0;
        for (int i = 0; i < 40; ++i) ((jumps((lo + hi) / 2).first < sheet) ? lo : hi) = (lo + hi) / 2;
        const auto [shown, taken] = jumps(hi);
        CHECK(std::abs(shown - sheet) < 0.011);
        CHECK(taken == Approx(frames));
    }
}

TEST_CASE("Gale Slash: its attacks' parts are each rounded up to whole frames, as the owner's clips read (owner, 2026-11-25)") {
    // Gale Slash's card without its falloff (Soaring), at the sheet's Attack Speed, its increased part and Finisher Combo's
    // -15% on the Starters.
    auto built = [](const char* name, double speed, double bonus, bool finisherCombo, int finishers, std::initializer_list<const char*> more = {}) {
        GameData data = attackData();
        nlohmann::json levels = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i)
            levels.push_back({{"level", i},
                              {"text", {"Combo Starter 1:", "Deals 100% Weapon Attack Damage.",
                                        "+20% additional Attack Speed for the Combo Starter 1 of this skill",
                                        "Combo Starter 2:", "Deals 100% Weapon Attack Damage",
                                        "Combo Finisher:", "Deals 100% Weapon Attack Damage",
                                        "-50% additional Attack Speed for the Combo Finisher of this skill"}}});
        for (const char* n : {"Gale Slash", "Plain Combo"})
            data.skills[n] = {{"name", n}, {"tags", {"Attack", "Melee", "Physical", "Combo"}},
                              {"stats", nlohmann::json::object()}, {"levels", levels}};
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = name;
        build["skills"]["active"][0]["name"] = name;
        build["items"][0]["lines"] = {"100 - 100 Physical Damage", "500 Critical Strike Rating",
                                      std::format("{} Attack Speed", speed / (1.0 + bonus / 100.0))};
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {std::format("+{}% Attack Speed", bonus)}}};
        if (finisherCombo) ring["lines"].push_back("-15% Attack Speed for the Combo Starter of this skill");
        if (finishers > 1) ring["lines"].push_back(std::format("+{} Combo Finisher charge(s)", finishers - 1));
        for (const char* l : more) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    auto frames = [&](double speed, double bonus, bool finisherCombo, int finishers) {
        return (2 + finishers) * 30.0 / built("Gale Slash", speed, bonus, finisherCombo, finishers).castsPerSecond;
    };
    struct Clip { double speed, bonus; bool finisherCombo; int finishers; double read; };
    const std::vector<Clip> clips{
        {6.766, 174, true, 1, 22.15}, {7.0799, 135, true, 1, 19.03}, {7.2607, 141, true, 1, 19.0}, {7.4414, 147, true, 1, 19.1},
        {7.8933, 162, true, 1, 19.05}, {8.0741, 168, true, 1, 18.05}, {8.2549, 174, true, 1, 18.1}, {9.0683, 201, true, 1, 17.03},
        {9.8817, 228, true, 1, 16.1}, {5.5707, 96, true, 1, 26.2}, {5.5434, 84, true, 1, 26.15}, {6.0857, 102, true, 1, 23.2},
        {8.0741, 168, false, 1, 17.07}, {6.0857, 102, false, 1, 22.2}, {9.8817, 228, false, 1, 16.2},
        {7.8933, 162, false, 1, 18.1}, {5.7242, 90, false, 1, 24.2}, {6.1158, 103, false, 2, 34.15},
        {7.0799, 135, true, 2, 29.05}, {7.0799, 135, true, 3, 39.07}, {7.4414, 147, true, 3, 37.15}, {8.0741, 168, true, 3, 36.2},
        {9.0683, 201, true, 3, 35.07}, {9.1587, 204, true, 3, 35.25}, {7.3511, 144, true, 3, 39.05}, {9.8817, 228, true, 3, 32.1},
        {10.424, 246, true, 3, 29.2}, {6.0857, 102, true, 3, 47.15}, {6.8991, 129, false, 3, 42.2}, {6.2012, 147, true, 3, 45.0}};
    for (const Clip& c : clips) {
        INFO(std::format("{} attacks a second, {}% increased, Finisher Combo {}, {} Finisher(s)", c.speed, c.bonus, c.finisherCombo, c.finishers));
        CHECK(std::abs(frames(c.speed, c.bonus, c.finisherCombo, c.finishers) - c.read) <= 0.3);
    }
    // Each of them a whole number of frames.
    CHECK(frames(8.0741, 168, true, 3) == Approx(36.0));
    CHECK(frames(10.424, 246, true, 3) == Approx(29.0));

    // No other Combo skill is rounded: 1/1.2 + 1 + 2 attacks' time, each extra Finisher 2.
    CHECK(5.0 / built("Plain Combo", 8.0741, 168, false, 3).castsPerSecond == Approx((1.0 / 1.2 + 1.0 + 6.0) / 8.0741));
    // The damage is the same, over the longer combo.
    const SkillDpsResult plain = built("Plain Combo", 8.0741, 168, false, 3), gale = built("Gale Slash", 8.0741, 168, false, 3);
    CHECK(gale.dps / gale.castsPerSecond == Approx(plain.dps / plain.castsPerSecond));

    // The plan the Dummy plays: the two earlier Finishers are a stage of their own time, the same damage.
    const SkillDpsResult three = built("Gale Slash", 6.0857, 102, true, 3);   // 12, 12 and 11 frames
    REQUIRE(three.combo.stages.size() == 4);
    CHECK(three.combo.order == std::vector<std::size_t>{0, 1, 3, 3, 2});
    CHECK(three.combo.stages[3].damage == Approx(three.combo.stages[2].damage));
    double walked = 0.0;
    for (const std::size_t i : three.combo.order) walked += three.combo.stages[i].time;
    CHECK(walked == Approx(5.0 / three.castsPerSecond));
    CHECK(built("Gale Slash", 8.0741, 168, true, 1).combo.stages.size() == 3);
    CHECK(built("Plain Combo", 8.0741, 168, true, 3).combo.stages.size() == 3);
    // Multistrike's extra attacks are rounded at their own speed (ASSUMED), each in whole frames.
    const SkillDpsResult repeated = built("Gale Slash", 8.0741, 168, true, 1, {"+100% Multistrike Chance"});
    for (const auto& st : repeated.combo.stages) {
        const double played = st.time * st.extraTime * 30.0;
        CHECK(played == Approx(std::round(played)));
        CHECK(st.extraTime <= 1.0);
    }
}

TEST_CASE("Sheet: Multistrike, Triple Damage, Movement Speed and Skill Area rows, only when the build uses them") {
    // Owner, 2026-11-22: Multistrike after the speed rows; Triple Damage after Double; Movement Speed and Skill Area on
    // the Other tab (the game's Adventure section), each only when a damage line reads it.
    const SkillDpsResult plain = withLines({});
    for (const char* name : {"Multistrike Chance", "Multistrike Increment", "Triple Damage Chance", "Movement Speed Bonus",
                             "Skill Area Bonus"})
        CHECK_FALSE(sheetRow(plain, name));

    const SkillDpsResult ms = withLines({"+150% chance to Multistrike", "Multistrikes deal 10% increasing damage",
                                         "Multistrikes deal 6% increasing damage", "+50% additional Multistrike damage increment",
                                         "+1 initial Multistrike Count",
                                         "+10% Attack Speed for this skill for every attack made during Multistrike",
                                         "+10% additional Attack Speed when performing Multistrikes",
                                         "+25% chance to deal Triple Damage"});
    const SheetStat* chance = sheetRow(ms, "Multistrike Chance");
    REQUIRE(chance);
    CHECK(chance->group == "Damage");
    CHECK(chance->value == "150%");
    REQUIRE(chance->sources.size() == 1);
    CHECK(chance->sources[0].value == "+150%");
    // The increments add, the additional one multiplies them: (10 + 6) x 1.5 = 24%.
    const SheetStat* increment = sheetRow(ms, "Multistrike Increment");
    REQUIRE(increment);
    CHECK(increment->value == "24%");
    CHECK(increment->sources.size() == 3);
    CHECK(increment->sources.back().value == "+50% additional");
    REQUIRE(sheetRow(ms, "Initial Multistrike Count"));
    CHECK(sheetRow(ms, "Initial Multistrike Count")->value == "1");
    // The built-in +20% and the line's +10%.
    REQUIRE(sheetRow(ms, "Multistrike Attack Speed Bonus"));
    CHECK(sheetRow(ms, "Multistrike Attack Speed Bonus")->value == "30%");
    REQUIRE(sheetRow(ms, "Multistrike Attack Speed Additional Bonus"));
    CHECK(sheetRow(ms, "Multistrike Attack Speed Additional Bonus")->value == "10%");
    REQUIRE(sheetRow(ms, "Triple Damage Chance"));
    CHECK(sheetRow(ms, "Triple Damage Chance")->value == "25%");
    // In the game's order: Multistrike after the speed rows, Triple after Double Damage's place.
    auto at = [&](const char* name) { return std::ranges::find_if(ms.sheet, [&](const SheetStat& s) { return s.name == name; }); };
    CHECK(at("Attacks per second") < at("Multistrike Chance"));
    CHECK(at("Multistrike Chance") < at("Attack Critical Strike Chance"));
    // Only the built-in +20%: no row for the extra attacks' speed.
    CHECK_FALSE(sheetRow(withLines({"+100% Multistrike Chance"}), "Multistrike Attack Speed Bonus"));
    // No Multistrike while moving: no rows.
    {
        nlohmann::json build = attackBuild(false, false);
        build["items"].push_back({{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", {"+100% Multistrike Chance"}}});
        build["config"]["flags_off"] = nlohmann::json::array({"standing still while attacking"});
        CHECK_FALSE(sheetRow(calculateMainSkillDps(loadBuild(attackData(), build)), "Multistrike Chance"));
    }

    // Cat Dive: 0.36% a Movement Speed point at +100% Movement Speed is a 36% chance; it reads Movement Speed.
    const SkillDpsResult dive = withLines({"+200% Multistrike Chance", "+100% Movement Speed",
                                           "During Multistrike, there is a 0.36% chance for this attack to deal damage equal to "
                                           "the Max Multistrike Count for every +1% Movement Speed you have"});
    REQUIRE(sheetRow(dive, "Max Multistrike Count Chance"));
    CHECK(sheetRow(dive, "Max Multistrike Count Chance")->value == "36%");
    REQUIRE(sheetRow(dive, "Movement Speed Bonus"));
    CHECK(sheetRow(dive, "Movement Speed Bonus")->group == "Other");
    CHECK(sheetRow(dive, "Movement Speed Bonus")->value == "100%");

    // Interest reads Movement Speed; the line alone does nothing, so no row.
    CHECK_FALSE(sheetRow(withLines({"+100% Movement Speed"}), "Movement Speed Bonus"));
    const SkillDpsResult interest = withLines({"36% of the increase/decrease on Movement Speed is also applied to additional "
                                               "Attack Damage, up to +54% additional Attack Damage",
                                               "+50% Movement Speed", "+20% additional Movement Speed"});
    REQUIRE(sheetRow(interest, "Movement Speed Bonus"));
    CHECK(sheetRow(interest, "Movement Speed Bonus")->value == "50%");
    REQUIRE(sheetRow(interest, "Movement Speed Additional Bonus"));
    CHECK(sheetRow(interest, "Movement Speed Additional Bonus")->value == "20%");

    // Rampage reads Skill Area for a Slash-Strike skill.
    const char* rampage = "29% of the bonuses and additional bonuses to Skill Area is also applied to the skill's additional Steep Strike Damage";
    CHECK_FALSE(sheetRow(skillWith("Test Slash", {"+15% Skill Area"}), "Skill Area Bonus"));
    const SkillDpsResult area = skillWith("Test Slash", {rampage, "+15% Skill Area"});
    REQUIRE(sheetRow(area, "Skill Area Bonus"));
    CHECK(sheetRow(area, "Skill Area Bonus")->group == "Other");
    CHECK(sheetRow(area, "Skill Area Bonus")->value == "15%");
}

TEST_CASE("Sheet: Critical Strike Chance past 100% shows the uncapped chance in brackets, as the game's sheet") {
    const SkillDpsResult high = withLines({"+2000% Critical Strike Rating"});
    const SheetStat* capped = sheetRow(high, "Attack Critical Strike Chance");
    REQUIRE(capped);
    INFO(capped->value);
    CHECK(capped->value.starts_with("100"));
    CHECK(capped->value.find(" (") != std::string::npos);
    const SkillDpsResult low = withLines({});
    const SheetStat* plain = sheetRow(low, "Attack Critical Strike Chance");
    REQUIRE(plain);
    CHECK(plain->value.find('(') == std::string::npos);
    // A spell's row too.
    const SkillDpsResult bolt = skillWith("Test Bolt", {"+5000% Critical Strike Rating"});
    const SheetStat* spell = sheetRow(bolt, "Spell Critical Strike Chance");
    REQUIRE(spell);
    INFO(spell->value);
    CHECK(spell->value.find(" (") != std::string::npos);
}

TEST_CASE("Combo: Unstoppable Force puts a Finisher in Multistrike at the Max Multistrike Count (owner, 2026-12-04)") {
    const char* force = "When a Combo Finisher is in Multistrike, it is guaranteed to deal damage equal to the Max Multistrike Count";
    const char* increment = "Multistrikes deal 10% increasing damage";
    // At 200% every chain is Starter 1, Starter 2, Finisher: the Finisher is already the chain's last.
    CHECK(skillWith("Test Combo", {"+200% Multistrike Chance", increment, force}).dps ==
          Approx(skillWith("Test Combo", {"+200% Multistrike Chance", increment}).dps));
    // At 300% (chains of 4) a Finisher in the middle of a chain moves up to count 3.
    CHECK(skillWith("Test Combo", {"+300% Multistrike Chance", increment, force}).dps >
          skillWith("Test Combo", {"+300% Multistrike Chance", increment}).dps);
}

TEST_CASE("Triggered casts of the main skill reach attacks too (owner, 2026-12-04)") {
    // A trigger every 1 s and Miraculous Gain's 10 casts (a quarter of 1 Gain a second: +2.5) add to an attack's own rate.
    const SkillDpsResult plain = withLines({});
    const SkillDpsResult every = withLines({"Triggers the Main Active Skill 0.5 s after using an Attack Horizontal Projectile Skill. Interval: 1 s"});
    CHECK(every.castsPerSecond == Approx(plain.castsPerSecond + 1.0));
    CHECK(every.hitDps == Approx(plain.hitDps * (plain.castsPerSecond + 1.0) / plain.castsPerSecond).epsilon(0.001));
    const SkillDpsResult gain = skillWith("Test Strike", {"Triggers Miraculous Gain when casting an Elixir Skill"},
                                          {{"elixir skills cast recently", 4}, {"miraculous gain blessings up", 0},
                                           {"miraculous gain god of war up", 0}});
    const SkillDpsResult none = skillWith("Test Strike", {"Triggers Miraculous Gain when casting an Elixir Skill"},
                                          {{"elixir skills cast recently", 4}, {"miraculous gain blessings up", 0},
                                           {"miraculous gain god of war up", 0}, {"miraculous gain casts", 0}});
    CHECK(gain.castsPerSecond == Approx(none.castsPerSecond + 2.5));
}

TEST_CASE("Groundshaker: the fissure's 1135% only on casts that consume a Demolisher Charge (owner, 2026-12-04)") {
    // Its card: a Demolisher Charge every 3 s; consuming one expands the fissure, which deals 1135% again at its max.
    auto partDps = [](const SkillDpsResult& r, const std::string& part) {
        for (const std::string& l : r.breakdown.sections.at("DPS"))
            if (l.starts_with(part + ":")) return std::stod(l.substr(l.rfind(", ") + 2));
        return -1.0;
    };
    for (const char* speed : {"+0% Attack Speed", "+300% Attack Speed"}) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Groundshaker";
        b["skills"]["active"][0]["name"] = "Groundshaker";
        b["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {speed}}});
        const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), b));
        REQUIRE(r.demolisherEvery == Approx(3.0));
        // A charge waits for the next cast: one cast in every ceil(3 s x casts a second).
        const double share = 1.0 / std::max(1.0, std::ceil(r.demolisherEvery * r.castsPerSecond - 1e-9));
        CHECK(partDps(r, "fissure secondary damage") ==
              Approx(partDps(r, "fission") * 1135.0 / 227.0 * share).epsilon(0.03));
    }
}

TEST_CASE("Movement Speed as additional Attack Speed: the Sheet row names its support (Wrathful Vault)") {
    nlohmann::json b = attackBuild(false, false);
    b["skills"]["main"] = "Groundshaker";
    b["skills"]["active"][0] = {{"name", "Groundshaker"}, {"supports", {{{"name", "Groundshaker: Wrathful Vault (Noble)"}}}}};
    b["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+40% Movement Speed"}}});
    const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), b));
    const SheetStat* row = sheetRow(r, "Attack Speed Additional Bonus");
    REQUIRE(row);
    CHECK(std::ranges::any_of(row->sources, [](const SheetSource& s) {
        return s.source == "Movement Speed (Groundshaker: Wrathful Vault (Noble))";
    }));
}

TEST_CASE("Bladerunner: Movement Speed's share is increased Attack Speed for Mobility Skills only") {
    const char* share = "70% of the bonuses for Movement Speed is also applied to the Attack and Cast Speed of Mobility Skills";
    auto run = [](const std::string& main, std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = main;
        build["skills"]["active"][0]["name"] = main;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(attackData(), build)).castsPerSecond;
    };
    // A Mobility Skill: 70% of +50% Movement Speed is +35% Attack Speed; a second line (Inverse Image's copy) adds.
    CHECK(run("Test Leap", {"+100% Attack Speed", "+50% Movement Speed", share}) ==
          Approx(run("Test Leap", {"+135% Attack Speed", "+50% Movement Speed"})));
    CHECK(run("Test Leap", {"+100% Attack Speed", "+50% Movement Speed", share, share}) ==
          Approx(run("Test Leap", {"+170% Attack Speed", "+50% Movement Speed"})));
    // Any other skill takes nothing.
    CHECK(run("Test Strike", {"+100% Attack Speed", "+50% Movement Speed", share}) ==
          Approx(run("Test Strike", {"+100% Attack Speed", "+50% Movement Speed"})));

    // Groundshaker takes it only with Wrathful Vault, which gives it the Mobility tag.
    auto groundshaker = [&](bool vault) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = "Groundshaker";
        b["skills"]["active"][0] = {{"name", "Groundshaker"}, {"supports", nlohmann::json::array()}};
        if (vault) b["skills"]["active"][0]["supports"].push_back({{"name", "Groundshaker: Wrathful Vault (Noble)"}});
        b["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {"+50% Movement Speed", share}}});
        const SkillDpsResult r = calculateMainSkillDps(loadBuild(gameData(), b));
        const SheetStat* row = sheetRow(r, "Attack Speed Bonus");
        return row && std::ranges::any_of(row->sources, [](const SheetSource& s) {
            return s.source == "Movement Speed (Mobility Skills)" && s.value == "+35%";
        });
    };
    CHECK(groundshaker(true));
    CHECK_FALSE(groundshaker(false));
}
