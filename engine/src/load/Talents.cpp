// Talent trees.
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

namespace tob::load {

namespace {

// Thea's Prophecy of Revelation: "Replaces some Talents on the No. 4 activated Talent Panel (only supports panels belonging
// to the God of Might, Goddess of Knowledge, or Goddess of Hunting) with Blessing-related Talents". The 4th page (as the
// Talents tab orders them) takes each Legendary Medium node's alternate version where it has one (tlidb's tree pages:
// talent_boards.json "prophecy_mods"; only those gods' profession trees have them); the rest of the page is as usual
// (owner, 2026-11-10).
bool prophecyOfRevelation(const nlohmann::json& build) {
    const nlohmann::json traits = build.value("traits", nlohmann::json::object());
    for (const auto& n : traits.value("nodes", nlohmann::json::array()))
        if (n.value("name", "") == "Prophecy of Revelation") return true;
    return false;
}

void loadTalents(BuildState& b, const GameData& data, const nlohmann::json& talents, bool revelation) {
    static const std::regex kWithinArea(R"(^All (Micro|Medium|Legendary Medium) Talent within the area also gain: (.*)$)");
    static const std::regex kActivating(R"(^When activating (\d+) Legendary Medium Talent within the area, (.*)$)");
    for (std::size_t page = 0; page < talents.size(); ++page) {
        const nlohmann::json& panel = talents[page];
        const bool alternates = revelation && page == 3;
        const std::string slug = panel.value("board", "");
        if (slug.empty()) continue;   // empty panel row
        const nlohmann::json* board = data.board(slug);
        if (!board) {
            b.lines.push_back({"Talent board", slug, false, false, "unknown talent board"});
            continue;
        }
        const std::string source = "Talents: " + slug;
        const auto prism = prismSlot(panel);
        const auto inverse = inverseSlot(panel);
        auto nodeAt = [&](Cell cell) -> const nlohmann::json* {
            for (const auto& node : (*board)["nodes"])
                if (node["col"] == cell.first && node["row"] == cell.second) return &node;
            return nullptr;
        };

        // Points per talent type inside the prism's area, for slot 2 and slot 3.
        std::vector<Cell> area;
        if (prism) area = prismAreaCells(*prism, panel["prism"].value("area", ""));
        int areaPoints[5] = {};
        int areaLegendaryActive = 0;

        for (const auto& n : panel.value("nodes", nlohmann::json::array())) {
            const Cell cell{n[0].get<int>(), n[1].get<int>()};
            const int points = n[2];
            if (cell == prism || cell == inverse) continue;
            // In an Inverse Image's mirrored area the talent shown is the mirrored source.
            const auto mirrored = inverseSource(panel, cell);
            const nlohmann::json* node = nodeAt(mirrored ? *mirrored : cell);
            if (!node) {
                b.lines.push_back({source, "node " + std::to_string(cell.first) + "," + std::to_string(cell.second), false,
                                   false, "no node at this position"});
                continue;
            }
            const double scale = mirrored ? inverseEffect(panel, talentType(*node)) : 1.0;
            const char* mods = alternates && node->contains("prophecy_mods") ? "prophecy_mods" : "mods";
            if (scale != 0.0) addLines(b, (*node)[mods], source, {.multiplier = points * scale});
            if (std::find(area.begin(), area.end(), cell) != area.end()) {
                areaPoints[std::clamp(talentType(*node), 0, 4)] += points;
                if (talentType(*node) == 4 && points > 0) ++areaLegendaryActive;
            }
        }

        const nlohmann::json p = panel.value("prism", nlohmann::json::object());
        const bool replaced = p.contains("core_replace");
        for (const auto& core : panel.value("core", nlohmann::json::array())) {
            const std::string name = core.get<std::string>();
            if (replaced) continue;   // the prism's core talent takes its place
            if (!firstCore(b, name, "Core talent: " + name)) continue;
            if (const nlohmann::json* c = data.coreTalent(name)) addLines(b, (*c)["mods"], "Core talent: " + name);
            else b.lines.push_back({"Core talent", name, false, false, "unknown core talent"});
        }
        if (panel.contains("prism")) {
            const std::string prismSource = "Prism: " + p.value("name", "");
            addLines(b, p.value("lines", nlohmann::json::array()), prismSource);
            if (!panel.value("core", nlohmann::json::array()).empty()) {   // the core talent needs its points too
                addLines(b, p.value("core_add", nlohmann::json::array()), prismSource);
                addLines(b, p.value("core_replace", nlohmann::json::array()), prismSource);
            }
            std::smatch m;
            const std::string slot2 = p.value("slot2", "");
            if (std::regex_match(slot2, m, kWithinArea)) {
                const std::string kind = m[1].str();
                const int points = areaPoints[kind == "Micro" ? 1 : kind == "Medium" ? 3 : 4];
                const double scale = points;
                if (points > 0) {
                    nlohmann::json lines = nlohmann::json::array();
                    std::string rest = m[2].str();
                    for (std::size_t bar; (bar = rest.find(" | ")) != std::string::npos; rest = rest.substr(bar + 3))
                        lines.push_back(rest.substr(0, bar));
                    lines.push_back(rest);
                    addLines(b, lines, prismSource, {.multiplier = scale});
                }
            }
            const std::string slot3 = p.value("slot3", "");
            if (std::regex_match(slot3, m, kActivating)) {
                if (areaLegendaryActive >= std::stoi(m[1].str())) addLine(b, m[2].str(), prismSource);
            } else if (slot3.find("Mutated Core Talents") != std::string::npos) {
                addLine(b, slot3.substr(0, slot3.find(" | ")), prismSource);   // the mutation's penalty
            }
        }
    }
}

} // namespace

void LoadContext::talentTrees() {
    loadTalents(b, data, build.value("talents", nlohmann::json::array()), prophecyOfRevelation(build));
}

} // namespace tob::load
