// Synthetic Troops (owner, 2026-11-03): a troop skill's damage is its troops'.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"
#include "DpsOnly.h"

namespace tob::calc {

// Synthetic Troops act in whole 1/15 s steps (owner's Spider Tank clips, 2026-11-10).
constexpr double kTroopTicksPerSecond = 15.0;

// --- Synthetic Troops (owner, 2026-11-03) ------------------------------------------------------
// A troop skill's damage is its troops' (Build.cpp loadTroops), and every troop hits the dummy. Every debuff on the
// enemy counts for their hits, resistance cuts included; your own lines reach them only when they say so
// (Minion-tagged mods). Command is one multiplier, +3% additional damage a point. Each troop casts its cooldown skills
// whenever they are ready and its other skill in between. A skill's buff on casting ("Gains a buff when casting this
// skill") is up for its share of the time, for all the troop's skills; Blitz Strike's "+100% for the next Burst
// Hammer" reaches as many Burst Hammers as there are Blitz Strikes. A skill cast when you cast the troop skill
// (Destructive Light Cannon) comes once per recast. Troops
// deal Double Damage and inflict Ignite, Wilt and Trauma as you do, from their own lines (owner, 2026-11-03).
// Recasts (owner, 2026-11-03): Summon Grim Phantom is cast on its cooldown; another troop skill is cast by its
// Activation Medium every few seconds (Rhythm), at your Cast Speed with Config "recast troop skills at cast speed", or
// never once its troops are up (Config "troop skill casts per second" sets the rate). Each cast resummons troops in
// order, one at a time (+N with Rally), so each troop is replaced once every troops / N casts, and its cooldowns start
// over: a cooldown skill is used ceil(time between resummons / cooldown) times per resummon. Pyromania's Persistent
// Fire Damage is that much a second, as damage over time (no crit, Double Damage or armor). ASSUMED: the troop skill's
// own cooldown (a Module's 4 s, 0.1 s with Order Calling) limits a Medium's triggers as it does your casts, a cooldown starts
// when its skill is used, two skills without one share the time equally, all the troops share one dummy's ailment
// stack limits (owner: for now), and Burst Hammer's use of your Tenacity Blessing is not counted yet.
// Spirit Magi follow the same rules (owner, 2026-11-04; Build.cpp loadMagus): a Magus casts its Empower Skill on its
// cooldown and uses its Base Skill in between, each use an Enhanced Skill by the Enhanced chance (+30% from Stage 2).
// Its Empower buff is up for its share of the time. Stage 5: +50% additional damage. ASSUMED: no base Enhanced chance.
SkillDpsResult CalcContext::troopsAndMagi() {
    r.pausesForCasts = false;   // the minions attack on through your casts
    troopMods();   // Troops.cpp
    magusTraits();   // Magi.cpp
    troopUses();   // Troops.cpp
    troopOverload();   // Troops.cpp
    troopRotation();   // Troops.cpp
    magusNourishment();   // Magi.cpp
    troopSkillMods();   // Troops.cpp
    fullBloom();   // Magi.cpp
    euphoria();   // Magi.cpp
    troopHits();   // Troops.cpp
    troopAilments();   // Troops.cpp
    troopSheet();   // Troops.cpp
    return r;
}

void CalcContext::troopMods() {
    magus = s.minions.magusStage > 0;
    // "Spirit Magus Skill Damage" lines (Whirlwind Tango's -60%, the Alchemist's) are the Magi's own, Minion words or not.
    for (const Mod& m : db.mods())
        if ((m.requiredTags & bit(SkillTag::Minion)) || (magus && (m.requiredTags & bit(SkillTag::SpiritMagus))) ||
            m.stat == "DamageTaken" || m.stat == "HitDamageTaken" || m.stat == "DotDamageTaken" ||
            m.stat == "CritDamageTaken" || (m.stat == "Penetration" && m.group == kEnemyDebuffGroup) ||
            m.stat == "EnemyResistanceIncrease" ||
            m.stat.starts_with("MinionAilment"))
            troopDb.add(m);
        else if (m.effectStat == "AuraEffect" && m.stat != "AuraEffect") {
            // Your auras reach every Magus and Synthetic Troop (owner, 2026-11-07: Rejuvenation; Weapon Amplification's
            // "you and allies"), at your Aura Effect.
            Mod own = m;
            own.value = db.effectiveValue(m, EvalContext{0, 0, &cfg, "", nullptr});
            own.effectStat.clear();
            own.per = {};
            troopDb.add(std::move(own));
        } else if (const auto support = s.minions.troopSupportTags.find(m.source); support != s.minions.troopSupportTags.end()) {
            // A support on the troop skill needs no Minion words: it applies to the minions' skills with its tags.
            Mod own = m;
            own.requiredTags |= support->second;
            troopDb.add(std::move(own));
        }
    command = std::clamp(cfg.varOr("command", 0.0), -100.0, 100.0);
    if (command > 0.0) {
        Mod m = builtin("Damage", ModType::Additional, 3.0 * command, std::format("Command ({:g})", command));
        m.requiredTags = bit(SkillTag::SyntheticTroop) | bit(SkillTag::Minion);
        troopDb.add(std::move(m));
    }
    if (!magus) commandSteps();
    // Bond (tlidb hover; owner, 2026-11-06): per stack +40% Minion Damage and +10% Minion Attack and Cast Speed, on builds with Bond.
    if (const double bond = cfg.flag("having bond") ? cfg.varOr("stack of bond", 0.0) : 0.0; bond > 0.0)
        for (const auto& [stat, each] : {std::pair{"Damage", 40.0}, {"AttackSpeed", 10.0}, {"CastSpeed", 10.0}}) {
            Mod m = builtin(stat, ModType::Increased, each * bond, std::format("Bond ({:g})", bond));
            m.requiredTags = bit(SkillTag::Minion);
            troopDb.add(std::move(m));
        }
    levelFactor = skillLevelDamageMultiplier(s.level);
    if (magus && !build.magi.inMap.empty()) {
        std::string out;
        for (const auto& [name, count] : build.magi.inMap) out += std::format("{}{} {}", out.empty() ? "" : ", ", name, count);
        r.breakdown.add("Troops", std::format("Spirit Magi in the map (at most {}): {}", build.magi.cap, out));
    }
    if (magus) r.breakdown.add("Troops", std::format("{} Spirit Magi, Base Damage {:g} (Lv. {}, x{:.3f} for the levels past 20), Stage {}",
                                                     s.minions.troops, s.minions.baseDamage, s.level, levelFactor, s.minions.magusStage));
    else r.breakdown.add("Troops", std::format("{} troops, Base Damage {:g} (Lv. {}, x{:.3f} for the levels past 20), Command {:g}",
                                               s.minions.troops, s.minions.baseDamage, s.level, levelFactor, command));
    troopTags = bit(SkillTag::Minion) | bit(magus ? SkillTag::SpiritMagus : SkillTag::SyntheticTroop);
    if (s.minions.magusStage >= 5) {
        Mod m = builtin("Damage", ModType::Additional, 50.0, "Spirit Magus Stage 5");
        m.requiredTags = troopTags;
        troopDb.add(std::move(m));
    }
}

// Command's sources for the Dummy (owner, 2026-11-10), with the values where a line that reads Command steps: its
// threshold ("when having at least 70 Command") and each whole "for every N Command" (every 5 at the finest; the
// Dummy draws straight lines between them).
void CalcContext::commandSteps() {
    if (!build.command) return;
    CommandGains g = *build.command;
    const double cap = std::max(0.0, std::min(g.cap, 100.0));
    for (const Mod& m : db.mods()) {
        for (const Condition& c : m.conditions)
            if (c.var == "command" && c.atLeast > 0.0 && c.atLeast <= cap) g.steps.push_back(c.atLeast);
        if (!m.per || m.per->var != "command" || m.per->per <= 0.0 || m.per->exact) continue;
        const double each = m.per->per, stride = std::max(each, 5.0);
        for (double v = each; v <= cap + 1e-9; v += each)
            if (std::fmod(v + 1e-9, stride) < 1e-6) g.steps.push_back(v);
    }
    std::ranges::sort(g.steps);
    g.steps.erase(std::unique(g.steps.begin(), g.steps.end(), [](double a, double b) { return std::abs(a - b) < 1e-6; }), g.steps.end());
    r.command = std::move(g);
}

void CalcContext::troopUses() {
    const bool withSummon = std::ranges::any_of(s.minions.skills, [](const MainSkill::MinionSkill& ms) { return ms.withSummon; });
    if (const double every = base("TriggerEvery"); every > 0.0) recasts = 1.0 / every;
    else if (withSummon || cfg.flag("recast troop skills at cast speed")) {
        recasts = std::min(kMaxActionsPerSecond, s.baseCastSpeed * (1.0 + db.sum(ModType::Increased, {"CastSpeed", "Speed"}, ctx) / 100.0) *
                                                     db.more({"CastSpeed", "Speed"}, ctx));
    }
    // A Module's 4 s cooldown is 0.1 s with Moto's Order Calling (owner, 2026-11-04).
    double troopCooldown = s.cardCooldown;
    if (s.name.starts_with("Module: "))
        for (const Mod& m : db.mods())
            if (m.stat == "ModuleCooldownSet" && db.applies(m, ctx)) troopCooldown = std::min(troopCooldown, m.value);
    // Moto's Fuel War with War: the troop skill triggered every 0.1 s, past a Modularization Skill's cooldown.
    if (flagSet("IgnoreModuleCooldown") && s.name.starts_with("Module: ")) troopCooldown = 0.0;
    if (const double every = base("FuelWarEvery"); every > 0.0) recasts = std::max(recasts, 1.0 / every);
    if (troopCooldown > 0.0 && characterRecovery > 0.0) recasts = std::min(recasts, characterRecovery / troopCooldown);
    recasts = std::max(0.0, cfg.varOr("troop skill casts per second", recasts));
    const double atATime = std::max(1.0, 1.0 + base("TroopsSummonedAtATime"));
    const double resummonCycle = recasts > 0.0 && !s.minions.troopsAutoSummon && s.minions.troops > 0
                                     ? std::ceil(s.minions.troops / atATime) / recasts : 0.0;
    if (recasts > 0.0)
        r.breakdown.add("Troops", std::format("{} cast {:.3g} times a second{}", s.name, recasts,
                                              resummonCycle > 0.0 ? std::format(": each troop resummoned every {:.3g} s ({:g} at a time)",
                                                                                resummonCycle, atATime) : ""));
    // Overload Program: troops are defeated 6 s after spawning unless resummoned before (owner, 2026-11-04). A troop
    // lives `life` s (0: until the end), its slot filled `alive` of the time.
    life = resummonCycle;
    if (const double lifetime = base("TroopLifetime"); lifetime > 0.0) {
        life = resummonCycle > 0.0 ? std::min(resummonCycle, lifetime) : lifetime;
        if (!s.minions.troopsAutoSummon) alive = resummonCycle > 0.0 ? life / resummonCycle : 0.0;
        r.breakdown.add("Troops", std::format("Defeated {:g} s after spawning: each troop up {:.0f}% of the time", lifetime, alive * 100.0));
    }
    // "For every Spider Tank summoned by this skill", Machine Army's "For each Minion on the field": the troops up.
    cfg.vars.try_emplace("troops summoned", s.minions.troops * alive);
    cfg.vars.try_emplace("minions on the field", s.minions.troops * alive);
}

// Back-to-back Enhanced procs share a use (dummy clips, 2026-11-04): k in a row land the hits of k + 1 uses, so a proc
// lands its hits less a use's for the chance that the one before it was Enhanced too. ASSUMED for Thunderlight Arrow.
double CalcContext::useHits(const MainSkill::MinionSkill& ms) {
    return ms.enhanced ? (ms.hits - enhancedChance * ms.sharedHits) * magusCastings : ms.hits;
}

double CalcContext::useRolls(const MainSkill::MinionSkill& ms) {
    return ms.rolls * useHits(ms) / ms.hits;
}

EvalContext CalcContext::skillCtx(const MainSkill::MinionSkill& ms) {
    return EvalContext{ms.tags | troopTags, 0, &cfg, s.name, &resolver};
}

// Moto's Overload (owner, 2026-11-04): a buff on all your minions, 4 s at base with Skill Effect Duration
// bonuses, whose "+60% additional damage" takes Overload Effect and Empower Effect bonuses (tlidb hover). Order
// Calling gives it when you cast any minion (Summon) skill, at most once per its 12 s cooldown: the troop skill's
// recasts and the Summon skills cast on their cooldowns (Dark Gate, Machine Army; Config "other summon skill
// casts per second"), to the troops summoned within 4 s after too; Overload Program at spawning. A new Overload refreshes the old. All In's
// bonus is for a troop's first Overload only, so resummoned troops keep it. The "when Minions have Overload"
// lines count for its uptime, as multipliers of their own. ASSUMED: Order Calling's 12 s cooldown takes no
// Cooldown Recovery Speed, Overload Program's 6 s takes the duration bonuses, and the uptime averages the bonus. Overload lasting 4 s x Veteran's +80% is
// the game's: a little over 7 s in the owner's run; Minion Duration does not lengthen it (owner, 2026-11-04).
void CalcContext::troopOverload() {
    if (const double grants = base("OverloadGrantsDamage"); grants > 0.0) {
        constexpr double kOverloadSeconds = 4.0, kOverloadSettle = 240.0;
        const double durationScale = (1.0 + db.sum(ModType::Increased, {"OverloadDuration", "SkillEffectDuration"}, ctx) / 100.0) *
                                     db.more({"OverloadDuration", "SkillEffectDuration"}, ctx);
        const double cooldown = base("OverloadOnSummon"), window = base("OverloadWindow");
        // Each Summon skill cast on its own cooldown, all starting together (ASSUMED): Order Calling comes with the
        // first cast after its cooldown, on average every `period` s (Config "other summon skill casts per second"
        // stands for the other skills).
        std::vector<double> cycles = build.summonCycles;
        std::vector<std::string> names = build.summonSkills;
        if (const auto rate = cfg.var("other summon skill casts per second")) {
            cycles = *rate > 0.0 ? std::vector{1.0 / *rate} : std::vector<double>{};
            names.assign(cycles.size(), "");
        }
        const bool ownCasts = cycles.empty();
        if (recasts > 0.0) {
            cycles.push_back(1.0 / recasts);
            names.emplace_back();
        }
        names.resize(cycles.size());
        double period = 0.0;
        if (cooldown > 0.0 && !cycles.empty()) {
            constexpr int kOrderCallings = 200;
            double ready = 0.0, last = 0.0;
            for (int i = 0; i < kOrderCallings; ++i) {
                last = std::numeric_limits<double>::max();
                for (const double c : cycles) last = std::min(last, std::ceil(ready / c - 1e-9) * c);
                ready = last + cooldown;
            }
            period = last / (kOrderCallings - 1);
        }
        const double spawn = base("OverloadOnSpawn") * durationScale;
        const double span = life > 0.0 ? life : kOverloadSettle;
        // With only the troop skill's recasts, each spawn falls on one of the casts between two Order Callings (the
        // time since the last one is k casts); with other Summon skills, anywhere between them.
        constexpr int kOverloadPhases = 240;
        const int casts = period <= 0.0 ? 1 : ownCasts ? std::max(1, static_cast<int>(std::lround(period * recasts))) : kOverloadPhases;
        double first = 0.0, later = 0.0;
        for (int k = 0; k < casts; ++k) {
            std::vector<std::pair<double, double>> gains;   // (time after spawning, duration)
            if (spawn > 0.0) gains.emplace_back(0.0, spawn);
            if (period > 0.0) {
                const double since = ownCasts ? k / recasts : (k + 0.5) / casts * period;
                if (since <= window + 1e-9) gains.emplace_back(0.0, kOverloadSeconds * durationScale);
                for (double t = period - since; t < span; t += period)
                    gains.emplace_back(t, kOverloadSeconds * durationScale);
            }
            std::ranges::sort(gains);
            double at = 0.0, end = 0.0;
            bool any = false, isFirst = false;
            for (const auto& [t, d] : gains) {
                if (any) (isFirst ? first : later) += std::max(0.0, std::min(end, t) - at);
                if (any && t <= at) {
                    end = std::max(end, t + d);   // at the same moment: one gain
                    continue;
                }
                isFirst = !any;
                any = true;
                at = t;
                end = t + d;
            }
            if (any) (isFirst ? first : later) += std::max(0.0, std::min(end, span) - at);
        }
        first /= casts * span;
        later /= casts * span;
        // The Dummy steps it (owner, 2026-11-10): Config "overload up" holds it down (0), up (1) or a troop's first (2).
        if (const auto held = cfg.var("overload up")) {
            first = *held >= 2.0 ? 1.0 : 0.0;
            later = *held >= 2.0 ? 0.0 : std::clamp(*held, 0.0, 1.0);
        } else if (period > 0.0 && spawn <= 0.0 && life <= 0.0) {
            r.overload = OverloadCycle{cycles, names, cooldown, kOverloadSeconds * durationScale, false};
        }
        const double effect = grants * (1.0 + db.sum(ModType::Increased, {"OverloadEffect", "EmpowerEffect"}, ctx) / 100.0) *
                              db.more({"OverloadEffect", "EmpowerEffect"}, ctx);
        const double firstEffect = effect * db.more({"OverloadFirstEffect"}, ctx);
        if (r.overload) r.overload->firstDiffers = std::abs(firstEffect - effect) > 1e-9;
        const double withOverload = db.more({"OverloadDamage"}, ctx);
        const double average = 1.0 - first - later + (first * (1.0 + firstEffect / 100.0) + later * (1.0 + effect / 100.0)) * withOverload;
        r.breakdown.add("Troops", std::format("Overload up {:.0f}% of the time ({:.0f}% the first), +{:.4g}% additional damage "
                                              "(+{:.4g}% the first) x{:.3f} with it: x{:.4f} on average",
                                              (first + later) * 100.0, first * 100.0, effect, firstEffect, withOverload, average));
        Mod m = builtin("Damage", ModType::Additional, (average - 1.0) * 100.0, "Overload");
        m.requiredTags = troopTags;
        troopDb.add(std::move(m));
        if (const double speed = db.sum(ModType::Increased, {"OverloadSpeed"}, ctx); speed > 0.0) {
            overloadUp = first + later;
            overloadSpeed = speed;
            if (overloadUp > 0.0)
                overloadUpDamage = (first * (1.0 + firstEffect / 100.0) + later * (1.0 + effect / 100.0)) * withOverload / overloadUp;
            overloadAverageDamage = average;
            Mod sm = builtin("Speed", ModType::Increased, speed * (first + later), "Overload");
            sm.requiredTags = troopTags;
            troopDb.add(std::move(sm));
        }
    }
}

// Charge Calling's Self-Destruct (owner, 2026-11-10): a troop explodes about at once at the dummy (Config "self-destruct
// seconds", at most 1 s), and a new one comes only when the troop skill is cast again into the empty slot, each cast
// bringing its "at a time" count (2 with Charge Calling, 3 with Rally too). So each troop explodes once every
// max(seconds to explode, rounded up to Fuel War's 0.1 s triggers; the troops' share of the casts). On the Dummy's Cold
// Start nothing explodes until those seconds after the first cast (owner).
double CalcContext::selfDestructRate(bool report) {
    const double seconds = std::clamp(cfg.varOr("self-destruct seconds", 0.0), 0.0, 1.0);
    const double every = base("FuelWarEvery");
    const double period = every > 0.0 ? std::ceil(seconds / every - 1e-9) * every : seconds;
    const double atATime = std::max(1.0, 1.0 + base("TroopsSummonedAtATime"));
    const double troops = std::max(1, s.minions.troops);
    const double byCasts = recasts * atATime / troops;
    const double rate = (period > 0.0 ? std::min(1.0 / period, byCasts) : byCasts) * cfg.varOr("self-destruct started", 1.0);
    if (report && seconds > 0.0) r.coldRamps.push_back({"self-destruct started", "Self-Destruct", 1.0, 0.0, 1.0 / seconds, 1.0});
    // Mechanical Parts (owner, 2026-11-10): a chance on each explosion, each pick-up counted for 4 s on its own; Artificial
    // Moon's bonus is up while one came in the last 4 s. Config "mechanical parts picked up recently" sets the count.
    const double chance = std::clamp(base("MechanicalPartChance") / 100.0, 0.0, 1.0);
    const double inFourSeconds = troops * rate * kRecentlySeconds;
    if (!build.config.var("mechanical parts picked up recently")) cfg.vars["mechanical parts picked up recently"] = chance * inFourSeconds;
    if (!build.config.var("mechanical part recently uptime"))
        cfg.vars["mechanical part recently uptime"] = chance > 0.0 ? 1.0 - std::pow(1.0 - chance, inFourSeconds) : 0.0;
    if (report && chance > 0.0)
        r.breakdown.add("Troops", std::format("Mechanical Parts picked up in the last 4 s: {:.3g} (one up {:.0f}% of the time)",
                                              *cfg.var("mechanical parts picked up recently"), *cfg.var("mechanical part recently uptime") * 100.0));
    if (report)
        r.breakdown.add("Troops", std::format("Self-Destruct: each troop explodes {:.3g} times a second ({:g} s to explode, {} cast {:.3g} "
                                              "times a second, {:g} at a time)", rate, seconds, s.name, recasts, atATime));
    return rate;
}

// Uses a second: cooldown skills whenever ready, the others in the time left.
void CalcContext::troopRotation() {
    n = s.minions.skills.size();
    perSecond = std::vector<double>(n, 0.0); speeds = std::vector<double>(n, 0.0); magusCycle = std::vector<double>(n, 0.0);
    overloadPairing = std::vector<double>(n, 1.0);
    magusSpeedBuffs.clear();
    // "+20% Minion Attack and Cast Speed for 4 s when your Synthetic Troops deal Double Damage" (Mechanical Throne):
    // up min(1, Double Damage hits a second of all the troops x 4 s), from their speeds without it (ASSUMED).
    std::vector<Mod> onDouble;
    for (const Mod& m : db.mods())
        if (m.stat == "SpeedOnTroopDoubleDamage" && db.applies(m, ctx)) onDouble.push_back(m);
    rotate(onDouble.empty());
    if (!onDouble.empty()) {
        double doubles = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            doubles += s.minions.troops * alive * perSecond[i] * useHits(s.minions.skills[i]) *
                       std::clamp(troopDb.sum(ModType::Base, {"DoubleDamageChance"}, skillCtx(s.minions.skills[i])) / 100.0, 0.0, 1.0);
        for (const Mod& m : onDouble) {
            const double uptime = std::min(1.0, doubles * m.castBuffSeconds);
            Mod sm = builtin("Speed", ModType::Increased, m.value * uptime, m.source);
            sm.requiredTags = troopTags;
            troopDb.add(std::move(sm));
            r.breakdown.add("Troops", std::format("+{:g}% Minion Attack and Cast Speed for {:g} s on Double Damage ({:.3g} a second): "
                                                  "up {:.0f}% of the time", m.value, m.castBuffSeconds, doubles, uptime * 100.0));
        }
        rotate(true);
    }
    // The skills' buffs on the troop, up min(1, uses a second x duration) of the time.
    for (std::size_t i = 0; i < n; ++i)
        for (Mod m : s.minions.skills[i].buffs) {
            const double uptime = std::min(1.0, perSecond[i] * m.castBuffSeconds);
            m.value *= uptime;
            // A Magus' Empower Skill buff (Gold Rush's Euphoria) takes the Magi's Empower Skill Effect (Source, owner 2026-11-07).
            double effect = 1.0;
            if (magus && s.minions.skills[i].empower && m.source.starts_with("Minion skill: ")) {
                const EvalContext mc = skillCtx(s.minions.skills[i]);
                effect = (1.0 + troopDb.sum(ModType::Increased, {"EmpowerEffect"}, mc) / 100.0) * troopDb.more({"EmpowerEffect"}, mc);
                m.value *= effect;
            }
            m.castBuffSeconds = 0.0;
            m.requiredTags |= troopTags;
            m.skillScope = s.name;
            r.breakdown.add("Troops", std::format("{} buff ({}) up {:.0f}% of the time{}", s.minions.skills[i].name, m.stat, uptime * 100.0,
                                                  effect != 1.0 ? std::format(", Empower Skill Effect x{:.2f}", effect) : ""));
            if (magus && uptime > 0.0 && uptime < 1.0 && (m.stat == "AttackSpeed" || m.stat == "CastSpeed" || m.stat == "Speed") &&
                (m.type == ModType::Increased || m.type == ModType::Additional))
                magusSpeedBuffs.push_back({m, uptime});
            troopDb.add(std::move(m));
        }
    if (magus) rotate(false);   // an Empower Skill's speed buff
    for (std::size_t i = 0; i < n; ++i) {
        if (s.minions.skills[i].enhanced) r.magusEnhancedPerSecond += perSecond[i];
        if (s.minions.skills[i].ultimate) r.magusUltimatePerSecond += perSecond[i];
        r.magusUsesPerSecond += perSecond[i];
    }
}

// A Magus' uses a second, each use rounded up to whole frames. An Empower Skill's speed buff (Thundercloud Surge's +35%
// additional Attack Speed) is rounded while it is up and while it is down, then the rates averaged by its uptime, as
// Overload is (owner, 2026-12-03: rounding the averaged speed lost a Lv. 16 Thunder Magus 3.6% of its uses: 21 frames
// for 18 up and 24 down).
double CalcContext::magusFramedSpeed(const MainSkill::MinionSkill& ms, const EvalContext& mc, std::string_view speedStat,
                                     double speedInc, double speedMore) {
    std::vector<std::pair<const MagusSpeedBuff*, double>> own;   // each buff and its full value
    for (const MagusSpeedBuff& b : magusSpeedBuffs)
        if ((b.averaged.stat == speedStat || b.averaged.stat == "Speed") && troopDb.applies(b.averaged, mc)) {
            const double averaged = troopDb.effectiveValue(b.averaged, mc);
            own.emplace_back(&b, averaged / b.uptime);
            if (b.averaged.type == ModType::Increased) speedInc -= averaged;
            else speedMore /= 1.0 + averaged / 100.0;
        }
    auto framed = [&](double inc, double more) {
        const double speed = std::min(kMaxActionsPerSecond, ms.castSpeed * (1.0 + inc / 100.0) * more);
        return kFramesPerSecond / std::max(1.0, std::ceil(kFramesPerSecond / speed - 1e-9));
    };
    // Every buff up or down on its own (one Empower Skill a Magus: one buff, or a few with the same uptime).
    double average = 0.0;
    for (std::size_t up = 0; up < (std::size_t{1} << own.size()); ++up) {
        double weight = 1.0, inc = speedInc, more = speedMore;
        for (std::size_t k = 0; k < own.size(); ++k) {
            const bool on = (up >> k) & 1u;
            weight *= on ? own[k].first->uptime : 1.0 - own[k].first->uptime;
            if (!on) continue;
            if (own[k].first->averaged.type == ModType::Increased) inc += own[k].second;
            else more *= 1.0 + own[k].second / 100.0;
        }
        if (weight > 0.0) average += weight * framed(inc, more);
    }
    return average;
}

void CalcContext::rotate(bool report) {
std::ranges::fill(perSecond, 0.0);
double busy = 0.0;
double baseUse = 0.0;   // a Magus' Base Skill: seconds a use
for (std::size_t i = 0; i < n; ++i) {
    const MainSkill::MinionSkill& ms = s.minions.skills[i];
    const EvalContext mc = skillCtx(ms);
    const std::string_view speedStat = (ms.tags & bit(SkillTag::Attack)) ? "AttackSpeed" : "CastSpeed";
    const double speedInc = troopDb.sum(ModType::Increased, {speedStat, "Speed"}, mc);
    const double speedMore = troopDb.more({speedStat, "Speed"}, mc);
    speeds[i] = std::min(kMaxActionsPerSecond, ms.castSpeed * (1.0 + speedInc / 100.0) * speedMore);
    // A Magus' use takes its time rounded up to whole frames (owner's Fire Magus clips, 2026-11-10: Blazing Dance every 13,
    // 15, 16, 17 and 10 frames at 12.2, 14.2, 15.3, 16.2 and 9.4 unrounded; 2026-11-04: 0.8 / 1.54 lands 16 frames apart).
    // Towering Mountains has its own fit (owner adopted 2026-11-12, replacing the 2026-11-10 one): at speed multiplier m a use
    // takes round(1.2 / m) + round(11.8 / m) + ceil(26 / m) + 7 frames. ASSUMED: a fit, not read from the game; the small
    // round(1.2 / m) part (one frame below x2.4) has no known stage of the animation. It matches 19 of the owner's 20 Rock
    // Magus clips (x1.06-x5.05, docs/review/spirit-magus-questions.md); x4.50 measured 17 frames where it gives 16. No rule
    // of up to three parts fits all 20; the 2026-11-10 fit missed 5.
    if (magus && ms.name == "Towering Mountains") {
        const double m = speeds[i] / std::max(1e-9, ms.castSpeed);
        speeds[i] = kFramesPerSecond / (std::round(1.2 / m) + std::round(11.8 / m) + std::ceil(26.0 / m - 1e-9) + 7.0);
    } else if (magus) {
        speeds[i] = magusFramedSpeed(ms, mc, speedStat, speedInc, speedMore);
    }
    // A Synthetic Troop's use takes its time rounded up to whole 1/15 s (owner's Spider Tank clips, 2026-11-10: Aimed Shot
    // every 6, 8, 10 and 12 frames at 5.07, 4.64/4.24/3.78, 3.45 and 2.89 a second). Modules are not tested yet.
    else if (!s.name.starts_with("Module: ")) {
        // Overload's speed is rounded while it is up and while it is down, then the rates averaged by its uptime.
        auto ticked = [&](double inc) {
            const double speed = std::min(kMaxActionsPerSecond, ms.castSpeed * (1.0 + inc / 100.0) * speedMore);
            return kTroopTicksPerSecond / std::max(1.0, std::ceil(kTroopTicksPerSecond / speed - 1e-9));
        };
        const double without = speedInc - overloadSpeed * overloadUp;
        const double down = ticked(without), up = overloadSpeed > 0.0 ? ticked(without + overloadSpeed) : down;
        speeds[i] = overloadSpeed > 0.0 ? (1.0 - overloadUp) * down + overloadUp * up : ticked(speedInc);
        // The faster uses come while Overload's damage is up: the hits' average is the uptime's, not two averages
        // multiplied (owner's Moto1 run, 2026-11-10: 862K against 441K down and 1,176K up at 57% up).
        if (overloadSpeed > 0.0)
            overloadPairing[i] = ((1.0 - overloadUp) * down + overloadUp * up * overloadUpDamage) / (speeds[i] * overloadAverageDamage);
    }
    if (ms.cooldown <= 0.0 && !ms.withSummon && !ms.enhanced) baseUse = 1.0 / speeds[i];
}
for (std::size_t i = 0; i < n; ++i) {
    const MainSkill::MinionSkill& ms = s.minions.skills[i];
    const EvalContext mc = skillCtx(ms);
    if (ms.withSummon) {
        perSecond[i] = std::min(recasts, speeds[i]);
        busy += perSecond[i] / speeds[i];
        if (report) r.breakdown.add("Troops", std::format("{} with each cast of {} ({:.3g} a second): {:.3g} a second", ms.name, s.name,
                                              recasts, perSecond[i]));
        continue;
    }
    if (ms.selfDestruct) {
        perSecond[i] = selfDestructRate(report);
        continue;
    }
    if (ms.ultimate && (tango || cannotUseUltimate)) continue;   // set below
    if (ms.cooldown <= 0.0) continue;
    const double cooldown = ms.cooldown / ((1.0 + troopDb.sum(ModType::Increased, {"CooldownRecoverySpeed"}, mc) / 100.0) *
                                           troopDb.more({"CooldownRecoverySpeed"}, mc));
    // A Magus fills its Empower Skill's cooldown with whole uses, then casts it (dummy clips, 2026-11-04, ASSUMED: 11.0 s
    // at 0.8 s uses, 10.53 s at 0.533 s). From the speeds without the Empower's own buff: Thundercloud Surge's clip is 11 s too.
    if (magus && magusCycle[i] <= 0.0 && ms.ultimate) {
        // The Ultimate (owner, 2026-11-04): 8 s from each use, with Cooldown Recovery, and Gentle Zephyr's +14% additional for
        // every stack it holds. ASSUMED: whole uses fill it, with no time added for its cast (his clips: 3.4-3.8 s at 10 stacks).
        const double recovery = cooldown / (1.0 + magusStat("UltimateCooldownRecovery") / 100.0);
        double cycle = recovery;
        for (int pass = 0; pass < 4; ++pass) {
            double held = 0.0;
            nourishedShare(1.0 / cycle, nourishInterval(), static_cast<int>(magusStat("NourishmentGain")), static_cast<int>(magusStat("NourishmentMaxStacks")),
                           magusStat("NourishmentLoss") / 100.0, magusStat("NourishmentLossPerStack") / 100.0, &held);
            cycle = recovery / (1.0 + magusStat("FullBloomUltimateCooldown") * held / 100.0);
            if (baseUse > 0.0) cycle = std::ceil(cycle / baseUse - 1e-9) * baseUse;
        }
        magusCycle[i] = std::max(cycle, 1.0 / speeds[i]);
    }
    if (magus && magusCycle[i] <= 0.0)
        magusCycle[i] = baseUse > 0.0 ? std::ceil(cooldown / baseUse - 1e-9) * baseUse + 1.0 / speeds[i] : cooldown + 1.0 / speeds[i];
    perSecond[i] = 1.0 / (magus ? magusCycle[i] : std::max(cooldown, 1.0 / speeds[i]));
    if (life > 0.0 && cooldown > 0.0) perSecond[i] = std::min(speeds[i], std::ceil(life / cooldown - 1e-9) / life);
    busy += perSecond[i] / speeds[i];
    if (report && !(tango && !cannotUseUltimate))
        r.breakdown.add("Troops", std::format("{} whenever ready (cooldown {:.3g} s): {:.3g} a second", ms.name, cooldown, perSecond[i]));
}
auto filler = [](const MainSkill::MinionSkill& ms) { return ms.cooldown <= 0.0 && !ms.withSummon && !ms.selfDestruct; };
const auto fillers = std::ranges::count_if(s.minions.skills, filler);
// A Magus' uses split by the Enhanced chance, each at its own cast speed.
double useTime = 0.0;
auto useShare = [&](const MainSkill::MinionSkill& ms) { return ms.enhanced ? enhancedChance : 1.0 - enhancedChance; };
if (magus)
    for (std::size_t i = 0; i < n; ++i)
        if (filler(s.minions.skills[i])) useTime += useShare(s.minions.skills[i]) / speeds[i];
for (std::size_t i = 0; i < n; ++i)
    if (filler(s.minions.skills[i])) {
        perSecond[i] = magus ? (useTime > 0.0 ? std::max(0.0, 1.0 - busy) / useTime * useShare(s.minions.skills[i]) : 0.0)
                             : std::max(0.0, 1.0 - busy) / static_cast<double>(fillers) * speeds[i];
        if (report && !(tango && !cannotUseUltimate))
            r.breakdown.add("Troops", std::format("{} in between: {:.3g} a second", s.minions.skills[i].name, perSecond[i]));
    }
// Whirlwind Tango (owner, 2026-11-07): with no cooldown, the Merged Magus uses only its Ultimate. Soft Storm: an Ultimate,
// with no cast time, for every 2 Enhanced Skill uses; the Magus cannot use it itself.
// Its Empower Skill still comes on its cooldown when Config lets a Merged Magus use it (owner's clip, 2026-11-07: Gold Rush
// on and off under Tango); the Ultimate fills the rest of the time.
if (tango && !cannotUseUltimate) {
    double empowering = 0.0;
    for (std::size_t i = 0; i < n; ++i)
        if (s.minions.skills[i].empower) empowering += perSecond[i] / speeds[i];
    for (std::size_t i = 0; i < n; ++i)
        perSecond[i] = s.minions.skills[i].ultimate ? speeds[i] * std::max(0.0, 1.0 - empowering)
                       : s.minions.skills[i].empower ? perSecond[i] : 0.0;
}
if (softStorm > 0.0) {
    double enhanced = 0.0;
    for (std::size_t i = 0; i < n; ++i)
        if (s.minions.skills[i].enhanced) enhanced += perSecond[i];
    for (std::size_t i = 0; i < n; ++i)
        if (s.minions.skills[i].ultimate) perSecond[i] = enhanced / softStorm;
}
if (report && merged)
    for (std::size_t i = 0; i < n; ++i)
        if (s.minions.skills[i].ultimate)
            r.breakdown.add("Troops", std::format("{}: {:.3g} a second{}", s.minions.skills[i].name, perSecond[i],
                                                  tango && !cannotUseUltimate ? " (Whirlwind Tango: only the Ultimate)"
                                                  : softStorm > 0.0 ? std::format(" (Soft Storm: every {:g} Enhanced uses)", softStorm) : ""));
}

// Each skill's own lines (Frostclaw's conversion, Sin of the Fallen's Wilt) count for it alone.
void CalcContext::troopSkillMods() {
    skillDbs = std::vector<ModDB>(n, troopDb);
    for (std::size_t i = 0; i < n; ++i)
        for (Mod m : s.minions.skills[i].own) {
            m.requiredTags |= troopTags;
            m.skillScope = s.name;
            // "For every 1 Beam(s)": the troop's +N Beams (owner, 2026-11-03), steps adding into one bonus.
            if (m.per && m.per->var == "additional beams") {
                const double beams = std::max(0.0, troopDb.sum(ModType::Base, {"Beams"}, skillCtx(s.minions.skills[i])));
                m.value *= std::floor(beams / std::max(1.0, m.per->per));
                m.per.reset();
            }
            // "For every +1% Attack Speed" (Towering Mountains; owner, 2026-11-07): ASSUMED the Magus' increased Attack Speed
            // lines (yours with Minion words, its supports'), fractions counted.
            if (m.per && m.per->var == "attack speed") {
                const double speed = std::max(0.0, troopDb.sum(ModType::Increased, {"AttackSpeed", "Speed"}, skillCtx(s.minions.skills[i])));
                m.value *= speed / std::max(1e-9, m.per->per);
                m.per.reset();
                r.breakdown.add("Troops", std::format("{}: +{:.1f}% additional damage for its +{:g}% Attack Speed",
                                                                   s.minions.skills[i].name, m.value, speed));
            }
            skillDbs[i].add(std::move(m));
        }
    // Moto's Essential Speed (owner, 2026-11-10): a share of all the troop's Attack Speed bonuses (Command and Overload
    // included) is Self-Destruct Damage: the plain ones as plain damage, each additional one as its own multiplier.
    // Heroic Sacrifice reads the troop's Max Life and Energy Shield (Config "synthetic troop max life and energy shield").
    cfg.vars.try_emplace("synthetic troop max life and energy shield",
                         cfg.varOr("synthetic troop max life", 0.0) + cfg.varOr("synthetic troop max energy shield", 0.0));
    const double share = base("EssentialSpeed") / 100.0;
    for (std::size_t i = 0; i < n && share > 0.0; ++i) {
        const MainSkill::MinionSkill& ms = s.minions.skills[i];
        if (!ms.selfDestruct) continue;
        const EvalContext mc = skillCtx(ms);
        const double speedInc = troopDb.sum(ModType::Increased, {"AttackSpeed", "Speed"}, mc);
        Mod speedDamage = builtin("Damage", ModType::Increased, share * speedInc, "Essential Speed");
        speedDamage.requiredTags = troopTags;
        skillDbs[i].add(std::move(speedDamage));
        double more = 1.0;
        for (const Mod& m : troopDb.mods())
            if (m.type == ModType::Additional && (m.stat == "AttackSpeed" || m.stat == "Speed") && troopDb.applies(m, mc)) {
                Mod extra = builtin("Damage", ModType::Additional, share * troopDb.effectiveValue(m, mc), "Essential Speed: " + m.source);
                extra.requiredTags = troopTags;
                more *= 1.0 + extra.value / 100.0;
                skillDbs[i].add(std::move(extra));
            }
        r.breakdown.add("Troops", std::format("Essential Speed: +{:.3g}% Self-Destruct Damage from +{:g}% Attack Speed, x{:.3f} from the "
                                              "additional ones", share * speedInc, speedInc, more));
    }
}

void CalcContext::troopHits() {
    // Quantum Convergence (owner, 2026-11-06): the Life its own line consumes is the Life lost. ASSUMED: from full Life, each use
    // taking its share of what is left in the second. Config "troop life lost" (%) sets it.
    if (const double consume = base("TroopLifeConsume"); consume > 0.0 && !cfg.var("troop life lost")) {
        double uses = 0.0;
        for (const double each : perSecond) uses += each;
        cfg.vars["troop life lost"] = 100.0 * (1.0 - std::pow(std::max(0.0, 1.0 - consume / 100.0), uses));
        r.breakdown.add("Troops", std::format("{:.3g} uses a second consume {:.1f}% of a troop's Life", uses, *cfg.var("troop life lost")));
    }
    // Warden's Breastpin (owner, 2026-11-06): X% of your totals on top of the minions' own. ASSUMED: your rating is your main-hand
    // weapon's, or the Spell base without one, with your lines that name no skill.
    critShare = base("MinionCritShare") / 100.0;
    const EvalContext you{0, 0, &cfg, "", &resolver};
    yourRating = ((build.weapons.empty() ? kBaseSpellCritRating : build.weapons.front().critRating) + db.sum(ModType::Base, {"CritRating"}, you)) *
                 (1.0 + db.sum(ModType::Increased, {"CritRating"}, you) / 100.0) * db.more({"CritRating"}, you);
    yourCritDamage = 100.0 + constants::kBaseCritDamagePct + db.sum(ModType::Base, {"CritDamage"}, you);
    // What applyConversions leaves, with the minions' "Adds X% of Physical Damage as Erosion Damage" and "can only deal" lines.
    auto troopPortions = [&](const DamageByType& raw, const std::vector<Conversion>& conv, const ModDB& own, const EvalContext& mc) {
        std::vector<DamagePortion> portions = applyConversions(raw, conv);
        const std::size_t original = portions.size();
        for (const Mod& m : own.mods()) {
            if (m.stat != "GainAs" || !own.applies(m, mc)) continue;
            const auto sep = m.group.find('>');
            const auto from = damageTypeMaskFromString(m.group.substr(0, sep));
            const auto to = damageTypeMaskFromString(m.group.substr(sep + 1));
            if (!from || !to) continue;
            const double share = own.effectiveValue(m, mc) / 100.0;
            for (DamageType t : kAllDamageTypeList) {
                if (bit(t) != *to) continue;
                for (std::size_t k = 0; k < original; ++k)
                    if (bit(portions[k].type) & *from)
                        portions.push_back({t, static_cast<DamageTypeMask>(portions[k].history | *to),
                                            {portions[k].damage.min * share, portions[k].damage.max * share}, portions[k].origin});
            }
        }
        for (const Mod& m : own.mods())
            if (m.stat == "MinionOnlyDealDamage" && own.applies(m, mc))
                if (const auto only = damageTypeMaskFromString(m.group))
                    std::erase_if(portions, [&](const DamagePortion& p) { return !(bit(p.type) & *only); });
        return portions;
    };
    sheetHit = std::vector<double>(n, 0.0); sheetCritChance = std::vector<double>(n, 0.0); sheetCritMultiplier = std::vector<double>(n, 1.0);   // for the sheet below
    for (std::size_t i = 0; i < n; ++i) {
        const MainSkill::MinionSkill& ms = s.minions.skills[i];
        const ModDB& own = skillDbs[i];
        const EvalContext mc = skillCtx(ms);
        std::vector<Conversion> conv;
        for (const Mod& m : own.mods()) {
            if (m.stat != "ConvertDamage" || !troopDb.applies(m, mc)) continue;
            const auto sep = m.group.find('>');
            const auto from = damageTypeMaskFromString(m.group.substr(0, sep));
            const auto to = damageTypeMaskFromString(m.group.substr(sep + 1));
            if (!from || !to) continue;
            Conversion c{DamageType::Physical, DamageType::Physical, troopDb.effectiveValue(m, mc)};
            for (DamageType d : kAllDamageTypeList) {
                if (*from == bit(d)) c.from = d;
                if (*to == bit(d)) c.to = d;
            }
            conv.push_back(c);
        }
        EvalContext tc = mc;
        tc.damageTypes = bit(ms.damageType);
        const double baseDamage = s.minions.baseDamage * ms.baseDamagePct / 100.0;
        DamageByType raw{};
        raw[index(ms.damageType)] = {baseDamage + troopDb.sum(ModType::Base, {"AddedDamageMin"}, tc) * ms.addedDamageEffectiveness,
                                     baseDamage + troopDb.sum(ModType::Base, {"AddedDamageMax"}, tc) * ms.addedDamageEffectiveness};
        double hit = 0.0;
        if (ms.persistent) {
            // Damage over time while the troop keeps casting it: no crit, Double Damage or armor.
            double dot = 0.0;
            for (const DamagePortion& p : troopPortions(raw, conv, own, mc)) {
                const DamageType t = mitigatedAs(p.type);
                EvalContext hc = mc, fc = mc;
                hc.damageTypes = p.history;
                fc.damageTypes = bit(t);
                double v = p.damage.avg() * (1.0 + own.sum(ModType::Increased, {"Damage", "DotDamage"}, hc) / 100.0) *
                           own.more({"Damage", "DotDamage"}, hc) * own.more({"DamageTaken", "DotDamageTaken"}, fc);
                if (t != DamageType::Physical) v *= 1.0 - (enemyRes(own, fc)) / 100.0;
                dot += v;
            }
            dot *= levelFactor * mainStatFactor(ms);
            if (ms.persistentSeconds > 0.0) dot *= std::min(1.0, perSecond[i] * ms.persistentSeconds);
            if (perSecond[i] > 0.0) perTroop += dot;
            sheetHit[i] = dot;
            r.breakdown.add("Troops", std::format("{}: {:g}% of Base Damage a second while it is cast, {:.4g} a second", ms.name,
                                                  ms.baseDamagePct, dot));
            continue;
        }
        for (const DamagePortion& p : troopPortions(raw, conv, own, mc)) {
            const DamageType t = mitigatedAs(p.type);
            EvalContext hc = mc, fc = mc;
            hc.damageTypes = p.history;
            fc.damageTypes = bit(t);
            double v = p.damage.avg() * (1.0 + own.sum(ModType::Increased, {"Damage", "HitDamage"}, hc) / 100.0) *
                       own.more({"Damage", "HitDamage"}, hc) * own.more({"DamageTaken", "HitDamageTaken"}, fc);
            if (cfg.flag("frostbitten") && t == DamageType::Cold) v *= 1.0 + r.frostbiteRating / 100.0 * frostbiteEffect(fc);
            if (t != DamageType::Physical)
                v *= 1.0 - (enemyRes(troopDb, fc)) / 100.0;
            v *= 1.0 - enemyArmor(troopDb, t, fc) / 100.0;
            hit += v;
        }
        const double rating = (s.minions.critRating + troopDb.sum(ModType::Base, {"CritRating"}, mc)) *
                              (1.0 + troopDb.sum(ModType::Increased, {"CritRating"}, mc) / 100.0) * troopDb.more({"CritRating"}, mc) +
                              critShare * yourRating;
        const double chance = std::clamp(rating * kCritChancePerRating, 0.0, kMaxCritChance);
        const double critMultiplier = (s.minions.critDamage + troopDb.sum(ModType::Base, {"CritDamage"}, mc) + critShare * yourCritDamage) / 100.0 *
                                      troopDb.more({"CritHitDamage", "CritDamageTaken"}, mc);
        // Fiend Crown (owner, 2026-11-06): a Critical Strike's damage roll is Lucky, min + 2/3 of the range.
        double luckyRoll = 1.0;
        if (const auto& roll = raw[index(ms.damageType)]; own.flag("MinionLuckyOnCrit", mc) && roll.avg() > 0.0)
            luckyRoll = (roll.min + (roll.max - roll.min) * 2.0 / 3.0) / roll.avg();
        const double doubleChance = std::clamp(own.sum(ModType::Base, {"DoubleDamageChance"}, mc) / 100.0, 0.0, 1.0);
        hit *= levelFactor * mainStatFactor(ms) * ((1.0 - chance) + chance * critMultiplier * luckyRoll) * (1.0 + doubleChance);
        sheetHit[i] = hit;
        sheetCritChance[i] = chance;
        sheetCritMultiplier[i] = critMultiplier;
        // Blitz Strike's bonus on the next Burst Hammer: the share of Burst Hammers that follow one.
        double next = 1.0;
        for (std::size_t j = 0; j < n; ++j)
            if (s.minions.skills[j].nextBonusPct > 0.0 && perSecond[i] > 0.0 &&
                normalizeText(s.minions.skills[j].nextSkill) == normalizeText(ms.name))
                next *= 1.0 + s.minions.skills[j].nextBonusPct / 100.0 * std::min(1.0, perSecond[j] / perSecond[i]);
        // Minions' Multistrike works as yours (owner, 2026-11-05): a chain's extra attacks deal 1 + count x increment at
        // +20% Attack Speed, on Attack skills, with no chance unless a line gives it. A cooldown skill's chain costs no time.
        double chainFactor = 1.0;
        if (const double multistrikeChance = std::max(0.0, own.sum(ModType::Base, {"MultistrikeChance"}, mc) / 100.0);
            multistrikeChance > 0.0 && (ms.tags & bit(SkillTag::Attack))) {
            const double msIncrement = own.sum(ModType::Base, {"MultistrikeIncrement"}, mc) / 100.0 * own.more({"MultistrikeIncrement"}, mc);
            const double initial = std::floor(std::max(0.0, own.sum(ModType::Base, {"MultistrikeInitialCount"}, mc)));
            const double full = std::floor(multistrikeChance), extra = multistrikeChance - full;
            // Iron and Bloom (owner, 2026-11-07): a proc gives a strike the damage of the chain's last strike.
            const double proc = std::clamp(own.sum(ModType::Base, {"MaxMultistrikeProc"}, mc) / 100.0, 0.0, 1.0);
            auto chain = [&](double length) {
                double total = 0.0;
                const double last = multistrikeMultiplier(msIncrement, length - 1.0);
                for (double k = 0; k < length; ++k) {
                    const double strike = multistrikeMultiplier(msIncrement, std::min(k + initial, length - 1.0));
                    total += strike + proc * (last - strike);
                }
                return total;
            };
            const double damage = (1.0 - extra) * chain(full + 1.0) + extra * chain(full + 2.0);
            const double speedInc = own.sum(ModType::Increased, {"AttackSpeed", "Speed"}, mc);
            const double time = 1.0 + multistrikeChance * (1.0 + speedInc / 100.0) / (1.0 + (speedInc + kMultistrikeAttackSpeed) / 100.0);
            chainFactor = ms.cooldown > 0.0 ? damage : damage / time;
            r.breakdown.add("Troops", std::format("{}: Multistrike {:.0f}%, +{:.1f}% increment: x{:.3f}", ms.name, multistrikeChance * 100.0,
                                                  msIncrement * 100.0, chainFactor));
        }
        perTroop += perSecond[i] * hit * useHits(ms) * next * chainFactor * overloadPairing[i];
        if (i == 0) {
            r.averageHit = hit;
            r.critChance = chance;
            r.critMultiplier = critMultiplier;
        }
        r.breakdown.add("Troops", std::format("{}: {:g}% of Base Damage, {:.4g} a hit with crit ({:.1f}% crit, x{:.2f}), "
                                              "{:.3g} hits a use{}", ms.name, ms.baseDamagePct, hit, chance * 100.0,
                                              critMultiplier, useHits(ms), next > 1.0 ? std::format(", x{:.3f} after Blitz Strike", next) : ""));
        if (doubleChance > 0.0) r.breakdown.add("Troops", std::format("{}: {:.0f}% Double Damage", ms.name, doubleChance * 100.0));
    }
    r.hitDps = r.dps = perTroop * s.minions.troops * alive;
}

// Your main stats reach the skill's damage (owner, 2026-11-04): one sum, +0.5% additional a point, as your own
// skills. ASSUMED: the Main Stat of the minion's skill, the one that deals the damage.
double CalcContext::mainStatFactor(const MainSkill::MinionSkill& ms) {
    return 1.0 + mainStatPerPoint * mainStatPoints(ms.mainStats) / 100.0;
}

// The troops' Ignite, Wilt and Trauma, as yours (addAilments): base ailment damage from their lines, a chance per
// hit landing, stacks over the ailment's duration up to the dummy's limit, scaled by the level and the troops'
// damage, DoT and ailment lines (not Spell or Hit ones), the enemy's damage taken and resistance.
void CalcContext::troopAilments() {
    struct TroopAilment {
        const char* name;
        const char* damageStat;
        DamageType type;
        double duration, maxStacks;
    };
    static constexpr TroopAilment kTroopAilments[] = {
        {"ignite", "IgniteDamage", DamageType::Fire, 4.0, 1.0},
        {"wilt", "WiltDamage", DamageType::Erosion, 1.5, 30.0},
        {"trauma", "TraumaDamage", DamageType::Physical, 4.0, 1.0},
    };
    for (const TroopAilment& a : kTroopAilments) {
        std::vector<double> applied(n, 0.0), perStack(n, 0.0);
        double total = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const ModDB& own = skillDbs[i];
            const EvalContext mc = skillCtx(s.minions.skills[i]);
            if (std::string_view(a.name) == "wilt" && own.flag("CannotInflictWilt", mc)) continue;
            auto group = [&](std::string_view stat) {
                double v = 0.0;
                for (const Mod& m : own.mods())
                    if (m.stat == stat && m.group == a.name && own.applies(m, mc)) v += own.effectiveValue(m, mc);
                return v;
            };
            const double base = (group("AilmentBaseMin") + group("AilmentBaseMax")) / 2.0 + group("MinionAilmentBase");
            const double chance = std::clamp((group("AilmentChance") + group("MinionAilmentChance")) / 100.0, 0.0, 1.0);
            if (base <= 0.0 || chance <= 0.0) continue;
            double durationInc = 1.0, durationMore = 1.0;
            for (const Mod& m : own.mods()) {
                if (m.stat != "AilmentDuration" || (!m.group.empty() && m.group != a.name) || !own.applies(m, mc)) continue;
                if (m.type == ModType::Additional) durationMore *= 1.0 + own.effectiveValue(m, mc) / 100.0;
                else durationInc += own.effectiveValue(m, mc) / 100.0;
            }
            applied[i] = s.minions.troops * alive * perSecond[i] * useRolls(s.minions.skills[i]) * chance * a.duration * durationInc * durationMore;
            total += applied[i];
            EvalContext dot = mc;
            dot.damageTypes = bit(a.type);
            dot.skillTags &= ~bit(SkillTag::Spell);
            double v = base * levelFactor * mainStatFactor(s.minions.skills[i]) * (1.0 + own.sum(ModType::Increased, {"Damage", "DotDamage", "AilmentDamage", a.damageStat}, dot) / 100.0) *
                       own.more({"Damage", "DotDamage", "AilmentDamage", a.damageStat}, dot) * own.more({"DamageTaken", "DotDamageTaken"}, dot);
            if (a.type != DamageType::Physical)
                v *= 1.0 - (enemyRes(own, dot)) / 100.0;
            perStack[i] = v;
        }
        if (total <= 0.0) continue;
        const double share = std::min(1.0, a.maxStacks / total);
        double v = 0.0;
        for (std::size_t i = 0; i < n; ++i) v += applied[i] * share * perStack[i];
        r.ailments.push_back({a.name, v, total * share, 0.0});
        r.dps += v;
        r.breakdown.add("Troops", std::format("{}: {:.2f} stacks on the dummy -> {:.4g} DPS", a.name, total * share, v));
    }
}

