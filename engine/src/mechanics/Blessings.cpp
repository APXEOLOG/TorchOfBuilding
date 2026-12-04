// Blessings: max stacks, sources, generation and consumption, their effects; Immolating World's trigger.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// Blessings (tlidb manual): base max 4 stacks, 10 s, every stack refreshed on gaining one. With a source the dummy
// triggers, the regular stacks sit at max (owner); the Config ("<type> blessing") sets fewer. "Additional" stacks
// (Arminius Guillotine) are owned on top: they never count towards the max and are never consumed.
// Owner (confirmed): "Own 1 additional stack" is a permanent stack, owned with no source, and raises the max by 1:
// with a source 4 + 1, of which only the 4 regular ones can be consumed. So the total counts per stack and for
// "at least N" conditions, and "at max" means the regular stacks are full.
// Per stack: Focus +5% additional damage; Agility +4% Attack and Cast Speed and +2% additional damage; Tenacity
// 4% less damage taken (defensive; Sacrifice changes it to additional damage per stack).
void CalcContext::blessingSources() {
    hasReaping = std::ranges::any_of(db.mods(), [&](const Mod& m) {
        return (m.stat == "ReapSource" || m.stat == "TerraRecastReap") && db.applies(m, ctx);
    });
    // A Non-Critical Strike source works unless every hit crits (owner); crit chance comes from the first pass.
    nonCrits = cfg.varOr("crit chance", 0.0) < 1.0;
    // Stacks gained per second: each source's chance per trigger x triggers per second (hits, crits, non-crits, casts
    // or a fixed period), one gain per interval at most, x stacks per gain. The rates come from the first pass; in the
    // first pass, and for a source whose rate is unknown (empty group), it is unbounded.
    hitsPerSecond = cfg.var("hits per second"); castsPerSecond = cfg.var("casts per second");
    critChance = cfg.varOr("crit chance", 0.0);
    // "Each time they were hit by the supported skill recently" (owner, 2026-11-01): the hits of the last 4 s, from the
    // first pass; until then full stacks.
    if (hitsPerSecond && !cfg.var("hits recently")) cfg.vars["hits recently"] = *hitsPerSecond * kRecentlySeconds;
    // Divine Realm (Thea): up on the dummy; the Config's "inside divine realm" says whether the player stands in it
    // (owner: builds do either). Outside, Tenacity Blessing turns into Agility (and Tenacity's max stack bonuses also
    // raise Agility's); inside the other way round.
    const bool realm = flagSet("DivineRealm");
    const bool inside = realm && cfg.flag("inside divine realm");
    if (realm) cfg.flags["divine realm active"] = true;
    if (inside) cfg.flags["inside divine realm"] = true;
    else cfg.flags["outside divine realm"] = true;
    tenacityToAgility = !inside && flagSet("DivineRealmConvertOutside");
    agilityToTenacity = inside && flagSet("DivineRealmConvertInside");
    agilityBonus = base("MaxAgilityBlessing"); tenacityBonus = base("MaxTenacityBlessing");
    focusBonus = base("MaxFocusBlessing");
    if (!inside && flagSet("DivineRealmMaxShareOutside")) agilityBonus += tenacityBonus;
    else if (inside && flagSet("DivineRealmMaxShareInside")) tenacityBonus += agilityBonus;
    if (flagSet("TenacityMaxBonusToFocus")) focusBonus += tenacityBonus;
    if (flagSet("BiggestMaxBonusToFocus")) focusBonus += std::max(agilityBonus, tenacityBonus);
    // Blasphemer (owner): each type's max stack bonuses lower its max instead, and up to 4 of them per type raise
    // Desecration's max (base 3). Extreme Desecration: once every type is at 0, further bonuses convert too, up to its cap.
    const double toDesecration = base("BlessingToDesecration");
    if (toDesecration > 0.0) {
        const double cap = base("ExtremeDesecration");
        const bool allZero = std::min({focusBonus, agilityBonus, tenacityBonus}) >= kBaseMaxBlessings;
        for (double* bonus : {&focusBonus, &agilityBonus, &tenacityBonus}) {
            desecrationMax += cap > 0.0 && allZero ? std::max(0.0, *bonus) : std::clamp(*bonus, 0.0, toDesecration);
            *bonus = -std::max(0.0, *bonus);
        }
        if (cap > 0.0) desecrationMax = std::min(desecrationMax, cap);
    }
    // Divine Grace: "Max stacks of each Blessing: 4" caps every Blessing at 4 (owner, 2026-10-28): lines raising a
    // Blessing's max do nothing, and permanent "additional" stacks count within the cap.
    fixedMax = db.findOverride("BlessingMaxFixed", ctx);
    maxFocus = fixedMax ? fixedMax->value : std::max(0.0, kBaseMaxBlessings + focusBonus);
    maxAgility = fixedMax ? fixedMax->value : std::max(0.0, kBaseMaxBlessings + agilityBonus);
    maxTenacity = fixedMax ? fixedMax->value : std::max(0.0, kBaseMaxBlessings + tenacityBonus);
    // "for each stack of Max Focus Blessing" (owner, 2026-11-10): the max stacks, permanent ones counted.
    for (const auto& [t, max] : {std::pair{"Focus", maxFocus}, {"Agility", maxAgility}, {"Tenacity", maxTenacity}}) {
        std::string var = std::string("max ") + t + " blessing";
        var[4] = static_cast<char>(std::tolower(static_cast<unsigned char>(var[4])));
        double total = max + base(std::string("Additional") + t + "Blessing");
        if (fixedMax) total = std::min(total, fixedMax->value);
        cfg.vars.try_emplace(var, total);
    }
}

