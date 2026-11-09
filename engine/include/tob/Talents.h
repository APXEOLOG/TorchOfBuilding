#pragma once

#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tob {

// Talent page geometry and the Ethereal Prism / Inverse Image rules (owner), shared by the build loader
// and the Talents editor. Cells are (column, row) on the 7x5 grid, 0-based.
using Cell = std::pair<int, int>;

inline constexpr int kTalentCols = 7;
inline constexpr int kTalentRows = 5;

// Cells covered by an area "CxR" (C columns, R rows) centred on `centre`; for even sizes the extra
// column goes right and the extra row goes down. Cells off the grid are dropped.
std::vector<Cell> prismAreaCells(Cell centre, const std::string& area);

// Prism and Inverse Image slots of a page ("prism"/"inverse" objects with "slot": [col, row]).
std::optional<Cell> prismSlot(const nlohmann::json& page);
std::optional<Cell> inverseSlot(const nlohmann::json& page);

// Inverse Image: the 3x3 around its slot (slot included) is mirrored left-right and top-bottom. For a
// cell in the mirrored area, the source cell whose talent it shows; nullopt elsewhere.
std::optional<Cell> inverseSource(const nlohmann::json& page, Cell cell);

// Effect multiplier of a reflected talent of node type `type` (1 Micro, 3 Medium, 4 Legendary Medium):
// 1 + effect / 100, where the effect is -100 (nothing) unless Tempered.
double inverseEffect(const nlohmann::json& page, int type);

// Talent type of a node ("type" on tlidb: 1 Micro, 3 Medium, 4 Legendary Medium).
int talentType(const nlohmann::json& node);

// Extra points a prism's slot 3 allows on this node ("Points can be allocated to all Micro Talent within
// the area 2 additional time(s)").
int prismExtraPoints(const nlohmann::json& page, const nlohmann::json& node, Cell cell);

// The prism's slot 3 "All Legendary Medium Talent within the area can ignore prerequisite point
// requirements" applies to this node.
bool prismIgnoresPrerequisites(const nlohmann::json& page, const nlohmann::json& node, Cell cell);

} // namespace tob
