// The player's buffs and stacks: Warcry, Fervor, Blur, Aggression, Hasten, Ferocity, Mystic Spread, skill
// buffs.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <map>

namespace tob::calc {

// Enemies a Warcry affects: the enemy count plus "+N to the minimum number of enemies affected by Warcry" (owner,
// 2026-10-30); each line's own stack cap still applies. Config var "enemies affected by warcry" overrides it.
void CalcContext::warcry() {
    if (!cfg.var("enemies affected by warcry")) cfg.vars["enemies affected by warcry"] = *cfg.var("enemy count") + base("WarcryMinEnemies");
    // "Doubles Max Warcry Skill Effects" (The Brave: Formless): each per-enemy Warcry line's stack cap doubles (owner,
    // 2026-11-01: 8 -> 16, reached on the dummy through the minimum number of enemies affected).
    if (flagSet("DoubleMaxWarcryStacks"))
        for (Mod& m : db.mutableMods()) {
            if (!m.per || m.per->var != "enemies affected by warcry") continue;
            if (m.per->maxStacks) *m.per->maxStacks *= 2.0;
            if (m.per->maxSteps) *m.per->maxSteps *= 2.0;
            if (m.per->limit) *m.per->limit *= 2.0;
        }
}

// Fervor (owner, confirmed): +2% Critical Strike Rating per point of Fervor Rating, max 100 and no decay
// by default, so a dummy sits at max. Fervor Effect scales this and every "Fervor gains an additional
// base effect" line, but not lines that only count Fervor Rating.
// "Has 80 point(s) of fixed Fervor Rating": the rating stays at that value whatever the Config says, when the build
// has Fervor or a way to gain it; on its own it gives none (owner, 2026-10-30). ASSUMED: with two such lines the
// highest holds.
void CalcContext::fervor() {
    std::optional<double> fixedFervor;
    for (const Mod& m : db.mods())
        if (m.stat == "FixedFervorRating" && db.applies(m, ctx)) fixedFervor = std::max(fixedFervor.value_or(0.0), m.value);
    // "Loses Fervor at Low Life" (a corroded line, its condition read from the Config's Low Life). A fixed rating stays
    // (owner, 2026-11-02; Girth's Rosa seals 80% of Life, Low Life, and his dummy run matches with its 130 Fervor).
    if ((flagSet("FervorSource") || cfg.flag("fervor")) && (fixedFervor || !flagSet("LosesFervor"))) {
        // A fixed rating holds whatever the Config says, past the usual max of 100 (owner, 2026-10-31: Unmatched Valor's 130).
        const double rating = fixedFervor ? *fixedFervor : std::clamp(cfg.varOr("fervor rating", 100.0), 0.0, 100.0);
        cfg.vars["fervor rating"] = rating;
        cfg.flags["fervor"] = rating > 0;
        // Cold Start (owner, 2026-11-09): Fervor builds up from 0 in combat to the rating held, at "Gains N Fervor Rating
        // when ... hits" for each hit, unless a fixed rating holds it. ASSUMED: each source's hits are the main skill's
        // (the first pass's hits a second); a source with no number in it gives the rating at the first hit.
        if (!fixedFervor) {
            double perHit = 0.0;
            for (const Mod& m : db.mods())
                if (m.stat == "FervorSource" && !m.group.empty() && db.applies(m, ctx)) perHit += std::stod(m.group);
            const double hits = cfg.varOr("hits per second", 0.0);
            r.coldRamps.push_back({"fervor rating", "Fervor Rating", rating, 100.0, perHit * hits, 10.0});
        }
        Mod m = builtin("CritRating", ModType::Increased, 2.0, "Fervor");
        m.per = perVar("fervor rating");
        m.effectStat = "FervorBaseEffect";
        db.add(m);
    } else {
        cfg.vars["fervor rating"] = 0.0;
    }

    // "For every N m moved recently" lines (owner): with Config "moved recently" they are fully on, at their stack cap,
    // whatever the distance (a Mobility Skill covers it in a moment). Config var "metres moved recently" sets a distance.
    if (!cfg.var("metres moved recently"))
        cfg.vars["metres moved recently"] = cfg.flag("moved recently") ? std::numeric_limits<double>::max() / 4.0 : 0.0;
    // Beams (owner, 2026-11-03): one beam hits the dummy; "+N Beams" counts only for lines that read it.
    if (!cfg.var("additional beams")) cfg.vars["additional beams"] = std::max(0.0, base("Beams"));
}

// Blur (tlidb manual): gaining it gives 100 Blur Rating, which drops 10 a second, and Blur ends at 0. Gaining Blur
// again while it is active does nothing; only Valerie's Night Stroll's "Refreshes Blur upon gaining Blur" sets it
// back to 100 (owner). The rating counts at its time average:
// - a source that keeps firing (Damage Over Time, Shadow hits, "Has Blur"): Blur runs 100 -> 0 over 10 s and is
//   gained again at once, 50 on average, ending every 10 s;
// - with Valerie's refresh as well: back to 100 every refresh interval, so 100 - 10 x interval / 2. A refresh counts
//   as losing and gaining Blur (owner), so "after Blur ends" lines trigger on every refresh;
// - "Gains Blur for N s after losing Blur" alone: a 10 + N s cycle, 500 / (10 + N) on average.
// ASSUMED: those sources fire at least once per refresh interval on the dummy, and lines "while Blur is active"
// count fully even with a gap of N s per cycle. Config var "blur rating" overrides the average. Blur's own effect
// is defensive; Blur Effect scales "Blur gains an additional effect" lines only (confirmed).
void CalcContext::blur() {
    // "+50% chance to gain Blur when Reaping" is a source while the build reaps (owner, 2026-11-03).
    const bool source = flagSet("BlurSource") || (flagSet("BlurSourceReaping") && hasReaping);
    double regainAfter = std::numeric_limits<double>::infinity();
    for (const Mod& m : db.mods())
        if (m.stat == "BlurRegainAfterLoss" && db.applies(m, ctx)) regainAfter = std::min(regainAfter, m.value);
    double refresh = std::numeric_limits<double>::infinity();
    for (const Mod& m : db.mods())
        if (m.stat == "BlurRefreshInterval" && db.applies(m, ctx)) refresh = std::min(refresh, m.value);
    // Rating gained every second offsets the decay; at the decay rate or more Blur never ends (owner, 2026-11-01).
    const double decay = std::max(0.0, kBlurDecayPerSecond - base("BlurRatingPerSecond"));
    const double lasts = decay > 0.0 ? kMaxBlurRating / decay : std::numeric_limits<double>::infinity();
    double average = 0.0, cycle = 0.0;   // cycle: seconds between Blur ending (or being refreshed)
    bool refreshed = false;
    if (source && !std::isfinite(lasts)) {
        average = kMaxBlurRating;   // never ends
    } else if (source && std::isfinite(refresh)) {
        refreshed = true;
        cycle = std::min(refresh, lasts);
        average = kMaxBlurRating - decay * cycle / 2.0;
    } else if (!std::isfinite(lasts)) {
        average = 0.0;   // nothing gives Blur
    } else if (source || std::isfinite(regainAfter)) {
        cycle = lasts + (source ? 0.0 : regainAfter);
        average = kMaxBlurRating / 2.0 * lasts / cycle;
    }
    const bool configured = cfg.var("blur rating").has_value();
    double rating = std::clamp(cfg.varOr("blur rating", average), 0.0, kMaxBlurRating);
    // "Has 100 point(s) of fixed Blur Rating": that rating whatever the Config says, past the max, with a Blur source.
    double fixedBlur = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "FixedBlurRating" && db.applies(m, ctx)) fixedBlur = std::max(fixedBlur, m.value);
    if (source && fixedBlur > 0.0) {
        rating = fixedBlur;
        cycle = 0.0;
    }
    cfg.vars["blur rating"] = rating;
    cfg.flags["blur"] = rating > 0;
    r.blurRating = rating;
    r.blurCycle = rating > 0 ? cycle : 0.0;
    r.blurRefreshed = rating > 0 && refreshed;
    // The Dummy steps the rating along its cycle (Config "blur rating" at each moment) unless the Config sets it.
    r.blurDecay = !configured && rating > 0 && cycle > 0.0 ? decay : 0.0;
    // Lich's Stab In The Back (owner, 2026-11-03: it depends on how Blur comes back): a Main Skill cast while Blur is
    // active spends it for +30% additional damage. A source on hit, on damage over time or always ("Has Blur") gives
    // it back at once, so every cast has it. ASSUMED: so do the other sources (a Terra cast, Reaping, moving, a fixed
    // rating). With only "Gains Blur for N s after losing Blur", it is back N s after a cast and the next cast takes
    // it: one cast in ceil(N x casts a second). Blur's average rating is left as worked out above.
    if (const double stab = base("StabInTheBack"); stab > 0.0) {
        const double casts = cfg.varOr("casts per second", 0.0);   // from the first pass
        double share = 0.0;
        if (source || fixedBlur > 0.0) share = 1.0;
        else if (std::isfinite(regainAfter) && casts > 0.0) share = 1.0 / std::max(1.0, std::ceil(regainAfter * casts - 1e-9));
        if (share > 0.0) db.add(builtin("Damage", ModType::Additional, stab * share, "Stab In The Back"));
        r.breakdown.add("Buffs", std::format("Stab In The Back: +{:g}% additional damage on {:.0f}% of casts (Blur spent "
                                             "and regained)", stab, share * 100.0));
    }
    // "+25% additional damage for 3 s after Blur ends": up its duration out of every cycle.
    for (const Mod& m : db.mods()) {
        if (m.stat != "BlurEndDamage" || !db.applies(m, ctx)) continue;
        const double uptime = cycle > 0.0 ? std::min(1.0, std::stod(m.group) / cycle) : 0.0;
        db.add(builtin("Damage", ModType::Additional, m.value * uptime, m.source));
    }
    if (rating > 0)
        r.breakdown.add("Buffs", std::format("Blur: {:.0f} Rating on average, {} every {:g} s", rating,
                                             refreshed ? "refreshed (lost and gained)" : "ends", cycle));
}