double CalcContext::blessingMax(const std::string& t) {
    return t == "Focus" ? maxFocus : t == "Agility" ? maxAgility : maxTenacity;
}

// The main skill's Multistrike chance as its chains have it (Attacks.cpp multistrike's rule: Attacks only, none for
// Mobility or Channeled skills or Sentries unless a line lets them, and none while moving).
double CalcContext::chainChance() {
    const TagMask none = bit(SkillTag::Mobility) | bit(SkillTag::Channeled) | (flagSet("SentryMultistrike") ? TagMask{0} : bit(SkillTag::Sentry));
    if (!(s.tags & bit(SkillTag::Attack)) || (s.tags & none) || (!sentry && !cfg.flag("standing still while attacking"))) return 0.0;
    return std::max(0.0, base("MultistrikeChance") / 100.0);
}

// What a source needs besides the dummy, by the suffix after "<Type>BlessingSource".
bool CalcContext::sourceWorks(std::string_view need) {
    if (need.empty()) return true;
    if (need == "SpellBurst") return base("MaxSpellBurst") > 0;
    // "upon inflicting damage to a Frostbitten enemy": whoever Frostbites it, the main skill, another skill (Girth's
    // Thunder Spike, 2026-11-01) or the Config.
    if (need == "Frostbite")
        return flagSet("InflictFrostbite") || cfg.flag("frostbitten") ||
               std::ranges::find(build.externalAilments, "Frostbite") != build.externalAilments.end();
    if (need == "Reaping") return hasReaping;
    if (need == "Curse") return cfg.flag("cursed");
    if (need == "NonCrit") return nonCrits;
    if (need == "Tangle") return tangled;   // "when Tangle casts a skill" needs Tangles
    // Prophecy of Revelation (owner, 2026-11-10): on an Ignited / Numbed enemy, or one with an Elemental Ailment. The
    // ailments are worked out after the Blessings, so the first pass's are read ("first pass ..."; in the first pass
    // the source counts); a Config switch says so too.
    if (need == "Ignited" || need == "Numbed" || need == "ElementalAilment") {
        if (!hitsPerSecond) return true;
        auto on = [&](const char* flag) { return cfg.flag(flag) || cfg.flag(std::string("first pass ") + flag); };
        if (need == "Ignited") return on("ignited");
        if (need == "Numbed") return on("numbed");
        return on("ignited") || on("numbed") || on("frostbitten");
    }
    if (need == "Warcry") return cfg.varOr("warcries cast recently", 0.0) > 0.0;
    if (need == "Multistrike") return chainChance() > 0.0;
    return false;                                    // OffDummy
}

TOB_NOINLINE double CalcContext::generation(const std::string& t) {
    double rate = 0.0;
    const std::string prefix = t + "BlessingSource";
    for (const Mod& m : db.mods()) {
        if (m.type != ModType::Flag || m.value == 0.0 || !m.stat.starts_with(prefix) || !db.applies(m, ctx)) continue;
        if (!sourceWorks(std::string_view(m.stat).substr(prefix.size()))) continue;
        const auto bar1 = m.group.find('|'), bar2 = m.group.rfind('|');
        if (m.group.empty() || bar1 == bar2 || !hitsPerSecond || !castsPerSecond) return kUnbounded;
        const std::string trigger = m.group.substr(0, bar1);
        const double interval = std::stod(m.group.substr(bar1 + 1, bar2 - bar1 - 1));
        double stacks = std::stod(m.group.substr(bar2 + 1));
        if (stacks <= 0.0) stacks = blessingMax(t);   // "Gains max stacks of ..."
        double triggers = 0.0;
        if (trigger == "hit") triggers = *hitsPerSecond;
        else if (trigger == "crit") triggers = critRolls(cfg).value_or(*hitsPerSecond) * critChance;
        else if (trigger == "noncrit") triggers = critRolls(cfg).value_or(*hitsPerSecond) * (1.0 - critChance);
        else if (trigger == "cast") triggers = *castsPerSecond;
        // Elixir Skill casts (Elixirs.cpp: the last 4 s's).
        else if (trigger == "elixir") triggers = cfg.varOr("elixir skills cast recently", 0.0) / kRecentlySeconds;
        else if (trigger.starts_with("every ")) triggers = 1.0 / std::stod(trigger.substr(6));
        // Regain (owner, 2026-11-10): on a hit, at most once a Life Regain Interval.
        else if (trigger == "regain") triggers = std::min(*hitsPerSecond, 1.0 / std::max(0.01, r.defences.lifeRegainInterval));
        // "for every 10% Mana consumed": the Mana spent a second (the first pass's costs) over that share of Max Mana.
        else if (trigger.starts_with("mana ")) {
            const double chunk = std::stod(trigger.substr(5)) / 100.0 * cfg.varOr("max mana", 0.0);
            triggers = chunk > 0.0 ? cfg.varOr("mana consumed per second", 0.0) / chunk : 0.0;
        }
        // Warcry casts (the last 4 s's, Build.cpp), each one stack an enemy affected (the dummy and the minimum).
        else if (trigger == "warcry") {
            triggers = cfg.varOr("warcries cast recently", 0.0) / kRecentlySeconds;
            stacks *= cfg.varOr("enemies affected by warcry", 1.0);
        }
        // Once a Multistrike chain: its attacks each count as a cast.
        else if (trigger == "chain") triggers = *castsPerSecond / (1.0 + chainChance());
        double gains = triggers * m.value;
        if (interval > 0.0 && gains > 0.0) gains = 1.0 / (interval + 1.0 / gains);
        rate += gains * stacks;
    }
    return rate;
}

