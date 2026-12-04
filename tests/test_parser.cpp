#include "tob/ModParser.h"
#include "tob/ModDB.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace tob;
using Catch::Approx;

TEST_CASE("Additional damage with qualifiers") {
    ParseResult r = parseModLine("+30% additional Attack Damage");
    REQUIRE(r.ok);
    REQUIRE(r.mods.size() == 1);
    CHECK(r.mods[0].type == ModType::Additional);
    CHECK(r.mods[0].stat == "Damage");
    CHECK(r.mods[0].requiredTags == bit(SkillTag::Attack));
    CHECK(r.mods[0].value == Approx(30));
}

TEST_CASE("Hit damage and elemental qualifiers") {
    ParseResult r = parseModLine("+5% additional Elemental Hit Damage");
    REQUIRE(r.ok);
    CHECK(r.mods[0].stat == "HitDamage");
    CHECK(r.mods[0].damageTypes == kElementalMask);
}

TEST_CASE("Plain percentage damage is increased") {
    ParseResult r = parseModLine("+45% Cold Damage");
    REQUIRE(r.ok);
    CHECK(r.mods[0].type == ModType::Increased);
    CHECK(r.mods[0].damageTypes == bit(DamageType::Cold));
}

TEST_CASE("Tangle damage without 'enhancement' is increased damage") {
    ParseResult r = parseModLine("+30% Tangle Damage");
    REQUIRE(r.ok);
    CHECK(r.mods[0].type == ModType::Increased);
    CHECK(r.mods[0].stat == "Damage");
    CHECK(r.mods[0].requiredTags == bit(SkillTag::Tangle));
}

TEST_CASE("Damage enhancement becomes a named bucket") {
    ParseResult r = parseModLine("+12% Tangle Damage Enhancement");
    REQUIRE(r.ok);
    CHECK(r.mods[0].type == ModType::Bucket);
    CHECK(r.mods[0].group == "tangle damage enhancement");
    CHECK(r.mods[0].requiredTags == bit(SkillTag::Tangle));   // tangled skills only (owner, 2026-11-21)
    CHECK(parseModLine("+12% Terra Damage Enhancement").mods.at(0).requiredTags == bit(SkillTag::Terra));
    // Focus Damage Enhancement is Focus skills' damage; Ailment Damage Enhancement ailment damage (owner, 2026-11-21).
    ParseResult focus = parseModLine("+60% Focus Damage Enhancement");
    REQUIRE(focus.ok);
    CHECK(focus.mods[0].stat == "Damage");
    CHECK(focus.mods[0].requiredTags == bit(SkillTag::Focus));
    ParseResult ailment = parseModLine("+60% Ailment Damage Enhancement");
    REQUIRE(ailment.ok);
    CHECK(ailment.mods[0].stat == "AilmentDamage");
    CHECK(ailment.mods[0].type == ModType::Bucket);
}

TEST_CASE("Crit rating flat vs percentage") {
    ParseResult flat = parseModLine("+250 Critical Strike Rating");
    ParseResult pct = parseModLine("+40% Critical Strike Rating");
    REQUIRE(flat.ok);
    REQUIRE(pct.ok);
    CHECK(flat.mods[0].type == ModType::Base);
    CHECK(pct.mods[0].type == ModType::Increased);
}

TEST_CASE("'Cold Skill' means the skill's Cold tag, not cold damage") {
    ParseResult r = parseModLine("+65% Cold Skill Critical Strike Damage");
    REQUIRE(r.ok);
    CHECK(r.mods[0].stat == "CritDamage");
    CHECK(r.mods[0].requiredTags == bit(SkillTag::Cold));
    CHECK(r.mods[0].damageTypes == 0);
}

TEST_CASE("Youga's Hero Memory offensive lines all parse") {
    for (const char* line : {"+80% Critical Strike Rating", "+65% Cold Skill Critical Strike Damage",
                             "+47% Cold Skill Critical Strike Damage", "+44% Spell Critical Strike Damage"}) {
        INFO(line);
        CHECK(parseModLine(line).ok);
    }
}

TEST_CASE("Crit damage is not swallowed by the generic damage rule") {
    ParseResult r = parseModLine("+50% Critical Strike Damage");
    REQUIRE(r.ok);
    CHECK(r.mods[0].stat == "CritDamage");
}

TEST_CASE("Penetration with and without 'resistance'") {
    ParseResult a = parseModLine("+20% Elemental Resistance Penetration");
    ParseResult b = parseModLine("+15% Erosion Penetration");
    REQUIRE(a.ok);
    REQUIRE(b.ok);
    CHECK(a.mods[0].damageTypes == kElementalMask);
    CHECK(b.mods[0].damageTypes == bit(DamageType::Erosion));
}

TEST_CASE("Additional crit damage multiplies the whole crit multiplier") {
    // Judgment (owner, 2026-10-31): x1.25 on the crit multiplier, as additional damage on Critical Strike.
    ParseResult r = parseModLine("+25% additional Critical Strike Damage against Paralyzed enemies");
    REQUIRE(r.ok);
    CHECK(r.mods.at(0).stat == "CritHitDamage");
    CHECK(r.mods[0].type == ModType::Additional);
    REQUIRE(r.mods[0].conditions.size() == 1);
}

TEST_CASE("Per-stat scaling with a cap") {
    ParseResult r = parseModLine("+33% additional Damage for every +1 Penetration, up to +132%");
    REQUIRE(r.ok);
    REQUIRE(r.mods[0].per.has_value());
    CHECK(r.mods[0].per->var == "penetration");
    CHECK(r.mods[0].per->per == Approx(1));
    CHECK(r.mods[0].per->limit.value() == Approx(132));
}

TEST_CASE("While conditions") {
    ParseResult r = parseModLine("+40% Attack Speed while Berserk");
    REQUIRE(r.ok);
    REQUIRE(r.mods[0].conditions.size() == 1);
    CHECK(r.mods[0].conditions[0].flag == "berserk");
    CHECK_FALSE(r.mods[0].conditions[0].negate);
}

TEST_CASE("Per-stack mods: additive by default, compounding with (multiplies)") {
    ParseResult bunch = parseModLine("+3% additional Spell Damage per stack of Focus Blessing owned");
    REQUIRE(bunch.ok);
    REQUIRE(bunch.mods[0].per.has_value());
    CHECK(bunch.mods[0].per->var == "focus blessing");   // canonical name shared by all wordings
    CHECK_FALSE(bunch.mods[0].per->multiplies);

    ParseResult rainbow = parseModLine(
        "+17% additional damage for every 2 types of Elemental Resistance with identical values (multiplies)");
    REQUIRE(rainbow.ok);
    REQUIRE(rainbow.mods[0].per.has_value());
    CHECK(rainbow.mods[0].per->per == Approx(2));
    CHECK(rainbow.mods[0].per->multiplies);
}

TEST_CASE("Legendary wordings: attributes, main skill level, labels, flags") {
    ParseResult all = parseModLine("+12% All Stats");
    REQUIRE(all.ok);
    CHECK(all.mods.size() == 3);
    CHECK(all.mods[0].type == ModType::Increased);

    ParseResult two = parseModLine("+30 Strength and Intelligence");
    REQUIRE(two.ok);
    REQUIRE(two.mods.size() == 2);
    CHECK(two.mods[0].stat == "Strength");
    CHECK(two.mods[1].stat == "Intelligence");

    ParseResult main = parseModLine("+4 Main Skill Level");
    REQUIRE(main.ok);
    CHECK(main.mods[0].stat == "SkillLevel");
    CHECK(main.mods[0].requiredTags == bit(SkillTag::Main));

    ParseResult beacon = parseModLine("[Beacon] +2 Max Spell Burst");
    REQUIRE(beacon.ok);
    CHECK(beacon.mods[0].stat == "MaxSpellBurst");

    ParseResult both = parseModLine("Adds 28 - 35 Physical Damage to Attacks and Spells");
    REQUIRE(both.ok);
    CHECK(both.mods[0].requiredTags == 0);

    CHECK(parseModLine("Lucky Critical Strike").mods.at(0).stat == "LuckyCrit");
}

TEST_CASE("Card tags Focus, Barrage, Elixir and Terra scope lines to those skills") {
    ParseResult focus = parseModLine("+15% additional damage for Focus Skills");
    REQUIRE(focus.ok);
    CHECK(focus.mods[0].requiredTags == bit(SkillTag::Focus));
    CHECK(parseModLine("+20% additional damage for Barrage Skills").mods.at(0).requiredTags == bit(SkillTag::Barrage));
    ParseResult level = parseModLine("-1 Focus Skill Level");
    REQUIRE(level.ok);
    CHECK(level.mods[0].stat == "SkillLevel");
    CHECK(level.mods[0].requiredTags == bit(SkillTag::Focus));
    CHECK(parseModLine("+8% Elixir Skill Effect").mods.at(0).stat == "ElixirEffect");
    CHECK(parseModLine("+1% additional Terra Skill Damage").mods.at(0).requiredTags == bit(SkillTag::Terra));
    // Focus Speed (tlidb manual: Focus Pts gained) is parsed; it times a Focus skill's own strike, not the main skill.
    CHECK(parseModLine("+40% Focus Speed").mods.at(0).stat == "FocusSpeed");
    // A Defensive skill's level stays a line with no DPS effect.
    CHECK(parseModLine("+15 Defensive Skill Level").inert);
    // Hero Trait Level is already in the trait levels the build has (the game shows them raised, owner).
    CHECK(parseModLine("+2 to Hero Trait Level").inert);
    // Kismet: Deeproot gives a Life Regeneration Aura.
    CHECK(parseModLine("Obtain a Lv. 20 Precise: Rejuvenation buff").mods.at(0).stat == "ExtraAura");
    // Warlord's Fire Infiltration node holds only while the enemy is Ignited.
    const ParseResult infiltrate = parseModLine("Inflicts Fire Infiltration when dealing Fire Damage to Ignited enemies");
    CHECK(infiltrate.mods.at(0).stat == "InflictFireInfiltration");
    CHECK(infiltrate.mods.at(0).conditions.at(0).flag == "ignited");
}

TEST_CASE("Infiltration on damage in either word order; farming lines have no DPS effect") {
    CHECK(parseModLine("When dealing damage, inflicts Fire Infiltration. Interval for each enemy: 1 s").mods.at(0).stat ==
          "InflictFireInfiltration");
    CHECK(parseModLine("Inflicts Lightning Infiltration when dealing damage. Interval for each enemy: 1 s").mods.at(0).stat ==
          "InflictLightningInfiltration");
    for (const char* line : {"+5% additional Drop Quantity", "+9% additional Compass Drop Quantity",
                             "Fluorescent Memories dropped have a 10% chance to be replicated 1 time(s)",
                             "When returning from a trade, there is a 5% chance to bring back 1 laborer",
                             "Upgrades 1 pre-fixes/suffixes by 1 tier during Arrogant Corrosion"})
        CHECK(parseModLine(line).inert);
    // Gear triggers (owner, 2026-11-01): one TriggeredSkill per skill named, with the trigger's cooldown or interval.
    {
        const ParseResult both = parseModLine("+80% chance to trigger Lv. 40 Bull's Rage and Burst of Anger on hit. Cooldown: 4s");
        REQUIRE(both.ok);
        REQUIRE(both.mods.size() == 4);
        CHECK(both.mods[0].group == "bull's rage");
        CHECK(both.mods[0].value == 40);
        CHECK(both.mods[1].stat == "TriggeredSkillInterval");
        CHECK(both.mods[1].value == 4);
        CHECK(both.mods[2].group == "burst of anger");
        const ParseResult curse = parseModLine("Trigger Lv. 25 Corruption Curse on hit. Cooldown: 1 s.");
        REQUIRE(curse.ok);
        CHECK(curse.mods[0].group == "corruption");
        const ParseResult warcry = parseModLine("Triggers Lv. 20 Fearless Warcry when hitting an enemy. Interval: 8s");
        REQUIRE(warcry.ok);
        CHECK(warcry.mods[1].value == 8);
        CHECK(parseModLine("Triggers Lv. 30 Secret Origin Unleash every 6s").mods.at(1).value == 6);
    }
    // "Recently" counts from rates (owner, 2026-11-01), averages that count their fractions.
    {
        const ParseResult lion = parseModLine("For each time Warcry has been cast recently, +5% Warcry Effect. Stacks up to 3 time(s)");
        REQUIRE(lion.ok);
        REQUIRE(lion.mods.at(0).per);
        CHECK(lion.mods[0].per->var == "warcries cast recently");
        CHECK(lion.mods[0].per->exact);
        CHECK(lion.mods[0].per->maxSteps == 3);
        CHECK(parseModLine("+20% additional Channeled Skill Damage for every Mobility Skill cast recently (multiplies). "
                           "Stacks up to 3 time(s)").mods.at(0).per->var == "mobility skills cast recently");
        const ParseResult hunter = parseModLine("Triggers the Main Active Skill 0.5 s after using an Attack Horizontal Projectile Skill. Interval: 1 s");
        REQUIRE(hunter.ok);
        CHECK(hunter.mods.at(0).stat == "MainSkillTriggerInterval");
        CHECK(hunter.mods.at(0).value == 1);
    }
    // Taunt is a Crowd Control Effect on the dummy (owner, 2026-11-01: every type counts), from Attacks.
    {
        const ParseResult taunt = parseModLine("+35% chance for Attacks to inflict Taunt on enemies on hit");
        REQUIRE(taunt.ok);
        CHECK(taunt.mods.at(0).stat == "InflictTaunt");
        CHECK(taunt.mods.at(0).requiredTags == bit(SkillTag::Attack));
    }
    // Defensive skills triggered by moving, kills, self damage and mobility charges do nothing on the dummy.
    for (const char* line : {"Triggers Lv. 21 Brisk Wind upon starting to move. Interval: 1 s",
                             "Triggers Lv. 20 Stoneskin when moving. Interval: 1 s", "1500 damaged absorbed damage.",
                             "Gains a stack of buff for each Evasion while the skill lasts",
                             "75% chance to eliminate Non-Elite enemies within 10m when defeating Elite enemies",
                             "When defeating a Frostbitten enemy, - 25% current cooldown of potion and Mobility skills",
                             "Takes 15 True Damage every 0.1s if you haven't used a Main Skill recently",
                             "+3 Max Mobility Skill Charges", "Mobility Skills gain 1 Charge for every 4 time(s) you channel",
                             "27% chance to double the effect of the Seal Whisper revealed when defeating Void Pirates"})
        CHECK(parseModLine(line).inert);
    // Prism allocation rules and labels: the Talents tab and the loader act on them.
    for (const char* line : {"Points can be allocated to all Micro Talent within the area 2 additional time(s)",
                             "All Medium Talent within the area can ignore prerequisite point requirements",
                             "Replaces the Core Talent on the God of Might/Goddess of Hunting/Goddess of Knowledge/God of War/"
                             "Goddess of Deception/God of Machines Advanced Talent Panel with Fiery Fantasy",
                             "+75% to the effects of Random Affixes on this Prism"})
        CHECK(parseModLine(line).inert);
    // Other wordings: "to Elites" is "against Elites"; Infiltration "on hit" is "when dealing damage".
    const ParseResult elites = parseModLine("+30% additional damage to Elites");
    REQUIRE(elites.ok);
    CHECK_FALSE(elites.mods.at(0).conditions.empty());
    CHECK(parseModLine("Inflicts Cold Infiltration on hit").mods.at(0).stat == "InflictColdInfiltration");
    // Warcry Effect is its own stat, with additional bonuses.
    CHECK(parseModLine("+25% Warcry Effect").mods.at(0).stat == "WarcryEffect");
    CHECK(parseModLine("+9% additional Warcry Effect").mods.at(0).type == ModType::Additional);
    // Gear wordings of lines read in another form.
    CHECK(parseModLine("Nearby enemies within 15 m have Frail").mods.at(0).stat == "InflictFrail");
    const ParseResult channel = parseModLine("+16% additional damage when channeling");
    REQUIRE(channel.ok);
    CHECK(channel.mods.at(0).stat == "Damage");
    CHECK_FALSE(channel.mods.at(0).conditions.empty());
    CHECK(parseModLine("+100% chance to Paralyze the target on hit").mods.at(0).stat == "InflictParalysis");
    const ParseResult block = parseModLine("+2% Critical Strike Rating and Critical Strike Damage for every 5% of Attack Block");
    REQUIRE(block.ok);
    REQUIRE(block.mods.size() == 2);
    for (const Mod& m : block.mods) CHECK((m.per && m.per->var == "attack block chance"));
    const ParseResult erosion = parseModLine("Adds 12% of Elemental Damage as Erosion Damage");
    REQUIRE(erosion.mods.size() == 3);
    CHECK(erosion.mods[0].group == "fire>erosion");
    CHECK(erosion.mods[2].group == "lightning>erosion");
    // A line about damage is never passed over as farming.
    CHECK_FALSE(parseModLine("+10% additional damage against enemies that drop rewards").inert);
    // Sever (Noble): the summoner's bonus is a buff on you, not on the Module it supports.
    const ParseResult summoner =
        parseModLine("+1.2% additional damage for the summoner when there is at least 1 Minion summoned by the supported skill");
    REQUIRE(summoner.ok);
    CHECK_FALSE(summoner.inert);
    CHECK(summoner.playerBuff);
    CHECK(summoner.mods.at(0).stat == "Damage");
    CHECK(summoner.mods.at(0).type == ModType::Additional);
    CHECK(summoner.mods.at(0).value == Approx(1.2));
}

TEST_CASE("Two stats in two sentences, crit rating for a skill kind, and enemy damage dealt") {
    ParseResult trade = parseModLine("+230 Dexterity. -100 Strength and Intelligence");
    REQUIRE(trade.ok);
    REQUIRE(trade.mods.size() == 3);
    CHECK(trade.mods[0].stat == "Dexterity");
    CHECK(trade.mods[0].value == Approx(230));
    CHECK(trade.mods[1].stat == "Strength");
    CHECK(trade.mods[2].value == Approx(-100));
    // Magnus' Scar (owner, 2026-11-03: a restriction removes what it names): no main stat damage, and the two stats.
    const ParseResult scar = parseModLine("The base main stat no longer additionally increases damage. -99% additional Dexterity and Intelligence");
    REQUIRE(scar.ok);
    REQUIRE(scar.mods.size() == 3);
    CHECK(scar.mods[0].stat == "NoMainStatDamage");
    CHECK(scar.mods[1].stat == "Dexterity");
    CHECK(scar.mods[2].stat == "Intelligence");
    CHECK(scar.mods[2].value == Approx(-99));

    ParseResult melee = parseModLine("+80% Critical Strike Rating for Melee Skills");
    REQUIRE(melee.ok);
    CHECK(melee.mods[0].requiredTags == bit(SkillTag::Melee));
    CHECK(melee.mods[0].stat == parseModLine("+80% Critical Strike Rating").mods.at(0).stat);

    CHECK(parseModLine("-15% additional damage dealt by Blinded enemies").inert);
    CHECK(parseModLine("+20% additional damage dealt by Nearby enemies").inert);
    // Terra: the three wordings of the charge bonus read the same variable; card facts are inert (Build.cpp reads them).
    for (const char* line : {"+26% additional damage for the skill for every Terra Charge consumed",
                             "For each Terra Charge consumed when this skill is cast, that cast deals 26% additional damage",
                             "For every stack of Terra Charge consumed, this skill +26% additional damage dealt to enemies on the Terra"}) {
        const ParseResult terra = parseModLine(line);
        REQUIRE(terra.ok);
        CHECK(terra.mods.at(0).stat == "Damage");
        CHECK(terra.mods[0].type == ModType::Additional);
        REQUIRE(terra.mods[0].per);
        CHECK(terra.mods[0].per->var == "terra charges consumed");
    }
    for (const char* line : {"Frost Terra lasts for 6s", "Thornfield lasts 6s", "The maximum stacks of Terra Charge are 1",
                             "Gain 1 stack of Terra Charge per 0.5s", "This skill's max base Terra quantity is 1.",
                             "Each wave rains down 3 Comet(s)",
                             "Rains down a wave of Comets every 0.8s. This interval is affected by Cast Speed",
                             "Deals 484 Persistent Cold damage every second for 2s."})
        CHECK(parseModLine(line).inert);
    CHECK(parseModLine("Max Terra Charge Stacks +2").mods.at(0).stat == "TerraChargeMax");
    CHECK(parseModLine("+1 Max Terra Charge stacks for the supported skill").mods.at(0).value == 1.0);
    CHECK(parseModLine("+33% Terra Charge Recovery Speed").mods.at(0).stat == "TerraChargeSpeed");
    CHECK(parseModLine("Terra Charge's Restoration Speed is set to 300% of the default value").mods.at(0).type == ModType::Override);
    CHECK(parseModLine("+30% Terra Skill Duration").mods.at(0).stat == "SkillEffectDuration");
    // Main-hand / off-hand lines carry that hand's condition.
    for (const char* line : {"+25% additional damage for Main-Hand Weapons", "+25% Main-Hand Weapon Attack Speed",
                             "Adds 92 - 122 Physical Damage to the Main-Hand Weapon",
                             "+36% Critical Strike Rating for the Main-Hand Weapon"}) {
        const ParseResult hand = parseModLine(line);
        REQUIRE(hand.ok);
        CHECK(hand.mods.at(0).conditions.at(0).flag == "main hand");
    }
    CHECK(parseModLine("+25% additional damage for Main-Hand Weapons").mods.at(0).stat == "WeaponBaseDamage");
    const ParseResult offBase = parseModLine("+40% additional Base Damage for Off-Hand Weapons");
    REQUIRE(offBase.ok);
    CHECK(offBase.mods.at(0).stat == "WeaponBaseDamage");
    CHECK(offBase.mods[0].conditions.at(0).flag == "off hand");
    // "damage dealt" is the plain increased damage bucket (owner).
    for (const char* line : {"+12% damage dealt when holding a Shield", "+25% damage dealt to Nearby enemies"}) {
        const ParseResult dealt = parseModLine(line);
        REQUIRE(dealt.ok);
        CHECK(dealt.mods.at(0).stat == "Damage");
        CHECK(dealt.mods[0].type == ModType::Increased);
        CHECK(dealt.mods[0].type == parseModLine("+12% damage").mods.at(0).type);
    }
    CHECK(parseModLine("Does not render this gear Bound during Void Corrosion").inert);
}

