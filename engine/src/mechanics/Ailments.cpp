// Ailments and Deterioration: Ignite, Wilt, Trauma, Frostbite, Freeze, Numbed, Affliction.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

#include <numeric>

namespace tob::calc {

constexpr double kMaxNumbedStacks = 10.0;   // tlidb's Numbed hover

// Frostbite Effect scales the Frostbite bonus (confirmed): its increases add up, "additional" ones (Gemma's First
// Flake of Strange Snow, -50%) multiply.
double CalcContext::frostbiteEffect(const EvalContext& c) {
    return (1.0 + db.sum(ModType::Increased, {"FrostbiteEffect"}, c) / 100.0) * db.more({"FrostbiteEffect"}, c);
}

// Elemental Fusion (owner): the main skill cannot inflict Ignite, Frostbite (so no Freeze) or Numbed. The same
// ailments from other sources still count: the follower's, or set in the Config.
void CalcContext::elementalAilments() {
    noElementalAilments = flagSet("CannotInflictElementalAilments");
    if (noElementalAilments)
        r.breakdown.add("Ailments", "The main skill cannot inflict Ignite, Frostbite or Numbed; only other sources apply them");
}

// Frostbite: the max rating is applied at once (confirmed); Frozen at 100 or more. Deepfreeze's "Frostbite Rating
// can exceed its upper limit, up to 200" raises the 120 cap (the highest one counts).
void CalcContext::frostbite() {
    double frostbiteCap = kFrostbiteRatingCap;
    for (const Mod& m : db.mods())
        if (m.stat == "FrostbiteRatingCap" && db.applies(m, ctx)) frostbiteCap = std::max(frostbiteCap, m.value);
    if (flagSet("InflictFrostbite") && !noElementalAilments && !flagSet("CannotInflictFrostbite")) {
        r.frostbiteRating = std::min(frostbiteCap, kBaseFrostbiteRating + base("FrostbiteRating"));
        cfg.flags["frostbitten"] = true;
        cfg.flags["frozen"] = r.frostbiteRating >= kFrozenAt;
    }
    // Another active skill's Frostbite (Build.cpp): the same rating, from the build's Frostbite Rating lines that reach
    // this skill (ASSUMED: that skill's own Frostbite Rating lines are not counted).
    if (!cfg.flags.contains("frostbitten") && std::ranges::find(build.externalAilments, "Frostbite") != build.externalAilments.end()) {
        r.frostbiteRating = std::min(frostbiteCap, kBaseFrostbiteRating + base("FrostbiteRating"));
        cfg.flags["frostbitten"] = true;
        cfg.flags["frozen"] = r.frostbiteRating >= kFrozenAt;
        r.breakdown.add("Ailments", std::format("Frostbite from another skill: rating {:g}", r.frostbiteRating));
    }
    // Frostbite switched on in the Config: the build's Frostbite Rating still counts (it was left at 0, Girth 2026-11-01).
    if (cfg.flag("frostbitten") && r.frostbiteRating <= 0.0)
        r.frostbiteRating = std::min(frostbiteCap, kBaseFrostbiteRating + base("FrostbiteRating"));
    // "When this skill hits an enemy with at least N Frostbite Rating" (Frost Spike); Config "frostbite rating" sets it.
    if (!cfg.var("frostbite rating")) cfg.vars["frostbite rating"] = r.frostbiteRating;
    // The Dummy's Debuff Timeline: the whole rating at the first hit (confirmed: the max rating is applied at once).
    if (cfg.flag("frostbitten") && r.frostbiteRating > 0.0)
        r.coldRamps.push_back({"", "Frostbite", r.frostbiteRating, std::max(frostbiteCap, r.frostbiteRating), 0.0, 1.0, true, "Enemy debuffs"});
}

// Ice Puppet's Ice Cage (owner): the prison lasts 6 s and its 10 s cooldown is fixed (Cooldown Recovery Speed does
// not shorten it); the debuff's 6 s is lengthened by the character's Skill Effect Duration. The prisons on the
// player and the Pactspirit add 2 stacks a second to a Frostbitten target, and each new stack refreshes them all,
// so they sit at the max while the prison is up and for the debuff's duration after: always up on the dummy when
// that covers the cooldown. ASSUMED: the prison lasts as long as the card's base debuff, and the first second's
// ramp is left out.
void CalcContext::iceCage() {
    for (const Mod& m : db.mods()) {
        if (m.stat != "IceCage" || !db.applies(m, ctx)) continue;
        const double stacks = std::stod(m.group.substr(0, m.group.find('|')));
        const std::string rest = m.group.substr(m.group.find('|') + 1);
        const double prison = std::stod(rest.substr(0, rest.find('|')));
        const double cooldown = std::stod(rest.substr(rest.find('|') + 1));
        const double debuff = characterDuration(prison);
        const double uptime = cooldown > 0.0 ? std::min(1.0, (prison + debuff) / cooldown) : 1.0;
        Mod taken = builtin("DamageTaken", ModType::Additional, m.value * stacks * uptime, m.source);
        taken.damageTypes = bit(DamageType::Cold);
        db.add(taken);
        r.breakdown.add("Enemy damage taken",
                        std::format("Ice Cage: {:g} stacks of +{:g}% additional Cold Damage taken for {:.1f} s after the "
                                    "prison, every {:g} s, up {:.0f}% of the time",
                                    stacks, m.value, debuff, cooldown, uptime * 100.0));
    }
}

void CalcContext::ignite() {
    // The enemy is Ignited when the main skill can Ignite, another source Ignites it, or the Config says so. ASSUMED
    // (owner, 2026-10-29: Mia's "+2% Fire Penetration against Ignited enemies"): an Igniting build keeps it Ignited, so
    // every "against Ignited enemies" line counts, as True Flame below. A Config switch set off keeps it off.
    if (!cfg.flags.contains("ignited") && !noElementalAilments && !flagSet("CannotInflictIgnite") && groupSum("AilmentChance", "ignite") > 0.0 &&
        groupSum("AilmentBaseMin", "ignite") + groupSum("AilmentBaseMax", "ignite") + groupSum("AilmentFromFlatMin", "ignite") +
                groupSum("AilmentFromFlatMax", "ignite") > 0.0)
        cfg.flags["ignited"] = true;
    for (const std::string& a : build.externalAilments)
        if ((a == "ignite" || a == "Ignite") && !cfg.flags.contains("ignited")) cfg.flags["ignited"] = true;
    // Minions' damaging ailments: on the enemy while the build has minions and the ailment has both a minion chance and
    // base damage; any chance keeps it up on the dummy (owner, 2026-11-02).
    if (cfg.flag("has minions"))
        for (const char* ailment : {"ignite", "wilt", "trauma"})
            if (groupSum("MinionAilmentChance", ailment) > 0.0 && groupSum("MinionAilmentBase", ailment) > 0.0)
                minionAilments.push_back(ailment);
    if (std::ranges::find(minionAilments, "ignite") != minionAilments.end() && !cfg.flags.contains("ignited"))
        cfg.flags["ignited"] = true;
    // Scorch in place of Ignite (owner, 2026-11-03): it is Ignite for every purpose and also lowers the enemy's
    // resistances by 20%. ASSUMED: its Elemental and Erosion Resistance, counted as Penetration (as Elementalist's Dirge),
    // and on top of a Scorch curse.
    if (flagSet("ScorchIgnite") && cfg.flag("ignited")) {
        Mod m = builtin("Penetration", ModType::Base, kScorchResistanceCut, "Scorch (in place of Ignite)");
        m.damageTypes = kElementalMask | bit(DamageType::Erosion);
        m.group = kEnemyDebuffGroup;
        db.add(m);
        r.breakdown.add("Ailments", std::format("Scorch in place of Ignite: -{:g}% enemy resistances", kScorchResistanceCut));
    }
    // "for every +1% Ignite Chance above 100%": all of that ailment's chance past 100% (owner, 2026-11-01).
    for (const char* ailment : {"ignite", "wilt", "trauma"})
        cfg.vars[std::string(ailment) + " chance above 100"] = std::max(0.0, groupSum("AilmentChance", ailment) - 100.0);
    r.igniteChance = std::clamp(groupSum("AilmentChance", "ignite") / 100.0, 0.0, 1.0);
}

// Crossbow: "+12% chance to deal double Trauma Damage": that ailment's damage x(1 + chance), its own roll, capped at
// double. "+12% additional Trauma Damage dealt by Critical Strikes": only the ailment inflicted by critical hits, so
// averaged over the crit chance (owner, 2026-12-04).
double CalcContext::ailmentRollFactor(const std::string& ailment, double hitCritChance) {
    const double doubled = std::clamp(groupSum("AilmentDoubleChance", ailment) / 100.0, 0.0, 1.0);
    const double fromCrits = groupSum("AilmentDamageOnCrit", ailment) / 100.0 * std::clamp(hitCritChance, 0.0, 1.0);
    return (1.0 + doubled) * (1.0 + fromCrits);
}

double CalcContext::groupSum(std::string_view stat, const std::string& group) {
    double total = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == stat && m.group == group && db.applies(m, ctx)) total += db.effectiveValue(m, ctx);
    return total;
}

