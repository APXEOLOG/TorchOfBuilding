// Divineshot's magazine: ammo, reloads, Special Ammo, Magic Shot and Heat Up (calculateMagazine).
// Passes over the whole calculation, called from SkillDps.cpp.

#include "CalcContext.h"

namespace tob::calc {

// Divineshot's magazine (owner, 2026-11-08; docs/review/divineshot-questions.md 1-5). With "Projectile Skills consume
// ammo", every Projectile Skill use takes one ammo, the main skill's and those triggered (Spell Burst casts too). No
// reload is clicked early: the magazine (C, its "initial magazine capacity" lines, plus Zealot of War's 3 for each
// Projectile Quantity from outside the skill and its supports) is emptied at U uses a second, then reloaded in T, so
// the skill fires C / (C + U x T) of the time, and every DPS figure takes that share.
//   T: the base reloading time / (1 + Reload Speed). Ranger of Glory: 150% of the larger of the increased Attack Speed
//   and Cast Speed (the owner's clips, 2026-11-08: additional Attack Speed does not count). Lethal Flash reloads its
//   Reload Quantity a step (Shadow Magazine: +1 for each whole 70% Projectile Speed, ASSUMED whole) and an interrupted
//   step keeps no progress (owner), so T = steps to refill C x the step time.
//   Auto-reloading (Ranger of Glory, Lethal Flash; owner, 2026-11-08: "like the clip"): the reload (a step for Lethal
//   Flash) runs between shots and a shot interrupts it, so when the gap between uses covers it the magazine never runs
//   dry and the skill fires all the time. The owner's clips (Ranger of Glory, 0.309 s reload): shots 0.341 s apart never
//   ran dry, 0.316 s apart did. ASSUMED: the reload rounds up to whole frames at 30 a second (10 frames here), which
//   fits both; the gap is 30 / U frames.
// ASSUMED: a Multistrike's attacks each take an ammo (they each count as a cast); a main skill that is not a Projectile
// Skill fires no ammo here. Projectile skills other than the main one and what it triggers are not counted.
//
// Special Ammo (owner, 2026-11-08; questions 6-10). Each ammo rolls on reload to be special, at p: the "chance to reload
// special ammo" lines plus Crushing Gale's share of the larger increased Attack or Cast Speed (as the base trait's). A
// special ammo carries one slot's support, each slot at equal chance, or with Crushing Gale's "in order" the next slot
// in turn. A shot that consumes special ammo gets the supports they carry, once each, and the "if a Special Ammo is
// consumed" lines; Landslide's "+x% additional damage for every Special Ammo consumed" counts them.
//   Normal shots take 1 ammo: special at p.
//   Magic Shot (Ammo Expert: a chance on consuming special ammo, its interval from the proc): each shot takes 3 ammo (the
//   whole magazine with Landslide), each special at p, and reloading is instant, so the magazine never stops it. It lasts
//   its duration x (1 + Skill Duration + Magic Shot Duration) (owner's clips: Skill Duration counts; owner: Magic Shot
//   Duration adds to it), plus Never Stopping's seconds for each special ammo consumed in it. Up D / (max(D, interval) +
//   the wait for the next proc after the interval: 1 / (chance x special ammo a second in normal shots)). ASSUMED: a proc
//   while it is up does not refresh it.
//
// Heat Up (Zealot of War; owner, 2026-11-08; questions 11-15). Each ammo consumed gives a stack, so the max is the
// magazine C. Its lines are per stack, scaled by Heat Up Effect (Artificial Moon's +50%, Burning Red's +100%, added).
//   Incinerated Glory: C shots with ammo build the stacks, then you Blank Fire at C stacks (no ammo bonuses, no stacks
//   gained) until Overheated forces a reload after 10 s; the reload drops the stacks. Averaged over the cycle.
//   Ceasefire: max stacks and Blank Firing all the time, never reloading.
//   Extreme Heat: at max stacks Burning Red (10 s, tlidb hover) in place of Overheated, Blank Firing with +100% Heat Up
//   Effect, then the reload: up 10 / (10 + the build-up + the reload).
// ASSUMED: a shot gets the stacks from before its own ammo (0 to C - 1 in the build-up), and each build-up shot is a
// blend of the 0 and C stack passes by its stacks (damage and time a shot are near linear in the stacks).
SkillDpsResult calculateMagazine(const BuildState& build) {
    SkillDpsResult r = calculateFiring(build);
    if (!(build.main.tags & bit(SkillTag::Projectile))) return r;
    const ModDB& db = build.mods;
    const EvalContext ctx{build.main.tags, 0, &build.config, build.main.name, nullptr};
    if (!db.flag("ConsumesAmmo", ctx)) return r;
    double outside = 0.0;   // Projectile Quantity from outside the skill and its linked supports
    for (const auto& c : db.contributions(ModType::Base, {"ProjectileQuantity"}, ctx))
        if (c.mod->skillScope.empty()) outside += c.value;
    const double perQuantity = db.sum(ModType::Base, {"MagazinePerQuantity"}, ctx);
    const double capacity = db.sum(ModType::Base, {"MagazineCapacity"}, ctx) + perQuantity * std::max(0.0, outside);
    const double baseTime = db.sum(ModType::Base, {"ReloadTime"}, ctx);
    if (capacity <= 0.0 || baseTime <= 0.0) return r;
    const EvalContext attackCtx{build.main.tags | bit(SkillTag::Attack), 0, &build.config, build.main.name, nullptr};
    const EvalContext spellCtx{build.main.tags | bit(SkillTag::Spell), 0, &build.config, build.main.name, nullptr};
    const double speedBonus = std::max(db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, attackCtx),
                                       db.sum(ModType::Increased, {"CastSpeed", "Speed"}, spellCtx));
    const double projectileSpeed = db.sum(ModType::Increased, {"ProjectileSpeed"}, ctx);
    const double reloadSpeed = db.sum(ModType::Base, {"ReloadSpeedFromSpeed"}, ctx) / 100.0 * std::max(0.0, speedBonus) +
                               db.sum(ModType::Base, {"ReloadSpeedPerProjectileSpeed"}, ctx) * std::max(0.0, projectileSpeed);
    const double stepTime = baseTime / std::max(0.01, 1.0 + reloadSpeed / 100.0);
    double quantity = db.sum(ModType::Base, {"ReloadQuantity"}, ctx);
    if (quantity > 0.0)
        for (const Mod& m : db.mods())
            if (m.stat == "ReloadQuantityPerProjectileSpeed" && db.applies(m, ctx) && !m.group.empty())
                quantity += db.effectiveValue(m, ctx) * std::floor(std::max(0.0, projectileSpeed) / std::stod(m.group));
    const double reload = quantity > 0.0 ? std::ceil(capacity / quantity) * stepTime : stepTime;
    auto usesOf = [](const SkillDpsResult& x) { return x.actionsPerSecond > 0.0 ? x.actionsPerSecond : x.castsPerSecond; };
    if (db.flag("HeatUpGain", ctx)) {
        constexpr double kBurningRedSeconds = 10.0;
        std::set<std::string> stackVars;
        for (const Mod& m : db.mods())
            if (m.effectStat == "HeatUpEffect" && m.per) stackVars.insert(m.per->var);
        auto pass = [&](double stacks, bool blank, bool red) {
            BuildState state = build;
            for (const std::string& v : stackVars) state.config.vars[v] = stacks;
            state.config.flags["blank firing"] = blank;
            state.config.flags["burning red"] = red;
            return calculateFiring(state);
        };
        const double most = std::max(1.0, std::floor(capacity + 1e-9));
        const bool blank = db.flag("BlankFiring", ctx);
        if (blank && (db.flag("HeatUpStartsMax", ctx) || db.flag("OverheatedNoReload", ctx))) {
            SkillDpsResult out = pass(most, true, false);
            out.breakdown.add("Speed", std::format("Heat Up (Ceasefire): {:g} stacks, Blank Firing all the time (no ammo bonuses)", most));
            return out;
        }
        const SkillDpsResult zero = pass(0.0, false, false), full = pass(most, false, false);
        const double u0 = usesOf(zero), uC = usesOf(full);
        if (u0 <= 0.0 || uC <= 0.0) return r;
        // C build-up shots at stacks 0 .. C - 1: weights (C + 1) / 2 on the 0 pass and (C - 1) / 2 on the C pass.
        const double at0 = (most + 1.0) / 2.0 / u0, atC = (most - 1.0) / 2.0 / uC;
        const bool red = db.flag("BurningRed", ctx);
        const double hot = red ? kBurningRedSeconds : blank ? db.sum(ModType::Base, {"OverheatedReload"}, ctx) : 0.0;
        const SkillDpsResult hotPass = hot > 0.0 ? pass(most, true, red) : full;
        const double cycle = at0 + atC + hot + reload;
        SkillDpsResult out = mixResults({{at0 / cycle, 1.0, &zero}, {atC / cycle, 1.0, &full}, {hot / cycle, 1.0, &hotPass}});
        out.breakdown.add("Speed", std::format("Heat Up: {:g} shots build {:g} stacks in {:.2f} s, then {}{:.2f} s reload "
                                               "(drops the stacks); {}",
                                               most, most, at0 + atC,
                                               hot <= 0.0 ? std::string()
                                               : red      ? std::format("Burning Red (Blank Firing, +100% Heat Up Effect) {:g} s, ", hot)
                                                          : std::format("Blank Firing at max stacks until Overheated forces a reload, {:g} s, ", hot),
                                               reload,
                                               red ? std::format("Burning Red up {:.1f}% of the time", hot / cycle * 100.0)
                                                   : std::format("Blank Firing {:.1f}% of the time", hot / cycle * 100.0)));
        return out;
    }
    // Special Ammo: the passes with each set of supports a shot can carry.
    const BuildState::SpecialAmmo* ammo = build.specialAmmo.get();
    const int slots = ammo ? static_cast<int>(ammo->slotSupport.size()) : 0;
    const double chance = slots > 0 ? std::clamp((db.sum(ModType::Base, {"SpecialAmmoChance"}, ctx) +
                                                  db.sum(ModType::Base, {"SpecialAmmoChanceFromSpeed"}, ctx) / 100.0 * std::max(0.0, speedBonus)) / 100.0,
                                                 0.0, 1.0)
                                    : 0.0;
    const bool inOrder = db.flag("SpecialAmmoInOrder", ctx);
    std::vector<SkillDpsResult> carried;   // by mask over ammo->supports
    if (chance > 0.0)
        for (const auto& state : ammo->states) carried.push_back(calculateFiring(*state));
    auto supportMask = [&](unsigned slotSet) {
        unsigned mask = 0;
        for (int k = 0; k < slots; ++k)
            if ((slotSet & (1u << k)) && ammo->slotSupport[k] >= 0) mask |= 1u << ammo->slotSupport[k];
        return mask;
    };
    // The slots j special ammo come from, as sets with their chances.
    auto slotSets = [&](int j) {
        std::map<unsigned, double> out;
        if (inOrder) {
            const int width = std::min(j, slots);
            for (int start = 0; start < slots; ++start) {
                unsigned set = 0;
                for (int w = 0; w < width; ++w) set |= 1u << ((start + w) % slots);
                out[set] += 1.0 / slots;
            }
            return out;
        }
        for (unsigned set = 1; set < (1u << slots); ++set) {
            double p = 0.0;   // exactly these slots (inclusion-exclusion)
            for (unsigned sub = set;; sub = (sub - 1) & set) {
                const int size = std::popcount(sub), missing = std::popcount(set) - size;
                p += (missing % 2 ? -1.0 : 1.0) * std::pow(static_cast<double>(size) / slots, j);
                if (sub == 0) break;
            }
            if (p > 1e-12) out[set] += p;
        }
        return out;
    };
    // Landslide: its passes count 1 special ammo; j of them scale it to (1 + L j) / (1 + L).
    double landslide = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "Damage" && m.type == ModType::Additional && m.per && m.per->var == "special ammo consumed")
            landslide += m.value / 100.0;
    auto landslideFactor = [&](int j) { return (1.0 + landslide * j) / (1.0 + landslide); };

    SkillDpsResult normal = r;
    if (chance > 0.0) {
        std::vector<MixPart> parts{{1.0 - chance, 1.0, &r}};
        for (int k = 0; k < slots; ++k) parts.push_back({chance / slots, 1.0, &carried[supportMask(1u << k)]});
        normal = mixResults(parts);
    }
    const double uses = usesOf(normal);
    if (uses <= 0.0) return r;
    const double reloadFrames = std::ceil(stepTime * constants::kFramesPerSecond - 1e-9);
    double share = 1.0;
    std::string magazine;
    if (db.flag("AutoReload", ctx) && constants::kFramesPerSecond / uses >= reloadFrames) {
        magazine = std::format("Magazine: {:.3f} uses a second, {:.1f} frames apart, cover the {:.3f} s reload ({:g} frames): "
                               "it reloads between shots and never runs dry", uses, constants::kFramesPerSecond / uses, stepTime, reloadFrames);
    } else {
        share = capacity / (capacity + uses * reload);
        magazine = std::format("Magazine: {:g} ammo emptied at {:.3f} uses a second, then reloaded in {:.3f} s{} "
                               "(Reload Speed +{:.1f}%): firing {:.1f}% of the time",
                               capacity, uses, reload, quantity > 0.0 ? std::format(" ({:g} a step of {:.3f} s)", quantity, stepTime) : "",
                               reloadSpeed, share * 100.0);
    }
    scaleDps(normal, share);
    SkillDpsResult out = normal;
    // Magic Shot.
    double gainChance = 0.0, duration = 0.0, interval = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "MagicShotChance" && db.applies(m, ctx) && m.group.find('|') != std::string::npos) {
            gainChance = std::max(gainChance, db.effectiveValue(m, ctx) / 100.0);
            duration = std::stod(m.group.substr(0, m.group.find('|')));
            interval = std::stod(m.group.substr(m.group.find('|') + 1));
        }
    if (chance > 0.0 && gainChance > 0.0 && duration > 0.0) {
        const int perShot = db.flag("MagicShotWholeMagazine", ctx) ? std::max(1, static_cast<int>(std::lround(capacity))) : 3;
        std::vector<MixPart> parts;
        for (int j = 0; j <= perShot; ++j) {
            const double pj = std::exp(std::lgamma(perShot + 1.0) - std::lgamma(j + 1.0) - std::lgamma(perShot - j + 1.0)) *
                              std::pow(chance, j) * std::pow(1.0 - chance, perShot - j);
            if (pj < 1e-12) continue;
            if (j == 0) {
                parts.push_back({pj, 1.0, &r});
                continue;
            }
            for (const auto& [set, ps] : slotSets(j)) parts.push_back({pj * ps, landslideFactor(j), &carried[supportMask(set)]});
        }
        const SkillDpsResult magic = mixResults(parts);
        const double baseDuration = duration *
                                    (1.0 + db.sum(ModType::Increased, {"SkillEffectDuration", "MagicShotDuration"}, ctx) / 100.0) *
                                    db.more({"SkillEffectDuration", "MagicShotDuration"}, ctx);
        const double extension = db.sum(ModType::Base, {"MagicShotExtension"}, ctx);
        const double specialsInside = usesOf(magic) * perShot * chance;   // a second, while it is up
        const double specialsOutside = usesOf(normal) * chance;
        double uptime = 0.0, lasts = 0.0;
        if (extension * specialsInside >= 1.0) {
            uptime = 1.0;
        } else {
            lasts = baseDuration / (1.0 - extension * specialsInside);
            const double wait = specialsOutside > 0.0 ? 1.0 / (gainChance * specialsOutside) : 0.0;
            uptime = specialsOutside > 0.0 ? std::min(1.0, lasts / (std::max(lasts, interval) + wait)) : 0.0;
        }
        out = mixResults({{1.0 - uptime, 1.0, &normal}, {uptime, 1.0, &magic}});
        out.breakdown.add("Speed", std::format("Magic Shot: {} ammo a shot, reloading instantly; lasts {}, up {:.1f}% of the time "
                                               "({:.0f}% chance on special ammo, {:g} s interval)",
                                               perShot, uptime >= 1.0 && lasts == 0.0 ? std::string("for ever (Never Stopping)") : std::format("{:.2f} s", lasts),
                                               uptime * 100.0, gainChance * 100.0, interval));
    }
    out.breakdown.add("Speed", magazine);
    if (chance > 0.0)
        out.breakdown.add("Speed", std::format("Special Ammo: {:.1f}% of ammo, from {} slot(s){}", chance * 100.0, slots,
                                               inOrder ? ", in order" : ", at equal chance"));
    return out;
}

} // namespace tob::calc