// Night Feather Entanglement (Witch of the Night): one stack per active Tangle, max 2.
void CalcContext::playerBuffs() {
    if (flagSet("NightFeatherSource")) {
        const double stacks = std::min(2.0, r.tangles);
        cfg.vars["night feather"] = stacks;
        cfg.flags["night feather"] = stacks > 0;
        Mod dmg = builtin("Damage", ModType::Additional, 7.0, "Night Feather Entanglement");
        dmg.requiredTags = bit(SkillTag::Tangle);
        dmg.per = perVar("night feather");
        dmg.effectStat = "NightFeatherEffect";
        db.add(dmg);
        Mod cdr = builtin("CooldownRecoverySpeed", ModType::Increased, 3.0, "Night Feather Entanglement");
        cdr.per = perVar("night feather");
        cdr.effectStat = "NightFeatherEffect";
        db.add(cdr);
    }

    // Spell Aggression: additionally +7% cast speed and spell damage, scaled by its effect.
    if (flagSet("GainSpellAggression") || cfg.flag("spell aggression")) {
        cfg.flags["spell aggression"] = true;
        Mod speed = builtin("CastSpeed", ModType::Additional, 7.0, "Spell Aggression");
        speed.effectStat = "SpellAggressionEffect";
        db.add(speed);
        Mod dmg = builtin("Damage", ModType::Additional, 7.0, "Spell Aggression");
        dmg.requiredTags = bit(SkillTag::Spell);
        dmg.effectStat = "SpellAggressionEffect";
        db.add(dmg);
    }
    // Attack Aggression (tlidb hover): additionally +5% Attack Speed and Attack Damage, scaled by its effect.
    if (flagSet("GainAttackAggression") || cfg.flag("attack aggression")) {
        cfg.flags["attack aggression"] = true;
        Mod speed = builtin("AttackSpeed", ModType::Additional, 5.0, "Attack Aggression");
        speed.effectStat = "AttackAggressionEffect";
        db.add(speed);
        Mod dmg = builtin("Damage", ModType::Additional, 5.0, "Attack Aggression");
        dmg.requiredTags = bit(SkillTag::Attack);
        dmg.effectStat = "AttackAggressionEffect";
        db.add(dmg);
    }
    if (stalker)
        db.add(builtin("MultistrikeExtraDamage", ModType::Additional, kStalkerDamagePerStack * stalkerStacks, "Stalker"));
    // Torment (Spacetime Cutting, owner 2026-10-30): a stack each time Damage Over Time is dealt, so at max.
    // Also gained when Reaping, while the build reaps; Torment Effect scales it and its "gains an additional effect"
    // lines (tlidb, owner 2026-11-01).
    if (flagSet("TormentSource") || (flagSet("TormentOnReap") && base("ReapSource") > 0.0)) {
        cfg.flags["torment"] = true;
        Mod torment = builtin("DotDamage", ModType::Additional, kTormentPerStack * kTormentMaxStacks, "Torment");
        torment.effectStat = "TormentEffect";
        db.add(torment);
    }
}