// The sheet (owner, 2026-11-07): like your own, a group for each troop or Magus skill, every row from the sums its damage
// above uses (its own lines, the minions' and the enemy's), with their sources.
void CalcContext::troopSheet() {
    if (!tDpsOnly) {   // the rows; what follows them is the DPS's (DpsOnly.h)
        SheetRows w{r.sheet};
        auto num = [](double v, int decimals) { return std::format("{:.{}f}", v, decimals); };
        w.add("Overall", std::string(magus ? "Spirit Magus" : "Synthetic Troop") + " DPS", std::format("{:.4g}", r.dps));
        w.add("Overall", "Main skill", std::format("{} (level {})", s.name, s.level));
        {
            SheetStat& row = w.add("Overall", magus ? "Spirit Magi" : "Synthetic Troops", std::format("{}", s.minions.troops));
            if (alive < 1.0) row.sources.push_back({"Each one up", SheetRows::pct(alive * 100.0) + " of the time"});
        }
        {
            SheetStat& row = w.add("Overall", "Base Damage", std::format("{:g}", s.minions.baseDamage));
            if (levelFactor != 1.0)
                row.sources.push_back({std::format("Levels past 20 (Lv. {})", s.level), std::format("x{:.3f} additional", levelFactor)});
        }
        if (magus) {
            w.add("Overall", "Stage", std::format("{}", s.minions.magusStage));
            SheetStat& row = w.add("Overall", "Enhanced Skill Chance", SheetRows::pct(enhancedChance * 100.0));
            if (magusStat("EnhancedChanceZero") > 0.0) {
                row.sources.push_back({"A line sets it to 0%", ""});
            } else {
                if (s.minions.magusStage >= 2) row.sources.push_back({"Stage 2 or higher", "+30%"});
                if (worldWithin > 0.0) row.sources.push_back({"World Within", std::format("{:+g}%", worldWithin)});
                w.sources(row, troopDb, ModType::Base, {"EnhancedSkillChance"}, magusCtx, true);
            }
        } else if (command > 0.0) {
            SheetStat& row = w.add("Overall", "Command", std::format("{:.1f}", command));
            row.sources.push_back({"+3% additional damage a point", SheetRows::pct(3.0 * command) + " additional"});
        }
        if (recasts > 0.0) w.add("Overall", s.name + " casts per second", num(recasts, 2) + " /s");
        const std::size_t firstOptional = r.sheet.size();

        const SheetRows::Filter generic = [](const Mod& m) { return m.damageTypes == 0; };
        auto ofType = [](DamageType t) -> SheetRows::Filter { return [t](const Mod& m) { return (m.damageTypes & bit(t)) != 0; }; };
        for (std::size_t i = 0; i < n; ++i) {
            const MainSkill::MinionSkill& ms = s.minions.skills[i];
            if (perSecond[i] <= 0.0) continue;   // not used in this setup (a Merged Magus' Base Skill under Whirlwind Tango)
            const ModDB& own = skillDbs[i];
            const EvalContext mc = skillCtx(ms);
            auto typed = [&](DamageType t) {
                EvalContext c = mc;
                c.damageTypes = bit(t);
                return c;
            };
            const std::string& group = ms.name;
            const bool attack = (ms.tags & bit(SkillTag::Attack)) != 0;
            const std::string kind = attack ? "Attack" : "Spell";
            const char* speedStat = attack ? "AttackSpeed" : "CastSpeed";
            {
                SheetStat& row = w.add(group, "Uses per second", num(perSecond[i], 2) + " /s");
                if (ms.cooldown > 0.0) row.sources.push_back({"Card cooldown", std::format("{:g} s", ms.cooldown)});
                row.sources.push_back({kind + " Speed with its bonuses", num(speeds[i], 2) + " /s"});
                if (ms.withSummon) row.sources.push_back({"Used with each cast of " + s.name, ""});
                if (ms.enhanced) row.sources.push_back({"An Enhanced use, by the Enhanced Skill Chance", ""});
                if (useHits(ms) != 1.0) row.sources.push_back({"Hits a use", std::format("{:.3g}", useHits(ms))});
            }
            // A skill that deals no damage itself (Gold Rush's buff): its speed and cooldown only.
            if (ms.baseDamagePct <= 0.0) {
                w.bonus(group, kind + " Speed Bonus", troopDb, ModType::Increased, {speedStat, "Speed"}, mc);
                w.additional(group, kind + " Speed Additional Bonus", troopDb, {speedStat, "Speed"}, mc);
                if (ms.cooldown > 0.0) {
                    w.bonus(group, "Cooldown Recovery Speed", troopDb, ModType::Increased, {"CooldownRecoverySpeed"}, mc);
                    w.additional(group, "Cooldown Recovery Speed Additional Bonus", troopDb, {"CooldownRecoverySpeed"}, mc);
                }
                continue;
            }
            if (ms.persistent) {
                SheetStat& row = w.add(group, "Damage a second", SheetRows::compact(sheetHit[i]));
                row.sources.push_back({std::format("{:g}% of Base Damage a second, after every bonus and the enemy", ms.baseDamagePct), ""});
            } else {
                SheetStat& row = w.add(group, "Average hit", SheetRows::compact(sheetHit[i]));
                row.sources.push_back({std::format("{:g}% of Base Damage, with crit and Double Damage, after the enemy", ms.baseDamagePct), ""});
            }
            const std::initializer_list<std::string_view> damageStats = {"Damage", ms.persistent ? "DotDamage" : "HitDamage"};
            w.bonus(group, "Damage Bonus", own, ModType::Increased, damageStats, typed(ms.damageType), generic);
            for (DamageType t : kAllDamageTypeList)
                w.bonus(group, std::format("{} Damage Bonus", toString(t)), own, ModType::Increased, damageStats, typed(t), ofType(t));
            w.additional(group, "Additional Damage Bonus", own, damageStats, typed(ms.damageType), generic);
            for (DamageType t : kAllDamageTypeList)
                w.additional(group, std::format("Additional {} Damage", toString(t)), own, damageStats, typed(t), ofType(t));
            w.bonus(group, kind + " Speed Bonus", troopDb, ModType::Increased, {speedStat, "Speed"}, mc);
            w.additional(group, kind + " Speed Additional Bonus", troopDb, {speedStat, "Speed"}, mc);
            if (ms.cooldown > 0.0) {
                w.bonus(group, "Cooldown Recovery Speed", troopDb, ModType::Increased, {"CooldownRecoverySpeed"}, mc);
                w.additional(group, "Cooldown Recovery Speed Additional Bonus", troopDb, {"CooldownRecoverySpeed"}, mc);
            }
            if (!ms.persistent) {
                {
                    SheetStat& row = w.add(group, kind + " Critical Strike Chance", num(sheetCritChance[i] * 100.0, 2) + "%");
                    row.sources.push_back({"Minion base rating", num(s.minions.critRating, 0)});
                    w.sources(row, troopDb, ModType::Base, {"CritRating"}, mc, false);
                    if (critShare > 0.0)
                        row.sources.push_back({std::format("{:g}% of your rating", critShare * 100.0), num(critShare * yourRating, 0)});
                }
                {
                    SheetStat& row = w.add(group, kind + " Critical Strike Rating Bonus", "");
                    row.value = SheetRows::pct(w.sources(row, troopDb, ModType::Increased, {"CritRating"}, mc, true));
                    w.sources(row, troopDb, ModType::Additional, {"CritRating"}, mc, true);
                }
                {
                    SheetStat& row = w.add(group, kind + " Critical Strike Damage", num(sheetCritMultiplier[i] * 100.0, 0) + "%");
                    row.sources.push_back({"Minion base", num(s.minions.critDamage, 0) + "%"});
                    w.sources(row, troopDb, ModType::Base, {"CritDamage"}, mc, true);
                    if (critShare > 0.0)
                        row.sources.push_back({std::format("{:g}% of yours", critShare * 100.0), std::format("{:+.4g}%", critShare * yourCritDamage)});
                    w.sources(row, troopDb, ModType::Additional, {"CritHitDamage"}, mc, true);
                }
            }
            for (DamageType t : kAllDamageTypeList)
                if (t != DamageType::Physical)
                    w.bonus(group, std::format("{} Penetration", toString(t)), troopDb, ModType::Base, {"Penetration"}, typed(t));
            w.bonus(group, "Armor DMG Mitigation Penetration", troopDb, ModType::Base, {"ArmorPenetration"}, typed(ms.damageType));
            if (!ms.persistent) {
                w.bonus(group, "Double Damage Chance", own, ModType::Base, {"DoubleDamageChance"}, mc);
                if (attack) w.bonus(group, "Multistrike Chance", own, ModType::Base, {"MultistrikeChance"}, mc);
            }
        }

        // Used by the engine, not on the in-game sheet.
        const std::string engineOnly = "Not on the in-game sheet";
        if (!s.minions.skills.empty()) {
            EvalContext c = skillCtx(s.minions.skills.front());
            c.damageTypes = bit(s.minions.skills.front().damageType);
            w.additional(engineOnly, "Enemy damage taken", troopDb, {"DamageTaken", "HitDamageTaken"}, c);
        }
        // Overload's "+60% additional damage" takes Overload Effect and Empower Effect bonuses (troopOverload); a Magus'
        // Empower Skill buff takes the Magi's Empower Skill Effect (troopRotation).
        if (base("OverloadGrantsDamage") > 0.0) {
            w.bonus(engineOnly, "Overload Effect", db, ModType::Increased, {"OverloadEffect", "EmpowerEffect"}, ctx);
            w.additional(engineOnly, "Additional Overload Effect", db, {"OverloadEffect", "EmpowerEffect"}, ctx);
        }
        if (magus)
            for (std::size_t i = 0; i < n; ++i)
                if (s.minions.skills[i].empower && perSecond[i] > 0.0) {
                    w.bonus(engineOnly, "Empower Skill Effect", troopDb, ModType::Increased, {"EmpowerEffect"}, skillCtx(s.minions.skills[i]));
                    w.additional(engineOnly, "Additional Empower Skill Effect", troopDb, {"EmpowerEffect"}, skillCtx(s.minions.skills[i]));
                    break;
                }
        const auto made = build.skillLevelMakeup.find(s.name);
        if (const auto level = build.skillLevels.find(s.name); made != build.skillLevelMakeup.end() && level != build.skillLevels.end()) {
            SheetStat& row = w.add(engineOnly, "Skill Level: " + s.name, num(level->second, 0));
            row.sources.push_back({"Gem level", num(made->second.gem, 0)});
            if (made->second.fixed) row.sources.push_back({"Level set by the gear line that gives it; Skill Level lines do not raise it", ""});
            else w.sources(row, db, ModType::Base, {"SkillLevel"}, EvalContext{made->second.tags, 0, &build.config, "", nullptr}, false);
        }
        w.keepUsed(firstOptional, [](const SheetStat& row) {
            return row.name.ends_with("per second") || row.name == "Average hit" || row.name == "Damage a second" ||
                   row.name.ends_with("Critical Strike Chance") || row.name.ends_with("Critical Strike Damage");
        });
    }
    r.castsPerSecond = 0.0;
    r.breakdown.add("DPS", std::format("{:.3g} troops x {:.4g} = {:.4g} DPS", s.minions.troops * alive, perTroop, r.dps));
}

} // namespace tob::calc
