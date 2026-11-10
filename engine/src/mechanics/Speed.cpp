// Cast speed, Mobility skills, triggered casts.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Mobility Skills (owner, 2026-10-28). With Config "used mobility skill recently" the player casts the equipped
// Mobility Skill just often enough to keep its effects up: once per 4 s ("recently"; the "for 4-5 s after using a
// Mobility Skill" buffs stay up too). Each cast takes its cast time from the main skill; its own damage is not
// counted. A Mobility main skill counts every cast. Only a main skill cast by hand loses time: not one cast by
// Clockwork Core, an Activation Medium (other than Still Attack and Motionless) or a Blessing trigger (owner).
// ASSUMED: an Attack Mobility Skill attacks at the weapons' speed with the build's Attack Speed bonuses (a spell at
// its card's Cast Speed); Config "mobility cast time" sets the seconds per cast.
void CalcContext::mobilitySkills() {
    // The Dummy (owner, 2026-11-10): a hand cast's animation pauses the main skill only when you cast or attack with it by
    // hand, not when a trigger casts it (True Flame Immolation by Immolating World's).
    r.pausesForCasts = r.pausesForCasts && !tangled && !s.autoCast && std::none_of(db.mods().begin(), db.mods().end(), [&](const Mod& b) {
                           return b.stat == "BlessingTrigger" && b.value > 0.0 && db.applies(b, ctx);
                       });
    if (s.tags & bit(SkillTag::Mobility)) {
        cfg.flags["used mobility skill recently"] = true;
        if (s.tags & bit(SkillTag::Attack)) cfg.flags["used attack mobility skill recently"] = true;
    } else if (build.mobility && cfg.flag("used mobility skill recently")) {
        const BuildState::MobilitySkill& m = *build.mobility;
        const bool attack = m.tags & bit(SkillTag::Attack);
        const EvalContext mctx{m.tags, 0, &cfg, m.name, &resolver};
        double castTime = 0.0;
        if (const auto t = cfg.var("mobility cast time")) {
            castTime = std::max(0.0, *t);
        } else {
            double speed = m.castSpeed;
            if (attack && !build.weapons.empty()) {
                speed = 0.0;
                for (const WeaponStats& w : build.weapons) speed += w.attackSpeed / static_cast<double>(build.weapons.size());
            }
            speed *= (1.0 + db.sum(ModType::Increased, {attack ? "AttackSpeed" : "CastSpeed", "Speed"}, mctx) / 100.0) *
                     db.more({attack ? "AttackSpeed" : "CastSpeed", "Speed"}, mctx);
            castTime = speed > 0.0 ? 1.0 / speed : 0.0;
        }
        mobilityInterval = kRecentlySeconds;
        const bool byHand = !tangled && !s.autoCast &&
                            std::none_of(db.mods().begin(), db.mods().end(), [&](const Mod& b) {
                                return b.stat == "BlessingTrigger" && b.value > 0.0 && db.applies(b, ctx);
                            });
        if (byHand) loopShare = std::max(0.0, 1.0 - castTime / mobilityInterval);
        if (attack) cfg.flags["used attack mobility skill recently"] = true;
        r.breakdown.add("Speed", std::format("{} cast every {:g} s for its effects: {:.3f} s each, the main skill keeps "
                                             "{:.1f}% of the time{}", m.name, mobilityInterval, castTime, loopShare * 100.0,
                                             byHand ? "" : " (the main skill is not cast by hand)"));
    }
    // "For every Mobility Skill cast recently" (owner, 2026-11-01: from the build's rates): the one cast every 4 s, or a
    // Mobility main skill's own casts of the last 4 s.
    // With the Config switch on, those lines sit at their stack cap (owner, 2026-11-03).
    if (!cfg.var("mobility skills cast recently")) {
        double recent = 0.0;
        if (cfg.flag("used mobility skill recently")) {
            recent = 1.0;
            for (const Mod& m : db.mods())
                if (m.per && m.per->var == "mobility skills cast recently")
                    recent = std::max({recent, m.per->maxStacks.value_or(1.0), m.per->maxSteps.value_or(1.0)});
        }
        if ((s.tags & bit(SkillTag::Mobility)) && castsPerSecond) recent = std::max(recent, *castsPerSecond * kRecentlySeconds);
        cfg.vars["mobility skills cast recently"] = recent;
    }
}

// --- Speed and projectiles ---------------------------------------------------------------------
void CalcContext::castRate() {
    castInc = db.sum(ModType::Increased, {"CastSpeed", "Speed"}, ctx);
    castMore = db.more({"CastSpeed", "Speed"}, ctx);
    r.castsPerSecond = std::min(kMaxActionsPerSecond, s.baseCastSpeed * (1.0 + castInc / 100.0) * castMore) * loopShare;
    // Scorching Beam's Fire Explosion comes once per trip to max (owner): "for every explosion ... recently" counts
    // those of the last 4 s.
    if (spendsChannel && s.spellParts.size() >= 2 && !cfg.var("explosions recently"))
        cfg.vars["explosions recently"] = kRecentlySeconds * r.castsPerSecond / channelRounds;
}

// "Triggers the Main Active Skill every 1.5 s" (owner, 2026-11-01): one more cast every interval, beside your own,
// whatever the Cast Speed. ASSUMED: each is a full cast of the main skill, and "for Triggered Skills" lines do not
// reach it (see docs/mechanics/needs-dummy-testing.md).
void CalcContext::triggeredCasts() {
    if (!sentry && isMain) {
        double triggered = 0.0;
        for (const Mod& m : db.mods())
            if (m.stat == "MainSkillTriggerInterval" && m.value > 0.0 && db.applies(m, ctx)) triggered += 1.0 / m.value;
        if (triggered > 0.0) {
            const double own = r.castsPerSecond;
            r.castsPerSecond = std::min(kMaxActionsPerSecond, own + triggered);
            r.breakdown.add("Speed", std::format("{:.3g} triggered casts a second on top of {:.3g} of your own", triggered, own));
        }
    }
    // A skill only a trigger casts (Gemma's Cold Pulse, Build.cpp): the trigger's rate, whatever the Cast Speed.
    if (const auto rate = build.config.var("triggered casts per second")) {
        r.castsPerSecond = std::min(kMaxActionsPerSecond, *rate);
        r.breakdown.add("Speed", std::format("Cast only by its trigger: {:.3g} a second", r.castsPerSecond));
    }
}

} // namespace tob::calc