// Hasten (tlidb "Quickness"): additionally +8% attack and cast speed.
void CalcContext::hasten() {
    if (flagSet("Hasten") || cfg.flag("hasten")) {   // scaled by "+X% Hasten Effect"
        cfg.flags.try_emplace("hasten", true);         // "... when having Hasten"
        for (const char* stat : {"CastSpeed", "AttackSpeed"}) {
            Mod m = builtin(stat, ModType::Additional, 8.0, "Hasten");
            m.effectStat = "HastenEffect";
            db.add(m);
        }
    }
}

// Ferocity (tlidb): +10% additional Physical Damage.
void CalcContext::ferocity() {
    if (flagSet("Ferocity")) {
        Mod m = builtin("Damage", ModType::Additional, kFerocityPhysical, "Ferocity");
        m.damageTypes = bit(DamageType::Physical);
        db.add(m);
    }
    // Projectile Amplification (follower): +1.4% additional projectile damage per stack (multiplies).
    if (cfg.varOr("projectile amplification", 0.0) > 0) {
        Mod m = builtin("Damage", ModType::Additional, 1.4, "Projectile Amplification");
        m.requiredTags = bit(SkillTag::Projectile);
        m.per = perVar("projectile amplification", /*multiplies=*/true);
        db.add(m);
    }
}

