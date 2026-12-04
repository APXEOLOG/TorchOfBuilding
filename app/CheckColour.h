#pragma once

#include <QColor>
#include <QString>

// "Check this again" (owner, 2026-12-04): what the player should look at again (an import's checks, a reminder) is
// amber; red stays for errors (a rule broken, something that cannot be done or was not done). One colour for both
// themes: it reads on the light theme's window (#efefef) and the dark theme's (#252526) at least as well as the red
// does (contrast 3.1 and 4.3; craft_selftest checks both).
namespace checkcolour {

inline constexpr const char* kName = "#b87a00";

inline QColor colour() { return QColor(kName); }
// A label's style sheet.
inline QString css() { return QString("color: ") + kName; }
// Rich text in the colour.
inline QString span(const QString& html) { return QString("<span style='color:%1'>%2</span>").arg(kName, html); }

// The import checks' banner on a tab: a dark amber box of its own, with light text, so it reads in either theme.
inline constexpr const char* kBannerBackground = "#3d2e08";
inline constexpr const char* kBannerText = "#ffe7b0";

} // namespace checkcolour
