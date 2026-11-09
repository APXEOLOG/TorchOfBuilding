// Pactspirits.
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

namespace tob::load {

// A Pactspirit's "Cooldown: 10s" line belongs to the effect line above it (Ice Cage, Burning Heart): read as one.
void LoadContext::pactspiritLines() {
    static const std::regex kCooldownLine(R"(^\s*cooldown: ?[\d.]+ ?s\.?\s*$)", std::regex::icase);
    for (const auto& p : arr(build, "pactspirits")) {
        nlohmann::json lines = nlohmann::json::array();
        for (const auto& l : arr(p, "lines")) {
            const std::string line = l.get<std::string>();
            if (std::regex_match(line, kCooldownLine) && !lines.empty())
                lines.back() = lines.back().get<std::string>() + " " + line;
            else lines.push_back(line);
        }
        addLines(b, lines, "Pactspirit: " + p.value("name", ""));
    }
}

} // namespace tob::load
