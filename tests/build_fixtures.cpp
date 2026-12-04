// The build tests' shared helpers (declared in build_fixtures.h).
#include "build_fixtures.h"

using namespace tob;

namespace buildtest {

const GameData& gameData() {
    static const GameData data = GameData::load(TOB_DATA_DIR);
    return data;
}

nlohmann::json youga() {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/youga_ultimate_one.json");
    return nlohmann::json::parse(in);
}

// A friend's Youga 3 ("Myth"), transcribed from screenshots of the exact setup used in its dummy runs.
nlohmann::json youga3() {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/youga_myth_test.json");
    return nlohmann::json::parse(in);
}

// Lewis's Youga, transcribed from screenshots and the owner's answers for the setup used in its dummy run.
nlohmann::json youga3Lewis() {
    std::ifstream in(std::string(TOB_DATA_DIR) + "/builds/youga_lewis_test.json");
    return nlohmann::json::parse(in);
}

void describe(const SkillDpsResult& r) {
    for (const DpsFactor& f : r.factors) UNSCOPED_INFO(f.name << ": x" << f.value);
    UNSCOPED_INFO("casts/s " << r.castsPerSecond << ", hits/cast " << r.hitsPerCast << ", tangles " << r.tangles
                             << ", unfired " << r.unfiredBolts << ", DPS " << r.dps);
}

// A tiny game data set with one attack skill, so weapon tests do not depend on scraped data.
GameData attackData() {
    GameData d;
    d.boards = nlohmann::json::array();
    d.traits = nlohmann::json::array();
    d.alternateYouga = nlohmann::json::object();
    nlohmann::json levels = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        levels.push_back({{"level", i}, {"text", {"Deals 200% Weapon Attack Damage."}}});
    d.skills = {{"Test Strike", {{"name", "Test Strike"}, {"tags", {"Attack", "Melee", "Physical"}},
                                 {"stats", nlohmann::json::object()}, {"levels", levels}}}};
    // Shadow Strike skills: a plain one, and one with Wilt Spike's buff (+3% per stack, +1 Shadow at max).
    d.skills["Test Spike"] = {{"name", "Test Spike"}, {"tags", {"Attack", "Melee", "Physical", "Shadow Strike"}},
                              {"stats", nlohmann::json::object()}, {"levels", levels}};
    nlohmann::json buffed = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        buffed.push_back({{"level", i},
                          {"text", {"Deals 200% Weapon Attack Damage.",
                                    "Gains 1 stack of buff when this skill hits. Lasts 4 s. Stacks up to 5 times",
                                    "+3% additional Physical Damage (multiplies) for every stack of buffs",
                                    "Shadow Quantity +1 when buff reaches max stacks"}}});
    d.skills["Test Buff Spike"] = {{"name", "Test Buff Spike"}, {"tags", {"Attack", "Melee", "Physical", "Shadow Strike"}},
                                   {"stats", nlohmann::json::object()}, {"levels", buffed}};
    // Frost Spike's card (Physical here): a thrust, and 2 Icy Blades that bonuses do not add to.
    nlohmann::json blades = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        blades.push_back({{"level", i},
                          {"text", {"Thrust:", "Deals 200% Weapon Attack Damage.", "Icy Blade:", "Deals 200% Weapon Attack Damage.",
                                    "Fires 2 Projectiles in its base state",
                                    "+1 Projectile Quantity when this skill hits an enemy with at least 60 Frostbite Rating",
                                    "+10% additional damage when this skill hits an enemy with at least 30 Frostbite Rating",
                                    "This skill's Projectile Quantity is not affected by bonuses",
                                    "+8% additional Damage for every +1 Projectile Quantity of this skill"}}});
    d.skills["Test Frost Spike"] = {{"name", "Test Frost Spike"},
                                    {"tags", {"Attack", "Melee", "Projectile", "Physical", "Shadow Strike"}},
                                    {"stats", nlohmann::json::object()}, {"levels", blades}};
    // Rain of Arrows' card: a share of Projectile Speed bonuses as additional damage.
    nlohmann::json arrows = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        arrows.push_back({{"level", i},
                          {"text", {"Deals 200% Weapon Attack Damage.",
                                    "25% of bonuses to Projectile Speed for this skill (up to 200% ) also apply to this skill's "
                                    "additional damage"}}});
    d.skills["Test Arrows"] = {{"name", "Test Arrows"}, {"tags", {"Attack", "Projectile", "Physical"}},
                               {"stats", nlohmann::json::object()}, {"levels", arrows}};
    // An Attack Mobility Skill to weave in.
    d.skills["Test Leap"] = {{"name", "Test Leap"}, {"tags", {"Attack", "Mobility", "Melee", "Physical"}},
                             {"stats", nlohmann::json::object()}, {"levels", levels}};
    // Double Thrusts: "thrusts forward twice" in its description.
    nlohmann::json thrust = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        thrust.push_back({{"level", i}, {"text", {"Thrust:", "Deals 100% Weapon Attack Damage"}}});
    d.skills["Test Thrusts"] = {{"name", "Test Thrusts"}, {"tags", {"Attack", "Melee", "Physical", "Shadow Strike"}},
                                {"stats", nlohmann::json::object()}, {"levels", thrust},
                                {"description", {{"Casts the skill and thrusts forward twice, dealing 100% Weapon Attack Damage."},
                                                 {"Thrust:", "Deals 100% Weapon Attack Damage"}}}};
    nlohmann::json twoPart = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        twoPart.push_back({{"level", i},
                           {"text", {"Lance:", "Deals 300% Weapon Attack Damage.", "Blast:", "Deals 100% Weapon Attack Damage."}}});
    d.skills["Test Shot"] = {{"name", "Test Shot"}, {"tags", {"Attack", "Projectile"}},
                             {"stats", nlohmann::json::object()}, {"levels", twoPart}};
    nlohmann::json spell = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) spell.push_back({{"level", i}, {"text", {"Deals 100-100 Spell Cold Damage"}}});
    nlohmann::json erosion = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) erosion.push_back({{"level", i}, {"text", {"Deals 100-100 Spell Erosion Damage"}}});
    d.skills["Test Rot"] = {{"name", "Test Rot"}, {"tags", {"Spell", "Erosion"}},
                            {"stats", {{"Cast Speed", "2"}}}, {"levels", erosion}};
    nlohmann::json ranged = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) ranged.push_back({{"level", i}, {"text", {"Deals 0-300 Spell Lightning Damage"}}});
    d.skills["Test Spark"] = {{"name", "Test Spark"}, {"tags", {"Spell", "Lightning"}},
                              {"stats", {{"Cast Speed", "1"}}}, {"levels", ranged}};
    // True Flame Immolation (in-game tooltip, owner): no level table below 20.
    d.skills["True Flame Immolation"] = {
        {"name", "True Flame Immolation"}, {"tags", {"Spell", "Cold"}}, {"stats", nlohmann::json::object()},
        {"granted_by", "Immolating World"},
        {"levels", {{{"level", 20},
                     {"text", {"Deals 233-233 Spell Cold Damage for each stack of Focus Blessing or Tenacity Blessing consumed",
                               "For every 1% Cooldown Recovery Speed, grants Focus Blessing and Tenacity Blessing with 2.5% "
                               "Max Stacks after this skill is cast",
                               "Converts 100% of this skill's Cold Damage to Fire Damage"}}}}}};
    // Cold Pulse (Gemma's Frostbitten Heart; owner's dummy tests): as in skills_owner.json.
    d.skills["Cold Pulse"] = {{"name", "Cold Pulse"}, {"tags", {"Spell", "Cold", "Area", "Elemental"}},
                              {"stats", nlohmann::json::object()}, {"granted_by", "Frostbitten Heart"},
                              {"levels", {{{"level", 20}, {"text", {"Deals 200-200 Spell Cold Damage"}}}}}};
    nlohmann::json timid = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) timid.push_back({{"level", i}, {"text", {"+39% additional Hit Damage taken by Cursed enemies"}}});
    d.skills["Timid"] = {{"name", "Timid"}, {"tags", {"Spell", "Curse"}}, {"stats", nlohmann::json::object()}, {"levels", timid}};
    nlohmann::json hex = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) hex.push_back({{"level", i}, {"text", {"+20% additional Hit Damage taken by Cursed enemies"}}});
    // A Synthetic Troop Module and three of its affixes (tlidb hover text).
    d.skills["Module: Test Captain"] = {{"name", "Module: Test Captain"}, {"tags", {"Spell", "Summon", "Synthetic Troop"}},
                                        {"stats", nlohmann::json::object()}, {"levels", nlohmann::json::array()}};
    d.skills["Module: Test Squad"] = {{"name", "Module: Test Squad"}, {"tags", {"Spell", "Summon", "Synthetic Troop"}},
                                      {"stats", nlohmann::json::object()}, {"levels", nlohmann::json::array()},
                                      {"description", {{"Summons 1 Test Squad", "This skill summons up to 4 Minions"}}}};
    d.moduleAffixes = {
        {"Agile Protocol", {{"id", 772000026}, {"ultimate_only", false},
                            {"lines", {"Minions summoned by this skill grant +30% Attack and Cast Speed to you and allies"}}}},
        {"Cold Protocol", {{"id", 772000011}, {"ultimate_only", false},
                           {"lines", {"Inflicts Cold Infiltration when Minions summoned by this skill deal Cold Damage"}}}},
        {"Critical Strike Program", {{"id", 772000006}, {"ultimate_only", false},
                                     {"lines", {"+100% Critical Strike Rating and +50% Critical Strike Damage for Minions "
                                                "summoned by this skill"}}}}};
    d.skills["Test Hex"] = {{"name", "Test Hex"}, {"tags", {"Spell", "Curse"}}, {"stats", nlohmann::json::object()}, {"levels", hex}};
    // An Elixir skill and a Sage-like trait tree: a Basic Scent Bottle in the second slot and two Ingredients.
    nlohmann::json elixir = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        elixir.push_back({{"level", i},
                          {"text", {"Casts this skill and gains an Elixir Effect:", "+10% additional damage", "Lasts for 3s",
                                    "Defeating enemies can increase the Charging Progress of this skill. At 15 Charging "
                                    "Progress, gains 1 Charge."}}});
    d.skills["Test Elixir"] = {{"name", "Test Elixir"}, {"tags", {"Persistent", "Elixir"}},
                               {"stats", {{"Cooldown", "0.5 s"}}}, {"levels", elixir}};
    d.traits.push_back(
        {{"slug", "Test_Sage"},
         {"nodes",
          {{{"name", "Test Note"},
            {"levels",
             {{{"level", 1},
               {"affix", {"Obtain a Basic Scent Bottle, which can be used to concoct Elixir Skills. The second Active Skill "
                          "slot is treated as the Basic Scent Bottle"}},
               {"server_affix", nlohmann::json::array()},
               {"ingredients",
                {{{"kind", "Damage Ingredient"}, {"name", "Scattered Spore"},
                  {"text", "This skill gains an additional base effect: +5% additional damage taken by enemies within 15m "
                           "when casting this skill. Stacks up to 2 times. Lasts for 8s"}},
                 {{"kind", "Functional Ingredient"}, {"name", "Husk"},
                  {"text", "This skill gains 5 Charging Progress on Critical Strike. Interval: 0.5 s (not affected by the "
                           "effects of Elixir Skills)"}}}}}}}}}}});
    d.skills["Test Bolt"] = {{"name", "Test Bolt"}, {"tags", {"Spell", "Cold"}},
                             {"stats", {{"Cast Speed", "2"}, {"Main Stat", "Intelligence"}}}, {"levels", spell}};
    // A canvas support whose tag grant is on its card only (Chromatic Shot: Condensed Cold and its forms).
    d.skills["Test Condensed Fire (Noble)"] = {
        {"name", "Test Condensed Fire (Noble)"}, {"tags", {"Support", "Fire"}},
        {"description", {{"Supports Test Bolt", "The supported skill gains the Fire Tag"},
                         {"Converts 100% of the supported skill's Physical Damage to Fire Damage"}}},
        {"levels", nlohmann::json::array()}};
    // Terra skills: a ground one (Frost Terra) and an eruption one (Fallen Star).
    nlohmann::json ground = nlohmann::json::array(), star = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) {
        ground.push_back({{"level", i},
                          {"text", {"Test Terra:", "Test Terra lasts for 6s", "Deals 100 Persistent Cold damage every second for 2s.",
                                    "+26% additional damage for the skill for every Terra Charge consumed",
                                    "The maximum stacks of Terra Charge are 1", "Gain 1 stack of Terra Charge per 0.5s",
                                    "This skill's max base Terra quantity is 1."}}});
        star.push_back({{"level", i},
                        {"text", {"Comet:", "Deals 100-100 Spell Physical Damage",
                                  "80% of the damage increase per Barrage Wave of this skill is also applied to Comet's Hit Damage",
                                  "+26% additional damage for the skill for every Terra Charge consumed",
                                  "Rains down a wave of Comets every 0.8s. This interval is affected by Cast Speed",
                                  "Each wave rains down 3 Comet(s)", "This skill's Shotgun Effect falloff coefficient is 70%",
                                  "The maximum stacks of Terra Charge are 1", "Gain 1 stack of Terra Charge per 0.5s",
                                  "This skill's max base Terra quantity is 1."}}});
    }
    d.skills["Test Terra"] = {{"name", "Test Terra"}, {"tags", {"Spell", "Cold", "Area", "Persistent", "Terra"}},
                              {"stats", nlohmann::json::object()}, {"levels", ground}};
    d.skills["Test Star"] = {{"name", "Test Star"}, {"tags", {"Spell", "Physical", "Area", "Persistent", "Terra", "Barrage"}},
                             {"stats", nlohmann::json::object()}, {"levels", star}};
    // Flame Jet, Storm Field, Nether Grasp and Voltaic Ripple shapes.
    nlohmann::json jet = nlohmann::json::array(), field = nlohmann::json::array(), grasp = nlohmann::json::array(),
                   ripple = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i) {
        jet.push_back({{"level", i},
                       {"text", {"Fire Terra Eruption:", "Deals 10-10 Spell Fire Damage.", "Fire Bomb:",
                                 "Deals 100-100 Spell Fire Damage.",
                                 "Erupts 2 Fire Bomb(s) every 0.5s. This interval is affected by Cast Speed"}}});
        field.push_back({{"level", i},
                         {"text", {"Currents Generation Interval: 1s (affected by Cast Speed)", "Currents:",
                                   "Deals 100-100 Spell Lightning Damage", "Thunderstrike:", "Deals 200-200 Spell Lightning Damage",
                                   "Additional Hit Damage Boost per Target Hit by Currents: 3%. Stacks up to 8 time(s)"}}});
        grasp.push_back({{"level", i},
                         {"text", {"Deals 100 Persistent Erosion Damage every second for 2s",
                                   "Creates a Nether Grasp to hit enemies every 0.5s, dealing 37-37 Spell Erosion Damage and "
                                   "Reverse Knocking Back enemies toward the central area of Nether Terra"}}});
        ripple.push_back({{"level", i},
                          {"text", {"Deals 100 Persistent Lightning Damage per second for 2s. This damage changes randomly "
                                    "between 50% and 150%."}}});
    }
    for (const auto& [name, tags, rows] :
         {std::tuple{"Test Jet", nlohmann::json{"Spell", "Fire", "Area", "Persistent", "Terra"}, jet},
          std::tuple{"Test Field", nlohmann::json{"Spell", "Lightning", "Area", "Persistent", "Terra"}, field},
          std::tuple{"Test Grasp", nlohmann::json{"Spell", "Erosion", "Area", "Persistent", "Terra"}, grasp},
          std::tuple{"Test Ripple", nlohmann::json{"Spell", "Lightning", "Area", "Persistent", "Terra"}, ripple}})
        d.skills[name] = {{"name", name}, {"tags", tags}, {"stats", nlohmann::json::object()}, {"levels", rows}};
    // Channelled skills: one keeps its stacks, a Beam spends them at max.
    nlohmann::json channel = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        channel.push_back({{"level", i}, {"text", {"Deals 100-100 Spell Cold Damage", "Channels up to 5 stacks.",
                                                   "+10% additional damage per channeled stack"}}});
    d.skills["Test Channel"] = {{"name", "Test Channel"}, {"tags", {"Spell", "Cold", "Channeled"}},
                                {"stats", {{"Cast Speed", "2"}}}, {"levels", channel}};
    d.skills["Test Beam"] = {{"name", "Test Beam"}, {"tags", {"Spell", "Cold", "Channeled", "Beam"}},
                             {"stats", {{"Cast Speed", "2"}}}, {"levels", channel}};
    // Slash-Strike (tlidb manual): Sweep Slash, or Steep Strike at the Steep Strike chance.
    nlohmann::json slash = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        slash.push_back({{"level", i}, {"text", {"Sweep Slash:", "Deals 100% Weapon Attack Damage.", "Steep Strike:",
                                                 "Deals 300% Weapon Attack Damage.", "This skill +20% Steep Strike chance."}}});
    d.skills["Test Slash"] = {{"name", "Test Slash"}, {"tags", {"Attack", "Melee", "Area", "Physical", "Slash-Strike"}},
                              {"stats", nlohmann::json::object()}, {"levels", slash}};
    // Whirlwind (owner): sweeps every round; at max it spends its stacks with the Steep Strike chance.
    nlohmann::json whirl = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        whirl.push_back({{"level", i}, {"text", {"Sweep Slash:", "Deals 100% Weapon Attack Damage.", "Steep Strike:",
                                                 "Deals 400% Weapon Attack Damage.", "This skill +20% Steep Strike chance.",
                                                 "Max channeled stacks: 5", "+10% additional damage per channeled stack"}}});
    // Released channels (owner): rounds, then a release; Demolisher Charge every 3 s.
    auto card = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    d.skills["Savage Charge"] = {{"name", "Savage Charge"}, {"tags", {"Attack", "Melee", "Physical", "Demolisher", "Channeled"}},
                                 {"stats", nlohmann::json::object()},
                                 {"levels", card({"Charge:", "Deals 100% Weapon Attack Damage.", "Savage Strike:",
                                                  "Deals 600% Weapon Attack Damage.",
                                                  "When consuming Demolisher Charge, this skill deals +90% additional Hit Damage.",
                                                  "The skill gains Demolisher Charge once every 3s.", "Max channeled stacks: 5."})}};
    d.skills["Charged Pummel"] = {{"name", "Charged Pummel"}, {"tags", {"Attack", "Melee", "Physical", "Demolisher", "Channeled"}},
                                  {"stats", nlohmann::json::object()},
                                  {"levels", card({"Pummel:", "Deals 400% Weapon Attack Damage.",
                                                   "When consuming Demolisher Charge, 70% additional Hit Damage for the Pummel per channeled stacks.",
                                                   "Electric Field:", "Deals 30% Weapon Attack Damage.",
                                                   "The skill gains Demolisher Charge once every 3s.", "Max channeled stacks: 5"})}};
    d.skills["Inexhaustible Barrage"] = {{"name", "Inexhaustible Barrage"}, {"tags", {"Attack", "Projectile", "Physical", "Channeled", "Barrage"}},
                                         {"stats", nlohmann::json::object()},
                                         {"levels", card({"Inexhaustible Barrage:", "Deals 100% Weapon Attack Damage.",
                                                          "Projectile Quantity of this skill +5", "Channels up to 5 stacks."})}};
    // Projectile counts (owner, 2026-10-27).
    auto shot = [&](const char* name, std::vector<std::string> text) {
        d.skills[name] = {{"name", name}, {"tags", {"Attack", "Projectile", "Horizontal", "Physical"}},
                          {"stats", nlohmann::json::object()}, {"levels", card(text)}};
    };
    shot("Test Arrow", {"Deals 100% Weapon Attack Damage.", "The skill fires 1 Projectile in its base state."});
    // A Ranged one (Sweeping Fury's "Main Ranged Horizontal Projectile Skills").
    d.skills["Test Ranged Arrow"] = {{"name", "Test Ranged Arrow"}, {"tags", {"Attack", "Ranged", "Projectile", "Horizontal", "Physical"}},
                                     {"stats", nlohmann::json::object()},
                                     {"levels", card({"Deals 100% Weapon Attack Damage.", "The skill fires 1 Projectile in its base state."})}};
    shot("Test Volley", {"Deals 100% Weapon Attack Damage.", "The skill fires 1 Projectile in its base state.",
                         "This skill's Shotgun Effect falloff coefficient is 70%"});
    // As Corrosive Throw's card (issue #8): a falloff, but its projectiles cannot hit the same enemy.
    shot("Test Throw", {"Deals 100% Weapon Attack Damage.", "The skill fires 1 Projectile in its base state.",
                        "In general, the Projectiles shot by this skill cannot hit the same enemy.",
                        "The skill's Shotgun Effect falloff coefficient is 87%."});
    shot("Test Spikes", {"Deals 100% Weapon Attack Damage.", "Fires 2 Projectiles in its base state",
                         "This skill's Projectile Quantity is not affected by bonuses",
                         "The Shotgun Effect falloff coefficient of this skill is 50%"});
    // Channelled spells with their own hit rates or at-max parts (owner, 2026-10-27).
    auto spellCard = [&](const char* name, std::vector<std::string> tags, std::vector<std::string> text) {
        d.skills[name] = {{"name", name}, {"tags", tags}, {"stats", {{"Cast Speed", "2"}, {"Main Stat", "Intelligence"}}},
                          {"levels", card(text)}};
    };
    spellCard("Thundercloud", {"Spell", "Lightning", "Channeled"}, {"Thundercloud:", "Deals 100-100 Spell Lightning Damage.",
                                                                    "Channels up to 5 stacks."});
    spellCard("Ring of Blades", {"Spell", "Cold", "Channeled", "Projectile"},
              {"Ring of Blades:", "Deals 100-100 Spell Cold Damage", "Max channeled stacks: 5"});
    spellCard("Howling Gale", {"Spell", "Cold", "Channeled"},
              {"Howling Gale:", "Deals 100-100 Spell Cold Damage.", "Max Channeled Stacks: 5"});
    spellCard("Scorching Beam", {"Spell", "Fire", "Channeled", "Beam"},
              {"Fire Beam:", "Deals 100-100 Spell Fire Damage.", "Fire Explosion:", "Deals 300-300 Spell Fire Damage.",
               "Channels up to 5 stacks."});
    spellCard("Icebound Beam", {"Spell", "Cold", "Channeled", "Projectile", "Beam"},
              {"Cold Beam:", "Deals 100-100 Spell Cold Damage.", "Icy Blade:", "Deals 300-300 Spell Cold Damage.",
               "Projectile Quantity of this skill +1", "Channels up to 5 stacks.",
               "The skill's Shotgun Effect falloff coefficient is 65%."});
    // Damage over time skills (owner, 2026-10-27): one refreshed instance, constant on the dummy.
    spellCard("Test Drain", {"Spell", "Erosion", "Channeled", "Persistent"},
              {"Link:", "Deals 100 Persistent Erosion Damage every second", "Channels up to 5 stacks."});
    spellCard("Test Wither Beam", {"Spell", "Erosion", "Channeled", "Persistent", "Beam"},
              {"Test Wither Beam:", "Deals 100 Spell Erosion Damage every second", "Lasts for 2s", "Reaping:",
               "Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time.", "Channels up to 5 stacks."});
    spellCard("Test Slow Wither Beam", {"Spell", "Erosion", "Channeled", "Persistent", "Beam"},
              {"Test Slow Wither Beam:", "Deals 100 Spell Erosion Damage every second", "Reaping:",
               "Reaps enemies within the Beam Area, dealing 0.5s of Damage Over Time.", "Cooldown: 5s.",
               "Channels up to 5 stacks."});
    d.skills["Whirlwind"] = {{"name", "Whirlwind"},
                             {"tags", {"Attack", "Melee", "Area", "Channeled", "Physical", "Slash-Strike"}},
                             {"stats", nlohmann::json::object()}, {"levels", whirl}};
    nlohmann::json combo = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        combo.push_back({{"level", i},
                         {"text", {"Combo Starter 1:", "Deals 200% Weapon Attack Damage",
                                   "Combo Starter 2:", "Deals 50% Weapon Attack Damage", "Deals 4 hit(s) of damage in total",
                                   "-50% additional Attack Speed for the Combo Starter 2 of this skill",
                                   "Combo Finisher:", "Deals 100% Weapon Attack Damage.",
                                   "Deals an additional hit of damage for every Combo Point consumed, up to 4 additional hit(s)",
                                   "+30% Combo Finisher Amplification for this skill",
                                   "-25% additional damage when this skill is triggered"}}});
    d.skills["Test Combo"] = {{"name", "Test Combo"}, {"tags", {"Attack", "Melee", "Physical", "Combo"}},
                              {"stats", nlohmann::json::object()}, {"levels", combo}};
    nlohmann::json clones = nlohmann::json::array();
    for (int i = 1; i <= 20; ++i)
        clones.push_back({{"level", i},
                          {"text", {"Combo Starter 1:", "Deals 100% Weapon Attack Damage", "On hit, inflicts Mark to the enemy",
                                    "Combo Starter 2:", "Deals 100% Weapon Attack Damage",
                                    "Combo Finisher:", "Deals 100% Weapon Attack Damage",
                                    "Generates 1 additional Clone for every Combo Point consumed, up to 4 Clone(s)",
                                    "The falloff coefficient of the Clones' Shotgun Effect is 70%"}}});
    d.skills["Test Clones"] = {{"name", "Test Clones"}, {"tags", {"Attack", "Melee", "Physical", "Combo"}},
                               {"stats", nlohmann::json::object()}, {"levels", clones}};
    // Aim's card (tlidb): an Empower Skill whose Euphoria buffs the caster.
    auto table = [](std::vector<std::string> text) {
        nlohmann::json rows = nlohmann::json::array();
        for (int i = 1; i <= 20; ++i) rows.push_back({{"level", i}, {"text", text}});
        return rows;
    };
    d.skills["Test Aim"] = {{"name", "Test Aim"}, {"tags", {"Spell", "Persistent", "Empower"}},
                            {"stats", {{"Cooldown", "10 s"}}},
                            {"levels", table({"Casts the skill and gains Euphoria:",
                                              "+35% additional damage for Projectile and Beam Skills",
                                              "+35% additional Ailment Damage for Projectile and Beam Skills",
                                              "-16% Attack and Cast Speed while this skill lasts. This effect is not affected by the effects of Empower Skills",
                                              "Lasts 6s."})}};
    d.skills["Test Mass Effect"] = {{"name", "Test Mass Effect"}, {"tags", {"Support", "Empower"}},
                                    {"levels", table({"Supports Empower Skills.", "+1 Max Charges for the supported skill",
                                                      "+20% effect for the supported skill for every +1 Charge, up to +60%"})}};
    d.skills["Test Battle"] = {{"name", "Test Battle"}, {"tags", {"Support", "Empower"}},
                               {"levels", table({"The supported skill +10% Effect every time it is cast, stacking up to 3 time(s)"})}};
    // Summon Thunder Magus' Origin, and Precise: Superpower.
    d.skills["Test Magus"] = {{"name", "Test Magus"}, {"tags", {"Spell", "Summon", "Lightning"}},
                              {"levels", table({"Summons 1 Thunder Magus.", "Origin of Spirit Magus:",
                                                "Gains Origin of Thunder: +6% additional Attack and Cast Speed and 8.25% additional damage to the summoner"})}};
    d.skills["Test Troop"] = {{"name", "Test Troop"}, {"tags", {"Spell", "Summon", "Physical", "Synthetic Troop"}},
                              {"levels", table({"Summons 1 Synthetic Troop."})}};
    d.skills["Test Periodic Burst"] = {{"name", "Test Periodic Burst"}, {"tags", {"Support", "Mobility"}},
                                       {"levels", table({"Support Mobility Skills.",
                                                         "Gains a stack of buff when using the supported skill every 6s: +30 % "
                                                         "Attack and Cast Speed after using a Mobility Skill",
                                                         "The buff lasts 2s"})}};
    d.skills["Test Superpower"] = {{"name", "Test Superpower"}, {"tags", {"Summon", "Support"}},
                                   {"levels", table({"+52% Origin of Spirit Magus effect for the supported skill"})}};
    return d;
}