// Feline Stimulant (Kitty Express) and Pure Heart (Azure Gunslinger), tlidb: "+5% additional Attack Damage for each
// stack (multiplies)", Feline up to 3 stacks and Pure Heart up to 5, plus "+N Max ... stacks". At max on the dummy
// (owner, 2026-10-31: the player keeps everything up). "when having Feline Stimulant" lines hold with it.
// Config "pure heart stacks" sets Pure Heart's stacks, max by default (owner, 2026-12-04); "feline stimulant stacks" sets
// Feline Stimulant's (owner, 2026-12-05: 0 for a build with no way to trigger its main skill, as GRosa2_Mana).
void CalcContext::stackBuffs() {
    struct StackBuff {
        const char* source;
        const char* maxStat;
        double baseMax;
        const char* name;
        const char* configVar;   // the Config value that sets the stacks, or empty
    };
    for (const StackBuff& buff : {StackBuff{"FelineStimulantSource", "MaxFelineStimulant", 3.0, "Feline Stimulant", "feline stimulant stacks"},
                                  StackBuff{"PureHeartSource", "MaxPureHeart", 5.0, "Pure Heart", "pure heart stacks"}}) {
        if (!flagSet(buff.source)) continue;
        const double max = buff.baseMax + base(buff.maxStat);
        const double stacks = *buff.configVar ? std::clamp(cfg.varOr(buff.configVar, max), 0.0, max) : max;
        if (stacks <= 0.0) continue;
        const std::string name = buff.name;
        if (name == "Feline Stimulant") cfg.flags["feline stimulant"] = true;
        Mod m = builtin("Damage", ModType::Additional, (std::pow(1.05, stacks) - 1.0) * 100.0,
                        std::format("{} ({:g} stacks, multiplying)", name, stacks));
        m.requiredTags = bit(SkillTag::Attack);
        db.add(m);
    }
}