bool CalcContext::hasSource(const std::string& t) {
    const std::string prefix = t + "BlessingSource";
    return std::ranges::any_of(db.mods(), [&](const Mod& m) {
        return m.type == ModType::Flag && m.value != 0.0 && m.stat.starts_with(prefix) && db.applies(m, ctx) &&
               sourceWorks(std::string_view(m.stat).substr(prefix.size()));
    });
}

// Miraculous Touch (a prism's core, owner 2026-12-04): "Triggers Miraculous Gain when casting an Elixir Skill", up to 4
// times within 1 s; each picks one of four effects for 6 s: an Empower or Defensive skill (left out: which one is not
// known), 5 stacks of God of War's Blessing (its effect is not in the data yet), 10 casts of the Main Active Skill 0.2 s
// apart (Speed.cpp triggeredCasts), max Tenacity, Agility and Focus Blessing stacks (blessingCounts). Each pick 1 in 4.
double CalcContext::miraculousGains() {
    if (!flagSet("MiraculousGain")) return 0.0;
    return std::min(4.0, cfg.varOr("elixir skills cast recently", 0.0) / kRecentlySeconds);
}

// The Empower and Defensive skills' lines load/Skills.cpp loaded as timed effects at one Gain a second: their interval at
// the Gains a second (none: off).
void CalcContext::miraculousSkills() {
    if (!flagSet("MiraculousGain")) return;
    const double gains = miraculousGains();
    cfg.vars["miraculous gains"] = gains;   // their uptime (ModDB): 1 - (1 - share)^(Gains x seconds)
    for (Mod& m : db.mutableMods())
        if (m.source.starts_with("Miraculous Gain: ")) {
            if (gains > 0.0) m.timedCooldown /= gains;
            else m.value = 0.0;
        }
}

void CalcContext::blessingCounts() {
    focus = blessingStacks("Focus", maxFocus, true);
    agility = blessingStacks("Agility", maxAgility, !flagSet("CannotGainAgilityBlessing") && !agilityToTenacity,
                             tenacityToAgility ? "Tenacity" : "");
    tenacity = blessingStacks("Tenacity", maxTenacity, !tenacityToAgility, agilityToTenacity ? "Agility" : "");
    // Miraculous Gain's max Blessings: up while a pick of it in the last 6 s holds, 1 - 0.75^(gains in 6 s). A Blessing
    // the Config sets keeps its count.
    if (const double gains = miraculousGains(); gains > 0.0) {
        miraculousStates(gains);
        const double up = cfg.varOr("miraculous gain blessings up", 1.0 - std::pow(0.75, gains * 6.0));
        if (!cfg.var("focus blessing")) focus += up * (maxFocus - focus);
        if (!cfg.var("agility blessing") && !flagSet("CannotGainAgilityBlessing")) agility += up * (maxAgility - agility);
        if (!cfg.var("tenacity blessing")) tenacity += up * (maxTenacity - tenacity);
        r.breakdown.add("Blessings", std::format("Miraculous Gain: {:.3g} a second, max Blessings {:.0f}% of the time", gains, up * 100.0));
        // Its 5 stacks of God of War's Blessing (owner, 2026-12-04): +10% Movement Speed and +10% Skill Area a stack, and
        // +0.5 Projectile Quantity a stack, whole projectiles only (projectileCount). Up as long as the Blessing pick.
        godOfWarUp = cfg.varOr("miraculous gain god of war up", 1.0 - std::pow(0.75, gains * 6.0));
        db.add(builtin("MovementSpeed", ModType::Increased, 50.0 * godOfWarUp, "Miraculous Gain: God of War's Blessing"));
        db.add(builtin("SkillArea", ModType::Increased, 50.0 * godOfWarUp, "Miraculous Gain: God of War's Blessing"));
        r.breakdown.add("Blessings", std::format("Miraculous Gain: 5 stacks of God of War's Blessing {:.0f}% of the time", godOfWarUp * 100.0));
    }
    multistrikeMaxSpeed();
}

