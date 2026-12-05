#pragma once
// The state of loading one build. loadBuild (Build.cpp) makes a LoadContext from the build file and runs its steps in
// order (LoadContext::run), one source at a time. Each step is a member function in its source's file under load/;
// the members below are the values the steps share, grouped by the file of the step that sets them. A step sees
// every line and Config value the steps before it loaded (skills last: their levels count every "+X Skill Level"
// mod): docs/engine/load-pipeline.md lists what each step reads and writes.

#include "NoInline.h"
#include "tob/Build.h"
#include "tob/GameData.h"

#include "tob/ModParser.h"
#include "tob/SkillDps.h"
#include "tob/Talents.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <functional>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace tob::load {

constexpr int kBaseSkillLevel = 20;
// Canvas (Noble/Magnificent) supports: separate additional damage by star level 1..5 (confirmed).
constexpr double kCanvasStarDamage[] = {0.0, 0.0, 4.0, 8.0, 14.0, 20.0};

struct LineOptions {
    std::string scope;          // skill the mods are limited to (empty = global)
    double multiplier = 1.0;    // talent points
    std::string effectStat;     // e.g. AuraEffect, CurseEffect
    std::string effectScope;
    std::string condition;      // a flag every mod also needs (a skill triggered "while standing still")
    int minions = 1;            // a Module's max minions, for Weakness Infiltration's per-minion debuff (game bug)
};

struct CommandBurst {
    double amount, interval;
    std::string skill;   // the skill whose cast gives it
};

// Build.cpp: the helpers the steps share.
void addLine(BuildState& b, const std::string& text, const std::string& source, const LineOptions& o = {});
void addLines(BuildState& b, const nlohmann::json& lines, const std::string& source, const LineOptions& o = {});
// j[key] read in place (an empty array when missing); j must outlive the reference, so pass a named json, never a
// temporary (a range-for over arr(tmp(), ...) would read a destroyed object).
const nlohmann::json& arr(const nlohmann::json& j, const char* key);
const nlohmann::json& obj(const nlohmann::json& j, const char* key);   // the same, an empty object when missing
TagMask cardTags(const nlohmann::json& card);
nlohmann::json levelText(const nlohmann::json& card, int level);
bool firstCore(BuildState& b, const std::string& name, const std::string& source, bool report = true);
// "<Aura> gains an additional (base) effect: <line>": kept for the Aura's own lines; false for any other line.
bool auraExtra(BuildState& b, const GameData& data, const std::string& line, const std::string& source);

// "110.0%" -> 1.1, "50%" -> 50.
inline constexpr auto percentStat = [](const nlohmann::json* card, const char* key, double fallback) {
    if (!card || !card->contains("stats") || !(*card)["stats"].contains(key)) return fallback;
    try { return std::stod((*card)["stats"][key].get<std::string>()); } catch (...) { return fallback; }
};

struct LoadContext {
    LoadContext(const GameData& d, const nlohmann::json& j, BuildState& out) : data(d), build(j), b(out) {}
    void run();   // Build.cpp: the steps, in order

    struct EmpowerBuff {
        std::string name;
        TagMask tags;
        nlohmann::json lines;
        double duration, cooldown;
        std::string condition;   // a gear trigger's ("while standing still")
        bool warcry = false;     // a Warcry's buff ("Casts the skill and lets out a Warcry:")
        double minInterval = 0.0;   // a gear trigger's cooldown or interval: the buff comes back no sooner
        double cooldownFloor = 0.0, cooldownCeiling = 0.0;   // the card's limits (cooldownLimits)
        // Harmonious Field: "+33% additional Empower Effect for this skill for every 1 channeled stack" and "+3s
        // duration" when channelled to max (owner, 2026-10-30: always to max, 5 + Max Channeled Stacks).
        double effectPerStack = 0.0, durationAtMax = 0.0;
        // Cast by hand (owner, 2026-11-10: not by an Activation Medium, a trigger or Preparation), and its card's Cast Speed
        // (casts a second; 0: no cast animation, cast_animation_owner.json).
        bool handCast = false;
        double cardCastSpeed = 0.0;
        std::string medium;   // the Activation Medium in its first support slot, if any (SkillDps renews event Media)
    };

    struct FocusPassive {
        nlohmann::json slot;
        int level;
        BuildState::FocusStrike strike;
    };

    const GameData& data;
    const nlohmann::json& build;   // the build file
    BuildState& b;   // the build being loaded: loadBuild's own, which it returns

    // --- Filled.cpp -----------------------------------------------------------------------------------------
    void filledValues();

    // --- Config.cpp -----------------------------------------------------------------------------------------
    nlohmann::json cfg;
    void readConfig();
    void enemyConfig();
    void extraLines();
    void ignitedSelf();
    void situationFlags();
    void recentlyLines();
    void dualWielding();
    void lifeAndManaStates();
    void supportSlotEnergy();

    // --- Gear.cpp -------------------------------------------------------------------------------------------
    double energy{};
    nlohmann::json wornItems;
    // Each worn item's own gear defences, by slot (gearSlotDefence).
    struct GearDefence {
        std::string source;
        double energyShield = 0.0, energyShieldPct = 0.0, armor = 0.0, evasion = 0.0, unused = 0.0;
    };
    std::map<std::string, GearDefence> gearDefence;
    void weaponConditions();
    void wornGear();
    void gearSlotDefence();
    void realmBeyondReach();

    // --- Skills.cpp -----------------------------------------------------------------------------------------
    nlohmann::json skills;
    std::string realMain;
    std::vector<EmpowerBuff> empowerBuffs;
    int auras = 0;
    std::vector<FocusPassive> focusPassives;
    bool aurasSet{};
    std::vector<CommandBurst> commandBursts;   // "Gains 19.5 Command" in a Euphoria: once per cycle (owner, 2026-11-03)
    void skillSlots();
    void realMainSkill();
    void gearCurses();
    void auraAllies();
    void triggeredSkills();
    void triggeredCurseTiming(const std::string& name, const nlohmann::json& card, int level, double cooldown);
    void activeSkillCards();
    void mainSkillTags();
    void elixirSkills();
    void passiveSkills();
    void auraCount();
    void empowerUptime();
    void focusStrikeSkills();
    void spellBurstSkillUses();
    void fullDpsNumbed();
    void intervalMedium();
    void handMobilitySkill();
    void stillAttackWillpower(nlohmann::json& supports);
    void instructions();
    EmpowerBuff readEmpower(const nlohmann::json& card, int level, const std::string& name, TagMask tags);
    void miraculousGainSkills();   // Skills.cpp
    void handCastOf(EmpowerBuff& buff, const nlohmann::json& card, const nlohmann::json& supports);

    // --- Talents.cpp ----------------------------------------------------------------------------------------
    void talentTrees();

    // --- Hero.cpp -------------------------------------------------------------------------------------------
    void heroTraits();
    void heroMemories();
    void alternateSpacetime();
    void specialAmmoSlots();
    void coldPulseTrait();
    void rehansAnger();
    void seethingSpirit();   // called from rehansAnger

    // --- Slates.cpp -----------------------------------------------------------------------------------------
    void divinitySlates();

    // --- Pactspirits.cpp ------------------------------------------------------------------------------------
    void pactspiritLines();

    // --- Follower.cpp ---------------------------------------------------------------------------------------
    void followerLines();

    // --- Minions.cpp ----------------------------------------------------------------------------------------
    void bond();
    void syntheticTroops();
    void mergingStream();
    int troops(const nlohmann::json& card, int count);
};

} // namespace tob::load
