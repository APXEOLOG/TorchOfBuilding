#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <unordered_map>

namespace tob {

// Game data scraped from tlidb (tools/scraper) and stored as JSON under data/json.
struct GameData {
    nlohmann::json boards;          // talent_boards.json: array of panels
    nlohmann::json skills;          // skills.json: name -> skill card + level table
    nlohmann::json traits;          // hero_traits.json: array of trait trees
    nlohmann::json alternateYouga;  // alternate_spacetime_youga.json: skill name -> lines
    nlohmann::json moduleAffixes;   // module_affixes.json: Synthetic Troop Module affix -> {lines, ultimate_only}
    nlohmann::json keystones;       // keystones.json: named effects (e.g. Vorax grafts "Wield My Sword") -> lines
    nlohmann::json minions;         // minions.json: Synthetic Troop minion skills and stat table (scraper "minions")

    // Throws std::runtime_error if a required file is missing or malformed.
    static GameData load(const std::string& dataDir);

    const nlohmann::json* board(const std::string& slug) const;
    // Core talents can appear outside their board (slates, blends), so search every board.
    const nlohmann::json* coreTalent(const std::string& name) const;
    // Name match ignoring case and punctuation ("Precise Spell Amplification" == "Precise: Spell Amplification").
    const nlohmann::json* skill(const std::string& name) const;
    const nlohmann::json* traitTree(const std::string& slug) const;
    // The lines a named effect stands for, when a line is just its name ("Wield My Sword"); else nullptr.
    const nlohmann::json* keystone(const std::string& name) const;

    // skill()'s index, looseKey -> card, made by load() (a build's load asks for cards hundreds of times; a scan of
    // every card was half its time). It holds for the skills map it was made from: a GameData copied, or whose skills
    // gained or lost cards since, is searched card by card as before.
    std::unordered_map<std::string, const nlohmann::json*> skillIndex;
    const void* skillIndexOf = nullptr;
    std::size_t skillIndexSize = 0;
    void indexSkills();
};

// Lowercase letters and digits only; used for forgiving name matching.
std::string looseKey(const std::string& name);

} // namespace tob
