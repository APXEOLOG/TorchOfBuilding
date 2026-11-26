// Build tests: the owner's answer sets and line audits that span several areas.
#include "build_fixtures.h"

using namespace tob;
using namespace buildtest;
using Catch::Approx;

TEST_CASE("Lines the inert keywords used to drop (audit 2026-11-02): enemy debuffs, crowd control, Minion-triggered curses") {
    const SkillDpsResult plain = skillWith("Test Bolt", {});
    // "by enemies within 10 m" / "by nearby enemies": the dummy in Proximity; typed ones need that type.
    CHECK(skillWith("Test Bolt", {"+14% additional Cold Damage taken by enemies within 10 m"}).hitDps == Approx(plain.hitDps * 1.14));
    CHECK(skillWith("Test Bolt", {"+14% additional Fire Damage taken by enemies within 10 m"}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {"+25% additional Attack Horizontal Projectile Damage taken by nearby enemies"}).hitDps ==
          Approx(plain.hitDps));
    // Impending at its 5 stacks.
    CHECK(skillWith("Test Bolt", {"Every 0.25 s, +6% additional damage taken for enemies within 10 m. Stacks up to 5 times"}).hitDps ==
          Approx(plain.hitDps * 1.3));
    // Six Crowd Control Effects at once (Frostbite +10% at rating 10, Paralysis +15%), each type +0.4%.
    const char* six = "Inflicts Paralysis, Blind, Weaken, Slow, Taunt, and Frostbite on hit";
    const char* perType = "For every type of crowd control effect the enemy has, you and your Minions deal 0.4% additional "
                          "damage to them";
    const SkillDpsResult cc = skillWith("Test Bolt", {six});
    CHECK(cc.hitDps == Approx(plain.hitDps * 1.15 * 1.1));
    CHECK(skillWith("Test Bolt", {six, perType}).hitDps == Approx(cc.hitDps * 1.024));
    // Vorax grafts: Intimidated (+12%), Paralysis and Weaken.
    CHECK(skillWith("Test Bolt", {"Adds Intimidated when you or Minions deal damage"}).hitDps == Approx(plain.hitDps * 1.12));
    CHECK(skillWith("Test Bolt", {"Inflicts Paralysis and Weaken when you or Minions deal damage"}).hitDps ==
          Approx(plain.hitDps * 1.15));
    CHECK(skillWith("Test Bolt", {"+30% chance to inflict Paralysis, Weaken, Slow, and Blind when you or Minions deal damage"}).hitDps ==
          Approx(plain.hitDps * 1.15));
    // Lucky and added damage "to your and your Minions'".
    CHECK(parseModLine("Your and Minions' damage gains Lucky").mods.at(0).stat == "LuckyDamage");
    CHECK(skillWith("Test Bolt", {"Adds 6 - 9 Cold Damage to your and your Minions' Attacks and Spells"}).hitDps > plain.hitDps);
    // A curse triggered by Minions' damage: only with a Summon skill in the build (the test data's Timid: +39%).
    const char* timid = "Triggers Lv. 20 Timid Curse when Minions deal damage to enemies. Cooldown: 0.2 s";
    CHECK(skillWith("Test Bolt", {timid}).hitDps == Approx(plain.hitDps));
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"][0]["name"] = "Test Bolt";
    build["skills"]["active"].push_back({{"name", "Test Magus"}});
    build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", {timid}}});
    const SkillDpsResult withMagus = calculateMainSkillDps(loadBuild(attackData(), build));
    build["items"].back()["lines"] = nlohmann::json::array();
    CHECK(withMagus.hitDps == Approx(calculateMainSkillDps(loadBuild(attackData(), build)).hitDps * 1.39));
}