// Cruelty's buff (and Precise: Cruelty's): "+40% chance to gain 5 stack(s) of buffs when hitting an Elite", "2.5% additional
// Aura Effect per stack of the buff for 4 s. Stacks up to 40 time(s)". The game shows no count; the stacks held come from
// the chance to gain them and the attack rate (owner, 2026-11-09): stacks gained a use x uses a second x each stack's
// duration, up to the max. The dummy counts as an Elite. ASSUMED: one roll for each use of the skill (not each hit or
// Shadow), each stack timed on its own. The uses a second come from the first pass; in the first pass the stacks are at
// max. Config "<aura> stacks" ("cruelty stacks") sets them.
void CalcContext::auraBuffStacks() {
    struct Stacks {
        double perStack = 0.0, max = 0.0, duration = 0.0, gain = 0.0, perProc = 0.0;
    };
    std::map<std::string, Stacks> auras;
    for (const Mod& m : db.mods()) {
        if (!m.stat.starts_with("AuraBuff")) continue;
        Stacks& a = auras[m.skillScope];
        if (m.stat == "AuraBuffPerStack") a.perStack += m.value;
        else if (m.stat == "AuraBuffMaxStacks") a.max = std::max(a.max, m.value);
        else if (m.stat == "AuraBuffDuration") a.duration = std::max(a.duration, m.value);
        else if (m.stat == "AuraBuffGain" && m.value > a.gain) {
            a.gain = m.value;
            a.perProc = m.group.empty() ? 0.0 : std::stod(m.group);
        }
    }
    // Seething Silhouette's Berserk: your uses and the Spirit's casts together (SkillDps.cpp, "aura stack uses").
    const std::optional<double> uses = cfg.var("aura stack uses") ? cfg.var("aura stack uses") : cfg.var("casts per second");
    for (const auto& [aura, a] : auras) {
        if (a.perStack <= 0.0 || a.max <= 0.0) continue;
        std::string key = aura;
        std::ranges::transform(key, key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        double stacks = a.max;
        const auto set = cfg.var(key + " stacks");
        if (set) stacks = std::clamp(*set, 0.0, a.max);
        else if (uses) stacks = std::min(a.max, a.gain * *uses * a.duration);
        Mod m = builtin("AuraEffect", ModType::Additional, a.perStack * stacks,
                        std::format("{} ({:.1f} of {:g} stacks: {:g} gained a use, {:.2f} uses a second, {:g} s each)", aura,
                                    stacks, a.max, a.gain, uses.value_or(0.0), a.duration));
        m.skillScope = aura;
        db.add(m);
        // Cold Start (owner, 2026-11-09, ruling 2): from 0, at the stacks gained a second, to the stacks held.
        r.coldRamps.push_back({key + " stacks", aura + " stacks", stacks, a.max, uses ? a.gain * *uses : 0.0, 1.0});
        // The Dummy rolls them (owner, 2026-11-10): each use rolls the chance for perProc stacks of `duration` s each.
        // ASSUMED: at the max, a success adds none (the count is capped, each stack keeping its own time).
        if (!set && uses && *uses > 0.0 && a.perProc > 0.0 && a.duration > 0.0)
            addChanceState({key + " stacks", aura + " stacks", "Buffs", "", stacks, a.max, *uses,
                            std::clamp(a.gain / a.perProc, 0.0, 1.0), a.perProc, a.duration, 0.0, false, "use"});
    }
}

// Mystic Spread (tlidb): "+14% additional Spell Damage for 8s, stacks up to 4 time(s)", each stack timed on its own;
// the stacks multiply (owner, 2026-10-31: the buff's tooltip says "(multiplies)"): 1.14^stacks. Ishtar's Arcane Circle (Origin Tartarus) grants 1 per cast, plus a 50% chance
// of 1 more per Spell Burst stack the follower consumes: the follower's Max Spell Burst decides the stacks held
// (owner, 2026-10-28: +3 keeps the 4-stack max). ASSUMED: 1 + the follower's Max Spell Burst, since its 6 s
// cooldown is shorter than the 8 s stacks and the 50% chances top them up. Config "mystic spread stacks" sets it.
void CalcContext::mysticSpread() {
    if (flagSet("MysticSpread")) {
        const double stacks = std::clamp(
            cfg.varOr("mystic spread stacks", 1.0 + cfg.var("follower max spell burst").value_or(0.0)), 0.0, 4.0);
        Mod m = builtin("Damage", ModType::Additional, (std::pow(1.14, stacks) - 1.0) * 100.0,
                        std::format("Mystic Spread ({:.2f} stacks, multiplying)", stacks));
        m.requiredTags = bit(SkillTag::Spell);
        db.add(m);
    }
}

// Terra (tlidb manual, owner 2026-10-28). One Terra at a time; a recast replaces it, so the player recasts as each
// Terra ends and it is always up. A cast consumes all Terra Charge stacks; each adds the card's bonus ("+26% additional
// damage for every Terra Charge consumed", the bonuses adding up) for that Terra's whole duration. Stacks restored
// during one Terra: a restore takes base / (1 + Terra Charge Recovery Speed bonuses) (Kingly Armor sets the speed
// instead). ASSUMED: the player recasts when the Terra ends, not when charges are full; skills with no stated
// duration (eruption skills) are recast at full charges. Config "terra charges consumed" sets the count.
//
// Selena (owner, 2026-10-28): Activation Medium: Terra recasts the Terra as soon as the charges are full, and builds
// with The Cycle I Resist cast that way too; a recast before the Terra ends reaps part of its remaining duration.
// Config "terra recast interval" sets the seconds between casts. Layered Hem adds Max Spell Burst to the max charges
// (up to its cap); The Cycle I Resist adds a share of Crit Rating bonuses to Terra Skill Duration; Artificial Moon
// makes each consumed charge worth its value instead of the card's. ASSUMED: a recast is never sooner than the
// card's Cooldown. Lonely Ensemble's Crimson Shades: one per N Max Spell Burst, up to the cap, each a copy of the
// Terra with the charge bonus and less damage (owner); ASSUMED all are up and on the dummy (needs a dummy test).
void CalcContext::skillBuffStacks() {
    // A skill's own buff stacks (Wilt Spike) sit at max while it keeps hitting (owner).
    // Arrow Einherjar's Advancement raises its Sentries' limit ("+5 buff stack upper limit").
    const Mod* most = db.findOverride("SkillBuffMaxStacks", ctx);
    if (most && !cfg.var("skill buff stacks")) cfg.vars["skill buff stacks"] = most->value + base("SkillBuffMaxStacksBonus");
    // Cold Start (owner, 2026-11-09, ruling 2): from 0 at the card's gain (a stack a hit, a use, or every N s) to the
    // stacks held. With no gain on the card, at the first hit, as Pre-buffed.
    if (most && !most->group.empty()) {
        const double held = cfg.varOr("skill buff stacks", 0.0);
        double gain = 0.0;
        if (most->group == "hit") gain = cfg.varOr("hits per second", 0.0);
        else if (most->group == "use") gain = cfg.varOr("casts per second", 0.0);
        else if (const double every = std::stod(most->group); every > 0.0) gain = 1.0 / every;
        r.coldRamps.push_back({"skill buff stacks", s.name + " buff stacks", held, std::max(held, most->value), gain, 1.0});
    }
    // Languish changes the buff's effect: the card's per-stack damage bonus no longer applies (owner).
    if (flagSet("SkillBuffReplaced"))
        std::erase_if(db.mutableMods(), [](const Mod& m) {
            return m.stat == "Damage" && m.per && m.per->var == "skill buff stacks";
        });
}

// Buffs gained on Critical Strike for N s (Mod::critBuffSeconds, ModDB::effectiveValue): the calculation holds each at
// its chance of a crit within its duration, or (with an interval) at its mean stack count. The Dummy rolls them on the
// crits (owner, 2026-11-10): one state per duration (and interval), all on the same crits. Config "crit buff up <s>" /
// "crit buff stacks <s>|<interval>" set them. ASSUMED: these crits are rolled apart from the hits' own crit damage.
void CalcContext::critBuffStates() {
    const auto chance = cfg.var("crit chance"), hits = critRolls(cfg);   // one crit roll a use and source
    const bool rates = chance && hits && *hits > 0.0;   // not in the first pass: the buffs are up there
    const double p = rates ? std::clamp(*chance, 0.0, 1.0) : 0.0;
    std::map<std::string, ChanceState> states;
    for (const Mod& m : db.mods()) {
        if (!rates || m.critBuffSeconds <= 0.0 || !db.applies(m, ctx)) continue;
        const bool stacking = m.critBuffInterval > 0.0;
        const std::string var = stacking ? std::format("crit buff stacks {:g}|{:g}", m.critBuffSeconds, m.critBuffInterval)
                                         : std::format("crit buff up {:g}", m.critBuffSeconds);
        if (states.contains(var) || cfg.var(var)) continue;
        ChanceState c{var, "", "Buffs", "crit"};
        c.event = "crit";
        c.eventsPerSecond = *hits;
        c.chance = p;
        c.seconds = m.critBuffSeconds;
        if (stacking) {
            const double h = 1.0 / *hits, k = std::max(1.0, std::ceil(m.critBuffInterval / h - 1e-9));
            c.label = std::format("On crit stacks ({:g} s, every {:g} s)", m.critBuffSeconds, m.critBuffInterval);
            c.held = p > 0.0 ? m.critBuffSeconds / (h * (k - 1.0 + 1.0 / p)) : 0.0;
            c.max = std::ceil(m.critBuffSeconds / m.critBuffInterval - 1e-9);
            c.interval = m.critBuffInterval;
        } else {
            c.label = std::format("On crit ({:g} s)", m.critBuffSeconds);
            c.held = 1.0 - std::pow(1.0 - p, *hits * m.critBuffSeconds);
            c.onOff = true;
        }
        states.emplace(var, std::move(c));
    }
    // A buff gained when casting for N s (Mod::castBuffSeconds): up from each use for N s (ruling 3), on the run's uses.
    // A Pactspirit effect up for N s out of a fixed cooldown (Mod::timedCooldown): from the first hit, on its cooldown.
    const double casts = cfg.varOr("casts per second", 0.0);
    const double scale = cfg.varOr("skill effect duration scale", 1.0);
    for (const Mod& m : db.mods()) {
        if (!db.applies(m, ctx)) continue;
        if (m.castBuffSeconds > 0.0 && casts > 0.0 && casts * m.castBuffSeconds < 1.0) {
            const std::string var = std::format("cast buff up {:g}", m.castBuffSeconds);
            if (states.contains(var) || cfg.var(var)) continue;
            ChanceState c{var, std::format("Buff on cast ({:g} s)", m.castBuffSeconds), "Buffs", ""};
            c.held = casts * m.castBuffSeconds;
            c.eventsPerSecond = casts;
            c.chance = 1.0;
            c.seconds = m.castBuffSeconds;
            c.onOff = true;
            c.event = "use";
            states.emplace(var, std::move(c));
        } else if (m.timedCooldown > 0.0 && m.source.starts_with("Miraculous Gain: ")) {
            // A Miraculous Gain pick (Blessings.cpp miraculousStates): one of the Gains' picks, rolled per Gain.
            const std::string var = m.source + " up";
            const double gains = miraculousGains();
            if (gains <= 0.0 || states.contains(var) || cfg.var(var)) continue;
            ChanceState c{var, m.source, "Buffs", "miraculous gain"};
            c.chance = std::min(1.0, 1.0 / (m.timedCooldown * gains));
            c.held = 1.0 - std::pow(1.0 - c.chance, gains * m.timedSeconds * scale);
            c.eventsPerSecond = gains;
            c.seconds = m.timedSeconds * scale;
            c.onOff = true;
            c.event = "pick";
            states.emplace(var, std::move(c));
        } else if (m.timedCooldown > 0.0 && m.timedSeconds * scale < m.timedCooldown) {
            const std::string var = std::format("timed effect up {:g}|{:g}", m.timedSeconds, m.timedCooldown);
            if (states.contains(var) || cfg.var(var)) continue;
            ChanceState c{var, m.source.empty() ? std::format("Timed effect ({:g} s)", m.timedSeconds) : m.source, "Buffs", ""};
            c.held = m.timedSeconds * scale / m.timedCooldown;
            c.eventsPerSecond = 1.0 / m.timedCooldown;
            c.chance = 1.0;
            c.seconds = m.timedSeconds * scale;
            c.onOff = true;
            states.emplace(var, std::move(c));
        }
    }
    for (auto& [var, c] : states) addChanceState(std::move(c));
}

} // namespace tob::calc