void CalcContext::ailmentsOnEnemy() {
    ailments = std::set<std::string>(build.externalAilments.begin(), build.externalAilments.end());
    // Numbed (tlidb) comes from Lightning hits: only when the main skill's damage is Lightning.
    // Chaotic Ending's crits Numb too, while the skill can crit (crit chance from the first pass, owner).
    ownHitNumbs = false;
    if (!noElementalAilments && !flagSet("CannotInflictNumbed") && (flagSet("InflictNumbedOnLightningHit") ||
                                 (flagSet("InflictNumbedOnCrit") && cfg.varOr("crit chance", 1.0) > 0.0))) {
        bool lightning = s.damageType == DamageType::Lightning;
        for (const Conversion& c : conversions) lightning = lightning || c.to == DamageType::Lightning;
        if (lightning) ailments.insert("Numbed");
        ownHitNumbs = lightning;
    }
    skillNumbs = ailments.contains("Numbed");   // the main skill or another Full DPS skill (Build.cpp)
    dealsLightning = s.damageType == DamageType::Lightning ||
                     std::ranges::any_of(conversions, [](const Conversion& c) { return c.to == DamageType::Lightning; });
    // Other ways of Numbing put Numbed on the dummy by themselves (otherNumbStacks).
    if (base("NumbedOwnStacks") > 0.0 || std::ranges::any_of(db.mods(), [&](const Mod& m) {
            return (m.stat == "ShadowNumbChance" || m.stat == "NumbedPerFocus" ||
                    (m.stat == "NumbedPerInterval" && (dealsLightning || m.source.starts_with("Support: "))) ||
                    (m.stat == "NumbedFromAgility" && dealsLightning)) && db.applies(m, ctx);
        }))
        ailments.insert("Numbed");
    // Another Full DPS skill's own stacks (Thunder Spike's True Body and Thunder Spike: Numb) need no way of Numbing of this
    // skill's (owner, 2026-11-23).
    if (std::ranges::any_of(build.fullDpsNumbed, [](const auto& p) { return p.stacks > 0.0; })) ailments.insert("Numbed");
    // Erika's Feline Figure Numbs on its own but fires once a fight, unless Charging Equation retriggers it every 1 s
    // (off any Numb, its own too: owner, 2026-11-10). Then each firing puts a stack per Electrify stack, plus each
    // "Inflicts N additional stack(s) of Numbed" (Thunder Manipulator, slates, talents: owner), lasting 2 s (4 s with
    // Electroplated Motif): it holds (Electrify + additional) x duration stacks, on top of your skills'. ASSUMED: it
    // fires exactly on its 1 s cooldown.
    felineNumbStacks = 0.0;
    if (flagSet("FelineFigureNumbs") && flagSet("FelineCharging")) {
        ailments.insert("Numbed");
        // 2 s, lengthened by Numbed Duration, Ailment Duration and Skill Effect Duration added together (owner,
        // 2026-11-10); Electroplated Motif doubles it (ASSUMED: after them).
        const double lengthen = 1.0 + db.sum(ModType::Increased, {"NumbedDuration", "AilmentDuration", "SkillEffectDuration"}, ctx) / 100.0;
        const double seconds = 2.0 * std::max(0.0, lengthen) * (flagSet("FelineNumbedDuration") ? 2.0 : 1.0);
        const double perFiring = cfg.varOr("electrify stacks", 0.0) + std::max(0.0, base("NumbedExtraStacks"));
        felineNumbStacks = std::min(kMaxNumbedStacks, perFiring * seconds);
        r.breakdown.add("Ailments", std::format("Feline Figure with Charging Equation: {:g} Numbed stacks", felineNumbStacks));
    }
}

// Each count a Numbed cycle holds, and its share of the time, most stacks first.
std::vector<std::pair<double, double>> numbedShares(const BuildState::NumbedCycle& c) {
    std::map<double, double, std::greater<>> share;
    for (std::size_t i = 0; i < c.steps.size(); ++i) {
        const double to = i + 1 < c.steps.size() ? c.steps[i + 1].first : c.seconds;
        share[c.steps[i].second] += (to - c.steps[i].first) / c.seconds;
    }
    return {share.begin(), share.end()};
}

namespace {
double averageNumbed(const BuildState::NumbedCycle& c) {
    double sum = 0.0;
    for (const auto& [stacks, share] : calc::numbedShares(c)) sum += stacks * share;
    return sum;
}

// The count held the longest; -1 without a cycle.
double mostHeldNumbed(const BuildState::NumbedCycle& c) {
    double count = -1.0, most = 0.0;
    for (const auto& [stacks, share] : numbedShares(c))
        if (share > most) {
            most = share;
            count = stacks;
        }
    return count;
}
} // namespace