// The Dummy plays Miraculous Gain out (owner, 2026-12-04: as in game): the Gains come evenly at their rate, each picks one
// of the four at random (one roll a Gain, stream "miraculous gain"; the Empower and Defensive cards' shares are
// published in Buffs.cpp critBuffStates): max Blessings for 6 s, God of War's Blessing for 6 s, and 10 casts of the
// Main Active Skill 0.2 s apart (Config "miraculous gain casts": the trains of 10 casts going on, each 5 casts a second
// for 2 s; Speed.cpp triggeredCasts). ASSUMED: a second Blessing or God of War pick while one holds restarts its 6 s,
// two trains of casts at once both go on; the Elixir casts (the Gains) come evenly.
void CalcContext::miraculousStates(double gains) {
    const double up = 1.0 - std::pow(0.75, gains * 6.0);
    ChanceState blessings{"miraculous gain blessings up", "Miraculous Gain: max Blessings", "Buffs", "miraculous gain",
                          up, 0.0, gains, 0.25, 1.0, 6.0, 0.0, true, "pick"};
    ChanceState godOfWar{"miraculous gain god of war up", "Miraculous Gain: God of War's Blessing", "Buffs", "miraculous gain",
                         up, 0.0, gains, 0.25, 1.0, 6.0, 0.0, true, "pick"};
    addChanceState(std::move(blessings));
    addChanceState(std::move(godOfWar));
    if (isMain && !sentry)
        addChanceState({"miraculous gain casts", "Miraculous Gain: 10 casts", "Buffs", "miraculous gain", gains * 0.25 * 2.0, 0.0,
                        gains, 0.25, 1.0, 2.0, 0.0, false, "pick"});
}