TEST_CASE("Weapon base and local gear lines become weapon stats") {
    ParseResult base = parseModLine("190 - 190 Physical Damage");
    REQUIRE(base.ok);
    CHECK(base.mods[0].stat == "WeaponBaseMin");
    CHECK(base.mods[0].damageTypes == bit(DamageType::Physical));
    CHECK(parseModLine("1.5 Attack Speed").mods.at(0).stat == "WeaponAttackSpeed");
    CHECK(parseModLine("+155% Gear Physical Damage").mods.at(0).stat == "WeaponDamage");
    CHECK(parseModLine("+27% gear Attack Speed").mods.at(0).type == ModType::Increased);
    CHECK(parseModLine("Adds 40 - 60 Physical Damage to the gear").mods.at(0).stat == "WeaponAddedMin");
    CHECK(parseModLine("+60% Attack Critical Strike Rating for this gear").mods.at(0).stat == "WeaponCritRating");
}

TEST_CASE("Support buffs granted to the player are not limited to the supported skill") {
    ParseResult r = parseModLine(
        "Gains a stack of buff when using the supported skill every 6s: +34.5 % Attack and Cast Speed after using a Mobility Skill");
    REQUIRE(r.ok);
    CHECK(r.playerBuff);
    CHECK_FALSE(r.supportScoped);
    REQUIRE(r.mods.size() == 2);
    CHECK(r.mods[1].stat == "CastSpeed");
    CHECK(r.mods[1].value == Approx(34.5));
    REQUIRE(r.mods[1].conditions.size() == 1);
    CHECK(r.mods[1].conditions[0].flag == "used mobility skill recently");
}

TEST_CASE("Ailment and damage-over-time wordings") {
    ParseResult base = parseModLine("Adds 10 - 30 Base Wilt Damage");
    REQUIRE(base.ok);
    CHECK(base.mods[0].stat == "AilmentBaseMin");
    CHECK(base.mods[0].group == "wilt");

    ParseResult all = parseModLine("+3% chance to inflict Damaging Ailments");
    REQUIRE(all.ok);
    CHECK(all.mods.size() == 3);

    CHECK(parseModLine("+3% Wilt chance").mods.at(0).group == "wilt");
    CHECK(parseModLine("+10% chance to Ignite targets").mods.at(0).group == "ignite");
    // Tartarus: Wilt Spike inflicts Wilt on every hit (owner).
    ParseResult spike = parseModLine("Inflicts 1 stack(s) of Wilt when this skill hits");
    REQUIRE(spike.ok);
    CHECK(spike.mods.at(0).stat == "AilmentChance");
    CHECK(spike.mods[0].group == "wilt");
    CHECK(spike.mods[0].value == 100.0);
    // No Shotgun Effect by default: already the engine's default (owner).
    CHECK(parseModLine("In general, the Projectiles shot by this skill cannot hit the same enemy").inert);
    CHECK(parseModLine("Projectiles fired by this skill cannot hit the same enemy").inert);

    ParseResult proj = parseModLine("+62% additional Ailment Damage dealt by Projectiles");
    REQUIRE(proj.ok);
    CHECK(proj.mods[0].stat == "AilmentDamage");
    CHECK(proj.mods[0].type == ModType::Additional);
    CHECK(proj.mods[0].requiredTags == bit(SkillTag::Projectile));

    CHECK(parseModLine("+9% Damage Over Time").mods.at(0).stat == "DotDamage");
    CHECK(parseModLine("+41% additional Ignite Damage for this skill").mods.at(0).stat == "IgniteDamage");
    CHECK(parseModLine("+30 Affliction inflicted per second").mods.at(0).stat == "AfflictionPerSecond");
    CHECK(parseModLine("+43% Affliction Effect").mods.at(0).stat == "AfflictionEffect");
    CHECK(parseModLine("Gains 10% - 20% of the added Flat Damage's value as Base Ignite Damage").mods.at(0).stat ==
          "AilmentFromFlatMin");
    // Still reads the original order for spells: "+19% additional Elemental Damage dealt by Spell Skills".
    ParseResult dream = parseModLine("+19% additional Elemental Damage dealt by Spell Skills");
    REQUIRE(dream.ok);
    CHECK(dream.mods[0].requiredTags == bit(SkillTag::Spell));
    CHECK(dream.mods[0].damageTypes == kElementalMask);
}

TEST_CASE("Reap sources and reaping modifiers") {
    ParseResult hit = parseModLine("Reaps 0.3 s of Damage Over Time when the skill hits");
    REQUIRE(hit.ok);
    CHECK(hit.mods[0].stat == "ReapSource");
    CHECK(hit.mods[0].value == Approx(0.3));
    CHECK(hit.mods[0].group == "hit|");

    ParseResult dot = parseModLine(
        "Reaps 0.3 s of Damage Over Time when dealing Damage Over Time. The effect has a 6 s Recovery Time against the same target");
    REQUIRE(dot.ok);
    CHECK(dot.mods[0].group == "dot|6");
    CHECK(dot.mods[0].conditions.empty());

    CHECK(parseModLine("Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time.").mods.at(0).group == "channel|");
    CHECK(parseModLine("+20% Reaping Duration").mods.at(0).stat == "ReapingDuration");
    CHECK(parseModLine("+25% additional Reaping Recovery Speed").mods.at(0).type == ModType::Additional);
}

TEST_CASE("Spell Burst wordings") {
    ParseResult speed = parseModLine("+20% Spell Burst Charge Speed");
    REQUIRE(speed.ok);
    CHECK(speed.mods[0].stat == "SpellBurstChargeSpeed");
    CHECK(parseModLine("-30% additional Spell Burst Charge Speed").mods.at(0).type == ModType::Additional);

    ParseResult support = parseModLine("+25% additional Hit Damage for the supported skills cast by Spell Burst");
    REQUIRE(support.ok);
    CHECK(support.supportScoped);
    CHECK(support.mods[0].stat == "HitDamage");
    REQUIRE(support.mods[0].conditions.size() == 1);
    CHECK(support.mods[0].conditions[0].flag == "cast by spell burst");

    ParseResult next = parseModLine("+30% additional Hit Damage for skills cast by Spell Burst during the next 2 Spell "
                                    "Burst(s) activated after casting the supported skill");
    REQUIRE(next.ok);
    CHECK(next.mods[0].conditions.at(0).flag == "cast by spell burst");

    // Moon Strike: Wax and Wane (Noble): lets the supported skill burst, and adds burst hit damage.
    ParseResult canvas = parseModLine("The supported skill can activate Spell Burst. +20% additional Hit Damage for "
                                      "skills cast by Spell Burst when Spell Burst is activated by the supported skill");
    REQUIRE(canvas.ok);
    REQUIRE(canvas.mods.size() == 2);
    CHECK(canvas.mods[0].stat == "CanActivateSpellBurst");
    CHECK(canvas.mods[1].stat == "HitDamage");
    CHECK(canvas.mods[1].conditions.at(0).flag == "cast by spell burst");
    // Serpent Beam: Torrent (Noble) lets only the Combo Finisher burst, which is not modelled (owner, 2026-10-30).
    CHECK_FALSE(parseModLine("The Combo Finisher of the supported skill can burst").ok);
}

TEST_CASE("Ill Omen wordings") {
    CHECK(parseModLine("Cursed enemies can gain Ill Omen").mods.at(0).stat == "IllOmen");
    ParseResult eff = parseModLine("+30.5% Ill Omen Cumulative Efficiency while Blur is active");
    REQUIRE(eff.ok);
    CHECK(eff.mods[0].stat == "IllOmenEfficiency");
    CHECK_FALSE(eff.mods[0].conditions.empty());
    ParseResult ominous = parseModLine("Nearby enemies within 15 m are cursed by Lv. 20 Ominous");
    REQUIRE(ominous.ok);
    CHECK(ominous.mods[0].stat == "TriggeredSkill");
    CHECK(ominous.mods[0].group == "ominous");
    CHECK(ominous.mods[0].value == 20);
}

TEST_CASE("Multistrike wordings") {
    ParseResult support = parseModLine("+101% chance for the supported skill to trigger Multistrike");
    REQUIRE(support.ok);
    CHECK(support.supportScoped);
    CHECK(support.mods[0].stat == "MultistrikeChance");
    CHECK(support.mods[0].value == Approx(101));
    CHECK(parseModLine("+30% Multistrike Chance for this skill").mods.at(0).stat == "MultistrikeChance");
    CHECK(parseModLine("Multistrikes of the supported skill deal 12% increasing damage").mods.at(0).stat ==
          "MultistrikeIncrement");
    CHECK(parseModLine("+40% additional Multistrike damage increment").mods.at(0).type == ModType::Additional);
    ParseResult speed = parseModLine("+8% Attack Speed for this skill for every attack made during Multistrike");
    REQUIRE(speed.ok);
    CHECK(speed.mods[0].stat == "MultistrikeAttackSpeed");
    CHECK_FALSE(speed.mods[0].per.has_value());
}

TEST_CASE("Fervor, Blessing, Blur, Intimidated, Lucky and gained-damage wordings") {
    CHECK(parseModLine("Gains 10 Fervor Rating when the supported skill hits an enemy").mods.at(0).stat == "FervorSource");
    ParseResult buff = parseModLine("Fervor gains an additional base effect: +3% additional Damage for every 4 Fervor Rating");
    REQUIRE(buff.ok);
    CHECK(buff.playerBuff);
    CHECK(buff.mods[0].effectStat == "FervorEffect");
    CHECK(buff.mods[0].conditions.at(0).flag == "fervor");
    CHECK(buff.mods[0].per->var == "fervor rating");

    ParseResult blur = parseModLine("Blur gains an additional effect: +0.75% additional Damage Over Time for each Blur Rating");
    REQUIRE(blur.ok);
    CHECK(blur.mods[0].stat == "DotDamage");
    CHECK(blur.mods[0].effectStat == "BlurEffect");

    ParseResult divine = parseModLine(
        "Gain a Divine Blessing every 2s in the following order: Focus Blessing - Agility Blessing - Tenacity Blessing");
    REQUIRE(divine.mods.size() == 3);   // Focus, Agility and Tenacity
    CHECK(divine.mods[1].stat == "AgilityBlessingSource");
    CHECK(parseModLine("+2% additional damage for the supported skill for each stack of Agility Blessing").mods.at(0).per->var ==
          "agility blessing");

    CHECK(parseModLine("Enemies within 12m are Intimidated").mods.at(0).stat == "InflictIntimidated");
    CHECK(parseModLine("+20% Intimidating effect").mods.at(0).stat == "IntimidatingEffect");
    CHECK(parseModLine("The supported skill deals Lucky Damage").mods.at(0).stat == "LuckyDamage");
    CHECK(parseModLine("+30% additional Max Damage").mods.at(0).stat == "MaxDamage");
    CHECK(parseModLine("-20% additional min damage").mods.at(0).value == Approx(-20));

    ParseResult gain = parseModLine("Adds 30% of Physical Damage as Fire Damage to the supported skill");
    REQUIRE(gain.ok);
    CHECK(gain.supportScoped);
    CHECK(gain.mods[0].group == "physical>fire");
    CHECK(parseModLine("Adds 10% of Physical Damage to Cold Damage").mods.at(0).group == "physical>cold");
}

TEST_CASE("'When you have at least N stacks of' is a stack-count condition") {
    ParseResult r = parseModLine("+135% Critical Strike Damage when you have at least 8 stack(s) of Agility Blessing");
    REQUIRE(r.ok);
    CHECK(r.mods[0].stat == "CritDamage");
    REQUIRE(r.mods[0].conditions.size() == 1);
    CHECK(r.mods[0].conditions[0].var == "agility blessing");
    CHECK(r.mods[0].conditions[0].atLeast == Approx(8));

    ParseResult adds = parseModLine("Adds 200 - 330 additional Physical Damage when you have at least 8 stack(s) of Agility Blessing");
    REQUIRE(adds.ok);
    CHECK(adds.mods[0].stat == "AddedDamageMin");
    CHECK(adds.mods[0].conditions.at(0).var == "agility blessing");
    CHECK(parseModLine("+30% additional Spell Damage when you have at least 6 stack(s) of Focus Blessing")
              .mods.at(0).conditions.at(0).var == "focus blessing");
}

TEST_CASE("(multiplies) is reported") {
    ParseResult r = parseModLine("+10% additional Spell Damage (multiplies)");
    REQUIRE(r.ok);
    CHECK(r.multiplies);
}

TEST_CASE("Unsupported text fails with a reason instead of being dropped") {
    ParseResult r = parseModLine("Summons a dragon whenever you sneeze");
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.error.empty());
}

TEST_CASE("Skill-card wordings: conversions, projectile count, Wilt, Frostbite, allies' Double Damage") {
    for (const char* line : {"Converts 100% of the skill's Physical Damage to Lightning Damage",
                             "Converts 100% of the supported skill's Physical Damage to Fire Damage",
                             "Converts 100% of Lightning Damage to Cold Damage"}) {
        ParseResult r = parseModLine(line);
        REQUIRE(r.ok);
        CHECK(r.mods.at(0).stat == "ConvertDamage");
        CHECK(r.mods[0].value == Approx(100));
    }
    CHECK(parseModLine("Converts 99% of Cold Damage to Fire Damage").mods.at(0).group == "cold>fire");
    // A Spirit Magus' conversion is the minion's own: no effect on the player's damage.
    ParseResult minion = parseModLine("Converts 100% of Physical Damage to Erosion Damage for Spirit Magi");
    CHECK(minion.inert);
    CHECK(minion.mods.empty());

    ParseResult quantity = parseModLine("Projectile Quantity of this skill +2");
    REQUIRE(quantity.ok);
    CHECK(quantity.mods[0].stat == "ProjectileQuantity");
    CHECK(quantity.mods[0].value == Approx(2));

    ParseResult wilt = parseModLine("+30% chance to Wilt");
    REQUIRE(wilt.ok);
    CHECK(wilt.mods[0].stat == "AilmentChance");
    CHECK(wilt.mods[0].group == "wilt");
    ParseResult base = parseModLine("Adds 1 - 1 Base Wilt Damage to this skill");
    REQUIRE(base.ok);
    CHECK(base.selfScoped);

    CHECK(parseModLine("Inflicts Frostbite when this skill deals damage").mods.at(0).stat == "InflictFrostbite");

    ParseResult spell = parseModLine("Allies' Spell Skills have a +20% chance to deal Double Damage");
    REQUIRE(spell.ok);
    CHECK(spell.mods[0].stat == "DoubleDamageChance");
    CHECK(spell.mods[0].requiredTags == bit(SkillTag::Spell));
    ParseResult attack = parseModLine("+20% chance for allies' Attack Skills to deal Double Damage");
    REQUIRE(attack.ok);
    CHECK(attack.mods[0].value == Approx(20));
    CHECK(attack.mods[0].requiredTags == bit(SkillTag::Attack));
}