// Numbed (tlidb): up to 10 stacks, each +5% additional Lightning Damage taken, all adding into one multiplier. On the
// dummy (owner, 2026-11-10; docs/review/numbed-questions.md): your skills' Numb is one stack, applied again as soon as
// it times out (the dummy never loses Life, so a hit never gives more), plus "Inflicts N additional stack(s) of
// Numbed"; every hit of every skill shares it. Other ways of Numbing (Feline Figure) add on top, up to 10. Config
// "numbed stacks" sets the count. Conductive and Assassin's Dirge change the per-stack value; Numbed Effect scales it
// (owner).
void CalcContext::numbed() {
    const double others = otherNumbStacks();
    const double fromSkills = skillNumbs || (felineNumbStacks <= 0.0 && others <= 0.0 && build.fullDpsNumbed.empty())
                                  ? 1.0 + std::max(0.0, base("NumbedExtraStacks"))
                                  : 0.0;
    // Thundercloud: Alarmed Awakening eats a stack whenever the dummy has one (owner): one fewer held. ASSUMED: one less on
    // average (it eats one a second; the skills' stack is put back by the next hit).
    const double eaten = flagSet("ConsumesNumbed") ? 1.0 : 0.0;
    const bool numbConfigured = cfg.var("numbed stacks").has_value();
    const double raw = fromSkills + felineNumbStacks + others - eaten;
    double stacks = std::clamp(cfg.varOr("numbed stacks", raw), 0.0, kMaxNumbedStacks);
    r.ownNumbCycle = numbCycle(ownHitNumbs && !s.name.empty() ? fromSkills : 0.0);
    // Gaps in a triggered skill's Numb: this pass holds the count held the longest, and SkillDps.cpp averages the DPS
    // over the others (numbedDips).
    if (!numbConfigured) r.numbedCycle = numbedOnDummy(raw, fromSkills);
    if (trueBodyHeld > 0.0 && !trueBodyOwn) r.ownNumbCycle = {};   // a line for every skill: not this skill's own stacks
    double ownMost = 0.0;   // this skill's own stacks at the cycle's most
    for (const auto& [from, held] : r.ownNumbCycle.steps) ownMost = std::max(ownMost, held);
    const double longest = mostHeldNumbed(r.numbedCycle);
    if (longest >= 0.0) stacks = longest;
    const double numbHitRate = cfg.varOr("hits per second", 0.0);
    cfg.vars["numbed stacks"] = stacks;   // before the effect: Charging Equation's +5% a stack reads it
    double perStack = 5.0;
    bool lightningOnly = true;
    if (const Mod* o = db.findOverride("NumbedBase", ctx)) {
        perStack = o->value;
        lightningOnly = o->group == "lightning";
    }
    // A skill's own Numbed Effect lines (Thunder Spike: Tremble's buff) raise only the stacks its own lines keep up
    // (owner, 2026-11-11); the rest raise every stack.
    auto ownLine = [&](const Mod& mod) { return !s.name.empty() && mod.skillScope == s.name; };
    double incAll = 0.0, incShared = 0.0;
    for (const auto& c : db.contributions(ModType::Increased, {"NumbedEffect"}, ctx)) {
        incAll += c.value;
        if (!ownLine(*c.mod)) incShared += c.value;
    }
    const double feline = felineCritNumbed(stacks);
    const double shared = perStack * (1.0 + incShared / 100.0) * db.more({"NumbedEffect"}, ctx, [&](const Mod& mod) { return !ownLine(mod); }) * feline;
    const double own = perStack * (1.0 + incAll / 100.0) * db.more({"NumbedEffect"}, ctx) * feline;
    // Config's count keeps the skills' own stacks as theirs (owner, 2026-11-21: Tremble still raises Thunder Spike's
    // own stacks when "numbed stacks" is set); the count is then the total held, the rest shared. A skill's own stacks
    // are all it applies: its hits' Numb (1 + additional stacks) and its own lines' (owner, 2026-11-22: Tremble raises
    // every stack Thunder Spike applies, True Body's with the additional stacks too, up to 10).
    const double ownHit = ownHitNumbs && !s.name.empty() ? std::min(fromSkills, stacks) : 0.0;
    const double ownHeld = std::min(ownMost > 0.0 ? ownMost : ownNumbStacks + ownHit, stacks);
    r.ownNumbStacks = ownMost > 0.0 ? std::min(ownMost, kMaxNumbedStacks) : ownHeld;
    r.ownNumbHitStacks = ownHit;
    r.ownNumbPerStack = own;
    r.ownNumbLightningOnly = lightningOnly;
    // The dummy holds up to 10 (or Config's count), strongest first (ASSUMED: the weakest stacks are the ones the cap
    // leaves out): this skill's and the other Full DPS skills' own stacks, each at its own strength, and the shared ones.
    struct Part { double stacks, each; std::string label; };
    std::vector<Part> parts = {{stacks - ownHeld, shared, "shared"}, {ownHeld, own, "this skill's own"}};
    // Another skill's hits' Numb is the same stack this skill's hits keep up: at its strength in place of the shared one,
    // not on top of it.
    double published = 0.0;
    for (const auto& p : build.fullDpsNumbed) {
        parts.push_back({p.stacks, p.perStack, p.skill + "'s own"});
        published += p.stacks - std::min(p.hitStacks, fromSkills);
    }
    std::ranges::stable_sort(parts, std::greater<>{}, &Part::each);
    const double cap = numbConfigured || longest >= 0.0 ? stacks : std::min(kMaxNumbedStacks, stacks + published);
    double held = 0.0, value = 0.0;
    std::string detail;
    for (const Part& p : parts) {
        const double taken = std::min(p.stacks, cap - held);
        if (taken <= 0.0) continue;
        held += taken;
        value += taken * p.each;
        detail += std::format("{}{:.3g} {} at +{:.3g}%", detail.empty() ? "" : ", ", taken, p.label, p.each);
    }
    Mod m = builtin("DamageTaken", ModType::Additional, value, "Numbed");
    if (lightningOnly) m.damageTypes = bit(DamageType::Lightning);
    db.add(m);
    cfg.vars["numbed stacks"] = held;
    cfg.flags["numbed"] = true;
    // The Dummy's row: every stack the dummy holds, the other Full DPS skills' too (they were left out of it, so it read 0
    // with Thunder Spike's 10 counted in the damage). Cold Start (ruling 5): from none, a stack a hit. ASSUMED: each hit
    // that can Numb adds one stack; stacks from other skills are there from the first hit, as the damage has them.
    if (!numbConfigured)
        r.coldRamps.push_back({"numbed stacks", "Numbed", held, kMaxNumbedStacks, held > stacks + 1e-9 ? 0.0 : numbHitRate, 1.0,
                               true, "Enemy debuffs"});
    r.breakdown.add("Ailments", std::format("Numbed: {:.3g} stacks ({})", held, detail));
    if (longest >= 0.0) {
        std::string shares;
        for (const auto& [count, share] : numbedShares(r.numbedCycle))
            shares += std::format("{}{:.3g} stacks {:.0f}% of the time", shares.empty() ? "" : ", ", count, share * 100.0);
        r.breakdown.add("Ailments", std::format("Numbed over its {:.2f} s cycle: {}", r.numbedCycle.seconds, shares));
    }
}

// A triggered skill's Numb over time (owner, 2026-11-25: Legolas's Thunder Spike on a 0.8 s Rhythm drops to 5 stacks).
// Its uses come on a fixed beat, and only they Numb: True Body's groups on the first use at least its interval after the
// last, each with its own timer; the hits' Numb cannot be renewed until it runs out (owner, 2026-11-22), so it comes back
// on the first use after it. One cycle of the two, from a use both land on: the skill's own stacks, its other lines'
// (Thunder Spike: Numb) at their average. Empty without gaps (its stacks never change), and for a skill you use yourself.
// ASSUMED: a use on the very moment the Numb runs out renews it; uses you make yourself leave no gaps (the owner's fast
// skill's clip, 2026-11-22, shows none).
BuildState::NumbedCycle CalcContext::numbCycle(double hitStacks) {
    BuildState::NumbedCycle out;
    const double rate = build.config.varOr("triggered casts per second", 0.0);
    const double seconds = numbSeconds();
    const double body = trueBodyEach > 0.0 && trueBodyInterval > 0.0 ? trueBodyEach : 0.0;
    if (rate <= 0.0 || seconds <= 0.0 || (body <= 0.0 && hitStacks <= 0.0)) return out;
    const double period = 1.0 / rate;
    auto beats = [&](double gap) { return std::max(1L, std::lround(std::ceil(gap / period - 1e-6))); };
    const long bodyBeats = body > 0.0 ? beats(trueBodyInterval) : 1, hitBeats = hitStacks > 0.0 ? beats(seconds) : 1;
    const long cycleBeats = std::lcm(bodyBeats, hitBeats);
    if (cycleBeats > 1000) return out;
    const double cycle = static_cast<double>(cycleBeats) * period;
    std::set<double> times{0.0};
    auto edges = [&](double spacing) {   // where its groups come and go
        for (double t = 0.0; t < cycle - 1e-9; t += spacing) {
            times.insert(t);
            times.insert(std::fmod(t + seconds, cycle));
        }
    };
    const double bodyEvery = static_cast<double>(bodyBeats) * period, hitEvery = static_cast<double>(hitBeats) * period;
    if (body > 0.0) edges(bodyEvery);
    if (hitStacks > 0.0) edges(hitEvery);
    auto groups = [&](double t, double spacing) { return std::floor((seconds - std::fmod(t, spacing)) / spacing) + 1.0; };
    const double steady = std::max(0.0, ownNumbStacks - (trueBodyOwn ? trueBodyHeld : 0.0));
    for (auto it = times.begin(); it != times.end(); ++it) {
        const double to = std::next(it) == times.end() ? cycle : *std::next(it);
        if (to - *it < 1e-6) continue;
        const double middle = (*it + to) / 2.0;
        const double held = steady + (body > 0.0 ? body * std::max(0.0, groups(middle, bodyEvery)) : 0.0) +
                            (hitStacks > 0.0 && std::fmod(middle, hitEvery) < seconds ? hitStacks : 0.0);
        if (out.steps.empty() || std::abs(out.steps.back().second - held) > 1e-9) out.steps.emplace_back(*it, held);
    }
    if (out.steps.size() < 2) return {};
    out.seconds = cycle;
    return out;
}