TOB_NOINLINE double CalcContext::blessingStacks(const std::string& t, double max, bool canGain, const std::string& alsoFrom) {
    std::string var = t;
    var[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(var[0])));
    var += " blessing";
    const bool source = canGain && (hasSource(t) || (!alsoFrom.empty() && hasSource(alsoFrom)));
    const auto configured = cfg.var(var);
    double regular = std::min(max, configured.value_or(source ? max : 0.0));
    const double rate = !source ? 0.0 : generation(t) + (alsoFrom.empty() ? 0.0 : generation(alsoFrom));
    const bool full = regular >= max;   // before consumption, for "at max" (ASSUMED)
    double perCast = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "BlessingCastBonus" && m.group.starts_with(t + "|") && db.applies(m, ctx))
            perCast += std::stod(m.group.substr(t.size() + 1));
    if (perCast > 0.0) {
        const double demand = perCast * castsPerSecond.value_or(0.0);
        const double share = regular <= 0.0 ? 0.0 : (demand <= 0.0 || rate >= demand) ? 1.0 : rate / demand;
        if (!configured && share < 1.0) regular = 0.0;
        for (const Mod& m : db.mods()) {
            if (m.stat != "BlessingCastBonus" || !m.group.starts_with(t + "|") || !db.applies(m, ctx)) continue;
            Mod bonus = builtin("Damage", ModType::Additional, m.value * share, m.source);
            bonus.damageTypes = m.damageTypes;
            db.add(bonus);
        }
        r.breakdown.add("Buffs", std::format("{} Blessing spent per cast: {:.2f} stacks/s gained against {:.2f} needed, "
                                             "{:.0f}% of casts get the bonus", t, rate, demand, share * 100.0));
    }
    // "Consumes 1 stack of Agility Blessing when casting an Attack Skill": with the gain keeping up, the stacks stay
    // as they are; otherwise each gained stack goes at once (ASSUMED). Any consumption makes "<Type> Blessing was
    // consumed recently" true (owner, 2026-11-03).
    double spentPerCast = 0.0;
    for (const Mod& m : db.mods())
        if (m.stat == "BlessingConsumePerCast" && m.group == t && db.applies(m, ctx)) spentPerCast += m.value;
    blessingSpends = 0.0;
    spendBonuses(t, rate, spentPerCast, regular, configured.has_value());
    if (spentPerCast > 0.0 && !configured) {
        const double demand = spentPerCast * castsPerSecond.value_or(0.0);
        if (rate < demand) regular = 0.0;
        r.breakdown.add("Buffs", std::format("{} Blessing spent on each cast: {:.2f} stacks/s gained against {:.2f} "
                                             "spent, {:.2f} held", t, rate, demand, regular));
    }
    veryLuckySpend(t, rate, regular, configured.has_value());
    // "for each time <Type> Blessing was consumed recently" (owner, 2026-11-10): the stacks spent in the last 4 s.
    {
        std::string spentVar = t + " blessing consumed recently times";
        spentVar[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(spentVar[0])));
        cfg.vars.try_emplace(spentVar, blessingSpends * kRecentlySeconds);
    }
    bool consumes = spentPerCast > 0.0 || perCast > 0.0 || blessingSpends > 0.0 || (t == "Focus" && base("GodsBoon") > 0.0);
    for (const Mod& m : db.mods())
        consumes = consumes || (m.stat == "BlessingPeriodicConsume" && m.group.starts_with(t + "|") && db.applies(m, ctx));
    if (consumes && (rate > 0.0 || regular > 0.0)) {
        std::string flag = t + " blessing consumed recently";
        flag[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(flag[0])));
        cfg.flags.try_emplace(flag, true);
    }
    for (const Mod& m : db.mods()) {
        if (m.stat != "BlessingPeriodicConsume" || !m.group.starts_with(t + "|") || !db.applies(m, ctx)) continue;
        const double period = std::stod(m.group.substr(t.size() + 1));
        const double taken = configured ? regular : std::min(regular, rate * period);
        db.add(builtin("Damage", ModType::Additional, m.value * taken, m.source));
        if (!configured && regular > 0.0) {
            const double fill = regular / rate;   // 0 when the rate is unbounded
            regular = fill < period ? regular * (1.0 - fill / (2.0 * period)) : rate * period / 2.0;
        }
        r.breakdown.add("Buffs", std::format("{} Blessing taken every {:g} s: {:.2f} stacks ({:.2f}/s gained), "
                                             "{:.2f} held on average", t, period, taken, rate, regular));
    }
    if (t == "Focus" && base("GodsBoon") > 0.0 && regular > 0.0) {
        const double cooldown = base("GodsBoon") / std::max(0.01, db.more({"GodsBoonRecovery"}, ctx) * characterRecovery);
        const double refill = regular / rate;   // 0 when the rate is unbounded
        const double period = std::max(cooldown, refill);
        const double consumed = regular;
        for (const Mod& m : db.mods()) {
            if (m.stat != "GodsBoonBuff" || !db.applies(m, ctx)) continue;
            std::vector<std::string> f;
            for (std::size_t a = 0, b; a <= m.group.size(); a = b + 1) {
                b = m.group.find('|', a);
                if (b == std::string::npos) b = m.group.size();
                f.push_back(m.group.substr(a, b - a));
            }
            const double uptime = std::min(1.0, characterDuration(std::stod(f[2])) / period);
            const double stacks = f[1] == "max" ? 1.0 : std::min(consumed, std::stod(f[3]) + base("GodsBoonExtraStacks"));
            db.add(builtin(f[0], f[0] == "Damage" ? ModType::Additional : ModType::Base, m.value * stacks * uptime, m.source));
        }
        if (!configured) regular *= 1.0 - refill / (2.0 * period);
        r.breakdown.add("Buffs", std::format("God's Boon: every {:.2f} s (cooldown {:.2f} s, Focus refills in {:.2f} s), "
                                             "{:g} stacks consumed, buffs up {:.0f}% of the time", period, cooldown, refill,
                                             consumed, std::min(1.0, characterDuration(10.0) / period) * 100.0));
    }
    if (t == "Agility" && base("BanquetLoss") > 0.0 && regular >= max && max > 0.0) {
        const double lost = std::min(max, base("BanquetLoss"));
        const double uptime = std::min(1.0, characterDuration(2.0) * rate / lost);   // one Banquet each time the lost stacks return
        db.add(builtin("ArmorPenetration", ModType::Base, 30.0 * uptime, "Banquet"));
        if (!configured) regular = max - lost / 2.0;
        r.breakdown.add("Buffs", std::format("Banquet: {:g} Agility stacks lost at max, back at {:.2f}/s, up {:.0f}% of the time",
                                             lost, rate, uptime * 100.0));
    }
    // Cold Start (owner, 2026-11-09): the regular stacks build up from 0 at the gain a second (each source's interval
    // counted), the permanent ones held from town. Without the rates (no first pass) they come at the first hit.
    if (source && regular > 0.0)
        r.coldRamps.push_back({var, t + " Blessing", regular, max, hitsPerSecond && castsPerSecond && rate < kUnbounded ? rate : 0.0, 1.0});
    double total = regular + base("Additional" + t + "Blessing");
    if (fixedMax) total = std::min(total, fixedMax->value);
    cfg.vars[var] = total;
    if (total > 0) cfg.flags[var + " active"] = true;
    if (max > 0 && full && regular >= max - 1e-9) cfg.flags[var + " at max"] = true;
    return total;
}

