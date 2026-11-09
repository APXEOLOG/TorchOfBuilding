// Tangles (Clockwork Core, Spell Tangle).
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Tangles: Clockwork Core's, or Spell Tangle's (owner, 2026-11-01: base 2, each at your Cast Speed, up to 4).
void CalcContext::tangleCount() {
    tangled = s.clockworkCore || s.spellTangle;
    r.tangles = tangled ? std::min(kMaxTangleCap, kBaseMaxTangles + base("MaxTangle")) : 1.0;
    // Each Tangle attaches to a target once and only one becomes active there; "You can apply 1 additional Tangle(s) to
    // enemies" lets one more attach. I Am the Ultimate One lets every Tangle attach, so the line does nothing for it
    // (owner, 2026-10-30). Spell Tangle's too (owner, 2026-11-02: 1 per target unless Peculiar Vibe or the crafted
    // necklace line adds more), unless the Nether King's "Tangle attaches to Minions instead of enemies" puts them on
    // the build's minions, where every one works.
    const bool onMinions = flagSet("TangleOnMinions") && cfg.flag("has minions");
    if (tangled && !build.tanglesAlwaysAttach && !onMinions) r.tangles = std::min(r.tangles, 1.0 + base("TangleAttach"));
    if (tangled) cfg.vars["activated tangles"] = r.tangles;
    // Dormant Entanglement (tlidb hover): "+40% additional Tangle Damage for each inactivated Tangle", the Tangles past
    // the ones that attach.
    if (tangled && flagSet("DormantEntanglement")) {
        const double inactive = std::min(kMaxTangleCap, kBaseMaxTangles + base("MaxTangle")) - r.tangles;
        if (inactive > 0.0) {
            Mod m = builtin("Damage", ModType::Additional, 40.0 * inactive,
                            std::format("Dormant Entanglement ({:g} inactivated Tangles)", inactive));
            m.requiredTags = bit(SkillTag::Tangle);
            db.add(m);
        }
    }
}

} // namespace tob::calc