// The Numbed stacks on the dummy over a triggered skill's cycle, its own or another Full DPS skill's: its stacks of the
// moment and everything else's average, up to 10. ASSUMED: this skill's hits do not fill the gaps in the other skill's
// hits' Numb (the same stack, at that skill's strength: numbed), as Legolas's clips show with Gale Slash; with several
// such skills only one's gaps are followed. Empty when the count never changes.
BuildState::NumbedCycle CalcContext::numbedOnDummy(double raw, double fromSkills) {
    BuildState::NumbedCycle out;
    const BuildState::NumbedCycle* cycle = r.ownNumbCycle.steps.empty() ? nullptr : &r.ownNumbCycle;
    double rest = raw;
    if (cycle) rest -= ownNumbStacks + (trueBodyOwn ? 0.0 : trueBodyHeld) + (ownHitNumbs && !s.name.empty() ? fromSkills : 0.0);
    for (const auto& p : build.fullDpsNumbed) {
        rest -= std::min(p.hitStacks, fromSkills);
        if (!cycle && !p.cycle.steps.empty()) cycle = &p.cycle;
        else rest += p.cycle.steps.empty() ? p.stacks : averageNumbed(p.cycle);
    }
    if (!cycle) return out;
    for (const auto& [from, own] : cycle->steps) {
        const double held = std::clamp(rest + own, 0.0, kMaxNumbedStacks);
        if (out.steps.empty() || std::abs(out.steps.back().second - held) > 1e-9) out.steps.emplace_back(from, held);
    }
    if (out.steps.size() < 2) return {};
    out.seconds = cycle->seconds;
    return out;
}

double CalcContext::numbSeconds() const {
    return 2.0 * std::max(0.0, 1.0 + db.sum(ModType::Increased, {"NumbedDuration", "AilmentDuration", "SkillEffectDuration"}, ctx) / 100.0);
}

// Other ways of Numbing (owner, 2026-11-10; docs/review/numbed-questions.md 8-18), each on top of the skills' stack.
// Also: the Assassin slate's K stacks every interval while 3 Agility Blessings are there to spend (at most the gain over
// the cost); Thundercloud: Thunderous Blow's 3 stacks on hit once a second; Voltaic Ripple: Jolt's 3 held (owner, until
// a dummy test); Thunder Focus: Tremor's K stacks for every N Focus consumed, on each Focus strike.
// Thunder Spike's True Body: trueBodyNumbStacks; Thunder Spike: Numb rolls its chance on each Shadow hit, so it holds Shadow
// hits a second x chance x stacks x duration; "Every N time(s) Lightning Damage is dealt, inflicts K stacks ... Interval:
// I s" (hits and Lightning damage over time) holds K x duration / I while you deal Lightning Damage. The duration: 2 s,
// lengthened by Numbed, Ailment and Skill Effect Duration added together. ASSUMED: the gear line's N Lightning
// instances always come within its interval; each Shadow hits once a use.
// Thunder Spike's True Body (owner's dummy clips, 2026-11-22: Rhythm every 0.5, 0.8 and 1 s): each application is its own
// stack group with its own timer, 1 stack and the "additional stacks" (owner, 2026-11-22). It comes only on a use, and at
// most once an interval, so it lands on the first use at least an interval after the last: every 1 s with uses every 0.5
// or 1 s, every 1.6 s with uses every 0.8 s (the clips held 2 groups, 2 and 1.25 on average). Held: duration / spacing.
// Before the second pass knows the uses a second, every interval.
double CalcContext::trueBodyNumbStacks(double stacks, double interval, double seconds) {
    const double each = std::max(0.0, stacks + std::max(0.0, base("NumbedExtraStacks")));
    trueBodyEach = each;
    trueBodyInterval = interval;
    double spacing = std::max(interval, 1e-3);
    if (const double rate = cfg.varOr("casts per second", 0.0); rate > 0.0) {
        const double period = 1.0 / rate;
        spacing = std::max(period, period * std::ceil(interval / period - 1e-6));
    }
    return trueBodyHeld = each * seconds / spacing;
}

double CalcContext::otherNumbStacks() {
    const double seconds = numbSeconds();
    double out = 0.0;
    trueBodyOwn = false;
    ownNumbStacks = trueBodyEach = trueBodyInterval = trueBodyHeld = 0.0;
    for (const Mod& m : db.mods()) {
        if (!db.applies(m, ctx)) continue;
        const double before = out;
        if (m.stat == "NumbedOwnStacks" && m.group.starts_with("true body|")) {
            trueBodyOwn = !s.name.empty() && m.skillScope == s.name;
            out += trueBodyNumbStacks(db.effectiveValue(m, ctx), std::stod(m.group.substr(10)), seconds);
        } else if (m.stat == "NumbedOwnStacks")
            out += std::max(0.0, db.effectiveValue(m, ctx));
        else if (m.stat == "ShadowNumbChance")
            out += cfg.varOr("shadow hits per second", 0.0) * m.value / 100.0 * std::stod(m.group) * seconds;
        else if (m.stat == "NumbedPerInterval" && (dealsLightning || m.source.starts_with("Support: ")) && std::stod(m.group) > 0.0)
            out += m.value * seconds / std::stod(m.group);
        else if (m.stat == "NumbedFromAgility" && dealsLightning && hasSource("Agility")) {
            // Every interval while 3 Agility Blessings are there to spend: at most the gain a second over the cost.
            const auto bar = m.group.find('|');
            const double cost = std::stod(m.group.substr(0, bar)), interval = std::stod(m.group.substr(bar + 1));
            const double fires = std::min(1.0 / interval, generation("Agility") / cost);
            out += m.value * seconds * fires;
        } else if (m.stat == "NumbedPerFocus" && std::stod(m.group) > 0.0) {
            // On the hits that consume Focus: (Focus consumed / N) x K stacks each, at the strikes' rate.
            const double consumed = cfg.varOr("focus pts consumed", 0.0);
            const double strikes = cfg.varOr("triggered casts per second", 0.0);
            out += std::floor(consumed / std::stod(m.group)) * m.value * seconds * strikes;
        }
        if (!s.name.empty() && m.skillScope == s.name) ownNumbStacks += out - before;   // this skill's own lines
    }
    if (out > 0.0) r.breakdown.add("Ailments", std::format("Other ways of Numbing: {:.3g} stacks", out));
    return out;
}

// Erika's Charging Tail (owner, 2026-11-10): Feline Figure crits at its own chance (a Spell, Lightning skill: 5% base,
// your Spell crit lines); after a crit, the Numbed it inflicts for N s is X% more effective, its own stacks only. With
// Charging Equation it fires every 1 s, so a crit has landed in the last N s for 1 - (1 - c)^N of the time. Its share
// of the dummy's stacks: its own held stacks ((Electrify + additional) x duration) over all of them (with your skills'
// Numb on top, the cap cuts its own last: ASSUMED). ASSUMED: it fires exactly every 1 s.
// The factor on the Numbed value: 1 + X% x uptime x share.
double CalcContext::felineCritNumbed(double stacks) {
    if (stacks <= 0.0 || !flagSet("FelineCanCrit") || !flagSet("FelineCharging") || !flagSet("FelineFigureNumbs")) return 1.0;
    double bonus = 0.0, window = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "FelineCritNumbed" && db.applies(m, ctx)) {
            bonus = std::max(bonus, m.value);
            window = std::max(window, std::stod(m.group));
        }
    if (bonus <= 0.0) return 1.0;
    EvalContext feline = ctx;
    feline.skillTags = bit(SkillTag::Spell) | bit(SkillTag::Lightning);
    feline.skillName = "Feline Figure";
    const double rating = (kBaseSpellCritRating + db.sum(ModType::Base, {"CritRating"}, feline)) *
                          (1.0 + db.sum(ModType::Increased, {"CritRating"}, feline) / 100.0) * db.more({"CritRating"}, feline);
    const double crit = std::clamp(rating * constants::kCritChancePerRating, 0.0, constants::kMaxCritChance);
    const double uptime = 1.0 - std::pow(1.0 - crit, std::floor(window));
    const double own = std::min(stacks, felineNumbStacks);
    const double share = own / stacks;
    r.breakdown.add("Ailments", std::format("Charging Tail: Feline Figure crits {:.1f}%, its +{:g}% up {:.0f}% of the time on {:g} of {:g} stacks",
                                            crit * 100.0, bonus, uptime * 100.0, own, stacks));
    return 1.0 + bonus / 100.0 * uptime * share;
}