TEST_CASE("Second round of dropped lines (owner, 2026-11-02): Life/Mana states, Low Life enemies, resistances, stacks") {
    auto with = [](std::initializer_list<const char*> lines, const nlohmann::json& vars, std::initializer_list<const char*> on,
                   std::initializer_list<const char*> off, const std::string& skill = "Test Bolt") {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = skill;
        build["skills"]["active"][0]["name"] = skill;
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        if (!vars.empty()) build["config"]["vars"] = vars;
        for (const char* f : on) build["config"]["flags"].push_back(f);
        for (const char* f : off) build["config"]["flags_off"].push_back(f);
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    const SkillDpsResult plain = skillWith("Test Bolt", {});
    const char* fullLife = "+35% additional damage when at Full Life";
    const char* lowLife = "+20% additional damage at Low Life";
    const char* notFullMana = "+40% additional Spell Damage when not at Full Mana";
    const char* lowMana = "+20% Spell Damage at Low Mana";
    const char* quickWits = "[Quick Wits] +25% additional Spell Damage when the Energy Shield is not low";
    // Nothing sealed or lost: Full Life and Full Mana, not Low; Energy Shield not low.
    CHECK(skillWith("Test Bolt", {fullLife}).hitDps == Approx(plain.hitDps * 1.35));
    CHECK(skillWith("Test Bolt", {lowLife}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {notFullMana}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {lowMana}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {quickWits}).hitDps == Approx(plain.hitDps * 1.25));
    // Full is at least 95% left (owner, 2026-11-02).
    CHECK(with({fullLife}, {{"life lost", 5.0}}, {}, {}).hitDps == Approx(plain.hitDps * 1.35));
    CHECK(with({fullLife}, {{"life lost", 6.0}}, {}, {}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {"+20% additional damage at Full Energy Shield"}).hitDps == Approx(plain.hitDps * 1.2));
    // 40% lost (or sealed): neither Full nor Low; over 65% lost leaves under 35%: Low Life (tlidb).
    CHECK(with({fullLife, lowLife}, {{"life lost", 40.0}}, {}, {}).hitDps == Approx(plain.hitDps));
    CHECK(with({fullLife, lowLife}, {{"life lost", 65.0}}, {}, {}).hitDps == Approx(plain.hitDps));
    CHECK(with({fullLife, lowLife}, {{"life lost", 70.0}}, {}, {}).hitDps == Approx(plain.hitDps * 1.2));
    // "Non-Full Life state will be considered as Low Life".
    CHECK(with({lowLife, "Non-Full Life state will be considered as Low Life"}, {{"life lost", 40.0}}, {}, {}).hitDps ==
          Approx(plain.hitDps * 1.2));
    // The Config switches override what the seals give.
    CHECK(with({fullLife}, {}, {}, {"full life"}).hitDps == Approx(plain.hitDps));
    CHECK(with({notFullMana, lowMana}, {}, {"low mana"}, {"full mana"}).hitDps == Approx(plain.hitDps * 1.4 * 1.2));
    CHECK(with({quickWits}, {}, {"low energy shield"}, {}).hitDps == Approx(plain.hitDps));

    // "Loses Fervor at Low Life": Fervor goes at Low Life, but a fixed rating stays (owner, 2026-11-02).
    const char* fervor = "Have Fervor";
    const char* loses = "Loses Fervor at Low Life";
    const double withFervor = with({fervor}, {{"life lost", 70.0}}, {}, {}).dps;
    REQUIRE(withFervor > plain.dps);
    CHECK(with({fervor, loses}, {{"life lost", 70.0}}, {}, {}).dps == Approx(plain.dps));
    CHECK(with({fervor, loses}, {{"life lost", 40.0}}, {}, {}).dps == Approx(withFervor));
    CHECK(with({fervor, loses, "Has 130 point(s) of fixed Fervor Rating"}, {{"life lost", 70.0}}, {}, {}).dps ==
          Approx(with({fervor, "Has 130 point(s) of fixed Fervor Rating"}, {{"life lost", 70.0}}, {}, {}).dps));

    // Minions inflict damaging ailments with a minion chance and base ailment damage, whatever their damage type (owner,
    // 2026-11-02): Warlock's "+6% chance for Minions to inflict Damaging Ailments" and the slate's base damage put Ignite,
    // Wilt and Trauma on the dummy, 3 more types for Dirty Tricks. Without base damage, or without minions, none.
    {
        auto summoned = [](std::initializer_list<const char*> lines, bool magus) {
            nlohmann::json build = attackBuild(false, false);
            build["skills"]["main"] = "Test Bolt";
            build["skills"]["active"][0]["name"] = "Test Bolt";
            if (magus) build["skills"]["active"].push_back({{"name", "Test Magus"}});
            nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
            for (const char* l : lines) ring["lines"].push_back(l);
            build["items"].push_back(ring);
            return calculateMainSkillDps(loadBuild(attackData(), build));
        };
        const char* dirty = "Upon inflicting damage, +12% additional Hit Damage (multiplies) for every type of Ailment the enemy has";
        const char* chance = "+18% chance for Minions to inflict Damaging Ailments";
        const char* base = "Adds 10 - 10 Base Ailment Damage to Minions(Max Active Divinity: 1)";
        const double none = summoned({dirty, chance}, true).hitDps;
        CHECK(summoned({dirty, chance, base}, true).hitDps == Approx(none * std::pow(1.12, 3)));
        CHECK(summoned({dirty, chance, base}, false).hitDps == Approx(summoned({dirty, chance}, false).hitDps));
        CHECK(parseModLine("+20% Ignite chance for Minions").mods.at(0).stat == "MinionAilmentChance");
    }

    // The enemy at Low Life: off, unless a trait deems it so or the Config says it is.
    const char* againstLow = "+12% additional damage against Low Life enemies";
    CHECK(skillWith("Test Bolt", {againstLow}).hitDps == Approx(plain.hitDps));
    // Thea's Incarnation deems it so 4.5 s of every 10 s (owner, 2026-11-10): 45% of the time.
    CHECK(skillWith("Test Bolt", {againstLow, "Upon inflicting damage, deem this enemy to be at Low Life for 4.5 s. This "
                                              "effect's Cooldown for the same enemy: 10 s"}).hitDps == Approx(plain.hitDps * (1.0 + 0.12 * 0.45)));
    CHECK(with({againstLow}, {}, {"enemy at low life"}, {}).hitDps == Approx(plain.hitDps * 1.12));

    // "For every 1% Lightning Resistance, ...": the uncapped total.
    const SkillDpsResult resisted = skillWith("Test Bolt", {"+100% Lightning Resistance"});
    REQUIRE(resisted.defences.lightning.total > 60.0);
    CHECK(skillWith("Test Bolt", {"+100% Lightning Resistance", "For every 1% Lightning Resistance, +1% Attack and Cast Speed, "
                                                                "up to +275%"}).dps ==
          Approx(resisted.dps * (1.0 + resisted.defences.lightning.total / 100.0)));

    // "Adds Elemental Damage equal to 1% of Max Energy Shield": the full amount as each of Fire, Cold and Lightning.
    const SkillDpsResult shield = skillWith("Test Bolt", {"+1000 Max Energy Shield"});
    REQUIRE(shield.defences.maxEnergyShield > 0.0);
    const std::string n = std::format("{:g}", shield.defences.maxEnergyShield / 100.0);
    const std::string fire = "Adds " + n + " - " + n + " Fire Damage to Attacks and Spells";
    const std::string cold = "Adds " + n + " - " + n + " Cold Damage to Attacks and Spells";
    const std::string lightning = "Adds " + n + " - " + n + " Lightning Damage to Attacks and Spells";
    CHECK(skillWith("Test Bolt", {"+1000 Max Energy Shield", "Adds Elemental Damage equal to 1% of Max Energy Shield to Attacks "
                                                             "and Spells"}).hitDps ==
          Approx(skillWith("Test Bolt", {"+1000 Max Energy Shield", fire.c_str(), cold.c_str(), lightning.c_str()}).hitDps));

    // Juggernaut's 10 stacks add up: -100% Armor, 20% Elemental and Erosion Resistance.
    const ParseResult jug = parseModLine("[Juggernaut] -10% additional Armor and -2% Elemental and Erosion Resistance for enemies "
                                         "on Critical Strike for 8 s. Stacks up to 10 times");
    REQUIRE(jug.ok);
    REQUIRE(jug.mods.size() == 2);
    CHECK(jug.mods[0].stat == "EnemyArmor");
    CHECK(jug.mods[0].value == Approx(-100.0));
    CHECK(jug.mods[1].stat == "Penetration");
    CHECK(jug.mods[1].value == Approx(20.0));

    // Discord of the Second Will: every Crowd Control effect it picks from (Frostbite +10%, Paralysis +15%).
    CHECK(skillWith("Test Bolt", {"[Discord of the Second Will] When dealing damage, inflicts a random crowd control effect "
                                  "(except Freeze and Knockback), prioritizing effects that have not yet been inflicted. "
                                  "Interval: 1s"}).hitDps == Approx(plain.hitDps * 1.15 * 1.1));
    // Tendonslicer's debuff: an additional multiplier.
    CHECK(skillWith("Test Bolt", {"When the supported skill deals damage, there is a 50% chance to inflict a debuff: +10% damage "
                                  "taken by the enemy from the supported skill for 4 s"}).hitDps == Approx(plain.hitDps * 1.1));

    // Wilt's per-stack debuff: the engine's Wilt stacks (whole ones), multiplying; Config "wilt stacks" sets them.
    const char* wiltBase = "Adds 10 - 30 Base Wilt Damage";
    const char* wiltChance = "+100% Wilt chance";
    const char* perWilt = "Upon inflicting damage, +2% additional damage taken (multiplies) for enemies for each stack of Wilt "
                          "they have. Stacks up to 30 time(s)";
    const SkillDpsResult wilted = skillWith("Test Strike", {wiltBase, wiltChance});
    double wiltStacks = 0.0;
    for (const AilmentDps& a : wilted.ailments)
        if (a.name == "wilt") wiltStacks = a.stacks;
    REQUIRE(wiltStacks >= 1.0);
    CHECK(skillWith("Test Strike", {wiltBase, wiltChance, perWilt}).hitDps ==
          Approx(wilted.hitDps * std::pow(1.02, std::floor(wiltStacks))));
    CHECK(skillWith("Test Strike", {wiltBase, wiltChance, perWilt}, {{"wilt stacks", 10.0}}).hitDps ==
          Approx(wilted.hitDps * std::pow(1.02, 10.0)));
    // Trauma's: Hit Physical Damage taken per stack.
    CHECK(skillWith("Test Strike", {"+12% additional Hit Physical Damage taken for every stack of Trauma the enemy has, up to +60%"},
                    {{"trauma stacks", 1.0}}).hitDps == Approx(skillWith("Test Strike", {}).hitDps * 1.12));
    // Deterioration's: Deterioration Damage per stack on the enemy, up to 8.
    const SkillDpsResult rot = skillWith("Test Rot", {"+50% Deterioration Chance"}, {{"deterioration stacks", 5.0}});
    REQUIRE(rot.deteriorationDps > 0.0);
    CHECK(skillWith("Test Rot", {"+50% Deterioration Chance", "+10% additional Deterioration Damage taken per stack of "
                                 "Deterioration the enemy has. Stacks up to 8 time(s)"},
                    {{"deterioration stacks", 5.0}}).deteriorationDps == Approx(rot.deteriorationDps * 1.5));
}

TEST_CASE("Gear-triggered curses, Grudge's Paralysis, Mystic Spread and the Sage build's other lines") {
    const double bolt = skillWith("Test Bolt", {}).hitDps;
    // Depicted Ward Ring: the curse is on the dummy, scaled by Curse Effect.
    const char* timid = "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 0.2 s";
    CHECK(skillWith("Test Bolt", {timid}).hitDps == Approx(bolt * 1.39));
    CHECK(skillWith("Test Bolt", {timid, "+100% Curse Effect"}).hitDps == Approx(bolt * 1.78));
    // It stays at its stated level: no level mods raise it (owner, 2026-10-29).
    CHECK(skillWith("Test Bolt", {timid, "+10 Spell Skill Level", "+2 to All Skills' Levels"}).hitDps /
              skillWith("Test Bolt", {"+10 Spell Skill Level", "+2 to All Skills' Levels"}).hitDps ==
          Approx(1.39));
    // Grudge: Paralysis only on a Cursed target.
    const char* grudge = "When the supported skill deals damage to a Cursed target, there is a +40% chance to Paralyze it";
    CHECK(skillWith("Test Bolt", {grudge}).hitDps == Approx(bolt));
    CHECK(skillWith("Test Bolt", {timid, grudge}).hitDps == Approx(bolt * 1.39 * 1.15));
    // Mystic Spread: +14% additional Spell Damage per stack, multiplying (owner, 2026-10-31: its tooltip says so), 1 + the
    // follower's Max Spell Burst held (owner: +3 keeps the 4-stack max; the app writes it as "follower max spell burst"),
    // the Config sets them.
    const char* mystic = "Grants 1 stack of Mystic Spread to allies when casting this skill. There is a 50% chance for allies "
                         "within this skill's area to gain 1 additional stack of Mystic Spread for each stack of Spell Burst "
                         "this unit consume";
    CHECK(skillWith("Test Bolt", {mystic}).hitDps == Approx(bolt * 1.14));
    CHECK(skillWith("Test Bolt", {mystic}, {{"follower max spell burst", 1.0}}).hitDps == Approx(bolt * 1.14 * 1.14));
    CHECK(skillWith("Test Bolt", {mystic}, {{"follower max spell burst", 3.0}}).hitDps == Approx(bolt * std::pow(1.14, 4)));
    CHECK(skillWith("Test Bolt", {mystic}, {{"follower max spell burst", 5.0}}).hitDps == Approx(bolt * std::pow(1.14, 4)));
    CHECK(skillWith("Test Bolt", {mystic}, {{"mystic spread stacks", 2.0}}).hitDps == Approx(bolt * 1.14 * 1.14));
    CHECK(skillWith("Test Strike", {mystic}).hitDps == Approx(skillWith("Test Strike", {}).hitDps));
    // The follower's Spell Aggression reaches you.
    CHECK(parseModLine("The Follower and allies have Spell Aggression", "test").mods.at(0).stat == "GainSpellAggression");
    auto stats = [](const char* line) {
        std::string out;
        for (const Mod& m : parseModLine(line, "test").mods) out += m.stat + " ";
        return out;
    };
    CHECK(stats("+30% Infiltration Effect taken by enemies for 4 s when the supported skill deals damage") ==
          "FireInfiltrationEffect ColdInfiltrationEffect LightningInfiltrationEffect ");
    CHECK(stats("+25 Affliction Per Second if the supported skill has dealt damage recently") == "AfflictionPerSecond ");
    // A minion line: only for Affliction the minions inflict, nothing for yours (owner, 2026-10-29).
    CHECK(parseModLine("+8 Affliction inflicted per second by Minions", "test").inert);
    CHECK(stats("When the supported skill deals Damage Over Time, it inflicts 8 Affliction on the enemy. Effect Cooldown: 1 s") ==
          "AfflictionPerSecond ");
    CHECK(stats("Affliction grants an additional 45.5% effect to the supported skill") == "AfflictionEffect ");
    // Cataclysm's even levels have a "+": "+36%" at Lv. 20, "+46%" at Lv. 40.
    CHECK(stats("Affliction grants an additional +46% effect to the supported skill") == "AfflictionEffect ");
    CHECK(parseModLine("Affliction grants an additional +36% effect to the supported skill", "test").mods.at(0).value == 36.0);
    CHECK(stats("+4% additional Ailment Damage dealt by Area Skills when there are at least 5 enemies within 10 m") ==
          "AilmentDamage ");
    CHECK(stats("Gains Blur per 5 stacks of Wilt inflicted") == "BlurSource ");
    for (const char* line : {"Always attempts to trigger the supported skill. Interval: 0.2s",
                             "+10% chance to be Ignited when you are hit by a Cursed enemy",
                             "41.75% Blinding Duration caused by the supported skill",
                             "+40% Ignite Chance against enemies that haven't been Ignited"}) {
        const ParseResult r = parseModLine(line, "test");
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Unlucky damage, Fire Infiltration, Cannot inflict, and conditions on ailments, weapons and triggers") {
    // Unlucky keeps the lower roll: 0-300 averages 100; with Lucky too they cancel (ASSUMED, as for crits).
    const double spark = skillWith("Test Spark", {}).averageHit;
    CHECK(skillWith("Test Spark", {"Unlucky Damage"}).averageHit == Approx(spark * 100.0 / 150.0));
    CHECK(skillWith("Test Spark", {"Unlucky Damage", "Lucky Damage"}).averageHit == Approx(spark));
    // Fire Infiltration (in-game tooltip): +13% additional Fire Damage taken, scaled by its effect.
    const char* toFire = "Converts 100% of Physical Damage to Fire Damage";
    const double fire = skillWith("Test Strike", {toFire}).hitDps;
    CHECK(skillWith("Test Strike", {toFire, "Inflicts Fire Infiltration on hit"}).hitDps == Approx(fire * 1.13));
    CHECK(skillWith("Test Strike", {toFire, "Inflicts Fire Infiltration on hit", "+100% Fire Infiltration Effect"}).hitDps ==
          Approx(fire * 1.26));
    CHECK(skillWith("Test Strike", {"Inflicts Fire Infiltration on hit"}).hitDps == Approx(skillWith("Test Strike", {}).hitDps));
    // Lightning Infiltration (in-game tooltip): the same +13% for Lightning Damage.
    const double sparkHit = skillWith("Test Spark", {}).hitDps;
    CHECK(skillWith("Test Spark", {"Inflicts Lightning Infiltration on hit"}).hitDps == Approx(sparkHit * 1.13));
    CHECK(skillWith("Test Spark", {"Inflicts Lightning Infiltration on hit", "+100% Lightning Infiltration Effect"}).hitDps ==
          Approx(sparkHit * 1.26));
    // "to enemies with Elemental Ailments": only while the target has one (Frostbite here); "Cannot inflict
    // Frostbite" takes it away.
    const char* frostbite = "Inflicts Frostbite when dealing Hit Cold Damage";
    const char* elemental = "+20% additional Elemental Damage to enemies with Elemental Ailments";
    const SkillDpsResult bitten = skillWith("Test Bolt", {frostbite});
    CHECK(skillWith("Test Bolt", {frostbite, elemental}).hitDps == Approx(bitten.hitDps * 1.2));
    CHECK(skillWith("Test Bolt", {elemental}).hitDps == Approx(skillWith("Test Bolt", {}).hitDps));
    CHECK(skillWith("Test Bolt", {frostbite, "Cannot inflict Frostbite"}).hitDps == Approx(skillWith("Test Bolt", {}).hitDps));
    // "when unarmed" needs no weapon; "when no enemies are nearby" is off against the dummy; a manually used skill is
    // one not triggered.
    const double strike = skillWith("Test Strike", {}).hitDps;
    CHECK(skillWith("Test Strike", {"+25% additional damage when unarmed"}).hitDps == Approx(strike));
    CHECK(skillWith("Test Strike", {"+30% additional Attack Damage when no enemies are nearby"}).hitDps == Approx(strike));
    CHECK(skillWith("Test Strike", {"+30% additional damage for manually used supported skill"}).hitDps == Approx(strike * 1.3));
}

TEST_CASE("Owner's answers, 2026-11-01: triggered main skill, skill slots, Projectile Speed as Projectile Damage") {
    auto table = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    GameData data = attackData();
    data.skills["Test Medium"] = {{"name", "Test Medium"}, {"tags", {"Support"}},
                                  {"description", {{"Triggers the supported skill when you attack."}}}, {"levels", table({})}};
    nlohmann::json build = attackBuild(false, false);
    CHECK_FALSE(loadBuild(data, build).config.flag("skill triggered"));
    CHECK(loadBuild(data, build).config.flag("attack skill in first slot"));
    build["skills"]["active"][0]["supports"] = {{{"name", "Test Medium"}}};
    CHECK(loadBuild(data, build).config.flag("skill triggered"));

    // Blind Vision: the share of increased Projectile Speed is increased damage for Projectile skills.
    CHECK(skillWith("Test Shot", {"+100% Projectile Speed", "50% of the Projectile Speed bonus is also applied to Projectile Damage"}).dps ==
          Approx(skillWith("Test Shot", {"+100% Projectile Speed", "+50% Projectile Damage"}).dps));
    CHECK(skillWith("Test Strike", {"+100% Projectile Speed", "50% of the Projectile Speed bonus is also applied to Projectile Damage"}).dps ==
          Approx(skillWith("Test Strike", {}).dps));
}

TEST_CASE("Owner's answers, 2026-11-01: one aura's effect, Max Damage to DoT, Blur gain and fixed Blur, Warcry stacks") {
    // Aura Effect for one aura (and its Precise version): only that aura's lines grow.
    const ParseResult named = parseModLine("+150% Erosion Amplification Aura Effect");
    REQUIRE(named.ok);
    CHECK(named.mods.at(0).stat == "AuraEffectFor:erosion amplification");
    CHECK(parseModLine("+120% Precise Projectiles Aura effect").mods.at(0).stat == "AuraEffectFor:precise projectiles");
    CHECK(parseModLine("-20% additional Fearless Sealed Mana Compensation").mods.at(0).stat == "SealedManaCompensationFor:fearless");
    ModDB db;
    Config cfg;
    Mod line = Mod{};
    line.stat = "Damage";
    line.type = ModType::Additional;
    line.value = 10.0;
    line.effectStat = "AuraEffect";
    line.effectScope = "Precise: Erosion Amplification";
    db.add(line);
    db.add(named.mods[0]);
    const EvalContext ctx{0, 0, &cfg, "", nullptr};
    CHECK(db.more({"Damage"}, ctx) == Approx(1.25));   // 10% x 2.5
    line.effectScope = "Spell Amplification";
    ModDB other;
    other.add(line);
    other.add(named.mods[0]);
    CHECK(other.more({"Damage"}, ctx) == Approx(1.10));

    // Blur: 20 Rating a second outlasts the 10 a second it loses, so it sits at 100; a fixed rating holds past it.
    CHECK(skillWith("Test Strike", {"Has Blur"}).blurRating == Approx(50.0));
    CHECK(skillWith("Test Strike", {"Has Blur", "Gain 20 Blur Rating per second"}).blurRating == Approx(100.0));
    CHECK(skillWith("Test Strike", {"Has Blur", "Has 150 point(s) of fixed Blur Rating"}).blurRating == Approx(150.0));

    // No effect on the dummy.
    for (const char* inert : {"+3 Max Warcry Skill Charges", "100% chance to spread Ignite to Nearby enemies upon inflicting Ignite",
                              "#！S10赛季玩法-宠物大点"})
        CHECK(parseModLine(inert).inert);
    // Every shot consumes ammo, except while Blank Firing (owner, 2026-11-08).
    const ParseResult ammoLine = parseModLine("+82% additional damage when consuming ammo");
    REQUIRE(ammoLine.mods.at(0).conditions.size() == 1);
    CHECK(ammoLine.mods.at(0).conditions[0].flag == "blank firing");
    CHECK(ammoLine.mods.at(0).conditions[0].negate);
    CHECK(parseModLine("+60% Projectile Damage against enemies in proximity").mods.at(0).type == ModType::Increased);
    const ParseResult distant = parseModLine("Projectile Damage increases with the distance traveled, dealing up to +48% damage to Distant enemies");
    REQUIRE(distant.ok);
    CHECK(distant.mods.at(0).conditions.at(0).flag == "distant");
    CHECK(parseModLine("90% of the bonuses and additional bonuses for Max Damage is also applied to Damage Over Time").mods.at(0).stat ==
          "MaxDamageToDot");
    CHECK(parseModLine("15% of the bonus to Erosion Damage also applied to Deterioration Damage, up to +30%").mods.at(0).stat ==
          "ErosionToDeterioration");
}

TEST_CASE("tlidb lookups, 2026-11-01: Torment sources and effect, Meditate, Crowd Control count, Bond and Growth inert") {
    // Torment: +5% additional DoT per stack, 3 stacks; from Reaping only while the build reaps; Torment Effect scales it.
    const ParseResult reap = parseModLine("Gains a stack of Torment when Reaping");
    REQUIRE(reap.ok);
    CHECK(reap.mods.at(0).stat == "TormentOnReap");
    CHECK(parseModLine("+40% Torment Effect").mods.at(0).stat == "TormentEffect");
    const ParseResult extra = parseModLine("Torment gains an additional effect: +4% additional Reaping Recovery Speed");
    REQUIRE(extra.ok);
    CHECK(extra.mods.at(0).effectStat == "TormentEffect");
    CHECK(extra.mods[0].conditions.at(0).flag == "torment");
    // Meditate: 5 stacks of +10% Multistrike increment while standing still.
    const ParseResult meditate = parseModLine("Gains 2 stacks of Meditate per second while standing still");
    REQUIRE(meditate.ok);
    CHECK(meditate.mods.at(0).stat == "MultistrikeIncrement");
    CHECK(meditate.mods[0].value == 50.0);
    CHECK(meditate.mods[0].conditions.at(0).flag == "standing still while attacking");
    // Crowd Control: one step per type on the enemy.
    const ParseResult cc = parseModLine("+12% additional Erosion Damage to an enemy for each type of Crowd Control Effect they are under");
    REQUIRE(cc.ok);
    CHECK(cc.mods.at(0).per->var == "crowd control types");
    CHECK(cc.mods[0].damageTypes == bit(DamageType::Erosion));
    // Minion mechanics: no effect on the player's damage.
    for (const char* inert : {"+1 Max Bond Stacks", "Can obtain Bond",
                              "Upon reaching the cap of Meditate, Critical Strikes can lose no more than 10 Fervor Rating, with an interval of 3 s"})
        CHECK(parseModLine(inert).inert);
}

TEST_CASE("Owner's rulings of 2026-11-03: fixed values, restrictions, returning projectiles, moving") {
    auto run = [](const char* skill, std::initializer_list<const char*> lines, std::initializer_list<const char*> flags = {},
                  std::initializer_list<const char*> flagsOff = {}) {
        nlohmann::json b = attackBuild(false, false);
        b["skills"]["main"] = skill;
        b["skills"]["active"] = nlohmann::json::array({{{"name", skill}}});
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        b["items"].push_back(ring);
        for (const char* f : flags) b["config"]["flags"].push_back(f);
        for (const char* f : flagsOff) b["config"]["flags_off"].push_back(f);
        return loadBuild(attackData(), b);
    };
    const SkillDpsResult plain = calculateMainSkillDps(run("Test Strike", {}));

    // "Fixed at" sets the weapon's base; its bonuses still scale it (Demons' Touch, Death's Touch).
    {
        nlohmann::json b = attackBuild(false, false);
        b["items"][0]["lines"].push_back("Weapon Attack Speed is fixed at 1.35");
        b["items"][0]["lines"].push_back("The Critical Strike Rating is fixed at 600 for the Weapon");
        const BuildState fixed = loadBuild(attackData(), b);
        REQUIRE(fixed.weapons.size() == 1);
        CHECK(fixed.weapons[0].attackSpeed == Approx(1.35 * 1.2));
        CHECK(fixed.weapons[0].critRating == Approx(600 * 1.5));
    }
    // "Critical Strikes cannot deal additional damage": a crit hits for x1.
    CHECK(calculateMainSkillDps(run("Test Strike", {"Critical Strikes cannot deal additional damage"})).averageHit == Approx(240));
    // "Physical Damage can't be converted to other types of damage": the conversion is dropped.
    const char* toLightning = "Converts 100% of Physical Damage to Lightning Damage";
    const SkillDpsResult converted = calculateMainSkillDps(run("Test Strike", {toLightning}));
    CHECK(converted.hitDps != Approx(plain.hitDps));
    CHECK(calculateMainSkillDps(run("Test Strike", {toLightning, "Physical Damage can't be converted to other types of damage"}))
              .hitDps == Approx(plain.hitDps));
    // "+30% Attack Speed for 2 s upon hitting an Elite": the dummy is an Elite.
    CHECK(calculateMainSkillDps(run("Test Strike", {"+30% Attack Speed for 2 s upon hitting an Elite. Effect cannot stack"}))
              .castsPerSecond == Approx(1.8 * 1.3));
    // A Fervor Rating gain is a Fervor source: max Fervor's +200% Critical Strike Rating.
    CHECK(calculateMainSkillDps(run("Test Strike", {"Gains 3 Fervor Rating on a Critical Strike"})).critChance ==
          Approx(plain.critChance * 3));

    // Returning Projectiles that hit again: the cast's hits come twice, the returning ones scaled by their own bonus.
    const SkillDpsResult arrows = calculateMainSkillDps(run("Test Arrows", {}));
    const char* back = "Normal Projectiles will return after reaching their max range and will hit enemies on their path again";
    CHECK(calculateMainSkillDps(run("Test Arrows", {back})).hitDps == Approx(arrows.hitDps * 2));
    CHECK(calculateMainSkillDps(run("Test Arrows", {back, "+100% additional Returning Projectile Damage"})).hitDps ==
          Approx(arrows.hitDps * 3));
    CHECK(calculateMainSkillDps(run("Test Strike", {back})).hitDps == Approx(plain.hitDps));   // not a Projectile skill
    // "Projectile Quantity is fixed at 1": one projectile, whatever the Quantity bonuses (owner, 2026-11-03).
    const char* spread = "Has Shotgun Effect";
    CHECK(calculateMainSkillDps(run("Test Arrows", {spread, "+2 Projectile Quantity"})).projectiles == Approx(3));
    CHECK(calculateMainSkillDps(run("Test Arrows", {spread, "+2 Projectile Quantity", "Projectile Quantity is fixed at 1"}))
              .projectiles == Approx(1));

    // "Unable to use Empower Skills": a gear-triggered Aim gives nothing.
    const char* aim = "Triggers Lv. 20 Test Aim while standing still. Interval: 1 s";
    CHECK(calculateMainSkillDps(run("Test Arrows", {aim})).averageHit > arrows.averageHit);
    CHECK(calculateMainSkillDps(run("Test Arrows", {aim, "Unable to use Empower Skills"})).averageHit == Approx(arrows.averageHit));

    // Gear triggered by moving: the curse is up while the Config says the player moved recently (on when a line reads it).
    const char* moving = "Triggers Lv. 20 Timid when moving. Cooldown: 5 s";
    const BuildState mover = run("Test Strike", {moving});
    CHECK(std::ranges::find(mover.curses, "Timid") != mover.curses.end());
    CHECK(run("Test Strike", {moving}, {}, {"moved recently"}).curses.empty());
    // "For every Mobility Skill cast recently ... Stacks up to 4 time(s)": at its cap with "used mobility skill recently".
    const char* elegy = "+20% additional Channeled Skill Damage and Ailment Damage dealt by Channeled Skills for every Mobility "
                        "Skill cast recently (multiplies). Stacks up to 4 time(s)";
    const double channel = calculateMainSkillDps(run("Test Channel", {})).hitDps;
    CHECK(calculateMainSkillDps(run("Test Channel", {elegy})).hitDps == Approx(channel));
    CHECK(calculateMainSkillDps(run("Test Channel", {elegy}, {"used mobility skill recently"})).hitDps ==
          Approx(channel * std::pow(1.2, 4)));

    // Lines for one ring slot: kept only there (Ring 1 is the left ring, ASSUMED).
    const BuildState left = run("Test Strike", {"Grants 10 Blur Rating per second when equipped in the right Ring slot"});
    CHECK(std::ranges::any_of(left.lines, [](const LineReport& l) { return l.error == "inactive: only in the right ring slot"; }));
    CHECK(std::ranges::none_of(left.mods.mods(), [](const Mod& m) { return m.stat == "BlurRatingPerSecond"; }));

    // Dragon Breath Armor: no Fire Damage unless you are Ignited; its own line Ignites you on the dummy.
    CHECK(run("Test Strike", {"You always receive +3 Ignite Damage when there are enemies nearby"}).config.flag("you are ignited"));
    const ParseResult noFire = parseModLine("You cannot deal Fire Damage unless you are Ignited");
    REQUIRE(noFire.mods.size() == 1);
    CHECK(noFire.mods[0].conditions.at(0).flag == "you are ignited");
    CHECK(noFire.mods[0].conditions.at(0).negate);

    // Scorch in place of Ignite: on an Ignited dummy, -20% Elemental and Erosion Resistance (30% -> 10%).
    const double rot = calculateMainSkillDps(run("Test Rot", {}, {"ignited"})).hitDps;
    CHECK(calculateMainSkillDps(run("Test Rot", {"Inflicts Scorch instead of Ignite"}, {"ignited"})).hitDps ==
          Approx(rot * 0.9 / 0.7));
}

// The owner's answers of 2026-11-03 to the open coverage questions.
TEST_CASE("Owner's answers of 2026-11-03: beams, returns, cooldown limits, Stab In The Back") {
    // High Energy Beam: all its beams hit the dummy, later ones at its 70% Shotgun falloff (+2 Beams: 1 + 2 x 30%).
    auto beam = [](std::initializer_list<const char*> lines) {
        std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Girth_Rosa.json");
        nlohmann::json build = nlohmann::json::parse(in);
        build["skills"]["main"] = "High Energy Beam";
        build["skills"]["active"][0] = {{"name", "High Energy Beam"}, {"supports", nlohmann::json::array()}};
        build["skills"].erase("real_main");
        for (const char* l : lines) build["extra_lines"].push_back(l);
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    CHECK(beam({"+2 Beams"}).hitsPerCast == Approx(beam({}).hitsPerCast * 1.6));

    // A return chance: that share of the projectiles hit again.
    CHECK(parseModLine("14% chance for Attack Horizontal Projectiles to return").mods.at(0).stat == "ReturnChance");

    // "Cooldown cannot be increased above 24s" (Selves of All Realms' card) / "cannot be reduced below 0.2s": the
    // cooldown after Cooldown Recovery Speed stays within them. (Selves itself is taken as always up.)
    auto aimCooldown = [](const char* limit, const char* recovery) {
        GameData data = attackData();
        data.skills["Test Aim"]["description"] = nlohmann::json::array({nlohmann::json::array({limit})});
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Shot";
        build["skills"]["active"] = nlohmann::json::array({{{"name", "Test Shot"}}, {{"name", "Test Aim"}}});
        build["items"][0]["lines"].push_back(recovery);
        const BuildState b = loadBuild(data, build);
        const auto aim = std::ranges::find_if(b.buffUptimes, [](const auto& u) { return u.name == "Test Aim"; });
        return aim == b.buffUptimes.end() ? -1.0 : aim->cooldown;
    };
    CHECK(aimCooldown("Cooldown cannot be increased above 24s.", "-50% additional Cooldown Recovery Speed") == Approx(20.0));
    CHECK(aimCooldown("Cooldown cannot be increased above 12s.", "-50% additional Cooldown Recovery Speed") == Approx(12.0));
    CHECK(aimCooldown("Cooldown cannot be reduced below 8s", "+100% Cooldown Recovery Speed") == Approx(8.0));

    // Stab In The Back: every Main Skill cast spends Blur for +30% when a source gives it back at once; with only "Gains
    // Blur for 1 s after losing Blur", one cast in ceil(1 s x casts a second).
    const char* stab = "While Blur is active, loses Blur after casting a Main Skill, and +30% additional damage for that cast";
    const SkillDpsResult plain = skillWith("Test Bolt", {});
    CHECK(skillWith("Test Bolt", {"Has Blur"}).hitDps == Approx(plain.hitDps));
    CHECK(skillWith("Test Bolt", {"Has Blur", stab}).hitDps == Approx(plain.hitDps * 1.3));
    const double share = 1.0 / std::ceil(plain.castsPerSecond - 1e-9);
    CHECK(skillWith("Test Bolt", {"Gains Blur for 1 s after losing Blur", stab}).hitDps == Approx(plain.hitDps * (1.0 + 0.3 * share)));
    CHECK(skillWith("Test Bolt", {stab}).hitDps == Approx(plain.hitDps));   // no Blur
}

// The owner's answers to the second set of coverage questions (2026-11-03).
TEST_CASE("Set 2 rulings: Focus supports, Transcendence, Melting Strike (owner, 2026-11-03)") {
    auto girth = [](const char* focus, nlohmann::json supports, std::initializer_list<const char*> extra = {}) {
        std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/Girth_Rosa.json");
        nlohmann::json build = nlohmann::json::parse(in);
        build["skills"]["main"] = "Berserking Blade";
        build["skills"]["passive"][3] = {{"name", focus}, {"supports", supports}};
        for (const char* l : extra) build["extra_lines"].push_back(l);
        build["config"]["vars"]["metres moved per second"] = 8.0;   // Thunder Focus: 20 Pts a second
        return calculateMainSkillDps(loadBuild(gameData(), build));
    };
    auto said = [](const SkillDpsResult& r, const std::string& text) {
        return std::ranges::any_of(r.breakdown.sections.at("DPS"), [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    const nlohmann::json none = nlohmann::json::array();
    // "+30 Focus Pts required to trigger the supported skill" (Dull Pain): each Acute Strike spends 130 of the 125 a second.
    CHECK(said(girth("Acuteness Focus", none, {"+30 Focus Pts required to trigger the supported skill"}),
               "Acuteness Focus: 125 Focus Pts a second, 0.962 strikes a second"));
    // "+40% additional Thunder Focus Damage": that Focus skill's strikes only.
    const SkillDpsResult thunder = girth("Thunder Focus", none, {});
    const SkillDpsResult boosted = girth("Thunder Focus", none, {"+40% additional Thunder Focus Damage"});
    CHECK(boosted.focusDps > thunder.focusDps);
    CHECK(boosted.hitDps == Approx(thunder.hitDps));
    // Mortal's Reverie: Transcendence 4 s per 1000 Pts spent: Acuteness spends 125 a second, so it is up half the time.
    CHECK(said(girth("Acuteness Focus", none, {"For every 1000 Focus Pts of the same skill consumed, gain Transcendence for 4 s"}),
               "Transcendence up 50%"));
    // Flame Focus: Flint: Melting Strike on hit, 15 Pts per Ignite inflicted.
    const SkillDpsResult flame = girth("Flame Focus", none, {"+100% chance to Ignite targets"});
    CHECK(flame.focusDps == 0.0);   // a defeat sets it off
    const SkillDpsResult flint = girth("Flame Focus", {{{"name", "Flame Focus: Flint (Magnificent)"}}}, {"+100% chance to Ignite targets"});
    CHECK(flint.focusDps > 0.0);
    CHECK(said(flint, "Flame Focus: 108 Focus Pts a second, 1.08 strikes a second"));   // 7.21 hits x 15 Pts (Realm +20% at full Mana, 96% sealed)
}

TEST_CASE("Set 2 rulings: granted buffs, Triple and Quadruple Damage, Spell Burst on waves (owner, 2026-11-03)") {
    // "Gains Lv. 20 Precise: Acuteness Focus Buff": its +15.6% additional Physical Damage, no strikes.
    GameData data = attackData();
    data.skills["Precise: Acuteness Focus"] = *gameData().skill("Precise: Acuteness Focus");
    data.skills["Summon Thunder Magus"] = *gameData().skill("Summon Thunder Magus");
    auto run = [&](std::initializer_list<const char*> lines) {
        nlohmann::json build = attackBuild(false, false);
        nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
        for (const char* l : lines) ring["lines"].push_back(l);
        build["items"].push_back(ring);
        return calculateMainSkillDps(loadBuild(data, build));
    };
    const SkillDpsResult plain = run({});
    const SkillDpsResult focus = run({"Gains Lv. 20 Precise: Acuteness Focus Buff"});
    CHECK(focus.hitDps == Approx(plain.hitDps * 1.156));
    CHECK(focus.focusDps == 0.0);
    // "Gains the Origin of Spirit Magus Effect of a Lv. 20 Thunder Magus": +7.25% additional damage per hit.
    CHECK(run({"Gains the Origin of Spirit Magus Effect of a Lv. 20 Thunder Magus"}).averageHit == Approx(plain.averageHit * 1.0725));
    // Three-Eyed Cat needs an Aura, Focus and an Origin at once; the granted ones count.
    const char* cat = "+30% additional damage when simultaneously affected by Aura, Focus, and Origin of Spirit Magus";
    CHECK(run({cat, "Gains Lv. 20 Precise: Acuteness Focus Buff"}).hitDps == Approx(focus.hitDps));
    nlohmann::json withAura = attackBuild(false, false);
    withAura["config"]["vars"]["auras"] = 1;
    withAura["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"},
                                 {"lines", {cat, "Gains Lv. 20 Precise: Acuteness Focus Buff",
                                            "Has Lv. 20 Thunder Magus Origin of Spirit Magus Effect"}}});
    nlohmann::json noCat = withAura;
    noCat["items"].back()["lines"].erase(0);
    CHECK(calculateMainSkillDps(loadBuild(data, withAura)).hitDps ==
          Approx(calculateMainSkillDps(loadBuild(data, noCat)).hitDps * 1.3));

    // Triple Damage rolled first: 50% Triple, else Double at 50%: 0.5 x 3 + 0.5 x 1.5 = 2.25 against 1.
    CHECK(run({"+50% chance to deal Triple Damage", "+50% chance to deal Double Damage"}).hitDps ==
          Approx(plain.hitDps * 2.25));
    // The Double chance past 100% is the Quadruple chance: 150% gives half the hits x4, half x2.
    CHECK(run({"+150% chance to deal Double Damage",
               "For every 1% overflown Double Damage Chance, there is a 1% chance to deal Quadruple Damage instead"}).hitDps ==
          Approx(plain.hitDps * 3.0));

    // Spell Burst spent by eruptions (owner: per eruption; only the part the card names): Flame Jet erupts twice a
    // second, Spell Burst (3) fills every 2 s, so a quarter of the eruptions' Fire Bombs take +100% x 3. The eruption's
    // own hit (10) does not: (10 + 200 x 1.75) / 210.
    const double jet = skillWith("Test Jet", {"+3 Max Spell Burst"}).hitDps;
    CHECK(skillWith("Test Jet", {"+3 Max Spell Burst", "When the supported skill erupts Fire Bombs, if Spell Burst is at max "
                                 "stacks, you can consume Spell Burst. +100% additional Hit Damage for these Fire Bombs for "
                                 "each stack consumed"}).hitDps == Approx(jet * (10.0 + 200.0 * 1.75) / 210.0));
    // "+50% chance to immediately gain 1 stack(s) of Spell Burst Charge when using a skill" (owner, 2026-11-03): the
    // Terra skill's recasts and the casts of the other skills ticked for Full DPS (a fast Path of Flames; here Test
    // Bolt) fill it faster. Stacks a second: 3 / 2 s + 0.5 x uses; the share of the 2 eruptions a second that find it full.
    auto withBolt = [](bool ticked) {
        nlohmann::json build = attackBuild(false, false);
        build["skills"]["main"] = "Test Jet";
        build["skills"]["active"][0]["name"] = "Test Jet";
        build["skills"]["active"][1] = {{"name", "Test Bolt"}, {"supports", nlohmann::json::array()}, {"full_dps", ticked}};
        build["items"].push_back({{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines",
            {"+3 Max Spell Burst", "+50% chance to immediately gain 1 stack(s) of Spell Burst Charge when using a skill",
             "When the supported skill erupts Fire Bombs, if Spell Burst is at max stacks, you can consume Spell Burst. +100% "
             "additional Hit Damage for these Fire Bombs for each stack consumed"}}});
        return calculateMainSkillDps(loadBuild(attackData(), build));
    };
    auto share = [](const SkillDpsResult& r, double uses) { return std::min(1.0, (1.5 + 0.5 * uses) / 3.0 / r.castsPerSecond); };
    const SkillDpsResult alone = withBolt(false);
    const SkillDpsResult ticked = withBolt(true);
    nlohmann::json boltBuild = attackBuild(false, false);
    boltBuild["skills"]["main"] = "Test Bolt";
    boltBuild["skills"]["active"][0]["name"] = "Test Bolt";
    const double bolt = calculateMainSkillDps(loadBuild(attackData(), boltBuild)).castsPerSecond;
    REQUIRE(bolt > 0.0);
    const double terra = (alone.hitDps / jet * 210.0 - 10.0) / 200.0 - 1.0;   // the share the Terra recasts alone give, x 3
    CHECK(ticked.hitDps == Approx(jet * (10.0 + 200.0 * (1.0 + terra + 3.0 * (share(ticked, bolt) - share(ticked, 0.0)))) / 210.0));
    CHECK(ticked.hitDps > alone.hitDps);
}