TEST_CASE("Combo wordings: stage conditions, Finisher Amplification, Combo Points, Damage Enhancement") {
    ParseResult s1 = parseModLine("+20% additional Attack Speed for the Combo Starter 1 of this skill");
    REQUIRE(s1.ok);
    CHECK(s1.selfScoped);
    CHECK(s1.mods.at(0).stat == "AttackSpeed");
    CHECK(s1.mods[0].conditions.at(0).flag == "combo starter 1");

    ParseResult starter = parseModLine("-15% Attack Speed for the supported skill's Combo Starter");
    REQUIRE(starter.ok);
    CHECK(starter.supportScoped);
    CHECK(starter.mods.at(0).conditions.at(0).flag == "combo starter");

    ParseResult finisher = parseModLine("+37% additional Hit Damage for the Combo Finisher of the supported skill");
    REQUIRE(finisher.ok);
    CHECK(finisher.supportScoped);
    CHECK(finisher.mods.at(0).stat == "HitDamage");
    CHECK(finisher.mods[0].conditions.at(0).flag == "combo finisher");
    CHECK(parseModLine("+22% Critical Strike Damage for Combo Finishers").mods.at(0).conditions.at(0).flag == "combo finisher");

    ParseResult perPoint = parseModLine(
        "+60% additional damage for the Combo Finisher of the supported skill for every 1 Combo Point consumed, stacking up to 4 time(s)");
    REQUIRE(perPoint.ok);
    CHECK(perPoint.mods.at(0).conditions.at(0).flag == "combo finisher");
    REQUIRE(perPoint.mods[0].per);
    CHECK(perPoint.mods[0].per->var == "combo points consumed");

    ParseResult amp = parseModLine("+30% Combo Finisher Amplification for this skill");
    REQUIRE(amp.ok);
    CHECK(amp.mods.at(0).stat == "ComboFinisherAmplification");
    CHECK(amp.mods[0].value == Approx(30));

    ParseResult points = parseModLine("+1 Combo Points gained from Combo Starters for the supported skill");
    REQUIRE(points.ok);
    CHECK(points.mods.at(0).stat == "ComboPointsPerStarter");

    ParseResult enhancement =
        parseModLine("+80% Combo Damage Enhancement if the Combo Finisher cast recently consumes at least 8 Combo Point(s)");
    REQUIRE(enhancement.ok);
    CHECK(enhancement.mods.at(0).type == ModType::Bucket);
    CHECK(enhancement.mods[0].requiredTags == bit(SkillTag::Combo));
    CHECK(enhancement.mods[0].conditions.at(0).var == "combo points consumed");
    CHECK(enhancement.mods[0].conditions[0].atLeast == Approx(8));

    CHECK(parseModLine("-25% additional damage when this skill is triggered").mods.at(0).conditions.at(0).flag == "skill triggered");

    for (const char* line : {"Combo Starter 2:", "Deals 6 hit(s) of damage in total",
                             "Deals an additional hit of damage for every Combo Point consumed, up to 4 additional hit(s)",
                             "When the Combo Starter of this skill hits, gains 1 stacks of Moon Halo",
                             "+5% movement distance for this skill's Starter for each current Combo Point. Stacks up to 4 time(s)"}) {
        ParseResult r = parseModLine(line);
        INFO(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Gale Slash and its canvas supports' lines (owner, 2026-11-20)") {
    const std::pair<const char*, const char*> lines[] = {
        {"After casting this skill's Starter, gains 1 stack of Wind Wake for every 1 Combo Point(s) gained from the Starter", "WindWakeSource"},
        {"This skill's Attack Speed bonus falls off at a rate equal to that of a normal Mobility Skill", "MobilityAttackSpeedFalloff"},
        {"The Attack Speed bonus provided by the supported skill no longer falls off", "NoAttackSpeedFalloff"},
        {"The supported skill no longer deals additional damage based on Attack Speed bonus", "NoAttackSpeedDamage"},
        {"The supported skill's Combo Finisher now deals an instance of damage again after a brief delay", "ComboFinisherRepeat"},
        {"Gains 2 Combo Point(s) on Critical Strikes from the Combo Starter of the supported skill. Each skill cast can only trigger this effect once",
         "ComboPointsOnStarterCrit"},
        {"Gains 3 Combo Point(s) after casting the Combo Starter 1 of the supported skill. Cooldown: 4 s", "ComboPointsAfterStarter1"}};
    for (const auto& [line, stat] : lines) {
        const ParseResult r = parseModLine(line);
        INFO(line);
        REQUIRE(r.ok);
        REQUIRE_FALSE(r.mods.empty());
        CHECK(r.mods[0].stat == stat);
    }
    CHECK(parseModLine("The max jump distance of the supported skill's Combo Finisher is increased to 7 m").ok);
}

TEST_CASE("Empower, Spirit Magus and follower debuff wordings") {
    ParseResult aim = parseModLine("+35% additional damage for Projectile and Beam Skills");
    REQUIRE(aim.ok);
    CHECK(aim.mods.at(0).type == ModType::Additional);
    CHECK(aim.mods[0].anyTags == (bit(SkillTag::Projectile) | bit(SkillTag::Beam)));
    CHECK(parseModLine("+35% additional Ailment Damage for Projectile and Beam Skills").mods.at(0).stat == "AilmentDamage");
    ParseResult slow = parseModLine(
        "-16% Attack and Cast Speed while this skill lasts. This effect is not affected by the effects of Empower Skills");
    REQUIRE(slow.ok);
    CHECK(slow.fixedEffect);

    ParseResult mass = parseModLine("+20% effect for the supported skill for every +1 Charge, up to +60%");
    REQUIRE(mass.ok);
    CHECK(mass.mods.at(0).stat == "EmpowerEffect");
    REQUIRE(mass.mods[0].per);
    CHECK(mass.mods[0].per->var == "max charges");
    CHECK(parseModLine("+1 Max Charges for the supported skill").mods.at(0).stat == "MaxCharges");
    ParseResult battle = parseModLine("The supported skill +10% Effect every time it is cast, stacking up to 3 time(s)");
    REQUIRE(battle.ok);
    CHECK(battle.mods.at(0).per->maxStacks == Approx(3));

    ParseResult origin =
        parseModLine("Gains Origin of Thunder: +6% additional Attack and Cast Speed and 8.25% additional damage to the summoner");
    REQUIRE(origin.ok);
    CHECK(origin.playerBuff);
    CHECK(origin.effectStat == "OriginEffect");
    CHECK(origin.mods.size() >= 2);
    CHECK(parseModLine("+52% Origin of Spirit Magus effect for the supported skill").mods.at(0).stat == "OriginEffect");

    ParseResult boots = parseModLine("+45% additional damage for 5 s after using Mobility Skills");
    REQUIRE(boots.ok);
    CHECK(boots.mods.at(0).conditions.at(0).flag == "used mobility skill recently");
    ParseResult channel = parseModLine("At max channeled stacks, +8% additional damage for Channeled Skills for 4 s");
    REQUIRE(channel.ok);
    CHECK(channel.mods.at(0).requiredTags == bit(SkillTag::Channeled));
    ParseResult phantom = parseModLine("Enemies take +12% additional Spell Damage when this skill hits");
    REQUIRE(phantom.ok);
    CHECK(phantom.mods.at(0).stat == "DamageTaken");

    CHECK(parseModLine("Inflicts Cold Infiltration when dealing damage to Frostbitten enemies(Max Active Divinity: 1)").mods.at(0).stat ==
          "InflictColdInfiltration");
    CHECK(parseModLine("Gains 1 stack(s) of Focus Blessing when Tangle casts a skill").mods.at(0).stat == "FocusBlessingSourceTangle");
    // Knight of Pale Blue: held at max on the dummy (owner, 2026-11-22).
    CHECK(parseModLine("Gains 1 stack(s) of Focus Blessing when using a Non-Main Skill").mods.at(0).stat == "FocusBlessingSource");
    for (const char* line : {"Summons 1 Thunder Magus.", "Spirit Magi become undefeatable",
                             "Converts 100% of Spirit Magi's Physical Damage to Lightning Damage.", "Base Skill: Lightning Star.",
                             "+40% additional Beam Length(Max Active Divinity: 1)",
                             "Activates Resonance when you use the supported skill",
                             "When using a Mobility Skill, you can use 1 stack(s) of Agility Blessing to reset the Mobility Skill's cooldown. Interval: 0.6 s"}) {
        ParseResult r = parseModLine(line);
        INFO(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("'for each type of Elemental Ailment' counts elemental ailments only") {
    ParseResult r = parseModLine(
        "Upon inflicting damage, penetrates 3% of Elemental Resistance for each type of Elemental Ailment the enemy has");
    REQUIRE(r.ok);
    REQUIRE(r.mods.at(0).per);
    CHECK(r.mods[0].per->var == "elemental ailment types");
    CHECK(parseModLine("+12% additional damage for every type of Ailment on the enemy").mods.at(0).per->var == "ailment types");
}

TEST_CASE("Penetration lines are never passed over as defence") {
    ParseResult spell = parseModLine("+14% Elemental Resistance Penetration for Spell Skills");
    REQUIRE(spell.ok);
    CHECK_FALSE(spell.inert);
    CHECK(spell.mods.at(0).stat == "Penetration");
    CHECK(spell.mods[0].requiredTags == bit(SkillTag::Spell));
    ParseResult frostbitten = parseModLine("Damage penetrates 35% Elemental Resistance of Frostbitten enemies");
    REQUIRE(frostbitten.ok);
    CHECK(frostbitten.mods.at(0).conditions.at(0).flag == "frostbitten");
    // Wordings not modelled yet are reported, not dropped; a minion's own penetration has no effect on the player.
    // Trinity's (owner, 2026-10-31): the lowest of the player's Fire, Cold and Lightning Resistance, worked out in SkillDps.
    CHECK(parseModLine("Gains Elemental Resistance Penetration equal to your minimum effective Elemental Resistance").mods.at(0).stat ==
          "PenFromMinElementalResistance");
    CHECK(parseModLine("Minion Damage penetrates 15% Elemental Resistance").inert);
}

TEST_CASE("Lewis's Youga lines: Double Damage, Focus Blessing over time, elite cast speed") {
    ParseResult star = parseModLine("+2% chance for Spells to deal Double Damage");
    REQUIRE(star.ok);
    CHECK(star.mods.at(0).stat == "DoubleDamageChance");
    CHECK(star.mods[0].requiredTags == bit(SkillTag::Spell));
    ParseResult water = parseModLine("Casts this skill to create a Water Area at the target location. Spell Skills of the "
                                     "allies within the Water Area have a +20% chance to deal Double Damage");
    REQUIRE(water.ok);
    CHECK(water.mods.at(0).stat == "DoubleDamageChance");
    CHECK(water.mods[0].value == 20.0);
    ParseResult heart = parseModLine("Gains 1 stack of Focus Blessing every 0.5 s. Loses Focus Blessing instead if you have "
                                     "not dealt any Critical Strikes recently");
    REQUIRE(heart.ok);
    CHECK(heart.mods.at(0).stat == "FocusBlessingSource");
    ParseResult atMax = parseModLine("+10% additional Spell Damage at Max Focus Blessings");
    REQUIRE(atMax.ok);
    CHECK(atMax.mods.at(0).conditions.at(0).flag == "focus blessing at max");
    ParseResult elite = parseModLine("+6% additional Cast Speed per second when an Elite is Nearby, up to +18%");
    REQUIRE(elite.ok);
    CHECK(elite.mods.at(0).stat == "CastSpeed");
    CHECK(elite.mods[0].value == 18.0);
    CHECK(elite.mods[0].conditions.at(0).flag == "not fighting an elite");   // true on the dummy unless set
    CHECK(parseModLine("Triggers the supported skill upon reaching the max Multistrike Count. Interval: 0.1s").inert);
    // Haze: Harmonious Field's Euphoria is modelled (owner, 2026-10-30).
    ParseResult haze = parseModLine("+30% Empower Skill Effect for Harmonious Field");
    REQUIRE(haze.ok);
    CHECK(haze.mods.at(0).stat == "EmpowerEffect");
    CHECK(haze.mods[0].skillScope == "Harmonious Field");
}

TEST_CASE("Skill-card and legendary wordings of Frostbite, Numbed and Paralysis") {
    ParseResult frost = parseModLine("Inflicts Frostbite when this skill deals Hit Cold Damage");
    REQUIRE(frost.ok);
    CHECK(frost.mods.at(0).stat == "InflictFrostbite");
    ParseResult numbed = parseModLine("Inflicts Numbed when this skill deals Hit Lightning Damage");
    REQUIRE(numbed.ok);
    CHECK(numbed.mods.at(0).stat == "InflictNumbedOnLightningHit");
    ParseResult paralysis = parseModLine("5% chance to inflict Paralysis on hit");
    REQUIRE(paralysis.ok);
    CHECK(paralysis.mods.at(0).stat == "InflictParalysis");
}

TEST_CASE("Defence and utility lines have no DPS effect, unless they mention damage") {
    for (const char* line : {"+18% Injury Buffer", "Taunts Nearby enemies.",
                             "+15 Defensive Skill Level", "Gains max stacks of Deflection on Evade",
                             "+12% Evade upper limit", "You lose 1 stack(s) of Fortify when a skill is cast",
                             "Reverse Knocks Back enemies every 0.3s", "+3 Max Restoration Skill Charges",
                             "Restoration Skills: +20% Restoration Effect", "+10% Bond gaining speed",
                             "+10% Projectile Size", "+20% Projectile Range", "Cannot block Attacks",
                             "+120 Fire Damage Reflection",
                             }) {
        INFO(line);
        const ParseResult r = parseModLine(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
    for (const char* line : {"For every Restoration Skill equipped in a non-main skill slot, +10% additional damage (multiplies)",
                             "+20% additional Wilt Damage if you haven't used any Restoration Skills recently",
                             "+20% chance to inflict an additional stack of Wilt if you haven't used any Restoration Skills recently"}) {
        INFO(line);
        CHECK_FALSE(parseModLine(line).inert);
    }
    // An enemy's Injury Buffer only delays the hit damage it takes by 4 s (tlidb hover), so it all still lands.
    CHECK(parseModLine("Enemies +10% Injury Buffer").inert);
    // Defences the EHP reads (no DPS effect either).
    CHECK(parseModLine("+20% Critical Strike Damage Mitigation").mods.at(0).stat == "CritDamageMitigation");
    // Origin of Spirit Magus is the buff on you, still parsed.
    CHECK_FALSE(parseModLine("+52% Origin of Spirit Magus effect for the supported skill").inert);
}

TEST_CASE("Holding a weapon type and 'when ... is active' are conditions") {
    for (const auto& [line, flag] : std::vector<std::pair<const char*, const char*>>{
             {"+12% Spell Damage when holding a Shield", "holding a shield"},
             {"+9% Attack Damage when holding a One-Handed Weapon", "holding a one-handed weapon"},
             {"+12% Attack Damage when holding a Two-Handed Weapon", "holding a two-handed weapon"},
             {"+4% Cast Speed when Focus Blessing is active", "focus blessing active"}}) {
        INFO(line);
        const ParseResult r = parseModLine(line);
        REQUIRE(r.ok);
        REQUIRE_FALSE(r.mods.empty());
        CHECK(r.mods[0].conditions.at(0).flag == flag);
    }
}

TEST_CASE("Durations and areas of always-up effects are recorded stats; curses on you are inert") {
    for (const char* line : {"+150% Curse Duration", "+45% Tangle Duration", "+50% Numbed Duration",
                             "+100% Aura Area", "-30% Holy Domain radius", "+12% Warcry Cooldown Recovery Speed",
                             "+20% Mark effect"}) {
        ParseResult r = parseModLine(line);
        INFO(line);
        REQUIRE(r.ok);
        REQUIRE(r.mods.size() == 1);
        CHECK(r.mods[0].type == ModType::Increased);
    }
    ParseResult fervor = parseModLine("+70% additional Fervor Duration");
    REQUIRE(fervor.ok);
    CHECK(fervor.mods[0].stat == "FervorDuration");
    CHECK(fervor.mods[0].type == ModType::Additional);

    ParseResult cursed = parseModLine("-95% Curse effect against you");
    CHECK(cursed.ok);
    CHECK(cursed.inert);
}

TEST_CASE("One ailment's duration is Ailment Duration grouped by that ailment") {
    ParseResult r = parseModLine("+50% Ignite Duration");
    REQUIRE(r.ok);
    CHECK(r.mods[0].stat == "AilmentDuration");
    CHECK(r.mods[0].group == "ignite");
    ParseResult intel = parseModLine("-50% additional Intelligence");
    REQUIRE(intel.ok);
    CHECK(intel.mods[0].stat == "Intelligence");
    CHECK(intel.mods[0].type == ModType::Additional);
}

TEST_CASE("Numbed Effect, Conductive and Assassin's Dirge") {
    CHECK(parseModLine("+20% Numbed Effect").mods.at(0).stat == "NumbedEffect");
    CHECK(parseModLine("+68% additional Numbed Effect").mods.at(0).type == ModType::Additional);
    ParseResult conductive = parseModLine("Changes the base effect of Numbed to: +11% additional Lightning Damage taken");
    REQUIRE(conductive.ok);
    CHECK(conductive.mods.at(0).stat == "NumbedBase");
    CHECK(conductive.mods.at(0).group == "lightning");
    ParseResult dirge = parseModLine("Assassin's Dirge");
    REQUIRE(dirge.ok);
    CHECK(dirge.mods.at(0).value == Approx(8));
    CHECK(dirge.mods.at(0).group == "all");
}

TEST_CASE("Electric Punishment's two parts share one multiplier; buffs on Critical Strike keep their duration") {
    ParseResult r = parseModLine("The supported skill deals +16% additional damage to Numbed enemies. For every stack of Numbed "
                                 "the enemy has, the supported skill deals +1% additional damage");
    REQUIRE(r.ok);
    REQUIRE(r.mods.size() == 2);
    CHECK(r.mods[0].group == r.mods[1].group);
    CHECK(r.mods[1].per->var == "numbed stacks");
    ParseResult buff = parseModLine("The supported skill gains a buff on Critical Strike: +66% Numbed Effect for 2 s");
    REQUIRE(buff.ok);
    CHECK(buff.mods.at(0).stat == "NumbedEffect");
    CHECK(buff.mods.at(0).critBuffSeconds == Approx(2));
    CHECK(parseModLine("Inflicts Numbed when the supported skill deals Hit Lightning Damage").ok);
    CHECK(parseModLine("Inflicts 2 additional stack(s) of Numbed").mods.at(0).stat == "NumbedExtraStacks");
}

TEST_CASE("Keep It Up: +7% additional damage on crits and -25% Critical Strike Rating, for 4 s after a crit") {
    // tlidb /cn/: 暴击时，在接下来的 4 秒内获得增益：暴击时额外 +7% 伤害，-25% 暴击值，该效果有 0.5 秒间隔.
    for (const char* line : {"When triggering a Critical Strike, gains the following buff for the next 4s: +7% additional damage "
                             "and -25% Critical Strike Rating on Critical Strike. Interval: 0.5s",
                             "When triggering a Critical Strike, gains the following buff for the next 4s: +7% additional damage "
                             "and -25% Critical Strike Rating on Critical Strike. Interval: 0.5s(Max Active Divinity: 1)"}) {
        ParseResult r = parseModLine(line);
        REQUIRE(r.ok);
        REQUIRE(r.mods.size() == 2);
        CHECK(r.mods[0].stat == "CritHitDamage");
        CHECK(r.mods[0].type == ModType::Additional);
        CHECK(r.mods[0].value == Approx(7));
        CHECK(r.mods[1].stat == "CritRating");
        CHECK(r.mods[1].type == ModType::Increased);
        CHECK(r.mods[1].value == Approx(-25));
        for (const Mod& m : r.mods) {
            CHECK(m.critBuffSeconds == Approx(4));
            CHECK(m.critBuffInterval == Approx(0.5));
        }
    }
}

TEST_CASE("Keep It Up stacks with their own 4 s, one per crit at most every 0.5 s (owner, 2026-11-01)") {
    ParseResult r = parseModLine("When triggering a Critical Strike, gains the following buff for the next 4s: +7% additional "
                                 "damage and -25% Critical Strike Rating on Critical Strike. Interval: 0.5s");
    REQUIRE(r.ok);
    ModDB db;
    auto value = [&](std::size_t i, std::optional<double> chance, double hits) {
        Config config;
        if (chance) {
            config.vars["crit chance"] = *chance;
            config.vars["hits per second"] = hits;
        }
        EvalContext ctx;
        ctx.config = &config;
        return db.effectiveValue(r.mods.at(i), ctx);
    };
    // Before the first pass: max stacks, 4 / 0.5 = 8, adding into one multiplier (owner): +56% additional damage on
    // crits (x1.56) and -200% Critical Strike Rating.
    CHECK(value(0, std::nullopt, 0) == Approx(56));
    CHECK(value(1, std::nullopt, 0) == Approx(-200));
    // Every hit crits, 6 a second: the 3rd hit after a stack is 0.5 s on, so a stack every 0.5 s: 8.
    CHECK(value(0, 1.0, 6) == Approx(56));
    // 5 hits a second: the 3rd hit (0.6 s) is the first allowed, a stack every 0.6 s: 6.67.
    CHECK(value(0, 1.0, 5) == Approx(7 * 4 / 0.6));
    // Half the hits crit, 10 a second: from the 5th hit on, 2 hits a crit on average: (4 + 2) x 0.1 = 0.6 s.
    CHECK(value(0, 0.5, 10) == Approx(7 * 4 / 0.6));
    // One hit every 2 s, all crits: a stack every 2 s, 2 up.
    CHECK(value(0, 1.0, 0.5) == Approx(14));
    CHECK(value(0, 0.0, 10) == Approx(0));
}

TEST_CASE("Elemental Fusion's line is a flag for the supported skill") {
    ParseResult r = parseModLine("The supported skill cannot inflict Ignite, Frostbite or Numbed");
    REQUIRE(r.ok);
    CHECK(r.supportScoped);
    CHECK(r.mods.at(0).stat == "CannotInflictElementalAilments");
}

TEST_CASE("Added Physical Damage's line adds flat damage to the supported skill") {
    ParseResult r = parseModLine("Supported skills add 78 - 130 physical damage");
    REQUIRE(r.ok);
    CHECK(r.supportScoped);
    REQUIRE(r.mods.size() == 2);
    CHECK(r.mods.at(0).stat == "AddedDamageMin");
    CHECK(r.mods.at(0).value == Approx(78));
    CHECK(r.mods.at(1).stat == "AddedDamageMax");
    CHECK(r.mods.at(1).value == Approx(130));
}

TEST_CASE("Ailment limits and additional stacks") {
    ParseResult limit = parseModLine("+1 Ignite limit for Numbed enemies");
    REQUIRE(limit.ok);
    CHECK(limit.mods.at(0).stat == "AilmentLimit");
    CHECK(limit.mods.at(0).group == "ignite");
    CHECK(parseModLine("+2 TraumaLimit").mods.at(0).group == "trauma");
    ParseResult extra = parseModLine("Inflicts 2 additional stack(s) of Ignite");
    REQUIRE(extra.ok);
    CHECK(extra.mods.at(0).stat == "AilmentExtraStacks");
}

TEST_CASE("Additional Ignite's per-stack line counts Ignite stacks, capped, for the supported skill") {
    ParseResult r = parseModLine("For each stack of Ignite an enemy has, the supported skill deals +9% additional Ignite Damage "
                                 "to the enemy, up to +27% .");
    REQUIRE(r.ok);
    CHECK(r.supportScoped);
    CHECK(r.mods.at(0).stat == "IgniteDamage");
    CHECK(r.mods.at(0).per->var == "ignite stacks");
    CHECK(*r.mods.at(0).per->limit == Approx(27));
    ParseResult extra = parseModLine("The supported skill inflicts 1 additional stack(s) of Ignite");
    REQUIRE(extra.ok);
    CHECK(extra.supportScoped);
    ParseResult beam = parseModLine("For each stack of Ignite additionally inflicted, +21% additional Ignite Damage for the supported skill");
    REQUIRE(beam.ok);
    CHECK(beam.mods.at(0).per->var == "additional ignite stacks");
}

TEST_CASE("Burning Shot's explosion lines; radius and spread are inert on one target") {
    ParseResult card = parseModLine("This skill causes an explosion upon hitting an Ignited enemy, dealing True Damage equal to 100% "
                                    "of the Ignite DPS taken by the enemy to enemies within a 3m radius. This effect's Cooldown "
                                    "for the same enemy: 5s");
    REQUIRE(card.ok);
    CHECK(card.mods.at(0).stat == "IgniteExplosion");
    CHECK(card.mods.at(0).group == "5");
    CHECK(parseModLine("When a Projectile of the supported skill hits, +10% base radius for the explosion for every stack of "
                       "Ignite the enemy has").inert);
    CHECK(parseModLine("When the supported skill's Projectiles cause an explosion, spreads 1 stack of Ignite inflicted by the "
                       "Projectiles this time to nearby targets").inert);
    ParseResult ignition = parseModLine("When the supported skill's explosions deal damage, +34% additional Ignite Damage taken by "
                                        "enemies for 4 s");
    REQUIRE(ignition.ok);
    CHECK(ignition.supportScoped);
    CHECK(parseModLine("+15% additional Ignite Duration for the supported skill").mods.at(0).type == ModType::Additional);
}

TEST_CASE("Damage against Elites counts unless 'not fighting an elite' is set") {
    ParseResult r = parseModLine("+20% additional Erosion Area Damage against Elites");
    REQUIRE(r.ok);
    CHECK(r.mods.at(0).requiredTags == bit(SkillTag::Area));
    CHECK(r.mods.at(0).damageTypes == bit(DamageType::Erosion));
    REQUIRE(r.mods.at(0).conditions.size() == 1);
    CHECK(r.mods.at(0).conditions[0].flag == "not fighting an elite");
    CHECK(r.mods.at(0).conditions[0].negate);
    // "when an Elite is Nearby" (Starcatcher) the same way.
    ParseResult nearby = parseModLine("+6% additional Cast Speed per second when an Elite is Nearby, up to +18%");
    REQUIRE(nearby.ok);
    CHECK(nearby.mods.at(0).conditions.at(0).flag == "not fighting an elite");
    CHECK(nearby.mods.at(0).conditions.at(0).negate);
}

TEST_CASE("Blessing sources: dummy-test triggers count, others are recognised without effect") {
    CHECK(parseModLine("This unit and allies gain 3 stack(s) of Tenacity Blessing when casting this skill").mods.at(0).stat ==
          "TenacityBlessingSource");
    CHECK(parseModLine("Gains a stack of Tenacity Blessing per 1 s while standing still").mods.at(0).stat == "TenacityBlessingSource");
    CHECK(parseModLine("+20% chance to gain 1 stack of Agility Blessing on defeat").mods.at(0).stat == "AgilityBlessingSourceOffDummy");
    // Moving counts while the Config says the player moved recently (owner, 2026-10-27).
    CHECK(parseModLine("30% chance to gain Agility Blessing per 2 m you move").mods.at(0).stat == "AgilityBlessingSource");
    CHECK(parseModLine("Gains 1 stack(s) of Tenacity Blessing, Agility Blessing, and Focus Blessing in turn. Interval: 2s").mods.size() == 3);
    CHECK(parseModLine("Gain a Divine Blessing every 3s in the following order: Focus Blessing - Agility Blessing - Tenacity Blessing")
              .mods.size() == 3);
    // More sources: on hit and on Critical Strike count; Blocking, Barrier and taking hits do not. Mobility Skills count
    // with the Config's "used mobility skill recently" (owner, 2026-11-03).
    CHECK(parseModLine("+100% chance to gain 1 stack of Focus Blessing on hit").mods.at(0).stat == "FocusBlessingSource");
    CHECK(parseModLine("100% chance to gain Agility Blessing on Critical Strike").mods.at(0).stat == "AgilityBlessingSource");
    CHECK(parseModLine("+80% chance to gain 1 stack of Agility Blessing on Critical Strike. Interval: 0.1 s.").mods.at(0).stat ==
          "AgilityBlessingSource");
    const Mod mobility = parseModLine("Gains a stack Agility Blessing when using Mobility Skills").mods.at(0);
    CHECK(mobility.stat == "AgilityBlessingSource");
    REQUIRE(mobility.conditions.size() == 1);
    CHECK(mobility.conditions[0].flag == "used mobility skill recently");
    CHECK(parseModLine("Gains 1 stack(s) of Tenacity Blessing every 1 s if you have Blocked recently").mods.at(0).stat ==
          "TenacityBlessingSourceOffDummy");
    CHECK(parseModLine("Gains 1 stack(s) of Tenacity Blessing every 1 s when having Barrier").mods.at(0).stat ==
          "TenacityBlessingSourceOffDummy");
    CHECK(parseModLine("After taking a hit, gains 1 stack of Tenacity Blessing every 0.25 s for 2 s").mods.at(0).stat ==
          "TenacityBlessingSourceOffDummy");
    // Sources that need something else in the build.
    CHECK(parseModLine("+100% chance to gain a stack of Focus Blessing upon inflicting damage to a Frostbitten enemy. Interval: 0.1s")
              .mods.at(0).stat == "FocusBlessingSourceFrostbite");
    CHECK(parseModLine("Gains 1 stack(s) of Focus Blessing when Reaping").mods.at(0).stat == "FocusBlessingSourceReaping");
    CHECK(parseModLine("When casting a Curse, simultaneously apply 1 stack(s) of Tenacity Blessing").mods.at(0).stat ==
          "TenacityBlessingSourceCurse");
    CHECK(parseModLine("+20% chance for Non-Critical Strikes to grant 1 stack of Focus Blessing").mods.at(0).stat ==
          "FocusBlessingSourceNonCrit");
    CHECK(parseModLine("+30% for Non-Critical Strikes to grant 1 stack of any Blessing").mods.size() == 3);
    // A random Blessing: every type (owner).
    const ParseResult random = parseModLine("Gains 1 stack of random Blessing upon dealing damage. Interval: 1 s");
    REQUIRE(random.mods.size() == 3);
    CHECK(random.mods[1].stat == "AgilityBlessingSource");
    CHECK(parseModLine("Gains 3 stack(s) of a random Blessing when consuming Spell Burst").mods.at(2).stat ==
          "TenacityBlessingSourceSpellBurst");
}

TEST_CASE("Blessing sources carry their rate; consuming lines") {
    // Chance per trigger as the flag's value; trigger, interval and stacks per gain in the group.
    const ParseResult crit = parseModLine("+80% chance to gain 1 stack of Agility Blessing on Critical Strike. Interval: 0.1 s.");
    REQUIRE(crit.ok);
    CHECK(crit.mods.at(0).value == Approx(0.8));
    CHECK(crit.mods[0].group == "crit|0.1|1");
    CHECK(parseModLine("Gains a stack of Tenacity Blessing per 2 s while standing still").mods.at(0).group == "every 2|0|1");
    CHECK(parseModLine("Gains 1 stack of random Blessing upon dealing damage. Interval: 1 s").mods.at(0).group == "hit|1|0.333333");
    CHECK(parseModLine("+20% chance for Non-Critical Strikes to grant 1 stack of Focus Blessing").mods.at(0).group == "noncrit|0|1");
    // A source of unknown rate has no group.
    CHECK(parseModLine("Gains 1 stack(s) of Focus Blessing when Reaping").mods.at(0).group.empty());

    const ParseResult thunderclap = parseModLine("[Thunderclap] If you have Agility Blessing stacks when casting the Main Skill, "
                                                 "consumes 1 stack(s) of Agility Blessing to make that cast deal +35% additional "
                                                 "Lightning Damage");
    REQUIRE(thunderclap.ok);
    CHECK(thunderclap.mods.at(0).stat == "BlessingCastBonus");
    CHECK(thunderclap.mods[0].value == 35.0);
    CHECK(thunderclap.mods[0].group == "Agility|1");
    CHECK(thunderclap.mods[0].damageTypes == bit(DamageType::Lightning));
    CHECK(parseModLine("If the summoner has Tenacity Blessing stacks when casting this skill, consumes 1 stack of Tenacity "
                       "Blessing to make this cast deal +30% additional damage").mods.at(0).group == "Tenacity|1");
    const ParseResult waiting = parseModLine("Consumes all Agility Blessing every 8s. For each stack consumed, +5% additional "
                                             "damage in the next 8s");
    REQUIRE(waiting.ok);
    CHECK(waiting.mods.at(0).stat == "BlessingPeriodicConsume");
    CHECK(waiting.mods[0].group == "Agility|8");
}

TEST_CASE("Thea's trait lines and Blessing gear lines parse") {
    const char* lines[] = {
        "Click the Trait Skill to cast God's Boon",
        "God's Boon: Consumes all Focus Blessings to grant self God's Boon. Cooldown: 15 s",
        "+52% additional damage if God's Boon consumes max stacks of Focus Blessing. Lasts for 10 s",
        "Automatically try to use God's Boon when Focus Blessing is at max stacks",
        "+10% Skill Area for each stack of Focus Blessing consumed by God's Boon. Lasts for +10 s. Stacks up to 5 time(s)",
        "6.5% additional damage for each stack of Focus Blessing that God's Boon consumes. Lasts for 10 s. Stacks up to 5 time(s)",
        "+8% Double Damage Chance for each stack of Focus Blessing that God's Boon consumes. Lasts for 10 s. Stacks up to 8 time(s)",
        "Buffs gained from God's Boon can stack 1 additional time",
        "-25% additional Cooldown Recovery Speed for God's Boon",
        "Click the Trait Skill to use Divine Realm on the closest enemy for 8 s. Cooldown: 8 s",
        "3.8% additional damage for every stack of Blessing when the Divine Realm is active. Stacks up to 8 time(s)",
        "Converts all Tenacity Blessing to Agility Blessing when outside the Divine Realm",
        "The increase/decrease of max Agility Blessing stacks is also applied to Tenacity Blessing when you're within the Divine Realm.",
        "Every 0.4 s, Prepares Divine Realm. Prioritizes triggering Divine Realm on the nearest enemy",
        "0.75% additional Attack and Cast Speed for every stack of any Blessing owned when outside the Divine Realm, up to an additional +15%",
        "-1.8% additional damage taken for every stack of any blessing owned while within area of Divine Realm, up to -38%",
        "When in the Divine Realm, +45% additional damage to enemies in the Divine Realm",
        "+65% Attack and Cast Speed when outside the Divine Realm while the Divine Realm is active",
        "+25% additional damage to enemies in the Divine Realm",
        "Click the Trait Skill to inflict Desecration on the enemy with the highest rarity within 15m. Cooldown: 5s. Inflicts "
        "one-third of the max stacks each time (rounded up)",
        "If the Max Blessings Stacks are further increased when the max stacks of all Blessings are 0, converts the effects of their "
        "affixes into effects that increase Max Desecration Stacks. Desecration stacks up to 25 times",
        "Desecration only affects Elites",
        "Loses 2 stack(s) of Agility Blessing and gains Banquet when Agility Blessing reaches max stacks",
        "Triggers a Main Skill once every 0.5 s while having at least 20 Max Blessing Stack(s). The interval is affected by Cast Speed",
        "Replaces the Main Skill with Lv. 23 True Flame Immolation",
    };
    for (const char* line : lines) {
        INFO(line);
        CHECK(parseModLine(line).ok);
    }
    CHECK(parseModLine("Loses 2 stack(s) of Agility Blessing and gains Banquet when Agility Blessing reaches max stacks").mods.at(0).stat ==
          "BanquetLoss");
    CHECK(parseModLine("+8% Double Damage Chance for each stack of Focus Blessing that God's Boon consumes. Lasts for 10 s. "
                       "Stacks up to 8 time(s)").mods.at(0).group == "DoubleDamageChance|stack|10|8");
}

TEST_CASE("Valerie's Night Stroll's Blur lines parse") {
    const ParseResult refresh = parseModLine("Refreshes Blur upon gaining Blur. Interval: 1s");
    REQUIRE(refresh.ok);
    CHECK(refresh.mods.at(0).stat == "BlurRefreshInterval");
    CHECK(refresh.mods[0].value == 1.0);
    const ParseResult corroded = parseModLine("Refreshes Blur upon gaining Blur, Interval: 1s. +45% Blur Effect");
    REQUIRE(corroded.ok);
    REQUIRE(corroded.mods.size() == 2);
    CHECK(corroded.mods[1].stat == "BlurEffect");
    CHECK(corroded.mods[1].value == 45.0);
    const ParseResult after = parseModLine("+25% additional damage for 3 s after Blur ends");
    REQUIRE(after.ok);
    CHECK(after.mods.at(0).stat == "BlurEndDamage");
    CHECK(after.mods[0].group == "3");
    CHECK(parseModLine("Gains Blur for 1 s after losing Blur").mods.at(0).stat == "BlurRegainAfterLoss");
}

TEST_CASE("Block: chance lines parse, block triggers are inert (the dummy never attacks)") {
    const ParseResult dual = parseModLine("+18% Attack and Spell Block while Dual Wielding");
    REQUIRE(dual.ok);
    REQUIRE(dual.mods.size() == 2);
    CHECK(dual.mods[0].stat == "AttackBlock");
    CHECK(dual.mods[1].stat == "SpellBlock");
    CHECK(dual.mods[0].conditions.at(0).flag == "dual wielding");
    const ParseResult crosser = parseModLine("For every +3% Attack or Spell Block Chance, +2% additional damage, up to +90%");
    REQUIRE(crosser.ok);
    REQUIRE(crosser.mods.at(0).per);
    CHECK(crosser.mods[0].per->var == "attack or spell block chance");
    CHECK(crosser.mods[0].per->per == 3.0);
    CHECK(crosser.mods[0].per->limit == 90.0);
    const ParseResult sentry = parseModLine("+120% Attack Damage when Attack Block Chance is greater than 60%");
    REQUIRE(sentry.ok);
    CHECK(sentry.mods.at(0).conditions.at(0).var == "attack block chance");
    CHECK(sentry.mods[0].conditions[0].atLeast > 60.0);
    const ParseResult ronin = parseModLine("While Dual Wielding, -10% additional Attack Speed, -30% Attack Block Chance, and +55% "
                                           "additional Melee Damage");
    REQUIRE(ronin.ok);
    REQUIRE(ronin.mods.size() == 3);
    CHECK(ronin.mods[1].stat == "AttackBlock");
    CHECK(ronin.mods[1].value == -30.0);
    for (const Mod& mod : ronin.mods) CHECK(mod.conditions.at(0).flag == "dual wielding");
    for (const char* line : {"Counterattack triggered on Block", "Paralyze enemies Nearby when Blocking",
                             "You take 500 Secondary Physical Damage when Blocking"}) {
        INFO(line);
        const ParseResult r = parseModLine(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Physique is cosmetic and Fortitude defensive; a line's other parts still count") {
    for (const char* line : {"Enlarges Physique by 20%", "+10% Physique while the skill lasts",
                             "Gains a stack of Fortitude when using a Melee Skill", "+2 Max Fortitude Stacks"}) {
        INFO(line);
        const ParseResult r = parseModLine(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
    // The Physique part is passed over, the damage part is kept.
    const ParseResult mixed = parseModLine("-5% Physique and +8% additional damage");
    REQUIRE(mixed.ok);
    CHECK_FALSE(mixed.inert);
    REQUIRE(mixed.mods.size() == 1);
    CHECK(mixed.mods[0].stat == "Damage");
    CHECK(mixed.mods[0].value == 8.0);
}

TEST_CASE("Movement lines read the Config's standing still / moved recently switches") {
    CHECK(parseModLine("+20% Sentry Damage when moving").mods.at(0).conditions.at(0).flag == "moving while attacking");
    CHECK(parseModLine("+27% additional damage after moving for more than 2 s").mods.at(0).conditions.at(0).flag ==
          "moving while attacking");
    CHECK(parseModLine("+30% Attack Speed while standing still").mods.at(0).conditions.at(0).flag ==
          "standing still while attacking");
    const ParseResult recent = parseModLine("+3% additional damage for every 8 m of movement made recently. Stacks up to 4 times.");
    REQUIRE(recent.ok);
    REQUIRE(recent.mods.at(0).per);
    CHECK(recent.mods[0].per->var == "metres moved recently");
    CHECK(recent.mods[0].per->per == 8.0);
    CHECK(recent.mods[0].per->maxSteps == 4.0);
    CHECK_FALSE(parseModLine("+10% additional damage for every 10 m moved recently").ok);   // no cap to sit at
    // Thea's Prophecy of Truth (issue #7, tlidb /cn/ "上限 8 个"): up to 8 talents, not up to 8%.
    const ParseResult truth = parseModLine("+3% additional damage for each Legendary Medium Talent allocated, up to 8");
    REQUIRE(truth.ok);
    REQUIRE(truth.mods.at(0).per);
    CHECK(truth.mods[0].value == 3.0);
    CHECK(truth.mods[0].per->maxSteps == 8.0);
    CHECK_FALSE(truth.mods[0].per->limit);
    const ParseResult agility = parseModLine("50% chance to gain Agility Blessing per 6 m you move");
    REQUIRE(agility.ok);
    CHECK(agility.mods.at(0).stat == "AgilityBlessingSource");
    CHECK(agility.mods[0].conditions.at(0).flag == "moved recently");
    CHECK(parseModLine("+30% Movement Speed").mods.at(0).stat == "MovementSpeed");
    CHECK(parseModLine("+20% additional Movement Speed").mods.at(0).type == ModType::Additional);
    const ParseResult blur = parseModLine("100% chance to gain Blur per 5 m you move");
    REQUIRE(blur.ok);
    CHECK(blur.mods.at(0).stat == "BlurSource");
    CHECK(blur.mods[0].conditions.at(0).flag == "moved recently");
}

TEST_CASE("Enemy-count wordings share one value") {
    for (const char* v : {"enemy affected", "enemy within 8 m", "enemy in the area of effect",
                          "enemy inside Realm of Mercury", "enemy hit by the Projectiles fired by this skill"}) {
        INFO(v);
        CHECK(canonicalVar(v) == "enemy count");
    }
    CHECK(canonicalVar("enemy defeated recently") != "enemy count");
    // Nearby (6 m) and Proximity (4 m) have their own counts, none when the player stands further away (owner).
    CHECK(canonicalVar("enemy in Proximity") == "enemies in proximity");
    CHECK(canonicalVar("enemy nearby") == "enemies nearby");
}

TEST_CASE("Buffs gained when casting, Fervor Effect sentences, Tide switch") {
    const ParseResult impale = parseModLine("Gains a buff when casting this skill: +60% Skill Area and +40% additional Area Damage for 4 s");
    REQUIRE(impale.ok);
    REQUIRE_FALSE(impale.mods.empty());
    for (const Mod& m : impale.mods) CHECK(m.castBuffSeconds == 4.0);
    const ParseResult lucky = parseModLine("Gains a buff when casting this skill: Lucky Damage and +60% additional Max Damage for 4 s");
    REQUIRE(lucky.ok);
    REQUIRE(lucky.mods.size() == 2);
    CHECK(lucky.mods[0].stat == "LuckyDamage");
    const ParseResult dealt = parseModLine("Gains a buff when casting this skill: +50% additional damage dealt. Lasts 5 s");
    REQUIRE(dealt.ok);
    CHECK(dealt.mods.at(0).stat == "Damage");
    CHECK(dealt.mods[0].castBuffSeconds == 5.0);
    const ParseResult fervor = parseModLine("While having Fervor, +20% Knockback Chance and +9% additional damage on Critical Strike "
                                            "for the supported skill. This effect is affected by Fervor Effect");
    REQUIRE(fervor.ok);
    REQUIRE(fervor.mods.size() == 1);
    CHECK(fervor.mods[0].stat == "CritHitDamage");
    CHECK(fervor.mods[0].effectStat == "FervorEffect");
    CHECK(fervor.mods[0].conditions.at(0).flag == "fervor");
    const ParseResult tide = parseModLine("+10% Skill Area and +15% Skill Effect Duration when on the Tide");
    REQUIRE(tide.ok);
    REQUIRE(tide.mods.size() == 2);   // Skill Area is read too (Berserking Blade: Rampage)
    CHECK(tide.mods[0].stat == "SkillArea");
    CHECK(tide.mods[1].stat == "SkillEffectDuration");
    CHECK(tide.mods[1].conditions.at(0).flag == "on the tide");
}

TEST_CASE("Ice Cage reads with its cooldown line joined on") {
    const ParseResult cage = parseModLine("Focus energy to create an ice prison Near yourself and the Pact Holder, which debuffs "
                                          "Frostbitten enemies inside every second and makes them take +13% additional Cold "
                                          "Damage, up to 4 stacks, for 6s. Cooldown: 10s");
    REQUIRE(cage.ok);
    CHECK(cage.mods.at(0).stat == "IceCage");
    CHECK(cage.mods[0].value == 13.0);
    CHECK(cage.mods[0].group == "4|6|10");
}

TEST_CASE("Blessing stacks, max stack sharing and stack conditions") {
    const ParseResult own = parseModLine("Own 2 additional stacks of Tenacity Blessing");
    REQUIRE(own.ok);
    CHECK(own.mods.at(0).stat == "AdditionalTenacityBlessing");
    CHECK(own.mods[0].value == 2.0);
    CHECK(parseModLine("Bonuses to Max Stacks of Tenacity Blessing also apply to Focus Blessing").mods.at(0).stat ==
          "TenacityMaxBonusToFocus");
    CHECK(parseModLine("The biggest max stack bonus of Agility Blessing or Tenacity Blessing is also applied to the max stack "
                       "bonus of Focus Blessing").mods.at(0).stat == "BiggestMaxBonusToFocus");
    CHECK(parseModLine("Unable to gain Agility Blessing").mods.at(0).stat == "CannotGainAgilityBlessing");
    auto flagOf = [](const char* line) {
        const ParseResult r = parseModLine(line);
        REQUIRE(r.ok);
        return r.mods.at(0).conditions.at(0).flag;
    };
    CHECK(flagOf("+250 Fire Spell Critical Strike Rating when at max Tenacity Blessing") == "tenacity blessing at max");
    CHECK(flagOf("+240 Attack and Spell Critical Strike Rating when Agility Blessing reaches max stacks") == "agility blessing at max");
    CHECK(flagOf("Has Hasten when reaching Max Agility Blessing stacks") == "agility blessing at max");
    CHECK(flagOf("When having Agility Blessing, has Hasten") == "agility blessing active");
    CHECK(flagOf("+3% Attack Speed and Cast Speed when having Agility Blessing") == "agility blessing active");
    CHECK(flagOf("+13% additional damage if the max stacks of Focus Blessing is not lower than the stacks of other Blessings") ==
          "focus blessing max highest");
    const ParseResult will = parseModLine("+28% chance to deal Double Damage when any Blessing is at least at 6 stack(s)");
    REQUIRE(will.ok);
    CHECK(will.mods.at(0).conditions.at(0).var == "highest blessing");
    CHECK(will.mods[0].conditions[0].atLeast == 6.0);
}

TEST_CASE("Spell Ripple's core talent line") {
    ParseResult r = parseModLine("[Spell Ripple] Main Spell Skills on hit have a 50% chance to spawn a Pulse, dealing True Damage "
                                 "equal to 150% of Hit Damage. Interval: 0.03s");
    REQUIRE(r.ok);
    REQUIRE(r.mods.size() == 2);
    CHECK(r.mods[0].stat == "RippleChance");
    CHECK(r.mods[1].value == Approx(150));
}

TEST_CASE("Channelled stack lines") {
    auto stat = [](const char* line) {
        const ParseResult r = parseModLine(line);
        REQUIRE(r.ok);
        return std::pair{r.mods.at(0).stat, r.mods.at(0).value};
    };
    CHECK(stat("Max channeled stacks: 5") == std::pair{std::string("BaseMaxChanneledStacks"), 5.0});
    CHECK(stat("Channels up to 5 stacks.") == std::pair{std::string("BaseMaxChanneledStacks"), 5.0});
    CHECK(stat("+2 Max Channeled Stacks for the supported skill") == std::pair{std::string("MaxChanneledStacks"), 2.0});
    CHECK(stat("+2 to the Min Channeled Stacks for the supported skill") == std::pair{std::string("MinChanneledStacks"), 2.0});
    const ParseResult perMax = parseModLine("This skill 21.5 % additional damage for every +1 additional Max Channeled Stack(s)");
    REQUIRE(perMax.ok);
    CHECK(perMax.mods.at(0).per->var == "additional max channeled stacks");
    const ParseResult spent = parseModLine("+9% additional damage for every 1 s spent channeling, up to 3 time(s)");
    REQUIRE(spent.ok);
    CHECK(spent.mods.at(0).per->var == "seconds channeling");
    const ParseResult excess = parseModLine("+26% additional Channeled Skill Damage for every 1 excess stack of Min Channeled Stacks");
    REQUIRE(excess.ok);
    CHECK(excess.mods.at(0).per->var == "excess min channeled stacks");
    const ParseResult atLeast =
        parseModLine("+50% additional Channeled Skill Damage when there are at least 3 excess stack(s) of Min Channeled Stacks");
    REQUIRE(atLeast.ok);
    CHECK(atLeast.mods.at(0).conditions.at(0).var == "excess min channeled stacks");
    CHECK(atLeast.mods[0].conditions[0].atLeast == 3.0);
    CHECK(stat("This skill +20% Steep Strike chance.") == std::pair{std::string("SteepStrikeChance"), 20.0});
    CHECK(stat("The supported skill +40% Steep Strike chance.") == std::pair{std::string("SteepStrikeChance"), 40.0});
    // Shockwave counts the beam's explosions of the last 4 s, up to 20.
    const ParseResult shock = parseModLine("For every explosion generated by the supported skill recently, +2% additional "
                                           "Skill Area and +1.2% additional damage for this skill, up to 20 time(s)");
    REQUIRE(shock.ok);
    bool damage = false;
    for (const Mod& m : shock.mods)
        if (m.stat == "Damage") {
            damage = true;
            CHECK(m.per->var == "explosions recently");
            CHECK(m.per->maxSteps == 20.0);
        }
    CHECK(damage);
    for (const char* inert : {"Movement is not restricted when the skill is being channeled.",
                              "You can pass through enemies while channeling this skill",
                              "The character will be forced to move forward when channeling the skill."})
    {
        INFO(inert);
        CHECK(parseModLine(inert).inert);
    }
}

TEST_CASE("Several damage types: added damage and gained-as damage give each type the value") {
    ParseResult added = parseModLine("Adds 5 - 10 Cold, Fire, Lightning, and Physical Damage to Spells");
    REQUIRE(added.ok);
    REQUIRE(added.mods.size() == 8);
    DamageTypeMask types = 0;
    for (const Mod& m : added.mods) {
        CHECK(m.requiredTags == bit(SkillTag::Spell));
        CHECK(m.value == Approx(m.stat == "AddedDamageMin" ? 5 : 10));
        types |= m.damageTypes;
    }
    CHECK(types == (kElementalMask | bit(DamageType::Physical)));
    CHECK(parseModLine("Adds 5 - 10 Cold and Fire Damage to Spells").mods.size() == 4);

    ParseResult gained = parseModLine("Adds 10% of Physical Damage as Fire, Cold, and Lightning Damage");
    REQUIRE(gained.ok);
    REQUIRE(gained.mods.size() == 3);
    CHECK(gained.mods[0].group == "physical>fire");
    CHECK(gained.mods[2].group == "physical>lightning");
    CHECK(gained.mods[1].value == Approx(10));
}

TEST_CASE("Defence lines: resistances, Max Resistance, Block Ratio, Armor's non-Physical rate") {
    ParseResult r = parseModLine("+8% Elemental and Erosion Resistance");
    REQUIRE(r.ok);
    CHECK(r.mods.size() == 4);
    ParseResult max = parseModLine("+3% Max Cold Resistance");
    REQUIRE(max.ok);
    CHECK(max.mods[0].stat == "MaxColdResistance");
    CHECK(parseModLine("+5% Block Ratio Upper Limit").mods[0].stat == "MaxBlockRatio");
    CHECK(parseModLine("+12% Armor Effective Rate against non-Physical Damage").mods[0].stat == "ArmorNonPhysicalRate");
    // Minions' lines are not the player's: their mods need the Minion tag, which only troops' skills carry.
    const ParseResult minionLife = parseModLine("+26% Minion Max Life");
    REQUIRE(minionLife.ok);
    CHECK(minionLife.mods[0].stat == "MaxLife");
    CHECK((minionLife.mods[0].requiredTags & bit(SkillTag::Minion)) != 0);
}

TEST_CASE("Clear-cut wordings: gear crit, additional Skill Effect Duration, unarmed, card facts") {
    const ParseResult crit = parseModLine("+50 Critical Strike Rating for this gear");
    REQUIRE(crit.ok);
    CHECK(crit.mods.at(0).stat == "WeaponCritRating");
    CHECK(crit.mods.at(0).type == ModType::Base);
    const ParseResult duration = parseModLine("Additional -30% Skill Effect Duration");
    REQUIRE(duration.ok);
    CHECK(duration.mods.at(0).type == ModType::Additional);
    CHECK(duration.mods.at(0).value == Approx(-30.0));
    const ParseResult unarmed = parseModLine("+25% additional damage when unarmed");
    REQUIRE(unarmed.ok);
    CHECK(unarmed.mods.at(0).conditions.at(0).flag == "unarmed");
    for (const char* fact : {"Projectiles from this skill always Penetrate", "This skill fires 1 Projectile in its base state.",
                             "The Shotgun Effect falloff coefficient of this skill is 70%",
                             "Projectiles fired by the skill are not affected by Projectile Quantity bonuses."})
        CHECK(parseModLine(fact).inert);
}

TEST_CASE("Sealed Mana Compensation for a skill, a tag, or the supported skill") {
    ParseResult named = parseModLine("+20% Sealed Mana Compensation for Steadfast");
    REQUIRE(named.ok);
    CHECK(named.mods[0].stat == "SealedManaCompensationFor:steadfast");
    ParseResult tagged = parseModLine("+8% Sealed Mana Compensation for Aura Skills");
    REQUIRE(tagged.ok);
    CHECK(tagged.mods[0].requiredTags == bit(SkillTag::Aura));
    // Spirit Magus skills have no card tag: the "Summon ... Magus" skills, matched by name (owner).
    CHECK(parseModLine("+8% Sealed Mana Compensation for Spirit Magus Skills").mods.at(0).stat ==
          "SealedManaCompensationFor:spirit magus");
}

TEST_CASE("Passive Skill Level and guaranteed Critical Strikes") {
    ParseResult level = parseModLine("+2 Passive Skill Level");
    REQUIRE(level.ok);
    CHECK(level.mods[0].stat == "SkillLevel");
    CHECK(level.mods[0].requiredTags == bit(SkillTag::Passive));
    ParseResult crit = parseModLine("This skill is guaranteed to land Critical Strikes");
    REQUIRE(crit.ok);
    CHECK(crit.mods[0].stat == "GuaranteedCrit");
}

TEST_CASE("Sentry wordings") {
    ParseResult penalty = parseModLine("-50% non-Sentry Active Skill damage");
    REQUIRE(penalty.ok);
    REQUIRE(penalty.mods.size() == 1);
    CHECK(penalty.mods[0].stat == "Damage");
    REQUIRE(penalty.mods[0].conditions.size() == 1);
    CHECK(penalty.mods[0].conditions[0].flag == "non-sentry main skill");
    ParseResult both = parseModLine("+30% additional Sentry Damage, -50% non-Sentry Active Skill damage");
    REQUIRE(both.ok);
    CHECK(both.mods.size() == 2);
    ParseResult ms = parseModLine("Multistrikes deal 15% increasing damage for every 1 Sentry(ies) deployed by this skill");
    REQUIRE(ms.ok);
    CHECK(ms.mods.at(0).stat == "MultistrikeIncrement");
    REQUIRE(ms.mods[0].per.has_value());
    CHECK(ms.mods[0].per->var == "sentries");
    ParseResult curse = parseModLine("Enemies within 8m Nearby Sentries receive Lv. 20 Timid Curse");
    REQUIRE(curse.ok);
    CHECK(curse.mods.at(0).stat == "TriggeredSkill");
    CHECK(curse.mods[0].group == "timid");
    CHECK(parseModLine("+1 to Max Tangle Quantity for every +1 to Max Sentry Quantity").mods.at(0).per->var ==
          "max sentry quantity bonus");
    // Arrow Einherjar's buff: at max with every Sentry up; its shorter interval only fills it sooner.
    CHECK(parseModLine("Sentries placed by this skill gain 1 stack of buff every 1 s. Stacks up to 5 time(s)").mods.at(0).stat ==
          "SkillBuffMaxStacks");
    CHECK(parseModLine("-10% interval for every 1 Sentry(ies) placed by this skill").inert);
    CHECK(parseModLine("+60% additional damage for deployed Sentries when they Multistrike").mods.at(0).stat ==
          "MultistrikeExtraDamage");
}

TEST_CASE("Speeds and Double Damage for a kind of skill, Frail Effect, Defensive Skill Effect") {
    // Elementalist: both speeds, each only for Channeled skills.
    for (const char* line : {"+3% Attack and Cast Speed for Channeled Skills", "+3% channeled attack and cast speed"}) {
        ParseResult r = parseModLine(line);
        REQUIRE(r.ok);
        REQUIRE(r.mods.size() == 2);
        CHECK(r.mods[0].stat == "AttackSpeed");
        CHECK(r.mods[1].stat == "CastSpeed");
        CHECK(r.mods[0].requiredTags == bit(SkillTag::Channeled));
        CHECK(r.mods[1].requiredTags == bit(SkillTag::Channeled));
    }
    ParseResult melee = parseModLine("+5% Attack Speed for Melee Skills");
    REQUIRE(melee.ok);
    CHECK(melee.mods.at(0).stat == "AttackSpeed");
    CHECK(melee.mods[0].requiredTags == bit(SkillTag::Melee));
    // Crimson King and Fog Scorpion: Double Damage for Attack Skills.
    for (const char* line : {"+2% chance for Attack Skills to deal Double Damage", "Attack Skills: a +2% chance to deal Double Damage"}) {
        ParseResult r = parseModLine(line);
        REQUIRE(r.ok);
        CHECK(r.mods.at(0).stat == "DoubleDamageChance");
        CHECK(r.mods[0].value == 2.0);
        CHECK(r.mods[0].requiredTags == bit(SkillTag::Attack));
    }
    ParseResult frail = parseModLine("+40% Frail Effect");
    REQUIRE(frail.ok);
    CHECK(frail.mods.at(0).stat == "FrailEffect");
    CHECK(frail.mods[0].type == ModType::Increased);
    CHECK(parseModLine("+20% Defensive Skill Effect").inert);
}

TEST_CASE("Attack Focus's crit line and additional Aura Effect") {
    ParseResult focus = parseModLine("For every 10 Fervor Rating, the supported skill +3% Critical Strike Rating");
    REQUIRE(focus.ok);
    CHECK(focus.mods.at(0).stat == "CritRating");
    REQUIRE(focus.mods[0].per.has_value());
    CHECK(focus.mods[0].per->per == 10.0);
    ParseResult aura = parseModLine("The supported skill -17.9% additional Aura Effect");
    REQUIRE(aura.ok);
    CHECK(aura.mods.at(0).stat == "AuraEffect");
    CHECK(aura.mods[0].type == ModType::Additional);
    CHECK(parseModLine("421% Weapon Attack Damage").inert);
    // Resurrection Warcry's Weaken only lowers the damage you take.
    CHECK(parseModLine("Weakens Nearby enemies.").inert);
    CHECK(parseModLine("The effect is not affected by Warcry effects.").inert);
}

TEST_CASE("Rosa's build lines (owner, 2026-10-31)") {
    // Base Ailment Damage: Ignite, Wilt and Trauma.
    ParseResult ailment = parseModLine("Adds 10 - 10 Base Ailment Damage");
    REQUIRE(ailment.ok);
    CHECK(ailment.mods.size() == 6);
    CHECK(parseModLine("Law of Trinity").mods.at(0).stat == "TrinityMultiplier");
    CHECK(parseModLine("Law of Trinity").mods[0].value == 5.0);
    CHECK(parseModLine("Edict of Trinity").mods.at(0).value == 6.0);
    ParseResult mystic = parseModLine("Mystic Mercury gains an additional effect: +25% additional Elemental Damage");
    REQUIRE(mystic.ok);
    CHECK(mystic.mods.at(0).stat == "Damage");
    CHECK(mystic.effectStat == "MysticMercuryEffect");
    // A "while active" line is not one of Mystic Mercury's effects: it counts in full while it exists (owner, 2026-11-22).
    CHECK(parseModLine("While Mystic Mercury is active, +22% additional damage for Main-Hand Weapon").effectStat == "MysticMercuryActive");
    CHECK(parseModLine("Mystic Mercury still exists when it becomes Realm of Mercury and retains 40% effect").mods.at(0).value == 40.0);
    CHECK(parseModLine("While Mystic Mercury is active, using non-Channeled Attack Skills grants Mercury Pts").inert);
    CHECK(parseModLine("Gains 4 Mercury Pts upon defeating an enemy within Realm of Mercury").inert);
    ParseResult sanctuary = parseModLine("For every enemy inside Realm of Mercury, +6% additional Elemental Damage, up to +60% additional damage");
    REQUIRE(sanctuary.ok);
    CHECK(sanctuary.effectStat == "RealmOfMercuryEffect");
    CHECK(parseModLine("When inflicting Numbed, gains Baptism: Indolent for 8s").mods.at(0).stat == "MaxDamage");
    CHECK(parseModLine("When inflicting Ignite, gains Baptism: Rage for 8s").mods.at(0).stat == "CritHitDamage");
    // Precise: Cruelty's stacks: per stack, max and duration; the stacks held are worked out from the attack rate
    // (owner, 2026-11-09).
    const ParseResult cruelty =
        parseModLine("2.5% additional Aura Effect per stack of the buff for 8 s. Stacks up to 40 time(s) (Not affected by Aura Effects)");
    REQUIRE(cruelty.mods.size() == 3);
    CHECK(cruelty.mods[0].stat == "AuraBuffPerStack");
    CHECK(cruelty.mods[0].value == 2.5);
    CHECK(cruelty.mods[1].value == 40.0);
    CHECK(cruelty.mods[2].value == 8.0);
    const ParseResult gain = parseModLine(
        "Gains 1 stack(s) of buffs upon defeating an enemy. +40% chance to gain 5 stack(s) of buffs when hitting an Elite");
    REQUIRE(gain.mods.size() == 1);
    CHECK(gain.mods[0].stat == "AuraBuffGain");
    CHECK(gain.mods[0].value == Approx(2.0));
    CHECK(parseModLine("Triggers the supported skill upon starting to move. Interval: 0.1s").inert);
}

TEST_CASE("Berserking Blade's lines: Desperation, Rampage, Skill Area, Ghost Slaughter, proximity debuff (owner, 2026-10-31)") {
    ParseResult desperation =
        parseModLine("For every 5% Life lost, +3.2% additional damage for the supported skill, up to 45% additional damage");
    REQUIRE(desperation.ok);
    REQUIRE_FALSE(desperation.inert);
    CHECK(desperation.mods.at(0).stat == "Damage");
    CHECK(desperation.mods[0].per->var == "life lost");
    CHECK(desperation.mods[0].per->limit == 45.0);
    CHECK(parseModLine("+12% Skill Area").mods.at(0).stat == "SkillArea");
    CHECK(parseModLine("+12% additional Skill Area").mods.at(0).type == ModType::Additional);
    CHECK(parseModLine("29% of the bonuses and additional bonuses to Skill Area is also applied to the skill's additional "
                       "Steep Strike Damage")
              .mods.at(0)
              .stat == "SkillAreaToSteepStrike");
    ParseResult ghost = parseModLine("Fervor gains an additional base effect: +1% additional Attack and Ailment Damage for every 1 "
                                     "Fervor Rating");
    REQUIRE(ghost.ok);
    REQUIRE(ghost.mods.size() == 2);
    CHECK(ghost.mods[0].stat == "Damage");
    CHECK(ghost.mods[1].stat == "AilmentDamage");
    for (const Mod& m : ghost.mods) CHECK(m.per->var == "fervor rating");
    ParseResult ranger = parseModLine("+15% additional damage taken by enemies in Proximity");
    REQUIRE(ranger.ok);
    CHECK(ranger.mods.at(0).stat == "DamageTaken");
}

TEST_CASE("Wordings of stats the engine has: Warcry duration, Projectile crits, Proximity, Max type damage, off-hand slot") {
    const ParseResult warcry = parseModLine("7.5% Warcry Skill Effect Duration");
    REQUIRE(warcry.ok);
    CHECK(warcry.mods.at(0).stat == "SkillEffectDuration");
    CHECK(warcry.mods[0].requiredTags == bit(SkillTag::Warcry));
    CHECK(parseModLine("+4 to Projectile Quantity for this skill").mods.at(0).stat == "ProjectileQuantity");
    const ParseResult critDamage = parseModLine("+21% additional Projectile Skill Critical Strike Damage against Distant enemies");
    REQUIRE(critDamage.ok);
    CHECK(critDamage.mods.at(0).stat == "CritHitDamage");
    CHECK(critDamage.mods[0].requiredTags == bit(SkillTag::Projectile));
    const ParseResult onCrit = parseModLine("+16% additional damage on Projectile Critical Strike");
    REQUIRE(onCrit.ok);
    CHECK(onCrit.mods.at(0).stat == "CritHitDamage");
    CHECK(onCrit.mods[0].requiredTags == bit(SkillTag::Projectile));
    const ParseResult proximity = parseModLine("+15% additional Physical Damage against enemies in Proximity");
    REQUIRE(proximity.ok);
    CHECK(proximity.mods.at(0).damageTypes == bit(DamageType::Physical));
    CHECK(proximity.mods[0].conditions.at(0).negate);
    const ParseResult maxLightning = parseModLine("+14% additional Max Lightning Damage");
    REQUIRE(maxLightning.ok);
    CHECK(maxLightning.mods.at(0).stat == "MaxDamage");
    CHECK(maxLightning.mods[0].damageTypes == bit(DamageType::Lightning));
    const ParseResult offHand = parseModLine("+120% Lightning Damage when your off-hand weapon slot is empty");
    REQUIRE(offHand.ok);
    CHECK(offHand.mods.at(0).conditions.at(0).flag == "off-hand slot empty");
    // The dummy is never defeated.
    const ParseResult undefeated = parseModLine("+72% Area Damage if no enemies are defeated recently");
    REQUIRE(undefeated.ok);
    CHECK(undefeated.mods.at(0).conditions.empty());
}

TEST_CASE("Owner's answers, 2026-11-01: Triggered Skills, area center, Proximity falloff, ailment chance above 100%, slots") {
    const ParseResult triggered = parseModLine("+9% damage for Triggered Skills");
    REQUIRE(triggered.ok);
    CHECK(triggered.mods.at(0).conditions.at(0).flag == "skill triggered");
    const ParseResult center = parseModLine("Area Skills deal up to +32% additional damage to enemies at the center");
    REQUIRE(center.ok);
    CHECK(center.mods.at(0).type == ModType::Additional);
    CHECK(center.mods[0].requiredTags == bit(SkillTag::Area));
    const ParseResult falloff = parseModLine(
        "Deals up to +40% additional Attack Damage to enemies in proximity, and this damage reduces as the distance from the enemy grows");
    REQUIRE(falloff.ok);
    CHECK(falloff.mods.at(0).value == 40.0);
    CHECK(falloff.mods[0].conditions.at(0).negate);
    const ParseResult ignite = parseModLine("+3% additional Ignite Damage, up to +150% , for every +1% Ignite Chance above 100%");
    REQUIRE(ignite.ok);
    CHECK(ignite.mods.at(0).stat == "IgniteDamage");
    CHECK(ignite.mods[0].per->var == "ignite chance above 100");
    CHECK(ignite.mods[0].per->limit == 150.0);
    CHECK(parseModLine("85% of the Projectile Speed bonus is also applied to Projectile Damage").mods.at(0).stat ==
          "ProjectileSpeedToDamage");
    const ParseResult slot = parseModLine("When an Attack Skill is equipped in the second slot, +10% damage");
    REQUIRE(slot.ok);
    CHECK(slot.mods.at(0).conditions.at(0).flag == "attack skill in second slot");
}

TEST_CASE("Dual Kismet: Sun Slash's Blazing Sun is read as its tlidb effect") {
    const ParseResult sun = parseModLine("Gains Blazing Sun");
    const ParseResult spelled =
        parseModLine("+1% Slash-Strike Skill Area and +1% additional Steep Strike Damage for every +6% Steep Strike chance");
    REQUIRE(sun.ok);
    REQUIRE(spelled.ok);
    REQUIRE(sun.mods.size() == spelled.mods.size());
    const auto steep = std::find_if(sun.mods.begin(), sun.mods.end(), [](const Mod& m) { return m.stat == "SteepStrikeDamage"; });
    REQUIRE(steep != sun.mods.end());
    CHECK(steep->type == ModType::Additional);
    REQUIRE(steep->per.has_value());
    CHECK(steep->per->per == 6.0);
    // Its Slash-Strike Skill Area reaches Berserking Blade's Rampage (owner, 2026-11-01).
    const auto area = std::find_if(sun.mods.begin(), sun.mods.end(), [](const Mod& m) { return m.stat == "SkillArea"; });
    REQUIRE(area != sun.mods.end());
    CHECK(area->requiredTags == bit(SkillTag::SlashStrike));
    REQUIRE(area->per.has_value());
    CHECK(area->per->per == 6.0);
}

TEST_CASE("Mammoth follower Slash-Strike lines count the follower's own Steep Strikes and Sweep Slashes") {
    const ParseResult buff = parseModLine("+40% Frostbite Effect for nearby allies for 4 s when this skill launches a Steep Strike");
    REQUIRE(buff.ok);
    CHECK(buff.mods.at(0).stat == "FrostbiteEffect");
    CHECK(buff.mods[0].value == 40.0);
    CHECK_FALSE(buff.mods[0].per.has_value());
    const ParseResult sweep =
        parseModLine("- 5% Frostbite Effect for nearby allies for each Sweep Slash launched by this skill recently. Stacks up to 4 time(s)");
    REQUIRE(sweep.ok);
    CHECK(sweep.mods.at(0).value == -5.0);
    REQUIRE(sweep.mods[0].per.has_value());
    CHECK(sweep.mods[0].per->var == "follower sweep slashes recently");
    CHECK(sweep.mods[0].per->maxSteps == 4);
    const ParseResult steep = parseModLine(
        "+7% additional Steep Strike Damage (multiplies) for the Follower and nearby allies for each Steep Strike cast recently. Stacks up to 8 time(s)");
    REQUIRE(steep.ok);
    CHECK(steep.mods.at(0).stat == "SteepStrikeDamage");
    REQUIRE(steep.mods[0].per.has_value());
    CHECK(steep.mods[0].per->var == "follower steep strikes recently");
    CHECK(steep.mods[0].per->multiplies);
    CHECK(steep.mods[0].per->maxSteps == 8);
}

TEST_CASE("Skill Area for a kind of skill: Raging Warcry's Attack Skill Area for allies") {
    const ParseResult ally = parseModLine("+80% Attack Skill Area for allies");
    REQUIRE(ally.ok);
    REQUIRE_FALSE(ally.inert);
    CHECK(ally.mods.at(0).stat == "SkillArea");
    CHECK(ally.mods[0].requiredTags == bit(SkillTag::Attack));
    const ParseResult spell = parseModLine("+50% Spell Skill Area");
    REQUIRE(spell.ok);
    CHECK(spell.mods.at(0).requiredTags == bit(SkillTag::Spell));
}

// Coverage pass, 2026-11-03: lines the owner's dummy rules already settle (never defeated, never hits you, area and
// spread do nothing on one target, Penetrate / Jump / Return do nothing on one dummy, fought standing), defence and
// Pactspirit farming events.
TEST_CASE("Lines the dummy rules settle have no DPS effect") {
    for (const char* line : {
          "+100% additional damage for the explosions generated when the supported skill defeats an enemy",
          "+5% additional damage for the next Focus Skill triggered for each enemy defeated. Stacks up to 10 time(s)",
          "Gains 7 Focus Pts for each enemy defeated",
          "25% chance to gain Attack Aggression on defeat",
          "25% chance to gain Attack Aggression on defeat(Max Active Divinity: 1)",
          "+100% chance to gain Blur on defeat",
          "+100% chance to refresh Duration on defeat while the skill lasts",
          "-10% current Cooldown for this skill upon defeating an enemy. Interval: 0.2s",
          "After defeating enemies, Projectiles fired by this skill each have a 50% chance to fire 1 Projectile at up to 2 enemy(ies) within 8m",
          "For every +1 Max Frostbite Rating, 0.8% chance for the supported skill to trigger the supported skill upon defeating an enemy",
          "+1 Jump(s) for the skill when the supported skill defeats an enemy",
          "Loses 1 point(s) of Order on defeat",
          "The supported skill gains 7 Focus Pts upon defeating an enemy. Interval: 0.1 s",
          "When defeating an enemy, this skill spreads Serpent Bind from the enemy to other enemies within 5m",
          "When defeating the enemies, +20% chance to be triggered again where the enemy is; Each icy ring may only trigger once",
          "When the supported skill defeats an enemy, refreshes the supported skill's channeled stacks",
          "When the supported skill's Clones defeat an enemy, there is a 50% chance to cause an Explosion, dealing 80% Hit Damage",
          "+100% chance to gain Blur when evading",
          "+10% chance to be Traumatized when hit by a Cursed enemy",
          "+10% chance to Wilt when you are hit by a Cursed enemy",
          "+100% Vigilance Effect gained by the supported skill if damage was taken in the last 8 s",
          "Gains 1 stack(s) of buff for every 20% of Max Life lost to damage",
          "When hit while having at least 10 stack(s) of Agility Blessing, consumes 10 stack(s) of Agility Blessing instead of losing Deflection. Interval: 3 s",
          "Effects of Control Effects received +50%",
          "-30% Ignite Effect received",
          "-45% Numbed Effect received",
          "-45% Paralysis Effect received",
          "-100% Ignite Effect received",
          "Inflicts Trauma that deals 100 Damage on yourself on Critical Strike",
          "Takes 10 True Damage every 0.1s",
          "+180% Warcry Area",
          "-25% additional Explosion Area for the supported skill",
          "+10% base radius for each explosion",
          "+30% base radius for the explosions of the supported skill's Projectiles",
          "+50% Jump radius and tracking radius for the supported skill's Chain Lightnings",
          "+50% Mechanical Part Pick-Up Radius",
          "+9% Spread Radius for Combo Starter 2 for each time the supported skill casts a Combo Finisher recently. Stacks up to 5 time(s)",
          "+10% Turmoil Radius for each stack of Spell Burst consumed recently",
          "For each stack of debuff, +2% base radius for explosions generated by the supported skill",
          "When a Projectile of the supported skill hits, for every 1 Frostbite Rating the enemy has, 0.2% base radius for the generated explosion, stacking up to 100 time(s)",
          "When at Stage 3 or higher, +15% base radius for the skill",
          "The supported skill's Projectile and Explosion Area are larger and have a longer casting distance",
          "The supported skill's Falling Star area can move forward",
          "The Ice Spikes generated by the supported skill will no longer deviate",
          "The landing points of the supported skill's Projectiles are more focused after splitting",
          "While the buff is active, -15 ° Max Projectile Spreading Angle for the supported skill",
          "While the buff is active, -5 ° Projectile Spreading Angle for the supported skill",
          "The supported skill's Projectiles are guaranteed to aim at enemies",
          "The supported skill's Projectiles will aim at different targets in front of you",
          "Projectiles fired by this skill cannot Jump or Penetrate",
          "Projectiles fired by this skill cannot Penetrate, Jump, or Return",
          "Projectiles from this skill cannot return",
          "The Projectiles fired by this skill cannot return.",
          "Projectiles of this skill cannot Penetrate, Jump, Return, or Recall",
          "Secondary Moonblades launched by this skill cannot return or be Recalled",
          "Small Fireballs launched by this skill cannot return or be Recalled",
          "Projectiles fired by this skill always Penetrate",
          "Projectiles from the supported skill always Penetrate",
          "+1 Penetration for the small fireballs split off from this skill",
          "+2 Projectile Penetration(s) for the skill when having Fervor",
          "When Nether King: Projection reaches max stacks, Horizontal Projectiles always Penetrate targets",
          "While Stasis Vault is active, Projectile Skills supported by Clockwork Core always Penetrate",
          "While this is active, Projectile Skills supported by Clockwork Core always Penetrate",
          "Charges forward 3.5m. If the enemy is too far away, instead charges 6m",
          "Move forward 2.5m",
          "Jump forward 4m",
          "Blinks to an enemy when casting an Attack Skill. Interval: 0.5s",
          "After being teleported, all Spirit Magus will switch targets to the enemies with the highest Rarity within 5m.",
          "Moves in the target direction when casting Dark Gate",
          "The supported skill cannot change directions",
          "Gains immunity to Elemental Ailment for 4 s after casting the supported skill",
          "Gains immunity to Wilt and Trauma for 4 s after casting the supported skill",
          "Elemental Shield Absorption Rate: 100%",
          "Elemental Shield is restored 8s after it is broken",
          "You gain an Elemental Shield that absorbs up to 2500 Elemental Damage",
          "Creates a bastion centered on you. You take -20% additional damage from enemies outside the bastion",
          "Affected allies take -5% additional Elemental Damage while this skill lasts",
          "Potent Resistance : +5% Max Elemental and Erosion Resistances to affected allies while this skill lasts",
          "Blocking is not guaranteed",
          "When they differ, the higher one gains Lucky Block",
          "After revealing a Bounty Order, gains 2 chance(s) to refresh Bounty Orders",
          "During the Surgical Preparation phase, Surgical Instrument refresh attempts +2 (takes effect immediately after entering the Surgical Preparation phase)",
          "In the Paint phase of each round, you gain 2 Brushstroke Effect refresh attempt(s). (Only takes effect if you are carrying this Pactspirit)",
          "must be carried at all times in Shelley's Operating Theater)",
          "There is a 100% chance to gain 1 Torture Instrument refresh count(s) during the Warden's Duty phase",
          "When entering the first level of the Overrealm, there is a 24% chance for an additional Bottled Shadow to appear on the Contract Board",
          "When entering the Tarot Path, there is a 100% chance to gain 1 Additional Note of Arcana",
          "When Strumming, there is a 25% chance to buff all activated units, replicating their drops 1 additional time",
         }) {
        INFO(line);
        const ParseResult r = parseModLine(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
    // A defeat clause on a line with its own damage effect is not swallowed.
    CHECK_FALSE(parseModLine("+30% additional Attack Damage for the next Main Skill every 0.5 s. Refreshes the interval on defeat.").inert);
    CHECK_FALSE(parseModLine("+(17–20)% additional Channeled Skill Damage and Ailment Damage dealt by Channeled Skills for every Mobility Skill cast recently (multiplies). Stacks up to 4 time(s)").inert);
}

TEST_CASE("New wordings of Aggression, Jumps, Weaken, Paralysis and Frail") {
    CHECK(parseModLine("Has Spell Aggression").mods.at(0).stat == "GainSpellAggression");
    // Nether King's Divinity (2026-11-11: it was read as inert).
    CHECK(parseModLine("You and your Minions have Spell Aggression").mods.at(0).stat == "GainSpellAggression");
    CHECK(parseModLine("Gains Attack Aggression on hit").mods.at(0).stat == "GainAttackAggression");
    const ParseResult jumps = parseModLine("+1 Jumps for the skill");
    REQUIRE(jumps.ok);
    CHECK(jumps.mods.at(0).stat == "Jumps");
    CHECK(jumps.mods[0].value == 1.0);
    for (const char* line : {"The supported skill inflicts Weaken on hit",
                             "There is a +60% chance to inflict Weaken when the supported skill deals damage",
                             "There is a 100% chance to inflict Weaken on enemies within 10m of this unit when casting the supported skill"}) {
        INFO(line);
        CHECK(parseModLine(line).mods.at(0).stat == "InflictWeaken");
    }
    CHECK(parseModLine("This skill inflicts Paralysis on hit").mods.at(0).stat == "InflictParalysis");
    CHECK(parseModLine("Nearby enemies are Paralyzed").mods.at(0).stat == "InflictParalysis");
    CHECK(parseModLine("Inflicts Frail on the enemy when this skill deals damage").mods.at(0).stat == "InflictFrail");
}

TEST_CASE("A Memory Revival affix's hero restriction is a label") {
    CHECK(parseModLine("Hero Trait Exclusive: Scent Weaver Sage|Licorice Note").inert);
    CHECK(parseModLine("Hero Trait Exclusive: Frostfire Gemma").inert);
}

TEST_CASE("Prophet: Mind Blade's lines read the Wand or Tin Staff switch") {
    const ParseResult gain = parseModLine("Adds 30% Physical Damage as Cold Damage when not wielding a Wand or Tin Staff");
    REQUIRE(gain.ok);
    CHECK(gain.mods.at(0).stat == "GainAs");
    CHECK(gain.mods[0].group == "physical>cold");
    REQUIRE(gain.mods[0].conditions.size() == 1);
    CHECK(gain.mods[0].conditions[0].flag == "wielding a wand or tin staff");
    CHECK(gain.mods[0].conditions[0].negate);
    const ParseResult cold = parseModLine("+25% additional Cold Damage when wielding a Wand or Tin Staff");
    REQUIRE(cold.ok);
    REQUIRE(cold.mods.at(0).conditions.size() == 1);
    CHECK(cold.mods[0].conditions[0].flag == "wielding a wand or tin staff");
    CHECK_FALSE(cold.mods[0].conditions[0].negate);
}

TEST_CASE("A Spirit Magus' own Enhanced Skill and Ultimate damage has no effect on yours") {
    CHECK(parseModLine("+68% additional Spirit Magus Enhanced Skill Damage and Ailment Damage dealt by Enhanced Skills").mods.at(0).requiredTags &
          bit(SkillTag::Minion));
    // Scale of Original Sin (2026-11-07): the Magi's Ultimates, while two of your attributes are equal.
    const ParseResult equal = parseModLine("+53% additional Spirit Magus Ultimate Damage and Ailment Damage dealt by Ultimate when any two of "
                                           "Strength, Dexterity, and Intelligence are equal");
    REQUIRE(equal.ok);
    CHECK_FALSE(equal.inert);
    CHECK((equal.mods.at(0).requiredTags & bit(SkillTag::Ultimate)) != 0);
    CHECK(equal.mods.at(0).conditions.at(0).var == "two attributes equal");
}

TEST_CASE("Owner's rulings of 2026-11-03: the lines they settle") {
    auto stat = [](const char* line) {
        const ParseResult r = parseModLine(line);
        INFO(line << " -> " << r.error);
        REQUIRE(r.ok);
        REQUIRE_FALSE(r.inert);
        return r.mods.at(0);
    };
    auto inert = [](const char* line) {
        const ParseResult r = parseModLine(line);
        INFO(line << " -> " << r.error);
        CHECK(r.ok);
        CHECK(r.inert);
    };
    // 1. Moving and Mobility Skills: with their Config switches.
    CHECK(stat("Triggers Lv. 20 Fire Burst when using a Mobility Skill. Interval: 1 s").conditions.at(0).flag ==
          "used mobility skill recently");
    CHECK(stat("Triggers Lv. 30 Black Hole when moving. Interval: 1.5 s").conditions.at(0).flag == "moved recently");
    CHECK(stat("When moving, triggers a Lv. 30 Split Shot every 0.4s").conditions.at(0).flag == "moved recently");
    CHECK(stat("Gains a stack of Agility Blessing per 0.5 s when moving").conditions.at(0).flag == "moved recently");
    CHECK(stat("Every 1m moved adds +20% damage to the next auto used supported skill, up to +65% . During Multistrike, the "
               "bonus persists until the multistrike ends").value == Approx(65));
    inert("+30% Cooldown Recovery Speed for Mobility Skills");
    // 2. Returning Projectiles.
    CHECK(stat("After reaching their max range, Projectiles will return and travel an additional 75% of that distance, "
               "hitting the enemies on their path again").stat == "ReturningProjectiles");
    CHECK(stat("+80% additional Returning Projectile Damage").stat == "ReturningProjectileDamage");
    // 3. Beams: a count read only by the lines that read it.
    CHECK(stat("+2 Beams").value == Approx(2));
    CHECK(stat("+2 additional Beams for the supported Beam Skill").stat == "Beams");
    CHECK(stat("For every 1 Beam(s), this skill 21.5% additional damage").per->var == "additional beams");
    inert("Additionally generates a Beam that shoots in the opposite direction when channeling the supported skill");
    // 4. Synthetic Troops.
    CHECK(stat("Max Synthetic Troop Quantity +1").stat == "MaxSyntheticTroops");
    CHECK(stat("+1 to the initial Multistrike Count for Synthetic Troops").stat == "MultistrikeInitialCount");
    // 5. Blur sources.
    CHECK(stat("+75% chance to gain Blur when casting a Terra Skill").conditions.at(0).flag == "has terra skill");
    CHECK(stat("+50% chance to gain Blur when Reaping").stat == "BlurSourceReaping");
    CHECK(stat("Gains 5 points of Blur Rating for every 5 m of movement").conditions.at(0).flag == "moved recently");
    CHECK(stat("Grants Blur 0.5s after losing Blur").stat == "BlurRegainAfterLoss");
    CHECK(stat("Weaken Nearby enemies when Blur is removed").stat == "WeakenOnBlurEnd");
    // 6. Fervor Rating: gains are a source; losing it while the skill is unused never happens.
    CHECK(stat("Gains 3 points of Fervor Rating for Non-Critical Strikes").stat == "FervorSource");
    inert("If the supported skill is not used within 1 s, lose 10 Fervor Rating every 0.1s");
    const Mod building = stat("The supported skill +5% additional damage every 0.2 s when you have at least 50 Fervor Rating, "
                              "stacking up to 10 time(s)");
    CHECK(building.value == Approx(50));
    CHECK(building.conditions.at(0).atLeast == Approx(50));
    CHECK(stat("While having 100 Fervor Rating, +8% additional damage for the supported skill every time it is used. Stacks "
               "up to 6 time(s). The damage bonus is lost when Fervor Rating is lower than 50").value == Approx(48));
    // 7. Scorch in place of Ignite; a curse on you does nothing to the dummy.
    CHECK(stat("The Ignite inflicted is replaced with Scorch").stat == "ScorchIgnite");
    CHECK(stat("The inflicted Ignite is replaced with Scorch while having at least 10 stack(s) of Tenacity Blessing")
              .conditions.at(0).atLeast == Approx(10));
    CHECK(stat("Gaining Tenacity Blessing triggers Lv. 25 Scorch. Interval: 0.2 s").conditions.at(0).flag ==
          "gains tenacity blessing");
    inert("You are cursed with a Lv. 15 Scorch");
    // 8. Fixed values.
    CHECK(stat("Projectile Quantity is fixed at 1").stat == "BaseProjectilesFixed");
    inert("The time before Combo Sequence resets is fixed at 0.3s");
    // 9. Restrictions.
    CHECK(stat("Unable to inflict Ignite, Numbed, Wilt, and Trauma").stat == "CannotInflictIgnite");
    CHECK(stat("This skill cannot inflict Wilt").stat == "CannotInflictWilt");
    CHECK(stat("Unable to trigger Empower Skills").stat == "NoEmpowerSkills");
    inert("This skill cannot be triggered");
    // 13. Small ones: card cooldown labels, Elites, Wilt Duration, spreading.
    inert("Cooldown: 3s");
    inert("Cooldown: 3.3s. Unaffected by Charges");
    CHECK(stat("+4% additional damage for 6 s if there are Elites within the area").stat == "Damage");
    CHECK(stat("The supported skill +30% Aura Effect if there is an Elite within 10 m. Otherwise, -15% additional Aura Effect")
              .stat == "AuraEffect");
    CHECK(stat("+150% additional Wilt Duration if enemies' Wilt stacks are less than 30").group == "30");
    inert("When Ignite is inflicted, it spreads to enemies within 10m. Interval: 0.3s");
    CHECK(stat("When Ignite is inflicted, Ignite spreads and +60% additional Ignite Damage taken by Nearby enemies").stat ==
          "IgniteDamage");
}

TEST_CASE("Owner's answers of 2026-11-03: return, Legendary units, Stab In The Back") {
    auto one = [](const char* line) {
        const ParseResult r = parseModLine(line);
        INFO(line << " -> " << r.error);
        REQUIRE(r.ok);
        REQUIRE_FALSE(r.inert);
        return r.mods.at(0);
    };
    CHECK(one("Projectiles fired by this skill will return after reaching their max range").stat == "ReturningProjectiles");
    const Mod chance = one("14% chance for Attack Horizontal Projectiles to return");
    CHECK(chance.value == Approx(14));
    CHECK(chance.requiredTags == (bit(SkillTag::Attack) | bit(SkillTag::Horizontal) | bit(SkillTag::Projectile)));
    // Legendary is Elite here: the dummy is one.
    const Mod legendary = one("+30% Wilt Duration against Legendary enemy units");
    const Mod elite = one("+30% Wilt Duration against Elites");
    CHECK(legendary.stat == elite.stat);
    CHECK(legendary.conditions.size() == elite.conditions.size());
    const Mod stab = one("While Blur is active, loses Blur after casting a Main Skill, and +30% additional damage for that cast");
    CHECK(stab.stat == "StabInTheBack");
    CHECK(stab.requiredTags == bit(SkillTag::Main));
    CHECK(parseModLine("The beams fired by the skill can hit the same enemy.").inert);
    // Focus Effect, Focus Buff's "buff effect" and Focus Buff Effect: the Focus buff's own stat.
    CHECK(one("+20% Focus Effect").stat == "FocusEffect");
    CHECK(one("+55% buff effect for the supported skill").stat == "FocusEffect");
    CHECK(one("+30% Focus Buff Effect").stat == "FocusEffect");
}

TEST_CASE("Set 2 rulings: the lines they read (owner, 2026-11-03)") {
    auto one = [](const char* line) {
        const ParseResult r = parseModLine(line);
        INFO(line << " -> " << r.error);
        REQUIRE(r.ok);
        REQUIRE_FALSE(r.inert);
        return r.mods;
    };
    // S1: Focus.
    CHECK(one("+30 Focus Pts required to trigger the supported skill").at(0).stat == "FocusPtsRequired");
    CHECK(parseModLine("+30 Max Focus Pts for the supported skill").inert);
    CHECK(one("+40% additional Thunder Focus Damage").at(1).skillScope == "Precise: Thunder Focus");
    CHECK(one("For every 100 Focus Pts gained by the supported skill recently, +3.3% additional damage. Stacks up to 20 times")
              .at(0).per->var == "focus pts gained recently");
    CHECK(one("For every 10 Focus Pts consumed by the supported skill, +4% additional damage").at(0).per->var == "focus pts consumed");
    // S2: granted buffs.
    CHECK(one("Gains Lv. 20 Precise: Acuteness Focus Buff").at(0).stat == "GrantFocusBuff");
    CHECK(one("Has Lv. 20 Erosion Magus Origin of Spirit Magus Effect").at(0).group == "summon erosion magus");
    // S3: gear-granted supports.
    const Mod lonesome = one("If only 1 Ring is equipped, the Main Skill is supported by a Lv. 10 Added Cold Damage").at(0);
    CHECK(lonesome.stat == "SupportMainSkill");
    CHECK(lonesome.conditions.at(0).flag == "only 1 ring equipped");
    CHECK(one("The first 2 Passive Skill slots are supported by Lv. 40 Precise: Restrain").at(0).group == "first 2|precise: restrain");
    CHECK(one("Demolisher Skills are supported by Lv. 35 Quick Return.").at(0).requiredTags == bit(SkillTag::Demolisher));
    // S4: Triple Damage for Attack Skills with a two-handed weapon.
    const Mod triple = one("+5% chance to deal Triple Damage for Attack Skills when holding a Two-Handed Weapon").at(0);
    CHECK(triple.stat == "TripleDamageChance");
    CHECK(triple.conditions.at(0).flag == "holding a two-handed weapon");
    // S5: the attribute comparison.
    const auto belt = one("When Strength is greater than Dexterity, gains 25% - 60% of the added Flat Damage's value as Base Trauma Damage");
    CHECK(belt.at(0).group == "trauma");
    CHECK(belt.at(0).conditions.at(0).var == "strength over dexterity");
    CHECK(one("Gains 10% - 10% of the added Flat Damage's Base value as Ailment Damage").size() == 6);
    // S6: Blessings consumed.
    CHECK(one("Consumes 1 stack of Agility Blessing when casting an Attack Skill").at(0).stat == "BlessingConsumePerCast");
    CHECK(one("+50% Numbed Effect if Agility Blessing was consumed recently").at(0).conditions.at(0).flag ==
          "agility blessing consumed recently");
    // S7: the part each Terra canvas support names takes the bonus ("Area Damage": all of it).
    const std::string burst = "if Spell Burst is at max stacks, you can consume Spell Burst. +100% additional Hit Damage for ";
    CHECK(one(("When the supported skill drops Comets, " + burst + "this wave of Comets for each stack consumed").c_str()).at(0).group == "comet");
    CHECK(one(("When the supported skill erupts Fire Bombs, " + burst + "these Fire Bombs for each stack consumed").c_str()).at(0).group == "fire bomb");
    CHECK(one(("When the supported skill erupts Torrents, " + burst + "these Torrents for each stack consumed").c_str()).at(0).group == "torrent");
    CHECK(one(("When the supported skill generates Currents, " + burst + "this Thunderstrike for each stack consumed").c_str()).at(0).group == "thunderstrike");
    CHECK(one(("When the supported skill deals Area Damage, " + burst + "this Area Damage for each stack consumed").c_str()).at(0).group.empty());
    // S8: follower Origin mods.
    CHECK(one("Elemental Intensification : +12% Elemental Damage for this unit and nearby allies for 4s when this skill hits").at(0).stat ==
          "Damage");
    CHECK(one("The Follower and nearby allies gain Hasten for 4s when casting this skill").at(0).stat == "Hasten");
    CHECK(parseModLine("Steep Strikes from this skill affect 8 directions simultaneously").inert);
}

TEST_CASE("Spirit Magus lines (owner, 2026-11-04)") {
    // Ultimate damage reaches only the Ultimate (Full Bloom, Build.cpp).
    {
        const ParseResult r = parseModLine("+4% additional Spirit Magus Ultimate Damage and Ailment Damage dealt by Ultimate.");
        REQUIRE(r.ok);
        REQUIRE(r.mods.size() == 1);
        CHECK(r.mods[0].stat == "Damage");
        CHECK((r.mods[0].requiredTags & bit(SkillTag::Ultimate)) != 0);
    }
    auto one = [](const char* line) {
        const ParseResult r = parseModLine(line);
        INFO(line << " -> " << r.error);
        REQUIRE(r.ok);
        REQUIRE_FALSE(r.inert);
        return r.mods;
    };
    CHECK(one("+30% additional Spirit Magus Skill Damage").at(0).requiredTags == (bit(SkillTag::Minion) | bit(SkillTag::SpiritMagus)));
    CHECK(one("+(14–16)% additional Spirit Magus Enhanced Skill Damage and Ailment Damage dealt by Enhanced Skills").at(0).requiredTags & bit(SkillTag::EnhancedSkill));
    CHECK(one("+(3–4)% additional Spirit Magi Damage for every Spirit Magus you have").at(0).per->var == "spirit magi");
    CHECK(one("+30% chance for Spirit Magi to use an Enhanced Skill").at(0).stat == "EnhancedSkillChance");
    CHECK(one("When Minions summoned by the supported skill are at Stage 2 or higher, +15% chance to use an Enhanced Skill").at(0).conditions.at(0).var ==
          "spirit magus stage");
    CHECK(one("0.02% additional damage for every 1 point(s) of Growth Minions summoned by the supported skill have").at(0).per->var == "spirit magus growth");
    CHECK(one("When Minions summoned by the supported skill are at Stage 3 or higher and Empowered, 15.6% additional damage for them").at(0).stat ==
          "MagusEmpoweredDamage");
    CHECK(one("+1 to Max Summonable Minions for the supported skill").at(0).stat == "MaxSummonableMinions");
    CHECK(one("+60 initial Growth for Spirit Magi").at(0).stat == "MagusGrowth");
    CHECK(one("If you have recently moved more than (10–20) m, Spirit Magi +(36–60) initial Growth").at(0).conditions.at(0).flag == "moved recently");
    const auto perHundred = one("For every 100 Growth a Spirit Magus has, it deals +(16–18)% additional damage and -3% additional Attack and Cast Speed");
    CHECK(perHundred.at(0).per->per == 100.0);
    CHECK(perHundred.at(1).stat == "Speed");
    CHECK(one("+1 Spirit Magus Skill Level").at(0).requiredTags == bit(SkillTag::SpiritMagus));
    CHECK(parseModLine("Spirit Magus Skills can be equipped to Active Skill slots").inert);
}

TEST_CASE("Legendary lines of 2026-11-05") {
    const ParseResult only = parseModLine("You can only deal Cold Damage");
    REQUIRE(only.ok);
    CHECK_FALSE(only.inert);
    REQUIRE(only.mods.size() == 1);
    CHECK(only.mods[0].stat == "OnlyDealDamage");

    const ParseResult bird = parseModLine("If you have recently moved more than 60 m, +60% additional damage dealt by Mobility Skills");
    REQUIRE(bird.ok);
    REQUIRE(bird.mods.size() == 1);
    CHECK(bird.mods[0].value == Approx(60.0));
    CHECK((bird.mods[0].requiredTags & bit(SkillTag::Mobility)) != 0);
    REQUIRE(bird.mods[0].conditions.size() == 1);
    CHECK(bird.mods[0].conditions[0].flag == "moved recently");

    const ParseResult guy = parseModLine("All Spirit Magi +80 initial Growth, +10% Physique, and gain immunity to damage while Reconjuring");
    REQUIRE(guy.ok);
    REQUIRE(guy.mods.size() == 1);
    CHECK(guy.mods[0].stat == "MagusGrowth");
    CHECK(guy.mods[0].value == Approx(80.0));

    // Gear triggers: their own damage is not counted (owner, 2026-11-03).
    for (const char* line : {"Triggers Lv. 30 Groundshaker when inflicting Paralysis. Interval: 1.5s.",
                             "Triggers Lv. 30 Ice Shot if you have inflicted Frostbite recently. Interval: 0.3s."}) {
        const ParseResult r = parseModLine(line);
        REQUIRE(r.ok);
        REQUIRE_FALSE(r.mods.empty());
        CHECK(r.mods[0].stat == "TriggeredSkill");
    }
    CHECK(parseModLine("Inflicts Frostbites when dealing Cold Damage").ok);
    CHECK(parseModLine("Always Penetrates").inert);
    CHECK(parseModLine("+35% additional Returning Projectile Speed").inert);
}

TEST_CASE("Legendary lines read as no effect until 2026-11-05") {
    for (const char* line : {
             "When a Spell hit inflicts Fire Damage, -20% Cold, Lightning, and Erosion Resistance for the target for 3 s",
             "-2% Elemental Resistance for enemies when a Barrage Skill hits. Stacks up to 6 time(s). Lasts for 2 s",
             "Ignores Armor when an Elite is Nearby",
             "Additionally increases Ignited enemies' Fire Resistance by 150%",
             "Damage ignores enemy Fire Resistance when you are Ignited",
             "+20% additional Minion Damage at Max Bond stacks",
             "The damage of Minion Multistrikes increments by an additional 60%",
             "The Max Minion Quantity for each Synthetic Troop Skill is 1, but +45% additional Synthetic Troop Minion Damage for each Synthetic Troop Minion (multiplies)",
             "+50% additional damage for a Non-Main Synthetic Troop Skill for each empty Support Skill slot this skill has",
             "+6% Minion Multistrike chance",
             "Minions' Multistrikes deal 55% increasing damage(Max Active Divinity: 1)",
             "+1 to the initial Multistrike Count for Spirit Magi"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK_FALSE(r.inert);
        CHECK_FALSE(r.mods.empty());
    }
}

TEST_CASE("Divineshot magazine lines are read (owner, 2026-11-08)") {
    for (const char* line : {
             "Projectile Skills consume ammo", "+6 initial magazine capacity", "+6 initial Magazine Capacity",
             "Click the Trait Skill to reload the magazine. Base reloading time is 0.6 s", "Base reloading time is 0.8 s",
             "150% of the max bonus to Attack Speed or Cast Speed is also applied to Reload Speed",
             "Always auto-reload ammo, reloading 2 ammo each time. Reload Time: 0.6 s",
             "+2% Reload Speed for every 1% Projectile Speed", "2.5% Reload Speed for every 1% Projectile Speed",
             "+1 to Reload Quantity for every 70% Projectile Speed", "Always auto-reloading ammo; Reloading can be interrupted.",
             "For every +1 Projectile Quantity or +1 Split Quantity, +3 Magazine Capacity (excludes the Projectile Quantity and Split "
             "Quantity provided by the skill itself and linked Support Skills)",
             // Special Ammo and Magic Shot.
             "+30% chance to reload special ammo", "+20% chance to Reload Special Ammo. +20% Magic Shot Duration",
             "+47% additional damage dealt by this Projectile Skill if a Special Ammo is consumed",
             "50% chance to gain Magic Shot for 4 s when consuming a Special Ammo. Interval: 8 s.",
             "While Magic Shot is active, using or triggering Projectile Skills consume all ammo in the magazine",
             "+17% additional damage for every Special Ammo consumed",
             "31% of the increase/decrease on Attack and Cast Speed is also applied to reload chance of special ammo",
             "Reload Special Ammo slots in order",
             "While Magic Shot is active, for every Special Ammo consumed, extends Magic Shot's Duration by 0.1 s"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK_FALSE(r.inert);
    }
    // The magazine is always emptied, then reloaded: these add nothing.
    for (const char* line : {"Projectile Skills are unavailable while reloading",
                             "Projectile Skills can be cast while reloading, but will interrupt the reloading process",
                             "+2 Special Ammo slot(s)",
                             "+1 Special Ammo slot(s). These slots can be installed with Projectile-exclusive Magnificent and Noble Support Skills",
                             "Projectiles can Jump off the ground, but cannot Jump toward enemies they have hit before"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Divineshot Heat Up lines are read (owner, 2026-11-08)") {
    for (const char* line : {"+50% Heat Up Effect", "+30% additional Heat Up Effect", "Allows Blank Firing",
                             "While having ammo, for every ammo consumed, gains 1 stack of Heat Up",
                             "Forced to reload once Overheated has been active for 10 s",
                             "Starts with max stacks of Heat Up but does not reload ammo at the beginning",
                             "While active, Overheated can last without forcing reload",
                             "At Max Heat Up Stacks, enter Burning Red instead of Overheated"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK_FALSE(r.inert);
        CHECK(r.mods.at(0).conditions.empty());
    }
    // The per-stack lines are no longer passed over for their spread; Heat Up Effect scales them.
    for (const char* line : {"Heat Up: For every stack of Heat Up, +3% additional Projectile Skill Damage and 0.1 Projectile Max Deviation Angle",
                             "Heat Up: For every stack of Heat Up, 1.6% additional Projectile Skill Damage and 0.1 Projectile Max Deviation Angle",
                             "Heat Up gains an additional effect: For every stack of Heat Up, 0.4% additional Attack and Cast Speed"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        REQUIRE(r.ok);
        CHECK_FALSE(r.inert);
        CHECK(r.effectStat == "HeatUpEffect");
        REQUIRE(r.mods.at(0).per);
    }
    // Self-Imposed Shackles: a Config switch (owner, 2026-11-08). The stacks are SkillDps's "heat up stacks".
    const ParseResult shackles = parseModLine("+30% additional Heat Up Effect after stopping movement. Lasts 8s");
    REQUIRE(shackles.ok);
    CHECK(shackles.mods.at(0).stat == "HeatUpEffect");
    CHECK(shackles.mods.at(0).type == ModType::Additional);
    REQUIRE(shackles.mods.at(0).conditions.size() == 1);
    CHECK(shackles.mods.at(0).conditions[0].flag == "stopped movement recently");
    CHECK_FALSE(shackles.mods.at(0).conditions[0].negate);
    CHECK(parseModLine("Heat Up: For every stack of Heat Up, +3% additional Projectile Skill Damage and 0.1 Projectile Max Deviation Angle")
              .mods.at(0).per->var == "heat up stacks");
    for (const char* line : {"During Blank Firing, gains Overheated when casting a Projectile Skill",
                             "After reloading, loses all stacks of Heat Up and Overheated", "Reload immediately when Burning Red ends",
                             "Extends the duration of Burning Red by 5 s and restores 3% Max Life and Energy Shield when defeating an Elite"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Third time's a charm: Speed per 3 m moved recently, stacking 3 times, when you have Hasten") {
    const ParseResult r = parseModLine("When you have Hasten, +7% Attack Speed and Cast Speed for every 3m of movement made recently. "
                                       "Stacks up to 3 time(s)");
    REQUIRE(r.ok);
    REQUIRE(r.mods.size() == 2);
    for (const Mod& m : r.mods) {
        CHECK((m.stat == "AttackSpeed" || m.stat == "CastSpeed"));
        REQUIRE(m.per);
        CHECK(m.per->var == "metres moved recently");
        CHECK(m.per->per == Approx(3));
        bool hasten = false;
        for (const Condition& c : m.conditions) hasten = hasten || c.flag == "hasten";
        CHECK(hasten);
    }
}

TEST_CASE("Anger lines are read (owner, 2026-11-09)") {
    for (const char* line : {"When not in the Berserk state, each Melee Attack Skill generates 10 Rage",
                             "When not in the Berserk state, each stack of Melee Attack Skill channeled generates 5 Rage",
                             "Enter Berserk automatically at Max Rage", "While Berserk is active, 15 Rage is consumed per second",
                             "Attacks trigger Burst once on hit while Berserk is active. Cooldown: 0.3 s",
                             "3.7% additional Burst Damage per 1 levels", "1.5% Burst Cooldown Recovery Speed for every 10 Rage",
                             "Generates 40 Rage per second instead of consuming Rage while Berserk is active",
                             "When triggering Burst, consumes 4 Rage", "When Burst lands a Critical Strike, generates 3 Rage. Interval: 0.03 s",
                             "-80% additional damage for non-Burst skills", "+110% additional Burst Damage",
                             "110% of the bonus and additional bonus to Attack Speed is also applied to Burst's Cooldown Recovery Speed",
                             "+200% additional Burst Area", "For every +2% Skill Area, +1% additional Burst Damage, up to +90%"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK_FALSE(r.inert);
    }
    const ParseResult rage = parseModLine("0.22% additional damage and 0.1% Movement Speed for every 1 Rage you have");
    REQUIRE(rage.mods.at(0).per);
    CHECK(rage.mods.at(0).per->var == "rage");
    CHECK(parseModLine("+10% additional damage while Berserk is active").mods.at(0).conditions.at(0).flag == "berserk");
    const ParseResult tunnel = parseModLine("-80% additional damage for non-Burst skills");
    CHECK(tunnel.mods.at(0).conditions.at(0).flag == "burst skill");
    CHECK(tunnel.mods.at(0).conditions.at(0).negate);
    const ParseResult moon = parseModLine("1.5% Burst Cooldown Recovery Speed for every 10 Rage");
    CHECK(moon.mods.at(0).stat == "CooldownRecoverySpeed");
    REQUIRE(moon.mods.at(0).per);
    CHECK(moon.mods.at(0).per->per == Approx(10.0));
    CHECK_FALSE(moon.mods.at(0).per->exact);   // whole steps of Rage (CLAUDE.md)
    const ParseResult area = parseModLine("For every +2% Skill Area, +1% additional Burst Damage, up to +90%");
    REQUIRE(area.mods.at(0).per);
    CHECK_FALSE(area.mods.at(0).per->exact);   // whole 2% steps (owner, ruling 7)
    // "Spell Burst" stays its own thing.
    CHECK(parseModLine("+20% Spell Burst Charge Speed").mods.at(0).conditions.empty());
}

TEST_CASE("Vendetta's Sting lines are read (owner, 2026-11-08)") {
    for (const char* line : {"Gains Incisive after casting Vendetta", "100% of the bonuses to Skill Area is also applied to Vendetta, up to 200%",
                             "+25% additional Attack Damage for skills triggered by Vendetta",
                             "+20% Vendetta Skill Area. +10% additional Attack Damage for skills triggered by Vendetta",
                             "+333% additional Incisive Duration. +99% Incisive Effect",
                             "+40% Incisive Effect for each stack of Agility Blessing, stacking up to 10 time(s)",
                             "Incisive gains an additional base effect: Within 5 m, damage taken increases the closer you are to the enemy, up to "
                             "+5% additional damage taken at 2 m"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK_FALSE(r.inert);
    }
    const ParseResult moon = parseModLine("+20% Vendetta Skill Area. +10% additional Attack Damage for skills triggered by Vendetta");
    REQUIRE(moon.mods.size() == 2);
    CHECK(moon.mods[1].conditions.at(0).flag == "triggered by vendetta");
    // Twinblade Onslaught, Feline Fury and Regain (owner, 2026-11-08; questions 7-10).
    for (const char* line : {"No additional Attack Speed bonus is granted while Dual Wielding. Instead, +30% additional Attack Damage",
                             "No Attack Block Chance bonus is granted while Dual Wielding. Instead, converts 50% of Life Regain and Shield Regain to "
                             "Restoration Over Time",
                             "+150 Attack Critical Strike Rating when Dual Wielding the same type of weapons",
                             "+20% additional attack damage for Critical Strikes when Dual Wielding different types of weapons",
                             "For every 2% Effective Critical Strike Chance, Vendetta has a 1% chance to trigger Main Melee Attack Skill 1 additional time",
                             "For every 0.6% Excess Critical Strike Chance, 1% chance to +100% additional Attack Damage for skills triggered by Vendetta",
                             "+6% Life Regain", "+6% Energy Shield Regain", "+5% Life Regain and Energy Shield Regain",
                             "-10% additional Regain Interval", "+10% additional Life Regain Interval",
                             "Vendetta has no Cooldown when you have Hasten",
                             "When having Hasten, Vendetta has no Cooldown and Vendetta gains +20% additional Attack Speed",
                             "-80% additional damage for manually used Main Skills while Incisive is active",
                             "Skills triggered by Vendetta deal +90% additional damage to Elites while Endless Vendetta is active",
                             "For every 3 casts of Vendetta, generates 1 Phantom that casts Vendetta 1 additional time on a random target within 9m",
                             "+30% additional Phantom Damage"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK_FALSE(r.inert);
    }
    CHECK(parseModLine("+150 Attack Critical Strike Rating when Dual Wielding the same type of weapons").mods.at(0).conditions.at(0).flag ==
          "dual wielding the same type of weapons");
    const ParseResult different = parseModLine("+20% additional attack damage for Critical Strikes when Dual Wielding different types of weapons");
    CHECK(different.mods.at(0).stat == "CritHitDamage");
    CHECK(different.mods.at(0).conditions.at(0).flag == "dual wielding different types of weapons");
    const ParseResult agile = parseModLine("+40% Incisive Effect for each stack of Agility Blessing, stacking up to 10 time(s)");
    CHECK(agile.mods.at(0).stat == "IncisiveEffect");
    REQUIRE(agile.mods.at(0).per);
    CHECK(agile.mods.at(0).per->var == "agility blessing");
}

TEST_CASE("Escapist trait lines: picks and trait levels have no effect, Creative Genius and the bombs are read") {
    for (const char* line : {
             "+1 to Non-Base Hero Trait Level",
             "Bing's ingenious ideas allow him to possess more Traits. In addition to Base Traits, an additional Trait can be selected at each level threshold."}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
    // Blast Nova's bomb lines: read (the calculation is tested in test_build.cpp), or no effect on damage.
    for (const char* line : {
             "Continuously inflicts enemies within 10 m of the bomb with Paralysis and Slow",
             "When using a Non-channeling or Non-Sentry Main Attack Projectile Skill, throw 2 bombs instead",
             "There can be up to 10 undetonated bombs at the same time. Exceeding the limit will detonate the bomb that landed first",
             "Base Bomb Throwing Speed is 1 time per second.",
             "100% of the bonus and additional bonus to Attack Speed is also applied to Bomb Throwing Speed",
             "+20% additional Bomb Damage",
             "-27% additional Bomb Throwing Speed while moving",
             "+3% additional Bomb Damage for each bomb recently thrown, up to 27%",
             "40% chance to +2 Bomb Quantity when throwing Bombs",
             "4.5% additional damage for every bomb on the battlefield when the bombs detonate, up to +45% additional damage.",
             "+40% additional Bomb Throwing Speed",
             "The projectiles of bombs upon detonation will not be fired in all directions.",
             "+55% additional damage to enemies within 10 m around a bomb when it detonates",
             "[Bing's Big Bang Pack] When bombs deal damage, they can generate 3 additional Spare Bomb(s), with a chance equal to 35% of the bomb's Critical Strike Chance. -60% additional Spare Bomb Damage"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK_FALSE(r.inert);
    }
    for (const char* line : {
             "The bomb automatically detonates 1s after landing, firing Projectiles in all directions",
             "Cannot use Main Skills",
             "Automatically throws bombs at nearby enemies",
             "Bombs explode immediately after landing",
             "Bombs do not automatically explode when the upper limit is not reached",
             "Upon starting to move or stopping moving, detonates all bombs on the ground"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK(r.inert);
    }
    // Creative Genius's lines are read (the calculation is tested in test_build.cpp).
    for (const char* line : {
             "Effect of Whimsy Signal enhanced to: +85% additional Spell Damage taken",
             "When Whimsy Essence reaches 100, dealing Spell Damage to an enemy causes Inspiration Machines to use a Whimsy Explosion, inflicting Whimsy Signal on affected enemies",
             "When Ingenuity Essence reaches 100, clicking the Trait Skill causes Inspiration Machines to use Ingenuity Overload",
             "Whimsy Explosion spawns an energy field. Gains 1 stack of Whimsy for every 0.5s staying in the energy field. Stacks up to 8 time(s)",
             "Casting a Main Skill has a 40% chance to trigger Whimsy Explosion without consuming Whimsy Essence. Interval: 2.5 s",
             "Ingenuity Overload has a 45% chance to not consume Ingenuity Essence",
             "+20% Ingenuity Essence restoration per Max Spell Burst",
             "+15% Whimsy Essence Recovery Speed",
             "For every 2 Empower or Defensive Skill(s) affecting you, +1 Max Spell Burst. Stacks up to 3 time(s)",
             "When casting Ingenuity Overload, gains Buff Effect: +35% additional Spell Burst Charge Speed for 10s",
             "Summons 3 Contingency Inspiration Machines when casting Ingenuity Overload. Their Skill Interval: 0.4 s"}) {
        const ParseResult r = parseModLine(line);
        CAPTURE(line);
        CHECK(r.ok);
        CHECK_FALSE(r.inert);
    }
    CHECK(parseModLine("When Ingenuity Essence reaches 100, triggers Ingenuity Overload").inert);
    {
        const ParseResult genius = parseModLine(
            "[Genius Idea Generator] +2 to Whimsy Explosion Projectile Quantity, +100% Whimsy Effect, +40% Whimsy Signal Effect");
        CHECK(genius.ok);
        CHECK(genius.mods.size() == 2);
    }
}

TEST_CASE("Skill buff stacks keep their card's gain (the Dummy's Cold Start)") {
    for (const auto& [line, gain] : std::vector<std::pair<std::string, std::string>>{
             {"Gains 1 stack of buff when this skill hits. Lasts 4 s. Stacks up to 5 times", "hit"},
             {"While standing still, gains 1 stack of buff when using the supported skill. Stacks up to 6 time(s)", "use"},
             {"Sentries placed by this skill gain 1 stack of buff every 1 s. Stacks up to 5 time(s)", "1"}}) {
        const ParseResult p = parseModLine(line);
        REQUIRE(p.ok);
        REQUIRE(p.mods.size() == 1);
        CHECK(p.mods[0].stat == "SkillBuffMaxStacks");
        CHECK(p.mods[0].group == gain);
        CHECK(!p.mods[0].per);
    }
}

TEST_CASE("Coverage pass 2026-11-11: new wordings of modelled stats") {
    // Two and three skill tags after "for": every tag named (Archery Bond, Dual Kismet: Star-Chasing Arrow).
    const ParseResult as = parseModLine("+20% Attack Speed for Attack Projectile Skills");
    REQUIRE(as.ok);
    CHECK(as.mods[0].stat == "AttackSpeed");
    CHECK(as.mods[0].requiredTags == (bit(SkillTag::Attack) | bit(SkillTag::Projectile)));
    const ParseResult cs = parseModLine("+20% Cast Speed for Spell Projectile Skills");
    REQUIRE(cs.ok);
    CHECK(cs.mods[0].requiredTags == (bit(SkillTag::Spell) | bit(SkillTag::Projectile)));
    const ParseResult hp = parseModLine("+15% additional damage for Attack Horizontal Projectiles");
    REQUIRE(hp.ok);
    CHECK(hp.mods[0].type == ModType::Additional);
    CHECK(hp.mods[0].requiredTags == (bit(SkillTag::Attack) | bit(SkillTag::Horizontal) | bit(SkillTag::Projectile)));
    CHECK_FALSE(parseModLine("+20% Attack Speed for Supported Projectile Skills").ok);   // not every word a tag
    // In Proximity: as "against enemies in Proximity".
    const ParseResult prox = parseModLine("The supported skill deals -10% additional damage to enemies in proximity");
    REQUIRE(prox.ok);
    REQUIRE(prox.mods[0].conditions.size() == 1);
    CHECK(prox.mods[0].conditions[0].flag == "not in proximity of the enemy");
    CHECK(prox.mods[0].conditions[0].negate);
    // The worn weapon's switches.
    const ParseResult gun = parseModLine("+29% additional damage for the supported skill when using a gun");
    REQUIRE(gun.ok);
    REQUIRE(gun.mods[0].conditions.size() == 1);
    CHECK(gun.mods[0].conditions[0].flag == "wielding a gun");
    const ParseResult cannon = parseModLine("+24% additional damage for the supported skill when using a cannon");
    REQUIRE(cannon.ok);
    CHECK(cannon.mods[0].conditions[0].flag == "wielding a cannon");
    // A leading stat threshold.
    const ParseResult dex = parseModLine("When having at least 240 Dexterity, +44% additional damage for the supported skill");
    REQUIRE(dex.ok);
    REQUIRE(dex.mods[0].conditions.size() == 1);
    CHECK(dex.mods[0].conditions[0].var == "dexterity");
    CHECK(dex.mods[0].conditions[0].atLeast == 240.0);
    // "when it lands a Critical Strike" is damage on Critical Strike.
    const ParseResult crit = parseModLine("+35.5% additional damage for the supported skill when it lands a Critical Strike");
    REQUIRE(crit.ok);
    CHECK(crit.mods[0].stat == "CritHitDamage");
    CHECK(crit.mods[0].value == 35.5);
    // Curse limit.
    const ParseResult curse = parseModLine("You can inflict 1 additional Curse");
    REQUIRE(curse.ok);
    CHECK(curse.mods[0].stat == "MaxCurses");
    // Non-Erosion: each of Physical, Fire, Cold and Lightning.
    const ParseResult wraith = parseModLine("Adds 25% Non-Erosion Damage as Erosion Damage");
    REQUIRE(wraith.ok);
    REQUIRE(wraith.mods.size() == 4);
    for (const Mod& m : wraith.mods) CHECK(m.group.ends_with(">erosion"));
    CHECK(wraith.mods[0].group == "physical>erosion");
    // "and Adds" joins two lines; "Converts" without "of"; "when wielding a hammer" is the worn weapon's switch.
    const ParseResult wilt = parseModLine("+100% Wilt chance and Adds 5 - 5 Base Wilt Damage");
    REQUIRE(wilt.ok);
    REQUIRE(wilt.mods.size() == 3);
    CHECK(wilt.mods[0].stat == "AilmentChance");
    CHECK(wilt.mods[1].stat == "AilmentBaseMin");
    const ParseResult sweet = parseModLine("Converts 99% Fire Damage to Erosion Damage");
    REQUIRE(sweet.ok);
    CHECK(sweet.mods[0].stat == "ConvertDamage");
    CHECK(sweet.mods[0].group == "fire>erosion");
    const ParseResult hammer = parseModLine("+60% Demolisher Charge Restoration Speed when wielding a hammer");
    REQUIRE(hammer.ok);
    REQUIRE(hammer.mods[0].conditions.size() == 1);
    CHECK(hammer.mods[0].conditions[0].flag == "wielding a hammer");
    // Squiddle's "+1 to Max Spell Burst when having Squidnova"; Precise: Concentrated's Aura count.
    const ParseResult squid = parseModLine("+1 to Max Spell Burst when having Squidnova");
    REQUIRE(squid.ok);
    CHECK(squid.mods[0].stat == "MaxSpellBurst");
    REQUIRE(squid.mods[0].conditions.size() == 1);
    CHECK(squid.mods[0].conditions[0].flag == "squidnova");
    const ParseResult concentrated =
        parseModLine("The supported skill 40.5% Aura Effect when the character is affected by no more than 2 Auras");
    REQUIRE(concentrated.ok);
    CHECK(concentrated.mods[0].stat == "AuraEffect");
    REQUIRE(concentrated.mods[0].conditions.size() == 1);
    CHECK(concentrated.mods[0].conditions[0].var == "auras");
    CHECK(concentrated.mods[0].conditions[0].atLeast == 3.0);
    CHECK(concentrated.mods[0].conditions[0].negate);
    // A count running into another sentence is not a count; Hare's Agility's line has its own rule since the owner's
    // ruling (2026-12-04, Coverage Set 3 G12): at its 5 stacks while moving (test_build_damage.cpp).
    CHECK(parseModLine("+14% additional damage dealt to enemies in proximity for each stack of buff. +8% Attack Speed").mods.at(0).stat ==
          "Damage");
}

TEST_CASE("Support and skill card lines with no DPS effect on the dummy are recognised (2026-12-01)") {
    for (const char* line : {"#skillstone, 1894, affix#", "Click it again while casting to interrupt.",
                             "Cooldown cannot be reduced below 0.2s", "Thundercloud attacks up to 3 targets.",
                             "The supported skill can now only hit 1 enemy", "Summon Trog 2nd General:",
                             "-20% additional damage dealt by enemies outside the circle as the buff lasts",
                             "When there are no enemies within 8 m, the supported skill cannot consume Demolisher Charge"}) {
        const ParseResult r = parseModLine(line);
        INFO(line << ": " << r.error);
        CHECK(r.ok);
        CHECK(r.inert);
    }
}

TEST_CASE("Support wordings read onto existing rules (2026-12-01)") {
    auto one = [](const char* line) {
        const ParseResult r = parseModLine(line);
        INFO(line << ": " << r.error);
        REQUIRE(r.ok);
        REQUIRE(r.mods.size() == 1);
        return r.mods[0];
    };
    const Mod wave = one("The supported skill +20% damage increase per wave");
    CHECK(wave.stat == "BarrageWaveDamage");
    CHECK(wave.value == 20.0);
    const Mod demolisher = one("When the cast of the Supported Skill consumes Demolisher Charge, +45% additional damage for that cast");
    CHECK(demolisher.stat == "Damage");
    CHECK(demolisher.type == ModType::Additional);
    CHECK(demolisher.value == 45.0);
    REQUIRE(demolisher.conditions.size() == 1);
    CHECK(demolisher.conditions[0].flag == "consuming demolisher charge");
    const Mod frostbite = one("When a Projectile of the supported skill hits, for every 1 Frostbite Rating the enemy has, 0.3% additional damage, up to +30%");
    CHECK(frostbite.stat == "Damage");
    CHECK(frostbite.value == 0.3);
    REQUIRE(frostbite.per.has_value());
    CHECK(frostbite.per->limit.value_or(0.0) == 30.0);
    const Mod mana = one("+1% additional damage for the skill for every 100 Max Mana, up to +70%");
    REQUIRE(mana.per.has_value());
    CHECK(mana.per->var == "max mana");
    CHECK(mana.per->per == 100.0);
}

// GRosa2_Mana (2026-12-04): lines the keyword list in inertPatterns() used to pass over.
TEST_CASE("Mana per Intelligence, Keen Intellect's Defensive count and Phantom's levels parse") {
    const ParseResult perInt = parseModLine("+1 Mana per 6 Intelligence");
    REQUIRE(perInt.ok);
    REQUIRE_FALSE(perInt.inert);
    REQUIRE(perInt.mods.size() == 1);
    CHECK(perInt.mods[0].stat == "MaxMana");
    REQUIRE(perInt.mods[0].per.has_value());
    CHECK(perInt.mods[0].per->var == "intelligence");
    CHECK(perInt.mods[0].per->per == 6.0);
    const ParseResult defensive = parseModLine("For every Active Defensive Skill equipped, +13% additional Max Mana (multiplies)");
    REQUIRE(defensive.ok);
    REQUIRE_FALSE(defensive.inert);
    CHECK(defensive.mods[0].stat == "MaxMana");
    CHECK(defensive.mods[0].type == ModType::Additional);
    REQUIRE(defensive.mods[0].per.has_value());
    CHECK(defensive.mods[0].per->var == "active defensive skill equipped");
    CHECK(defensive.mods[0].per->multiplies);
    const ParseResult levels = parseModLine("For every 16% Life Sealed when at Full Mana, Main Skill's level +1");
    REQUIRE(levels.ok);
    REQUIRE_FALSE(levels.inert);
    CHECK(levels.mods[0].stat == "SkillLevel");
    REQUIRE(levels.mods[0].per.has_value());
    CHECK(levels.mods[0].per->var == "life sealed");
    CHECK(levels.mods[0].per->per == 16.0);
    REQUIRE(levels.mods[0].conditions.size() == 1);
    CHECK(levels.mods[0].conditions[0].flag == "full mana");
}