void CalcContext::ailmentTypeCounts() {
    if (cfg.flag("frostbitten")) ailments.insert("Frostbite");
    if (cfg.flag("frozen")) ailments.insert("Freeze");
    // The damaging ailments the main skill inflicts (a chance and base damage, as worked out below) are on the enemy
    // too: "for every type of Ailment the enemy has" (Dirty Tricks) counts them (tlidb Help: Trauma, Ignite, Frostbite,
    // Freeze, Wilt and Numbed are Ailments; Paralysis is Crowd Control).
    if (cfg.flag("ignited")) ailments.insert("Ignite");
    for (const auto& [name, label] : {std::pair{"wilt", "Wilt"}, {"trauma", "Trauma"}})
        if (groupSum("AilmentChance", name) > 0.0 &&
            groupSum("AilmentBaseMin", name) + groupSum("AilmentBaseMax", name) + groupSum("AilmentFromFlatMin", name) +
                    groupSum("AilmentFromFlatMax", name) > 0.0)
            ailments.insert(label);
    for (const std::string& a : minionAilments) ailments.insert(a);
    std::set<std::string> named;   // external sources write them lower case
    for (std::string a : ailments) {
        if (!a.empty()) a[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(a[0])));
        named.insert(a);
    }
    ailments = named;
    if (!ailments.empty()) {
        std::string list;
        for (const std::string& a : ailments) list += (list.empty() ? "" : ", ") + a;
        r.breakdown.add("Ailments", std::format("{} ailment types on the enemy: {}", ailments.size(), list));
    }
    cfg.vars["ailment types"] = static_cast<double>(ailments.size());
    r.enemyAilments.assign(ailments.begin(), ailments.end());
    // Ailment Termination leaves Freeze out (owner's dummy runs, 2026-11-08; see ModParser canonicalVar).
    cfg.vars["ailment types without freeze"] = static_cast<double>(ailments.size() - ailments.count("Freeze"));
    // Elemental ailments: those of Fire, Cold and Lightning Damage (Trauma is physical, Wilt erosion).
    cfg.vars["elemental ailment types"] = static_cast<double>(
        std::count_if(ailments.begin(), ailments.end(), [](const std::string& a) {
            return a == "Ignite" || a == "Frostbite" || a == "Freeze" || a == "Numbed";
        }));
    cfg.flags["affected by ailments"] = !ailments.empty();
}

// --- Ailments: damage over time from Ignite, Wilt and Trauma ------------------------------------
// tlidb: base damage comes from "Adds X - Y Base <Ailment> Damage" and from a share of the added
// flat damage; it ignores the skill damage multiplier. Owner (confirmed): ailments cannot crit or
// deal Double Damage; resistance applies, armor does not; damage-taken debuffs of the matching
// type apply; chance above 100% does nothing; Ignite/Trauma refresh a single stack (by default)
// while Wilt stacks independently up to 30, limited by hit rate; Affliction sits at max.
// "+1 Ignite limit" lets Ignite hold more stacks, and "Inflicts 2 additional stack(s) of Ignite" applies more at
// once (owner); with a limit above 1 the stacks run independently, like Wilt's.
void CalcContext::ailmentDefs() {
    // Optional fight length (config "fight duration", seconds). Unset = steady state. When set, effects
    // that ramp up are averaged over the fight: something that grows linearly from 0 to full over `rampTime`
    // averages to this fraction of its full value.
    fight = cfg.varOr("fight duration", 0.0);

    // Burning Shot's explosion (tlidb): on hitting an Ignited enemy, True Damage equal to a share of the Ignite DPS
    // on it, once per cooldown per enemy. ASSUMED (needs a dummy test): nothing scales it but the explosion's own
    // "additional damage for the explosion" lines, like Reaping, and Cooldown Recovery Speed does not shorten it.
    auto findExplosion = [&]() -> std::optional<Mod> {
        if (flagSet("NoExplosion")) return std::nullopt;
        for (const Mod& m : db.mods())
            if (m.stat == "IgniteExplosion" && db.applies(m, ctx)) return m;
        return std::nullopt;
    };
    explosion = findExplosion();
}

double CalcContext::rampAverage(double rampTime) {
    if (fight <= 0.0 || rampTime <= 0.0) return 1.0;
    return fight >= rampTime ? 1.0 - rampTime / (2.0 * fight) : fight / (2.0 * rampTime);
}

// Burning Shot: Ignition's debuff after each explosion: up for its duration out of every cooldown.
void CalcContext::burningShot() {
    if (explosion) {
        const double cooldown = std::stod(explosion->group);
        std::vector<Mod> debuffs;
        for (const Mod& m : db.mods())
            if (m.stat == "ExplosionIgniteDamageTaken" && db.applies(m, ctx)) {
                const double uptime = cooldown > 0.0 ? std::min(1.0, std::stod(m.group) / cooldown) : 1.0;
                debuffs.push_back(builtin("IgniteDamage", ModType::Additional, db.effectiveValue(m, ctx) * uptime,
                                          std::format("{} (up {:.0f}%)", m.source, uptime * 100.0)));
            }
        for (Mod& d : debuffs) db.add(std::move(d));
    }
}

// Magmaskull (owner, 2026-10-28): "Affliction gains an additional effect: +29% additional Hit Fire Damage taken, up
// to +160%": a flat debuff while the enemy has Affliction, scaled by Affliction Effect, capped at +160%.
void CalcContext::afflictionEffect() {
    const double effect = (1.0 + db.sum(ModType::Increased, {"AfflictionEffect"}, ctx) / 100.0) *
                          db.more({"AfflictionEffect"}, ctx);
    std::vector<Mod> extra;
    for (const Mod& m : db.mods()) {
        EvalContext own = ctx;   // its damage type is checked where the debuff applies, not here
        if (m.damageTypes) own.damageTypes = m.damageTypes;
        if (m.stat == "AfflictionExtraTaken" && db.applies(m, own)) {
            Mod taken = builtin(m.group.starts_with("hit") ? "HitDamageTaken" : "DamageTaken", ModType::Additional,
                                std::min(std::stod(m.group.substr(m.group.find('|') + 1)), m.value * effect), m.source);
            taken.damageTypes = m.damageTypes;
            extra.push_back(taken);
        }
    }
    for (Mod& m : extra) db.add(std::move(m));
}

// Magmaskull (owner, 2026-11-05): "+12% additional Hit Fire Damage to enemies with Max Affliction". The dummy is at max
// unless Affliction per second is 0 or less; Config "affliction" sets its stacks. ASSUMED: over a timed fight it counts
// once Affliction has built up, for that share of the fight.
void CalcContext::maxAffliction() {
    const double rate = base("AfflictionPerSecond");
    double atMax = cfg.varOr("affliction", rate > 0.0 ? 100.0 : 0.0) >= 100.0 ? 1.0 : 0.0;
    if (atMax > 0.0 && fight > 0.0 && !cfg.var("affliction") && base("AfflictionInitial") < 100.0)
        atMax = std::max(0.0, 1.0 - 100.0 / rate / fight);
    std::vector<Mod> extra;
    for (const Mod& m : db.mods()) {
        EvalContext own = ctx;   // its damage type is checked where the bonus applies, not here
        if (m.damageTypes) own.damageTypes = m.damageTypes;
        if (m.stat == "MaxAfflictionHitDamage" && atMax > 0.0 && db.applies(m, own)) {
            Mod hit = builtin("HitDamage", ModType::Additional, m.value * atMax, m.source);
            hit.damageTypes = m.damageTypes;
            extra.push_back(hit);
        }
        // Pain Amplification (owner, 2026-12-04): "+30% additional Damage Over Time against enemies with Max Affliction".
        if (m.stat == "MaxAfflictionDotDamage" && atMax > 0.0 && db.applies(m, own))
            extra.push_back(builtin("DotDamage", ModType::Additional, m.value * atMax, m.source));
    }
    for (Mod& m : extra) db.add(std::move(m));
}