nlohmann::json attackBuild(bool offHand, bool conspire) {
    nlohmann::json skill = nlohmann::json::object();
    skill["name"] = "Test Strike";
    nlohmann::json b = nlohmann::json::object();
    b["skills"]["main"] = "Test Strike";
    b["skills"]["active"] = nlohmann::json::array({skill});
    b["items"] = {{{"slot", "Main Hand"}, {"name", "Test Axe"},
                   {"lines", {"100 - 100 Physical Damage", "500 Critical Strike Rating", "1.5 Attack Speed",
                              "Adds 20 - 20 Physical Damage to the gear", "+100% Gear Physical Damage",
                              "+20% gear Attack Speed", "+50% Critical Strike Rating for this gear"}}}};
    if (offHand)
        b["items"].push_back({{"slot", "Off Hand"}, {"name", "Test Dagger"},
                              {"lines", {"50 - 50 Physical Damage", "500 Critical Strike Rating", "1.0 Attack Speed"}}});
    if (conspire) b["items"].push_back({{"slot", "Gloves"}, {"name", "Demons' Touch"}, {"lines", {"Conspire"}}});
    return b;
}

SkillDpsResult withLines(std::initializer_list<const char*> lines) {
    nlohmann::json build = attackBuild(false, false);
    nlohmann::json gloves = {{"slot", "Gloves"}, {"name", "Test Gloves"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) gloves["lines"].push_back(l);
    build["items"].push_back(gloves);
    return calculateMainSkillDps(loadBuild(attackData(), build));
}

double ailmentDps(const SkillDpsResult& r, const std::string& name) {
    for (const AilmentDps& a : r.ailments)
        if (a.name == name) return a.dps;
    return 0.0;
}

// The given main skill with extra ring lines and config vars.
SkillDpsResult skillWith(const std::string& skill, std::initializer_list<const char*> lines,
                         const nlohmann::json& vars) {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = skill;
    build["skills"]["active"][0]["name"] = skill;
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) ring["lines"].push_back(l);
    build["items"].push_back(ring);
    if (!vars.empty()) build["config"]["vars"] = vars;
    return calculateMainSkillDps(loadBuild(attackData(), build));
}

