// Divinity Slates.
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

namespace tob::load {

namespace {

// Talent pages. Each allocated node adds its lines times its points. An Ethereal Prism replaces the
// talent in its slot and adds (owner):
//   "core_add" lines to the page's core talent, or "core_replace" lines instead of it (the replacement is then
//     the page's only core talent option); either only while the page has a core talent selected;
//   slot 2 "All <type> Talent within the area also gain: X", once per allocated point of that type in its
//     area. A prism with "+75% to the effects of Random Affixes" ("amplify") rolls its values already boosted, so
//     the line is cosmetic (owner, 2026-10-29);
//   slot 3 "When activating N Legendary Medium Talent within the area, X" once N of them are allocated, a
//     core mutation's penalty line, or allocation rules that only matter while editing;
//   "lines": extra lines as written in older build files (e.g. an uncrafted prism).
// An Inverse Image replaces the talent in its slot; talents in the mirror of its 3x3 show the mirrored
// source talent, at (1 + Tempered effect / 100) of its value.
// A "(Max Active Divinity: 1)" slate talent with its numbers taken out, and the copy's size (the sum of its numbers),
// so a copy Judgment boosted is still the same talent.
std::pair<std::string, double> divinityTalent(const std::string& line) {
    static const std::regex kNumber(R"([+-]?\d+(?:\.\d+)?)");
    double size = 0.0;
    for (std::sregex_iterator it(line.begin(), line.end(), kNumber), end; it != end; ++it) size += std::abs(std::stod(it->str()));
    return {std::regex_replace(line, kNumber, "#"), size};
}

} // namespace

// Divinity Slates. A line marked "(Max Active Divinity: 1)" applies once for the whole board: a second
// copy on another slate is reported as inactive (owner). The slate editor writes "effective_lines" when
// the board changes a slate's talents (Nether King: Judgment's boost, Contamination's projections), and
// "core_talent_effect" for a Judgment-boosted Pedigree of Gods' core talents.
// Only slates placed on the board count; one in the slate list but not on the board is listed as inactive, and so
// is one the slate editor marks "unsettled" (owner, 2026-11-02: dropped where it overlaps a counted slate, hangs off
// the board or is over its kind's cap; it counts once moved to a free spot).
// Copies are the same talent at any values (Judgment or a projection scales one copy's numbers, which must not
// let both apply): the strongest copy applies (owner, 2026-11-02), the first of equal ones.
void LoadContext::divinitySlates() {
    const nlohmann::json& boardSlates = build.value("slates", nlohmann::json::array());
    auto slateLines = [](const nlohmann::json& slate) { return arr(slate, slate.contains("effective_lines") ? "effective_lines" : "lines"); };
    std::map<std::string, std::pair<double, std::string>> activeDivinity;   // talent -> strongest copy (size, text)
    for (const auto& slate : boardSlates)
        if (slate.contains("cell") && !slate.contains("unsettled"))
            for (const auto& l : slateLines(slate)) {
                const std::string line = l.get<std::string>();
                if (line.find("Max Active Divinity: 1") == std::string::npos) continue;
                const auto [key, size] = divinityTalent(line);
                auto [it, fresh] = activeDivinity.try_emplace(key, size, line);
                if (!fresh && size > it->second.first) it->second = {size, line};
            }
    std::set<std::string> usedDivinity;
    for (const auto& slate : boardSlates) {
        const std::string source = "Slate: " + slate.value("name", "");
        if (!slate.contains("cell") || slate.contains("unsettled")) {
            const std::string why = slate.contains("cell") ? "inactive: not counted on the board (" + slate.value("unsettled", "") + ")"
                                                           : "inactive: not on the board";
            for (const auto& l : arr(slate, "lines")) b.lines.push_back({source, l.get<std::string>(), true, true, why});
            for (const auto& core : arr(slate, "core_talents")) b.lines.push_back({source, core.get<std::string>(), true, true, why});
            continue;
        }
        nlohmann::json lines = nlohmann::json::array();
        for (const auto& l : slateLines(slate)) {
            const std::string line = l.get<std::string>();
            const std::string key = line.find("Max Active Divinity: 1") != std::string::npos ? divinityTalent(line).first : "";
            if (!key.empty() && (activeDivinity.at(key).second != line || !usedDivinity.insert(key).second)) {
                b.lines.push_back({source, line, true, true, "inactive: Max Active Divinity 1 already applies"});
                continue;
            }
            if (!auraExtra(b, data, line, source)) lines.push_back(line);
        }
        addLines(b, lines, source);
        const double coreEffect = slate.value("core_talent_effect", 1.0);
        for (const auto& core : arr(slate, "core_talents")) {
            if (!firstCore(b, core.get<std::string>(), source)) continue;
            if (const nlohmann::json* c = data.coreTalent(core.get<std::string>()))
                addLines(b, (*c)["mods"], source, {.multiplier = coreEffect});
            else b.lines.push_back({source, core.get<std::string>(), false, false, "unknown core talent"});
        }
    }
}

} // namespace tob::load