// True Flame (core talent, 2026-10-28): "When an enemy is Ignited, 65% of the additional bonus to Damage Over Time
// taken from Affliction is also applied to your Fire Hit Damage". Affliction's bonus is +1% per point (100 held)
// times Affliction Effect; 65% of it is a separate additional Fire Hit Damage multiplier (owner). The enemy is Ignited
// as set above.
void CalcContext::trueFlame() {
    if (const double share = base("AfflictionToFireHit"); share > 0.0) [&]() TOB_NOINLINE {
        double affliction = 0.0;
        if (base("AfflictionPerSecond") > 0 || cfg.var("affliction"))
            affliction = std::clamp(cfg.varOr("affliction", 100.0), 0.0, 100.0);
        if (fight > 0.0 && !cfg.var("affliction") && base("AfflictionPerSecond") > 0 && base("AfflictionInitial") < affliction)
            affliction *= rampAverage(affliction / base("AfflictionPerSecond"));
        const double bonus = affliction * (1.0 + db.sum(ModType::Increased, {"AfflictionEffect"}, ctx) / 100.0) *
                             db.more({"AfflictionEffect"}, ctx);
        if (cfg.flag("ignited") && bonus > 0.0) {
            Mod m = builtin("HitDamage", ModType::Additional, share / 100.0 * bonus, "True Flame");
            m.damageTypes = bit(DamageType::Fire);
            db.add(m);
            r.breakdown.add("Additional damage", std::format("True Flame: {:g}% of Affliction's +{:.1f}% Damage Over Time "
                                                             "taken: +{:.1f}% additional Fire Hit Damage",
                                                             share, bonus, share / 100.0 * bonus));
        }
    }();
}