// Spends of one stack a cast (owner, 2026-11-10, Prophecy of Revelation): a cast spends when it rolls to and a stack is
// there, so with the gain keeping up every roll spends, otherwise the gain's share of them. "+140% Critical Strike Rating
// when a Projectile Skill consumes Agility Blessing" and "90% of Multistrike Chance also applies to Attack Damage bonuses
// when an Attack Skill consumes Agility Blessing" count on that share of casts. ASSUMED: averaged over the casts (one
// pass, not a blend of spending and plain casts).
void CalcContext::spendBonuses(const std::string& t, double rate, double spentPerCast, double regular, bool configured) {
    if (spentPerCast <= 0.0) return;
    const double casts = castsPerSecond.value_or(0.0);
    const double demand = spentPerCast * casts;
    const double kept = configured ? (regular >= 1.0 ? 1.0 : 0.0) : (demand <= 0.0 || rate >= demand) ? 1.0 : rate / demand;
    const double share = std::min(1.0, spentPerCast) * kept;   // of casts that spend a stack
    blessingSpends += demand * kept;
    for (const Mod& m : db.mods()) {
        if (m.stat != "BlessingSpendBonus" || !m.group.starts_with(t + "|") || !db.applies(m, ctx)) continue;
        const std::string rest = m.group.substr(t.size() + 1);
        const std::string stat = rest.substr(0, rest.find('|'));
        const std::string scale = rest.substr(rest.find('|') + 1);
        const double value = m.value * (scale == "multistrike chance" ? base("MultistrikeChance") : 1.0) * share;
        Mod bonus = builtin(stat, ModType::Increased, value, m.source);
        bonus.requiredTags = m.requiredTags;
        db.add(bonus);
    }
    r.breakdown.add("Buffs", std::format("{} Blessing spent by {:.0f}% of casts ({:.2f} stacks/s gained, {:.2f} wanted)", t,
                                         share * 100.0, rate, demand));
}

// Assassin (Prophecy of Revelation): "While having Lucky Damage, consumes 1 stack of Agility Blessing every 4s, making
// Hit Damage Very Lucky for the next 4s": Very Lucky while a stack is there every period, so the share of periods the
// gain brings one (all of them at max stacks on the dummy). ASSUMED: the stack is taken at once when one is gained.
void CalcContext::veryLuckySpend(const std::string& t, double rate, double regular, bool configured) {
    for (const Mod& m : db.mods()) {
        if (m.stat != "BlessingVeryLucky" || m.group != t || !db.applies(m, ctx) || !db.flag("LuckyDamage", ctx)) continue;
        const double period = m.value;
        const double uptime = configured ? (regular >= 1.0 ? 1.0 : 0.0) : regular > 0.0 || rate >= kUnbounded ? 1.0 : std::min(1.0, rate * period);
        if (uptime > 0.0) db.add(builtin("VeryLuckyDamage", ModType::Flag, uptime >= 1.0 ? 1.0 : uptime, m.source));
        blessingSpends += uptime / period;
        r.breakdown.add("Buffs", std::format("{} Blessing spent every {:g} s for Very Lucky Hit Damage, up {:.0f}% of the time", t,
                                             period, uptime * 100.0));
    }
}

// Bladerunner (Prophecy of Revelation; owner, 2026-11-10): "+6% additional Attack Speed for 4s upon reaching Max Multistrike
// Count". Each chain ends at its max count (Wind Stalker ruling, 2026-10-30), so the buff starts on a chain's last attack
// and holds while the next chain comes within its duration: up its duration's share of a chain (from the first pass's
// attacks a second; every attack counts as a cast), all of it when chains come faster.
void CalcContext::multistrikeMaxSpeed() {
    const double chance = chainChance();
    if (chance <= 0.0) return;
    for (const Mod& m : db.mods()) {
        if (m.stat != "MultistrikeMaxSpeed" || !db.applies(m, ctx)) continue;
        const double duration = characterDuration(std::stod(m.group));
        const double chain = castsPerSecond && *castsPerSecond > 0.0 ? (1.0 + chance) / *castsPerSecond : 0.0;
        const double uptime = chain > 0.0 ? std::min(1.0, duration / chain) : 1.0;
        Mod speed = builtin("AttackSpeed", ModType::Additional, m.value * uptime, m.source);
        db.add(speed);
        r.breakdown.add("Buffs", std::format("At Max Multistrike Count: +{:g}% additional Attack Speed for {:.2f} s, a chain every "
                                             "{:.2f} s, up {:.0f}% of the time", m.value, duration, chain, uptime * 100.0));
    }
}

