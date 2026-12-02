#pragma once

#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

struct CraftData;

// Reads a character's worn gear from the game's own log (UE_game.log in the game's Saved/Logs folder). On login the
// game dumps the character's data as indented trees ("|   +Prefix+1+Id [107320000]"); worn items sit on page -1.
// Ids map to text through item_ids.json (scraper `ids`): a crafted affix id is its family * 100 + its tier
// ("107320000": family 1073200, tier 0), a legendary line id is its legendaries.json line id * 10 + 1 (normal),
// + 0 (corroded) or + 2 / 3 (lower tiers, legendary_tiers.json), and base, mutation, tower and blending ids are looked up by the text tlidb shows for them.
namespace gamelog {

// One tree node: "Prefix" with children "1", "2", ...; leaves carry the bracketed value.
struct Node {
    std::string key, value;
    std::vector<Node> kids;
    const Node* get(const std::string& key) const;
    std::string val(const std::string& key) const;   // a child's value, "" when missing
};

// Every dump in the log text, in order.
std::vector<Node> parseDumps(const std::string& text);

struct Affix {
    long long id = 0;
    std::vector<double> values;
};

struct Item {
    std::string slot;            // "Helmet", "Main Hand", ... (empty when the game's slot number is unknown)
    int gameSlot = 0;
    long long base = 0, legendary = 0;
    int level = 0;
    bool corroded = false;
    int energy = 0;              // the item's Energy (the dump's "cost": 61, 122 on a chest)
    std::vector<Affix> prefixes, suffixes, baseAffixes, tower, blending;
};

// The worn items of the last login in the log text.
std::vector<Item> wornItems(const std::string& text);

// Where the log's last character starts: the first login after the last record of another character (each login's
// player record has "+PlayerId [N]"). A log can hold several characters, and every part reads only the last one.
std::size_t lastCharacterStart(const std::string& text);

// A worn item as the gear crafter's "craft" block, or what stopped it.
struct Imported {
    std::string slot;
    nlohmann::json craft;       // null when the item could not be read
    std::vector<std::string> notes;   // guesses and lines left out, for the import summary
    int energy = 0;
};

// `itemIds` is item_ids.json.
std::vector<Imported> importGear(const std::vector<Item>& items, const CraftData& data, const nlohmann::json& itemIds);

// An equipped skill or support. On login the game writes one line per equipped skill item
// ("ItemChange@ Add Id=7349_<uid> BagNum=1 in PageId=-6 SlotId=1"), which, unlike the dumps, is never cut short.
// Slots: active skill s is s and its supports s * 100 + 1..5; passive p is 1000 + 6 * (p - 1) + 1 and its
// supports the five after it.
struct SkillItem {
    int slot = 0;
    long long id = 0;          // skills.json "id"
    std::string uid;
    int level = 0;             // from the dump, 0 when the dump left it out (gem level; a canvas support's stars)
    std::vector<long long> affixIds;   // its affixes (the last digit is the tier), from the dump
    std::vector<double> rolls;   // its affixes' values, from the dump
    std::vector<Affix> affixes;  // both, per affix
};
std::vector<SkillItem> equippedSkills(const std::string& text);

// The rest of the character the log names: skills, talent pages and hero traits, in the build file's own form.
// Empty (null) parts were not in the log.
struct Character {
    nlohmann::json skills;    // the build's "skills": {"active", "passive", "main"}
    nlohmann::json talents;   // the build's "talents" pages
    std::string hero;         // hero_traits.json "hero" ("Spacetime Witness|Youga")
    nlohmann::json traits;    // {"tree", "picks", "picks_b"}, as the Hero tab writes them
    std::vector<int> memoryLevels;   // Hero Memory levels, Origin / Discipline / Progress slots (0: not in the log,
                                     // -1: the slot is listed with no memory in it)
    // The three memories' "memory" parts as the Hero tab writes them ({rarity, level, base, fixed, random}), null
    // where the log has none. An affix whose id item_ids.json lacks is {"unknown": id, "values": [...]}.
    nlohmann::json memories;
    // The Base Trait slot a revived memory opens (Artificial Moon): {"type" 0-2 (Origin, Discipline, Progress), "level",
    // "memory"}; {} when the log lists the slot empty, null when it does not list it.
    nlohmann::json baseMemory;
    // Scent Bottle Ingredients (Sage) by the bottle's Active Skill slot (1-based), in its Ingredient slots' order.
    std::map<int, std::vector<std::string>> ingredients;
    int level = 0;            // character level (0: not in the log)
    long long heroId = 0;     // its HeroPurchaseId (0: not in the log)
    // What the owner should check, per section.
    std::vector<std::string> skillNotes, talentNotes, heroNotes;
};
// The character sheet the game logs ("RoleAttrMgr@Attri.Id  Spell DPS  10103", then "RoleAttrMgr@[1] = 810913792.1,
// [2] = ..."; [2] is the top of a min-max range): the last one written while hero `hero` (HeroPurchaseId; 0: any)
// was played. Its Damage stats are for the skill picked on the in-game sheet. An internal check (the self-test's log
// hook compares it with the engine's sheet); the app does not show it.
struct SheetValue {
    std::string name;
    long long id = 0;
    std::vector<double> values;
};
std::vector<SheetValue> gameSheet(const std::string& text, long long hero = 0);

// `skills` is skills.json, `boards` talent_boards.json, `heroTraits` hero_traits.json, `itemIds` item_ids.json,
// `prisms` prisms.json (installed Ethereal Prisms are read with both; the prism crafter completes them, so this needs
// a QApplication), `revivals` crafting.json's "memory_revival" (a revived memory's Revived Affix).
Character importCharacter(const std::string& text, const nlohmann::json& skills, const nlohmann::json& boards,
                          const nlohmann::json& heroTraits, const nlohmann::json& itemIds = nlohmann::json::object(),
                          const nlohmann::json& prisms = nullptr, const nlohmann::json& revivals = nullptr);
// Writes the parts that were read into a build file: character level, skills (a support whose rolls the log does not give keeps
// the build's own when the same support was there), talents, hero and traits, and the trait levels of Hero
// Memories that have no rolled affixes, or the memories themselves when the log gives their affixes (an unknown
// affix keeps the build's own row at that place). The Hero tab then rewrites their lines
// (HeroEditor::refreshMemoryLines). Returns what is left for the owner to set.
std::vector<std::string> applyCharacter(nlohmann::json& build, const Character& character);

// The battle Pactspirits on the Pact page (the log's "ContractInfosV2", owner-confirmed 2026-10-26): areas 1-3 hold
// them in page order (servant id -> name from pactspirit_ids_owner.json "servants"); a node is area * 100 + point,
// points 1-6 the Micro nodes and 7-9 the Medium nodes along the branch (point - 1 is the Pact tab's node index), 10
// the major node and 11 the Undetermined slot. A point with a Fate carries it ("tattoInfo"; matched by text against
// fates.json through item_ids.json "fates"). Returns three entries, null where the area's Pactspirit is unknown:
// {name, fates {index: {name, values}}, listed [indexes the log names]}. The game writes at most 30 points.
nlohmann::json importPacts(const std::string& text, const nlohmann::json& itemIds, const nlohmann::json& fates,
                           const nlohmann::json& servants, std::vector<std::string>& notes);
// Writes them over the build's "pactspirits": a Pactspirit the build already had keeps its level, Undetermined slot
// and the Fates on nodes the log left out; a new one starts at level 6. The Pact tab then writes the lines
// (PactEditor::writeLines). Returns what is left for the owner to check.
std::vector<std::string> applyPacts(nlohmann::json& build, const nlohmann::json& pacts);

// The Divinity Slates on the board (page -4 of the login dump; owner-checked against a screenshot 2026-10-26). A
// slate's "Index" is 10 * (column + 1) + (row + 1) of its anchor cell on the 6 x 6 box round the 24-cell board, and
// "Direction" turns its shape a quarter clockwise per step about that cell. Its talents are talent ids, as on the
// talent pages (a core talent's id has column 0). Returns the build's "slates", in the Slates tab's form, with lines
// for god and legendary slates. `boards` is talent_boards.json, `itemIds` item_ids.json (a Nether King slate's
// talents, "slate_talents"), `slates` slates.json (its "pools" give each talent's text as the Slates tab lists it);
// `before` is the build's own slates (a Sparks of Moth Fire whose InfluenceId gives no known side keeps the build's).
nlohmann::json importSlates(const std::string& text, const nlohmann::json& boards, const nlohmann::json& itemIds,
                            const nlohmann::json& slates, const nlohmann::json& before, std::vector<std::string>& notes);


}  // namespace gamelog