// shotgunShare: the average damage of a landing hit after the Shotgun falloff (in-game tooltip: it applies to ailment
// damage too). Only Wilt's independent stacks keep each hit's own value; Ignite and Trauma keep their strongest
// instance, the first full-damage one (owner).
TOB_NOINLINE void CalcContext::addAilments(double hitsPerSec, double flatAddedAvg, double shotgunShare) {
    // Affliction: +1% additional damage over time taken per point, max 100, scaled by Affliction Effect.
    double affliction = 0.0;
    if (base("AfflictionPerSecond") > 0 || cfg.var("affliction"))
        affliction = std::clamp(cfg.varOr("affliction", 100.0), 0.0, 100.0);
    // Over a timed fight Affliction builds from 0 at its per-second rate, unless a value is set.
    // "Changes the initially inflicted Affliction to 100" (Magmaskull) starts it there.
    if (fight > 0.0 && !cfg.var("affliction") && base("AfflictionPerSecond") > 0 && base("AfflictionInitial") < affliction)
        affliction *= rampAverage(affliction / base("AfflictionPerSecond"));
    // Torturer's Touch (owner, 2026-11-06): each Reap takes Affliction away and "full Affliction" Reaps wait for it to build up
    // again, so a low Affliction per second loses both. ASSUMED: Reaps as often as the shortest Recovery Time allows, the
    // Affliction rising evenly back to 100; Affliction's other lines keep their value. A set "affliction" stays as set.
    const double reapRemoves = std::min(100.0, base("ReapRemovesAffliction"));
    const double afflictionRate = base("AfflictionPerSecond");
    double reapRefill = 0.0;
    if (reapRemoves > 0.0 && afflictionRate > 0.0 && !cfg.var("affliction") && !flagSet("CannotReap")) {
        const double speed = base("ReapingRecoveryFixed") > 0.0 ? base("ReapingRecoveryFixed") / 100.0
                                                                : (1.0 + db.sum(ModType::Increased, {"ReapingRecoverySpeed"}, ctx) / 100.0) *
                                                                      db.more({"ReapingRecoverySpeed"}, ctx);
        double recovery = std::numeric_limits<double>::infinity();
        for (const Mod& m : db.mods()) {
            if (m.stat != "ReapSource" || !db.applies(m, ctx)) continue;
            std::string rec = m.group.substr(m.group.find('|') + 1);
            rec.resize(std::min(rec.size(), rec.find('|')));
            if (!rec.empty()) recovery = std::min(recovery, std::stod(rec) / speed);
        }
        if (std::isfinite(recovery)) {
            reapRefill = reapRemoves / afflictionRate;
            const double cycle = std::max(recovery, reapRefill);
            const double mean = 100.0 - reapRemoves / 2.0 * reapRefill / cycle;
            affliction *= mean / 100.0;
            r.breakdown.add("Damage over time", std::format("Reaping removes {:g}% Affliction: {:.2f} s to build up again, {:.1f} on average",
                                                            reapRemoves, reapRefill, mean));
        }
    }
    const double afflictionFactor =
        1.0 + affliction / 100.0 * (1.0 + db.sum(ModType::Increased, {"AfflictionEffect"}, ctx) / 100.0) *
                  db.more({"AfflictionEffect"}, ctx);
    // Skill level and main stats scale ailment damage like hits (confirmed). The flat-damage share
    // is not scaled by added damage effectiveness (owner's best guess, untested).
    const double mainStatSum = mainStatPoints(s.mainStats);
    const double skillFactor =
        skillLevelDamage(s) * (1.0 + mainStatPerPoint * mainStatSum / 100.0);

    std::map<std::string, double> inflictRate;   // ailment -> applications a second, for "Reaps ... when inflicting X"
    for (const AilmentDef& a : kAilments) {
        if ((noElementalAilments || flagSet("CannotInflictIgnite")) && std::string_view(a.name) == "ignite") continue;
        if (flagSet("CannotInflictWilt") && std::string_view(a.name) == "wilt") continue;
        if (flagSet("CannotInflictTrauma") && std::string_view(a.name) == "trauma") continue;
        const double ailmentBaseAvg = (groupSum("AilmentBaseMin", a.name) + groupSum("AilmentBaseMax", a.name)) / 2.0 * db.more({"AilmentBaseMore"}, ctx) +
                               flatAddedAvg * (groupSum("AilmentFromFlatMin", a.name) +
                                               groupSum("AilmentFromFlatMax", a.name)) / 200.0;   // average of the A%-B% range (confirmed)
        const double chance = std::clamp(groupSum("AilmentChance", a.name) / 100.0, 0.0, 1.0);
        if (ailmentBaseAvg <= 0.0 || chance <= 0.0) continue;

        // Ailment Duration, plus that ailment's own ("+50% Ignite Duration", owner); additional ones multiply.
        double durationInc = 1.0, durationMore = 1.0;
        for (const Mod& m : db.mods()) {
            if (m.stat != "AilmentDuration" || (!m.group.empty() && m.group != a.name) || !db.applies(m, ctx)) continue;
            if (m.type == ModType::Additional) durationMore *= 1.0 + db.effectiveValue(m, ctx) / 100.0;
            else durationInc += db.effectiveValue(m, ctx) / 100.0;
        }
        durationInc *= durationMore;
        const double maxStacks = a.maxStacks + groupSum("AilmentLimit", a.name);
        const double perApplication = 1.0 + groupSum("AilmentExtraStacks", a.name);
        const double applied = hitsPerSec * chance * perApplication * a.duration * durationInc;
        inflictRate[a.name] = hitsPerSec * chance;
        double stacks = std::min(maxStacks, applied);
        // "+150% additional Wilt Duration if enemies' Wilt stacks are less than 30" (owner, 2026-11-03: a longer Wilt
        // holds more stacks): the longer duration builds the stacks up to that count and no further.
        if (std::string_view(a.name) == "wilt") {
            double below = 1.0, threshold = 0.0;
            for (const Mod& m : db.mods())
                if (m.stat == "WiltDurationBelow" && db.applies(m, ctx)) {
                    below *= 1.0 + db.effectiveValue(m, ctx) / 100.0;
                    threshold = std::max(threshold, std::stod(m.group));
                }
            if (below > 1.0 && applied < threshold) stacks = std::min({maxStacks, threshold, applied * below});
        }
        // Independent stacks build up linearly until steady: one duration, or sooner at the cap.
        if (maxStacks > 1.0 && applied > 0.0)
            stacks *= rampAverage(a.duration * durationInc * std::min(1.0, maxStacks / applied));
        // For "for each stack of Ignite an enemy has" and "for each stack of Ignite additionally inflicted".
        cfg.vars[std::string(a.name) + " stacks"] = stacks;
        cfg.vars["additional " + std::string(a.name) + " stacks"] = perApplication - 1.0;

        EvalContext dotCtx = ctx;
        dotCtx.damageTypes = bit(a.type);
        // Spell damage mods (increased and additional) do not apply to ailments (confirmed by testing).
        dotCtx.skillTags &= ~bit(SkillTag::Spell);
        // Hit-only mods ("HitDamage") are left out; generic, type, DoT, ailment and per-ailment mods apply.
        // Warlock: "For every +2% Ignite, Wilt, and Trauma Chance, +1% Ignite, Wilt, and Trauma Damage respectively"
        // (owner, 2026-12-04): all the chance, past 100% too, in fractional steps. Value = damage % per chance %.
        const double ailmentIncreased = db.sum(ModType::Increased, {"Damage", "DotDamage", "AilmentDamage", a.damageStat}, dotCtx) +
                                        base("AilmentDamagePerChance") * groupSum("AilmentChance", a.name);
        const double more = db.more({"Damage", "DotDamage", "AilmentDamage", a.damageStat}, dotCtx);
        double v = ailmentBaseAvg * stacks * skillFactor * (1.0 + ailmentIncreased / 100.0) * more * db.more({"DamageTaken", "DotDamageTaken"}, dotCtx) *
                   afflictionFactor * (std::string_view(a.name) == "wilt" ? shotgunShare : 1.0) * ailmentRollFactor(a.name, r.critChance);
        if (a.type != DamageType::Physical)
            v *= 1.0 - (enemyRes(db, dotCtx)) / 100.0;
        const double toSteady = maxStacks > 1.0 && applied > 0.0 ? a.duration * durationInc * std::min(1.0, maxStacks / applied) : 0.0;
        r.ailments.push_back({a.name, v, stacks, ailmentBaseAvg, toSteady});
        r.breakdown.add("Ailments", std::format("{}: base {:.4g}/s, {:.2f} stacks, +{:.0f}% inc, x{:.3f} additional, "
                                                "affliction x{:.2f} -> {:.4g} DPS",
                                                a.name, ailmentBaseAvg, stacks, ailmentIncreased, more, afflictionFactor, v));
        r.dps += v;
    }

    // --- The skill's own damage over time ---------------------------------------------------------
    // "Deals 981 Spell Erosion Damage every second" (owner, 2026-10-27): one instance, refreshed while the skill
    // keeps it up, so constant on the dummy (Wilting Beam, Path of Flames, Mind Control's one link). Scaled like a
    // hit by skill level, main stats and generic, type, Spell and tag bonuses, plus Damage Over Time ones; not by
    // Hit-only or Ailment-only ones. No crit, Double Damage or armor (tlidb); Affliction and resistance apply.
    if (s.dotPerSecond > 0.0) {
        EvalContext dotCtx = ctx;
        dotCtx.damageTypes = bit(s.damageType);
        const double dotIncreased = db.sum(ModType::Increased, {"Damage", "DotDamage"}, dotCtx);
        const double more = db.more({"Damage", "DotDamage"}, dotCtx);
        double v = s.dotPerSecond * skillFactor * (1.0 + dotIncreased / 100.0) * more * db.more({"DamageTaken", "DotDamageTaken"}, dotCtx) *
                   afflictionFactor;
        // Voltaic Ripple rolls 50%-150%: 100% on average, 116.7% Lucky (the better of two rolls, owner).
        if (s.dotRandomRoll) v *= 0.5 + rollShare(ctx);
        // Damage over time that lasts a while after each cast (Melting Strike's 1 s): up that share of the time.
        if (s.dotDuration > 0.0) v *= std::min(1.0, r.castsPerSecond * s.dotDuration);
        if (s.damageType != DamageType::Physical)
            v *= 1.0 - (enemyRes(db, dotCtx)) / 100.0;
        r.ailments.push_back({s.name, v, 1.0, s.dotPerSecond});
        r.breakdown.add("Damage over time", std::format("{}: {:.4g}/s, +{:.0f}% inc, x{:.3f} additional, affliction "
                                                        "x{:.2f} -> {:.4g} DPS",
                                                        s.name, s.dotPerSecond, dotIncreased, more, afflictionFactor, v));
        r.dps += v;
    }

    // --- Burning Shot's explosion ----------------------------------------------------------------
    if (explosion && hitsPerSec > 0.0) {
        double igniteDps = 0.0;
        for (const AilmentDps& a : r.ailments)
            if (a.name == "ignite") igniteDps = a.dps;
        const double cooldown = std::stod(explosion->group);
        const double rate = cooldown > 0.0 ? std::min(hitsPerSec, 1.0 / cooldown) : hitsPerSec;
        const double more = db.more({"ExplosionDamage"}, ctx);
        const double v = explosion->value / 100.0 * igniteDps * more * rate;
        if (v > 0.0) {
            r.explosionDps += v;
            r.dps += v;
            r.breakdown.add("Explosion", std::format("{:.0f}% of {:.4g} Ignite DPS, x{:.3f} additional, {:.3f} explosions/s "
                                                     "-> {:.4g} DPS", explosion->value, igniteDps, more, rate, v));
        }
    }

    // --- Reaping: True Damage equal to N seconds of the DoT currently on the target -------------
    // Confirmed: uses the DoT's final DPS (after resistance, Affliction and every multiplier); only
    // Reaping Duration (seconds reaped) and Reaping Recovery Speed (cooldown) scale it; each source
    // has its own cooldown per target.
    double dotDps = 0.0;
    for (const AilmentDps& a : r.ailments) dotDps += a.dps;
    if (dotDps <= 0.0 || flagSet("CannotReap")) return;
    // Reaping Duration: the generic lines lengthen every reap, "+16% Trauma Reaping Duration" only the Trauma part
    // of it (owner); "+10% additional Reaping Duration for each type of Damaging Ailment the enemy has" counts the
    // ailments with damage on the target.
    int ailmentTypes = 0;
    for (const AilmentDps& a : r.ailments)
        if (a.dps > 0.0 && (a.name == "ignite" || a.name == "wilt" || a.name == "trauma")) ++ailmentTypes;
    const double perTypeMore = 1.0 + base("ReapingDurationPerAilmentType") / 100.0 * ailmentTypes;
    auto durationScale = [&](const std::string& dot) {
        double inc = 1.0, more = perTypeMore;
        for (const Mod& m : db.mods()) {
            if (m.stat != "ReapingDuration" || (!m.group.empty() && m.group != dot) || !db.applies(m, ctx)) continue;
            if (m.type == ModType::Additional) more *= 1.0 + db.effectiveValue(m, ctx) / 100.0;
            else inc += db.effectiveValue(m, ctx) / 100.0;
        }
        return inc * more;
    };
    // "Reaping Recovery Speed is fixed at 375% of the default value" replaces every Recovery Speed bonus.
    const double recoveryScale = base("ReapingRecoveryFixed") > 0.0
                                     ? base("ReapingRecoveryFixed") / 100.0
                                     : (1.0 + db.sum(ModType::Increased, {"ReapingRecoverySpeed"}, ctx) / 100.0) *
                                           db.more({"ReapingRecoverySpeed"}, ctx);
    for (const Mod& m : db.mods()) {
        if (m.stat != "ReapSource" || !db.applies(m, ctx)) continue;
        const std::string trigger = m.group.substr(0, m.group.find('|'));
        std::string rec = m.group.substr(m.group.find('|') + 1);
        // "Only Reaps Trauma Damage" (Cutthroat): a third field names the one ailment reaped.
        std::string only;
        if (const auto bar = rec.find('|'); bar != std::string::npos) {
            only = rec.substr(bar + 1);
            rec.resize(bar);
        }
        // The DoT reaped, each part lengthened by its own Reaping Duration (the skill's own DoT by the generic one).
        double reaped = 0.0;
        for (const AilmentDps& a : r.ailments)
            if (only.empty() || a.name == only) reaped += a.dps * durationScale(a.name);
        // How often the trigger happens on its own (per target).
        double triggerRate = 0.0;
        if (trigger == "hit") triggerRate = hitsPerSec;
        // "when inflicting Ignite": each hit that inflicts it; "an Ailment": any damaging one (ASSUMED: Frostbite,
        // Numbed and the like are left out, and the most frequent one stands for all).
        else if (trigger.starts_with("inflict:")) {
            const std::string what = trigger.substr(8);
            for (const auto& [name, rate] : inflictRate)
                if (what == "any" || what == name) triggerRate = std::max(triggerRate, rate);
        }
        else if (trigger == "dot") triggerRate = std::numeric_limits<double>::infinity();   // DoT ticks continuously
        else if (trigger == "affliction")
            triggerRate = reapRefill > 0.0 ? 1.0 / reapRefill : affliction >= 100.0 ? std::numeric_limits<double>::infinity() : 0.0;
        else if (trigger == "terracast") triggerRate = terraCastRate;
        // Beam reaps happen once per channel cycle: at max channeled stacks the stacks reset (confirmed), so
        // the rate is how fast cast speed rebuilds them, capped by any stated cooldown (owner: Wilting Beam).
        // Once per cycle of max - Min rounds at cast speed; Config var "beam reaps per second" overrides it.
        else if (trigger == "channel")
            triggerRate = cfg.var("beam reaps per second")
                              .value_or(spendsChannel ? r.castsPerSecond / channelRounds : 0.0);
        // A source without a stated recovery time reaps every time it triggers (owner).
        const double cooldownRate = rec.empty() ? std::numeric_limits<double>::infinity()
                                                : recoveryScale / std::stod(rec);
        const double rate = std::min(triggerRate, cooldownRate);
        if (!std::isfinite(rate) || rate <= 0.0) continue;
        const double v = m.value * reaped * rate;
        r.reapingDps += v;
        r.dps += v;
        r.breakdown.add("Reaping", std::format("{}: {:.2f} s of {:.4g} DoT/s (after Reaping Duration), {:.3f} reaps/s "
                                               "-> {:.4g} DPS",
                                               m.source.empty() ? trigger : m.source, m.value, reaped, rate, v));
    }
}

