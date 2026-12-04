// Values the calculation fills in instead of reading them (BuildState::filled): a skill or support with no level is
// worked out at the base gem level, 20, exactly as one with "level": 20, so the number alone cannot tell them apart.
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

namespace tob::load {

namespace {

// One slotted skill or support's level: absent (no "level"), guessed (the build marks it: "level_guessed", the game-log
// import's cut-off levels) or read. Empty slots (null, or no name) are not used, so they fill in nothing.
void gemLevel(BuildState& b, const nlohmann::json& entry, const std::string& field) {
    if (!entry.is_object() || entry.value("name", "").empty()) return;
    const bool absent = !entry.contains("level") || !entry["level"].is_number();
    const bool guessed = entry.value("level_guessed", false);
    if (!absent && !guessed) return;
    const int used = absent ? kBaseSkillLevel : entry["level"].get<int>();
    b.filled.push_back({field + ".level", entry.value("name", ""), std::to_string(used), guessed ? "guessed" : "absent"});
}

} // namespace

void LoadContext::filledValues() {
    const nlohmann::json skills = build.value("skills", nlohmann::json::object());
    if (!skills.is_object()) return;
    for (const char* group : {"active", "passive"}) {
        const nlohmann::json slots = skills.value(group, nlohmann::json::array());
        if (!slots.is_array()) continue;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            const std::string field = std::string("skills.") + group + "[" + std::to_string(i) + "]";
            gemLevel(b, slots[i], field);
            if (!slots[i].is_object()) continue;
            const nlohmann::json supports = slots[i].value("supports", nlohmann::json::array());
            if (!supports.is_array()) continue;
            for (std::size_t k = 0; k < supports.size(); ++k)
                gemLevel(b, supports[k], field + ".supports[" + std::to_string(k) + "]");
        }
    }
}

} // namespace tob::load