// Desecration (owner, 2026-11-10; docs/review/thea-traits-questions.md 1-6): held at its max (Config "desecration
// stacks"). Each cast of the Trait Skill inflicts a third of the max, rounded up: on its 5 s cooldown (Cooldown Recovery
// Speed counts), and with Blasphemer's line again on every Blessing gained, at most once an interval (0.3 s). That only
// sets the Dummy's Cold Start build-up. Disgraced Minister: Sacrificial Pawn on the lone dummy, +10% additional Erosion
// Damage taken and a Crowd Control Effect (crowdControl, EnemyDebuffs.cpp). ASSUMED: every Blessing gained counts, the
// Divine Blessing every 2 s among them, whatever its max.
void CalcContext::desecration() {
    const double stacks = std::clamp(cfg.varOr("desecration stacks", desecrationMax), 0.0, desecrationMax);
    cfg.flags.try_emplace("desecrated", stacks > 0.0);
    Mod m = builtin("DamageTaken", ModType::Additional, (std::pow(1.15, stacks) - 1.0) * 100.0, std::format("Desecration ({:g} stacks)", stacks));
    m.damageTypes = bit(DamageType::Erosion);
    db.add(m);
    if (flagSet("SacrificialPawn") && cfg.flag("desecrated")) {
        cfg.flags.try_emplace("sacrificial pawn", true);
        if (cfg.flag("sacrificial pawn")) {
            Mod pawn = builtin("DamageTaken", ModType::Additional, 10.0, "Sacrificial Pawn");
            pawn.damageTypes = bit(DamageType::Erosion);
            db.add(pawn);
        }
    }
    const double perCast = std::ceil(desecrationMax / 3.0 - 1e-9);
    double casts = characterRecovery / 5.0;
    if (const double interval = base("DesecrationOnBlessing"); interval > 0.0) {
        double gains = 0.0;
        for (const char* t : {"Focus", "Agility", "Tenacity"}) gains += generation(t);
        casts = std::max(casts, std::min(1.0 / interval, gains));
    }
    if (stacks > 0.0 && perCast > 0.0)
        r.coldRamps.push_back({"desecration stacks", "Desecration", stacks, desecrationMax, perCast * casts, perCast, true, "Enemy debuffs"});
}

// True Flame Immolation (owner, 2026-10-28): each cast consumes the regular Focus and Tenacity stacks (permanent
// "additional" ones are never consumed) and then grants 2.5% of their max per 1% Cooldown Recovery Speed, so the
// next cast consumes that refill, up to the max (40% or more refills them). ASSUMED: other Blessing sources do not
// top them up between casts, and the Blessing buffs count at the stacks held between casts.
void CalcContext::blessingEffects() {
    if (s.damagePerBlessingConsumed) {
        const double recovery = db.sum(ModType::Increased, {"CooldownRecoverySpeed"}, character);
        const double refill =
            s.blessingRefillPerRecovery > 0.0 ? std::clamp(s.blessingRefillPerRecovery * recovery / 100.0, 0.0, 1.0) : 1.0;
        const double regularFocus = std::max(0.0, focus - base("AdditionalFocusBlessing"));
        const double regularTenacity = std::max(0.0, tenacity - base("AdditionalTenacityBlessing"));
        blessingsConsumed = std::min(regularFocus, refill * maxFocus) + std::min(regularTenacity, refill * maxTenacity);
        r.breakdown.add("Hit", std::format("{} Focus and Tenacity Blessing stacks consumed per cast ({:.0f}% of max refilled by "
                                           "{:g}% Cooldown Recovery Speed)", blessingsConsumed, refill * 100.0, recovery));
    }
    cfg.vars["highest blessing"] = std::max({focus, agility, tenacity});
    cfg.vars["total blessing"] = focus + agility + tenacity;
    // Life Regeneration again with the stacks known ("per stack of Tenacity Blessing owned").
    r.defences.lifeRegenPerSecond = lifeRegeneration(db, character, r.defences.maxLife);
    // Prophecy of Punishment: the two counts are equal.
    if (std::abs(agility - focus) < 0.5) cfg.flags["agility equals focus blessing"] = true;
    if (std::abs(tenacity - focus) < 0.5) cfg.flags.try_emplace("tenacity equals focus blessing", true);   // Prophecy of Shelter
    // Desecration (tlidb): +15% additional Erosion Damage taken (multiplies) per stack; it builds to the max (owner).
    if (enemyGets("InflictDesecration")) desecration();
    // Providential Grace compares max stacks with max stacks (owner).
    if (maxFocus >= std::max(maxAgility, maxTenacity)) cfg.flags["focus blessing max highest"] = true;
    if (maxAgility >= std::max(maxFocus, maxTenacity)) cfg.flags["agility blessing max highest"] = true;
    if (maxTenacity >= std::max(maxFocus, maxAgility)) cfg.flags["tenacity blessing max highest"] = true;
    if (!cfg.var("tenacity blessing on enemy")) cfg.vars["tenacity blessing on enemy"] = maxTenacity;   // Cover the Sun
    // The Blessings' own effects take the exact (possibly time-averaged) stack count.
    // Divine Grace replaces every Blessing's base effect with +X% additional damage per stack: a Blessing's stacks add
    // up, and the three Blessings multiply each other (owner, 2026-11-02: 4 stacks each is 1.16^3).
    // ASSUMED: it also replaces Sacrifice's Tenacity effect.
    if (const Mod* all = db.findOverride("AllBlessingBase", ctx)) {
        const double stacks = focus + agility + tenacity;
        if (stacks > 0)
            db.add(builtin("Damage", ModType::Additional,
                           ((1.0 + all->value * focus * blessingEffect("focus") / 100.0) *
                                (1.0 + all->value * agility * blessingEffect("agility") / 100.0) *
                                (1.0 + all->value * tenacity * blessingEffect("tenacity") / 100.0) - 1.0) * 100.0,
                           std::format("Blessings, Divine Grace ({:g} Focus, {:g} Agility, {:g} Tenacity)", focus, agility, tenacity)));
        // Its "-4% additional damage taken (multiplies)": every stack multiplies (owner, 2026-11-02). The defences were
        // worked out before the stacks were known, so again with it.
        if (const Mod* taken = db.findOverride("AllBlessingTaken", ctx); taken && stacks > 0) {
            BuildState graced = build;
            for (const Mod& m : elixirs) graced.mods.add(m);
            graced.mods.add(builtin("IncomingDamage", ModType::Additional,
                                    (std::pow(1.0 + taken->value / 100.0, stacks) - 1.0) * 100.0,
                                    std::format("Blessings, Divine Grace ({:g} stacks)", stacks)));
            r.defences = calculateDefences(graced);
        }
    } else if (focus > 0) {
        db.add(builtin("Damage", ModType::Additional, 5.0 * focus * blessingEffect("focus"), "Focus Blessing"));
    }
    if (agility > 0 && !db.findOverride("AllBlessingBase", ctx)) {
        const double effect = blessingEffect("agility");
        for (const char* stat : {"AttackSpeed", "CastSpeed"})
            db.add(builtin(stat, ModType::Increased, 4.0 * agility * effect, "Agility Blessing"));
        db.add(builtin("Damage", ModType::Additional, 2.0 * agility * effect, "Agility Blessing"));
    }
    if (tenacity > 0 && !db.findOverride("AllBlessingBase", ctx)) {
        if (const Mod* sacrifice = db.findOverride("TenacityBase", ctx))
            db.add(builtin("Damage", ModType::Additional, sacrifice->value * tenacity * blessingEffect("tenacity"),
                           "Tenacity Blessing (Sacrifice)"));
    }
}

