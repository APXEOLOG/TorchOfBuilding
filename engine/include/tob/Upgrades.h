#pragma once


#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace tob {

struct GameData;

// Upgrade finder: what a modifier line would add to the build's DPS, and what each part of the build is
// worth (DPS with it against DPS without it). Both re-run the normal calculation on a changed copy of the
// build, so they use only mechanics the calculator already has.

struct StatWeight {
    std::string line;
    double dps = 0.0;    // DPS with the line added
    double gain = 0.0;   // dps / base - 1
    bool used = true;    // false when the calculator does not read the line (unsupported or no DPS effect)
};

struct Contribution {
    std::string group;   // Item, Skill, Support, Pactspirit, Follower, Hero Memory, Talent page, Slate
    std::string name;
    double dpsWithout = 0.0;
    double worth = 1.0;  // base / dpsWithout: the multiplier this part gives (0 when DPS without it is 0)
};

// Full DPS of a build file: the main skill and the skills marked "full_dps" (0 when it has no main skill).
double buildDps(const GameData& data, const nlohmann::json& build);

// A set of common modifier lines to compare (flat damage, additional damage, speed, crit, levels, ...).
std::vector<std::string> defaultUpgradeLines();

// DPS with each line added to the build's extra modifiers, best first.
std::vector<StatWeight> statWeights(const GameData& data, const nlohmann::json& build, const std::vector<std::string>& lines);

// Whether a support can support a skill. The game's own rule decides first (support_rules.json, from the game's
// files: the skill's tags against the support's needs and excludes; owner 2026-12-03: the game files win over the
// card's text). A summon's supports act on its minions' skills, whose tags the summon lacks, so for a summon the
// game's "no", and any skill or support with no rule, fall back on the support card's text: "Supports Spell
// Skills.", "Supports Empower, Defensive, ... and Elixir Skills.", "Supports Focused Shot.", "Cannot support
// Channeled Skills or Attack Skills." Unknown when the card says something the reader does not understand
// ("Supports skills that hit enemies"), so callers only refuse on DoesNotFit.
enum class SupportFit { Fits, DoesNotFit, Unknown };
SupportFit supportFits(const nlohmann::json& skillData, const std::string& skill, const std::string& support,
                       std::string* reason = nullptr);

// A skill and its Precise version are one skill for what can be on together (owner, 2026-11-22: Precise: Focus Buff and
// Focus Buff, Precise: Cruelty and Cruelty): the looseKey of the name without its "Precise: " ("Precise " when the rest
// is a card, Precise Restrain; Precise Projectiles is itself the plain card of Precise: Precise Projectiles).
std::string skillFamily(const nlohmann::json& skillData, const std::string& name);

// DPS without each item, non-main skill, main-skill support, Pactspirit, follower, Hero Memory, talent page and
// slate, most valuable first.
std::vector<Contribution> contributions(const GameData& data, const nlohmann::json& build);

} // namespace tob