// --- Deterioration: True Damage equal to 60% of each hit's erosion damage, 1 s later -----------
// Confirmed: base chance 0%; uses the hit's erosion damage after mitigation and all multipliers;
// only Deterioration-specific mods scale it; each stack (up to 99) is independent.
TOB_NOINLINE void CalcContext::addDeterioration(double erosionHitDps, double hitRate) {
    const double chance = std::clamp(base("DeteriorationChance") / 100.0, 0.0, 1.0);
    if (erosionHitDps <= 0.0 || chance <= 0.0) return;
    // Ruinous Star: "Skills not enhanced by Obliterate cannot inflict Deterioration". This pass is blended by the share of
    // casts enhanced, so the stacks on the enemy come from that share of the hits.
    if (flagSet("DeteriorationNeedsObliterate") && !cfg.flag("enhanced by obliterate")) return;
    const double enhanced = cfg.varOr("obliterate share", 1.0);
    // "For every stack of Wilt inflicted recently" (Evanescence): the Wilt stacks of the last 4 s, from the hits'
    // Wilt chance and extra stacks (owner).
    const double wiltChance = std::clamp(groupSum("AilmentChance", "wilt") / 100.0, 0.0, 1.0);
    const double wiltStacks = 1.0 + groupSum("AilmentExtraStacks", "wilt");
    if (!cfg.var("wilt stacks recently")) {
        cfg.vars["wilt stacks recently"] = hitRate * wiltChance * wiltStacks * kRecentlySeconds;
        // The Dummy rolls them (owner, 2026-11-10): each hit's chance, the stacks of the last 4 s.
        if (wiltChance > 0.0 && wiltChance < 1.0 && hitRate > 0.0)
            addChanceState({"wilt stacks recently", "Wilt inflicted recently", "Enemy debuffs", "",
                            *cfg.var("wilt stacks recently"), 0.0, hitRate, wiltChance, wiltStacks, kRecentlySeconds, 0.0, false, "hit"});
    }
    const double stacksPerHit = chance * (1.0 + base("DeteriorationExtraStacks"));
    r.deteriorationStacksPerSecond = hitRate * stacksPerHit;
    const double duration = 1.0 * (1.0 + db.sum(ModType::Increased, {"DeteriorationDuration"}, ctx) / 100.0) *
                            db.more({"DeteriorationDuration"}, ctx);
    const double active = hitRate * stacksPerHit * duration * enhanced;
    // Ruinous Star (owner, 2026-11-05): instead of paying out at the end, a stack deals its 60% once per tick while it lasts,
    // each tick's increment adding: 1, 1.3, 1.6, 1.9 and 2.2 times at +30%. 1 s is 3 ticks; Duration lines reach the rest.
    double ticks = 1.0;
    for (const Mod& m : db.mods())
        if (m.stat == "DeteriorationTicks" && db.applies(m, ctx)) {
            const auto bar = m.group.find('|');
            const int count = std::min(static_cast<int>(std::floor(duration / std::stod(m.group.substr(0, bar)) + 1e-9)),
                                       std::stoi(m.group.substr(bar + 1)));
            ticks = 0.0;
            for (int k = 0; k < count; ++k) ticks += 1.0 + m.value / 100.0 * k;
        }
    const double capFactor = active > 99.0 ? 99.0 / active : 1.0;   // stacks beyond 99 are not applied
    // "+10% additional Deterioration Damage taken per stack of Deterioration the enemy has": the stacks on it.
    if (!cfg.var("deterioration stacks")) {
        cfg.vars["deterioration stacks"] = std::min(active, 99.0);
        // The Dummy rolls them (owner, 2026-11-10): each hit's chance for its stacks, each lasting the duration, at most 99.
        // The damage they pay out stays averaged; the count reaches lines "per stack of Deterioration".
        if (hitRate * enhanced > 0.0)
            addChanceState({"deterioration stacks", "Deterioration", "Enemy debuffs", "", std::min(active, 99.0), 99.0,
                            hitRate, chance * enhanced, 1.0 + base("DeteriorationExtraStacks"), duration, 0.0, false, "hit"});
    }
    const double scale = (1.0 + db.sum(ModType::Increased, {"DeteriorationDamage"}, ctx) / 100.0) *
                         db.more({"DeteriorationDamage"}, ctx);
    // Each stack pays out when it expires, so a timed fight loses its first `duration` seconds.
    const double delayFactor = fight > 0.0 ? std::max(0.0, fight - duration) / fight : 1.0;
    r.deteriorationDps = erosionHitDps * stacksPerHit * capFactor * 0.6 * scale * delayFactor * ticks;
    r.dps += r.deteriorationDps;
    r.breakdown.add("Deterioration", std::format("{:.4g} erosion hit DPS x {:.3f} stacks/hit x 60% x {:.3f} = {:.4g} DPS ({:.1f} active stacks)",
                                                 erosionHitDps, stacksPerHit * capFactor, scale, r.deteriorationDps,
                                                 std::min(active, 99.0)));
}

} // namespace tob::calc
