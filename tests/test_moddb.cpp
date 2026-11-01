#include "tob/ModDB.h"
#include "tob/ModParser.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace tob;
using Catch::Approx;

namespace {

Mod mod(ModType type, double value, std::string group = {}) {
    Mod m;
    m.stat = "Damage";
    m.type = type;
    m.value = value;
    m.group = std::move(group);
    return m;
}

} // namespace

TEST_CASE("Increased mods add together") {
    ModDB db;
    db.add(mod(ModType::Increased, 50));
    db.add(mod(ModType::Increased, 50));
    EvalContext ctx;
    CHECK(db.sum(ModType::Increased, {"Damage"}, ctx) == Approx(100));
}

TEST_CASE("Each additional mod multiplies separately") {
    ModDB db;
    db.add(mod(ModType::Additional, 50));
    db.add(mod(ModType::Additional, 50));
    EvalContext ctx;
    CHECK(db.more({"Damage"}, ctx) == Approx(2.25));
}

TEST_CASE("Additional mods in the same group add before multiplying") {
    ModDB db;
    db.add(mod(ModType::Additional, 50, "helmet:damage"));
    db.add(mod(ModType::Additional, 50, "helmet:damage"));
    EvalContext ctx;
    CHECK(db.more({"Damage"}, ctx) == Approx(2.0));
}

TEST_CASE("Bucket mods add within the bucket and multiply with everything else") {
    ModDB db;
    db.add(mod(ModType::Bucket, 10, "tangle damage enhancement"));
    db.add(mod(ModType::Bucket, 10, "tangle damage enhancement"));
    db.add(mod(ModType::Additional, 50));
    EvalContext ctx;
    CHECK(db.more({"Damage"}, ctx) == Approx(1.2 * 1.5));
}

TEST_CASE("Tag and damage type requirements filter mods") {
    ModDB db;
    Mod attackFire = mod(ModType::Increased, 30);
    attackFire.requiredTags = bit(SkillTag::Attack);
    attackFire.damageTypes = bit(DamageType::Fire);
    db.add(attackFire);

    EvalContext spellFire{bit(SkillTag::Spell), bit(DamageType::Fire), nullptr};
    EvalContext attackCold{bit(SkillTag::Attack), bit(DamageType::Cold), nullptr};
    EvalContext attackFireCtx{bit(SkillTag::Attack) | bit(SkillTag::Projectile), bit(DamageType::Fire), nullptr};
    CHECK(db.sum(ModType::Increased, {"Damage"}, spellFire) == 0);
    CHECK(db.sum(ModType::Increased, {"Damage"}, attackCold) == 0);
    CHECK(db.sum(ModType::Increased, {"Damage"}, attackFireCtx) == Approx(30));
}

TEST_CASE("Per-stack steps of one mod add up unless the mod multiplies") {
    Config cfg;
    cfg.vars["focus blessing"] = 6;
    cfg.vars["matching resistances"] = 4;
    EvalContext ctx{0, 0, &cfg};

    ModDB additive;
    Mod bunch = mod(ModType::Additional, 3);
    bunch.per = PerStat{"focus blessing", 1, std::nullopt, false};
    additive.add(bunch);
    CHECK(additive.more({"Damage"}, ctx) == Approx(1.18));          // 1 + 6 x 3%

    ModDB compound;
    Mod rainbow = mod(ModType::Additional, 17);
    rainbow.per = PerStat{"matching resistances", 2, std::nullopt, true};
    compound.add(rainbow);
    CHECK(compound.more({"Damage"}, ctx) == Approx(1.17 * 1.17));   // 2 steps, compounding
}

TEST_CASE("Conditions and per-stat scaling use the config") {
    Config cfg;
    ModDB db;
    Mod m = mod(ModType::Increased, 2);
    m.conditions.push_back({"berserk", false});
    m.per = PerStat{"rage", 10, 15.0};
    db.add(m);

    EvalContext ctx{0, 0, &cfg};
    CHECK(db.sum(ModType::Increased, {"Damage"}, ctx) == 0);   // not berserk

    cfg.flags["berserk"] = true;
    cfg.vars["rage"] = 55;                                       // 5 steps -> 10
    CHECK(db.sum(ModType::Increased, {"Damage"}, ctx) == Approx(10));

    cfg.vars["rage"] = 200;                                      // 20 steps -> 40, capped at 15
    CHECK(db.sum(ModType::Increased, {"Damage"}, ctx) == Approx(15));
}

TEST_CASE("Per-% steps count their fractions, other steps whole") {
    // Owner, 2026-10-31: 52.5% Sealed Mana Compensation with "+2% Aura Effect per +3% Sealed Mana Compensation" is
    // 35% Aura Effect on the sheet (17.5 steps), not 34%.
    const ParseResult aura = parseModLine("+2% Aura Effect per +3% Sealed Mana Compensation");
    REQUIRE(aura.ok);
    REQUIRE(aura.mods.at(0).per);
    CHECK(aura.mods.at(0).per->exact);
    CHECK_FALSE(parseModLine("+3% additional Damage for every 4 Fervor Rating").mods.at(0).per->exact);

    Config cfg;
    ModDB db;
    db.add(aura.mods.at(0));
    cfg.vars[aura.mods.at(0).per->var] = 52.5;
    EvalContext ctx{0, 0, &cfg};
    CHECK(db.sum(ModType::Increased, {"AuraEffect"}, ctx) == Approx(35));

    Mod whole = mod(ModType::Increased, 2);
    whole.per = PerStat{"rage", 10};
    ModDB rage;
    rage.add(whole);
    cfg.vars["rage"] = 55;                                       // still 5 steps
    CHECK(rage.sum(ModType::Increased, {"Damage"}, ctx) == Approx(10));
}

// The Config tab (alpha feedback 2): only names a calculation asks for. A line ruled out by its skill or by an earlier
// condition asks for nothing; logs nest, and nothing is noted with none open.
TEST_CASE("A ConfigReadLog notes only the conditions that are checked") {
    ModDB db;
    Mod other = mod(ModType::Increased, 10);
    other.skillScope = "Other Skill";
    other.conditions.push_back(Condition{.flag = "holding a shield"});
    Mod chained = mod(ModType::Increased, 10);
    chained.conditions.push_back(Condition{.flag = "frozen"});
    chained.conditions.push_back(Condition{.flag = "low life"});
    Mod counted = mod(ModType::Increased, 10);
    counted.conditions.push_back(Condition{.var = "rage", .atLeast = 50});
    db.add({other, chained, counted});
    Config cfg;
    const EvalContext ctx{0, 0, &cfg, "Main Skill", nullptr};

    std::set<std::string> read, inner;
    db.sum(ModType::Increased, {"Damage"}, ctx);
    {
        const ConfigReadLog log(read);
        db.sum(ModType::Increased, {"Damage"}, ctx);
        CHECK(read == std::set<std::string>{"frozen", "rage"});
        cfg.flags["frozen"] = true;
        {
            const ConfigReadLog nested(inner);
            db.sum(ModType::Increased, {"Damage"}, ctx);
        }
        CHECK(inner == std::set<std::string>{"frozen", "low life", "rage"});
        cfg.flag("after nesting");
    }
    cfg.flag("closed");
    CHECK(read == std::set<std::string>{"frozen", "rage", "after nesting"});
}