// Test Bolt with Test Elixir in the second slot (the Scent Bottle with the Test_Sage trait) and Timid in the third.
SkillDpsResult elixirWith(std::initializer_list<const char*> lines, const nlohmann::json& ingredients, bool sage,
                          bool curse) {
    nlohmann::json build = attackBuild(false, false);
    build["skills"]["main"] = "Test Bolt";
    build["skills"]["active"] = {{{"name", "Test Bolt"}}, {{"name", "Test Elixir"}, {"ingredients", ingredients}}};
    if (curse) build["skills"]["active"].push_back({{"name", "Timid"}});
    if (sage) build["traits"] = {{"tree", "Test_Sage"}, {"nodes", {{{"name", "Test Note"}, {"level", 1}}}}};
    nlohmann::json ring = {{"slot", "Ring 1"}, {"name", "Test Ring"}, {"lines", nlohmann::json::array()}};
    for (const char* l : lines) ring["lines"].push_back(l);
    build["items"].push_back(ring);
    return calculateMainSkillDps(loadBuild(attackData(), build));
}

// attackData() with the Seething Silhouette trait tree (Berserker Rehan), its lines as tlidb has them.
tob::GameData seethingSilhouetteData() {
    tob::GameData data = attackData();
    auto node = [](const char* name, std::vector<std::string> affix) {
        return nlohmann::json{{"name", name}, {"levels", {{{"level", 1}, {"affix", affix}, {"server_affix", nlohmann::json::array()}}}}};
    };
    data.traits.push_back(
        {{"slug", "Seething_Silhouette"},
         {"nodes",
          {node("Seething Silhouette",
                {"When not in the Berserk state, each Melee Attack Skill generates 10 Rage", "+1% Attack Speed for every 5 Rage",
                 "Enter Berserk automatically at Max Rage", "+20% Movement Speed while Berserk is active",
                 "Gains bonuses twice the Max Rage while Berserk is active", "While Berserk is active, 10 Rage is consumed per second",
                 "Casting Melee Attack Skills no longer generates Rage and consumes 10 points of Rage instead while Berserk is active. The mode "
                 "ends when Rage runs out",
                 "+45% Skill Area while Berserk is active", "+34% additional damage while Berserk is active", "Artificial Moon:",
                 "+1% chance to deal Double Damage every 5 points of Rage you have"}),
           node("Ritual of Offering", {"Own Seething Spirit", "Seething Spirit will always exist and attack automatically while Berserk is active",
                                       "You are Disarmed while Berserk is active", "+40% additional Seething Spirit Damage"}),
           node("Fury's Onslaught", {"Own Seething Spirit",
                                     "When a Melee Main Skill is used while Berserk is active, Seething Spirit appears and automatically attacks for 2 s. "
                                     "Using the Melee Main Skill again will refresh the Seething Spirit's duration",
                                     "-30% additional Seething Spirit Attack Speed",
                                     "Rage will no longer be naturally consumed while Berserk is active. The Rage consumed by Melee Attack Skills will be "
                                     "halved. +68% additional damage dealt by the player"}),
           node("Growing Anger", {"Gains 13 additional Rage when Seething Spirit uses a skill. The Rage gained is doubled when Seething Spirit deals "
                                  "Double Damage. Interval: 0.03s"}),
           node("Self-damage", {"While Berserk is active, takes Secondary Physical Damage equal to 1% of current Life every 0.2 s. This damage is "
                                "not affected by bonuses"}),
           node("Hysteria", {"Generates 1 points of Rage when taking damage equal to 3% of the sum of Max Life and Max Energy Shield"}),
           node("Life Rage", {"Generate 1 Rage for every 3% Max Life consumed"}),
           node("Missing Life", {"0.7% additional Attack Damage for every 1% Missing Life"}),
           node("Split Form", {"Life Regain no longer requires a hit to activate", "+5% additional Max Life", "+2% Rage gained for every 40 Max Life"}),
           node("Rage Infusion", {"+5% additional damage per 25 points of Rage gained recently. Stacks up to 8 times",
                                  "You will no longer be Disarmed after Berserk has been active for 5s. +40% Rage gained"})}}});
    return data;
}

} // namespace buildtest
