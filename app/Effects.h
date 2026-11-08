#pragma once
// Performance settings (the Settings menu): animations that can be switched off. Both are on by default (owner,
// 2026-11-08). Read from QSettings once, then kept here, so a frame can ask without touching the registry.

#include <QSettings>

namespace effects {

struct State {
    bool loaded = false;
    bool talent = true;   // the Talents tab's floating sparks
    bool slate = true;    // the slate board's drifting nebulae, twinkling stars and moving cells
};

inline State& state() {
    static State s;
    if (!s.loaded) {
        QSettings settings;
        s.talent = settings.value("effects/talentPage", true).toBool();
        s.slate = settings.value("effects/slateAnimations", true).toBool();
        s.loaded = true;
    }
    return s;
}

inline bool talentPage() { return state().talent; }
inline bool slateAnimations() { return state().slate; }

inline void setTalentPage(bool on) {
    state().talent = on;
    QSettings().setValue("effects/talentPage", on);
}

inline void setSlateAnimations(bool on) {
    state().slate = on;
    QSettings().setValue("effects/slateAnimations", on);
}

}  // namespace effects