// Blessing Effect (owner, 2026-12-04): scales each stack's bonuses; "+X% <Type> Blessing Effect" adds, "additional"
// ones multiply (a Prism's "-100% additional Tenacity, Agility and Focus Blessing Effect" turns them off).
double CalcContext::blessingEffect(const std::string& type) {
    double increased = 0.0, more = 1.0;
    for (const Mod& m : db.mods()) {
        if (m.stat != "BlessingEffect" || (!m.group.empty() && m.group != type) || !db.applies(m, ctx)) continue;
        if (m.type == ModType::Additional) more *= 1.0 + db.effectiveValue(m, ctx) / 100.0;
        else increased += db.effectiveValue(m, ctx);
    }
    return std::max(0.0, (1.0 + increased / 100.0) * more);
}

// Immolating World: the main skill cast once per interval, the interval shortened by Cast Speed, while the three
// max Blessing stacks (permanent ones included) add up to the threshold. Only the trigger counts (owner).
// Mia's dummy runs (2026-10-29): additional Cast Speed counts, and the interval rounds to the NEAREST frame at 30 a
// second, with no minimum (breakpoints at x2.308, x3.333 and x6.0 total speed confirmed: +25% at 4.66 -> 4.44
// frames, x1.5 at 2.67 -> 2.46). Her older "+8% additional changed nothing" test does not fit and is unexplained.
// ASSUMED (owner, 2026-10-29): the trigger is the gear's, not the skill's, so Cast Speed for the supported skill only
// (Quick Decision, a skill's own lines) does not shorten it.
void CalcContext::blessingTriggers() {
    for (const auto& c : db.contributions(ModType::Increased, {"CastSpeed", "Speed"}, ctx))
        if (characterOnly(*c.mod)) triggerInc += c.value;
    triggerMore = db.more({"CastSpeed", "Speed"}, ctx, characterOnly);
    for (const Mod& m : db.mods()) {
        if (m.stat != "BlessingTrigger" || m.value <= 0.0 || !db.applies(m, ctx)) continue;
        const double maxStacks = maxFocus + maxAgility + maxTenacity + base("AdditionalFocusBlessing") +
                                 base("AdditionalAgilityBlessing") + base("AdditionalTenacityBlessing");
        if (maxStacks < std::stod(m.group)) continue;
        const double interval = m.value / ((1.0 + triggerInc / 100.0) * triggerMore);
        const double frames = std::max(1.0, std::round(interval * kFramesPerSecond));
        r.castsPerSecond = std::min(kMaxActionsPerSecond, kFramesPerSecond / frames);
        triggerTiming = BlessingTriggerTiming{m.value, (1.0 + triggerInc / 100.0) * triggerMore, interval, frames};
        r.breakdown.add("Speed", std::format("Triggered once every {:g} s at {:g} max Blessing stacks, shortened by Cast Speed "
                                             "to {:.3f} s, rounded to {:g} frames",
                                             m.value, maxStacks, interval, frames));
    }
}

} // namespace tob::calc
