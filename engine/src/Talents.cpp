#include "tob/Talents.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <regex>

namespace tob {

namespace {

std::optional<Cell> slotOf(const nlohmann::json& page, const char* key) {
    if (!page.contains(key) || !page[key].is_object()) return std::nullopt;
    const auto slot = page[key].value("slot", std::vector<int>{});
    if (slot.size() != 2) return std::nullopt;
    return Cell{slot[0], slot[1]};
}

bool inArea(const nlohmann::json& page, Cell cell) {
    const auto slot = prismSlot(page);
    if (!slot) return false;
    const std::string area = page["prism"].value("area", "");
    if (area.empty()) return false;
    const auto cells = prismAreaCells(*slot, area);
    return cell != *slot && std::find(cells.begin(), cells.end(), cell) != cells.end();
}

// "Micro" -> 1, "Medium" -> 3, "Legendary Medium" -> 4.
int typeFromWord(const std::string& word) { return word == "Micro" ? 1 : word == "Medium" ? 3 : 4; }

} // namespace

std::vector<Cell> prismAreaCells(Cell centre, const std::string& area) {
    std::vector<Cell> out;
    static const std::regex kArea(R"((\d+)x(\d+))");
    std::smatch m;
    if (!std::regex_match(area, m, kArea)) return out;
    const int cols = std::stoi(m[1].str()), rows = std::stoi(m[2].str());
    const int left = (cols - 1) / 2, up = (rows - 1) / 2;   // even sizes: the extra goes right / down
    for (int c = centre.first - left; c < centre.first - left + cols; ++c)
        for (int r = centre.second - up; r < centre.second - up + rows; ++r)
            if (c >= 0 && c < kTalentCols && r >= 0 && r < kTalentRows) out.push_back({c, r});
    return out;
}

std::optional<Cell> prismSlot(const nlohmann::json& page) { return slotOf(page, "prism"); }
std::optional<Cell> inverseSlot(const nlohmann::json& page) { return slotOf(page, "inverse"); }

std::optional<Cell> inverseSource(const nlohmann::json& page, Cell cell) {
    const auto slot = inverseSlot(page);
    if (!slot) return std::nullopt;
    const Cell source{kTalentCols - 1 - cell.first, kTalentRows - 1 - cell.second};
    if (std::abs(source.first - slot->first) > 1 || std::abs(source.second - slot->second) > 1) return std::nullopt;
    if (source == cell) return std::nullopt;   // a cell that mirrors onto itself keeps its own talent
    return source;
}

double inverseEffect(const nlohmann::json& page, int type) {
    if (!page.contains("inverse")) return 0.0;
    const char* key = type == 4 ? "legendary" : type == 3 ? "medium" : "micro";
    return 1.0 + page["inverse"].value(key, -100.0) / 100.0;
}

int talentType(const nlohmann::json& node) { return node.value("type", 1); }

int prismExtraPoints(const nlohmann::json& page, const nlohmann::json& node, Cell cell) {
    if (!inArea(page, cell)) return 0;
    static const std::regex kExtra(R"(Points can be allocated to all (Micro|Medium) Talent within the area (\d+) additional time)");
    std::smatch m;
    const std::string slot3 = page["prism"].value("slot3", "");
    if (!std::regex_search(slot3, m, kExtra) || typeFromWord(m[1].str()) != talentType(node)) return 0;
    return std::stoi(m[2].str());
}

bool prismIgnoresPrerequisites(const nlohmann::json& page, const nlohmann::json& node, Cell cell) {
    return inArea(page, cell) && talentType(node) == 4 &&
           page["prism"].value("slot3", "").find("can ignore prerequisite point requirements") != std::string::npos;
}

} // namespace tob
