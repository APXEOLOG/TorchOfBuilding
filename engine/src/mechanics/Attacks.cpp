// Attacks: weapon damage, per-hand crit and speed, Multistrike, attack parts, Combo skills.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"

namespace tob::calc {

// --- Attacks: weapon damage, per-weapon crit and speed, weapons alternate ------------------------
SkillDpsResult CalcContext::attackDps() {
    windWake();   // Speed.cpp
    weaponHands();   // Attacks.cpp
    attackSpeedFalloff();   // Speed.cpp
    attackStrike();   // Attacks.cpp
    multistrike();   // Attacks.cpp
    if ((s.tags & bit(SkillTag::Combo)) && !s.attackComponents.empty()) return comboAttack();   // Attacks.cpp
    attackRate();   // Attacks.cpp
    attackParts();   // Attacks.cpp
    attackResults();   // Attacks.cpp
    return r;
}

double CalcContext::offHandMerge() {
    return std::max({flagSet("Conspire") ? 1.0 : 0.0, flagSet("JoinedForces") ? 0.6 : 0.0, base("OffHandMerge") / 100.0});
}

void CalcContext::weaponHands() {
    weapons = build.weapons;
    // Main-hand and off-hand lines count only on that hand's swings (owner: the sheet shows each hand's crit).
    // The first weapon is the main hand; one weapon, or Conspire / Joined Forces, attacks with the main hand only.
    mainCfg = cfg; offCfg = cfg;
    mainCfg.flags["main hand"] = true;
    offCfg.flags["off hand"] = true;
    EvalContext mainCtx = ctx, offCtx = ctx;
    mainCtx.config = &mainCfg;
    offCtx.config = &offCfg;
    // "Adds X - Y Physical Damage to the Main-Hand Weapon" joins the weapon's base flat damage, scaled by its
    // "% Gear <type> Damage" (owner); "+40% additional Base Damage for Off-Hand Weapons" multiplies that weapon's
    // damage, like other additional mods (owner), and so does "+16% additional damage for Main-Hand Weapons": the weapon's
    // own damage only (owner, 2026-11-24).
    for (std::size_t h = 0; h < weapons.size() && h < 2; ++h) {
        const EvalContext& handCtx = h == 0 ? mainCtx : offCtx;
        const double scale = db.more({"WeaponBaseDamage"}, handCtx);
        // "+15% Main-Hand Weapon Attack Speed": that weapon's own speed, before the hands are averaged (owner's
        // sheet). From another item it adds to the weapon's "% gear Attack Speed" (owner's sheet: a 1.5 weapon with +9%
        // shows 1.64, with Death's Touch +16% 1.88 = 1.5 x 1.25).
        if (const double handSpeed = db.sum(ModType::Increased, {"HandAttackSpeed"}, handCtx); handSpeed != 0.0)
            weapons[h].attackSpeed =
                weapons[h].baseAttackSpeed * (1.0 + (weapons[h].gearAttackSpeedInc + handSpeed) / 100.0);
        for (DamageType t : kAllDamageTypeList) {
            EvalContext tctx = handCtx;
            tctx.damageTypes = bit(t);
            DamageRange& d = weapons[h].damage[index(t)];
            const double gear = weapons[h].gearDamageScale[index(t)];
            d.min = (d.min + db.sum(ModType::Base, {"HandAddedMin"}, tctx) * gear) * scale;
            d.max = (d.max + db.sum(ModType::Base, {"HandAddedMax"}, tctx) * gear) * scale;
        }
    }
    // Conspire (100%) / Joined Forces (60%): the off-hand does not attack; that share of its
    // damage is added to the main-hand base damage instead (confirmed).
    // Joined Force (core talent / blend) writes its share out: "Adds 60% of the damage of the Off-Hand Weapon ...".
    const double merge = offHandMerge();
    if (merge > 0 && weapons.size() > 1) {
        for (std::size_t i = 0; i < kDamageTypeCount; ++i) {
            weapons[0].damage[i].min += merge * weapons[1].damage[i].min;
            weapons[0].damage[i].max += merge * weapons[1].damage[i].max;
        }
        weapons.resize(1);
    }
}

// Hits are computed at 100% weapon damage and scaled per component; damage is linear in it.
void CalcContext::attackStrike() {
    // One attack, averaged over the weapons (they alternate, one hit per weapon in turn, confirmed), under
    // the current config: a combo stage sets its own flags first, so stage-only mods take part.
    // Frantic Shadow (owner, 2026-10-28): "X% chance to gain +Y% Attack Speed for Z s when Shadows hit enemies".
    // Each line is its own buff and a new proc refreshes it, so it is up 1 - e^(-chance x Shadow hits/s x Z) of the
    // time; the Attack Speed raises the Shadows' hit rate, so the two are worked out together.
    {
        struct Proc { std::size_t index; double speed, chance, seconds; };
        std::vector<Proc> procs;
        if (shadowCount > 0.0) {
            for (const Mod& m : db.mods()) {
                if (m.stat != "ShadowHitAttackSpeed" || !db.applies(m, ctx)) continue;
                const auto bar = m.group.find('|');
                procs.push_back({0, m.value, std::stod(m.group.substr(0, bar)) / 100.0, std::stod(m.group.substr(bar + 1))});
            }
        }
        double hitsPerAttack = 0.0;   // each Shadow's hits per attack: every part, all landing blades
        for (const auto& c : s.attackComponents)
            hitsPerAttack += c.hits * (c.name == s.projectiles.component ? partProjectileHits : 1.0);
        if (hitsPerAttack <= 0.0) hitsPerAttack = 1.0;
        for (Proc& p : procs) {
            p.index = db.mods().size();
            db.add(builtin("AttackSpeed", ModType::Increased, 0.0, "Frantic Shadow"));
        }
        // Config "frantic shadow up <n>" (the n-th line, from 1) sets its uptime (the Dummy's rolled procs: 1 or 0).
        double shadowHits = 0.0;
        for (int pass = 0; pass < 20 && !procs.empty(); ++pass) {
            const Strike t = strike(false);
            shadowHits = t.time > 0.0 ? shadowCount * hitsPerAttack / t.time : 0.0;
            for (std::size_t i = 0; i < procs.size(); ++i) {
                const Proc& p = procs[i];
                const auto set = cfg.var(std::format("frantic shadow up {}", i + 1));
                db.mutableMods()[p.index].value =
                    p.speed * (set ? std::clamp(*set, 0.0, 1.0) : 1.0 - std::exp(-p.chance * shadowHits * p.seconds));
            }
        }
        // The Dummy rolls each line's procs on the Shadows' hits (owner, 2026-11-10). ASSUMED: the Shadows' hits come
        // evenly, at their average rate.
        for (std::size_t i = 0; i < procs.size(); ++i) {
            const std::string var = std::format("frantic shadow up {}", i + 1);
            if (cfg.var(var) || shadowHits <= 0.0) continue;
            const Proc& p = procs[i];
            addChanceState({var, std::format("Frantic Shadow (+{:g}% Attack Speed)", p.speed), "Buffs", "",
                            db.mods()[p.index].value / p.speed, 0.0, shadowHits, p.chance, 1.0, p.seconds, 0.0, true});
        }
        for (const Proc& p : procs)
            r.breakdown.add("Shadows", std::format("Frantic Shadow: +{:g}% Attack Speed for {:g} s at {:g}% per Shadow hit, "
                                                   "up {:.1f}% of the time", p.speed, p.seconds, p.chance * 100.0,
                                                   db.mods()[p.index].value / p.speed * 100.0));
    }
    // Spare Bombs (Bing's Big Bang Pack) roll on the bomb's crit chance, which a first pass gives.
    if (throwsBombs && std::ranges::any_of(db.mods(), [](const Mod& m) { return m.stat == "SpareBombs"; }))
        bombCritChance = strike(false).critChance;
    plain = strike(true);
    r.castsPerSecond = plain.time > 0 ? 1.0 / plain.time : 0.0;
    if (s.tags & bit(SkillTag::Attack)) bardSong(r.castsPerSecond);   // Speed.cpp: Selena's Bard Song ticks at it
}

auto CalcContext::strike(bool log) -> Strike {
    Strike st;
    st.speedInc = db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, ctx);
    // A Sentry's Multistrike follow-ups speed up its Cast Frequency instead (ASSUMED).
    if (sentry) st.speedInc = (sentryFrequency(ctx, st.speedInc, 1.0) - 1.0) * 100.0;
    const double mainStatSum = mainStatPoints(s.mainStats);
    const double common = skillLevelDamage(s) * (1.0 + mainStatPerPoint * mainStatSum / 100.0) *
                          multipleDamageNow();
    const bool noCritDamage = flagSet("NoCritDamage");   // crits at x1 (owner, 2026-11-03)
    const double critMultiplier = noCritDamage ? 1.0 : 1.0 + (constants::kBaseCritDamagePct + base("CritDamage")) / 100.0;
    const double critHitMore = noCritDamage ? 1.0 : db.more({"CritHitDamage", "CritDamageTaken"}, ctx);

    const double weaponSpeed = weaponsSpeed();   // Speed.cpp
    std::vector<SkillDpsResult::HandHit> hands;   // for the Dummy simulator
    for (const WeaponStats& w : weapons) {
        // The current config (a combo stage's flags) plus this hand's flag.
        Config handCfg = *ctx.config;
        handCfg.flags[&w == &weapons.front() ? "main hand" : "off hand"] = true;
        EvalContext hctx = ctx;
        hctx.config = &handCfg;
        const double critInc = 1.0 + db.sum(ModType::Increased, {"CritRating"}, hctx) / 100.0;
        const double critMore = db.more({"CritRating"}, hctx);
        const double handSpeedInc = db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, hctx);
        const double speedMore = db.more({"AttackSpeed", "Speed"}, hctx);
        DamageByType raw{};
        for (DamageType t : kAllDamageTypeList) {
            EvalContext tctx = hctx;
            tctx.damageTypes = bit(t);
            const double addMin = db.sum(ModType::Base, {"AddedDamageMin"}, tctx);
            const double addMax = db.sum(ModType::Base, {"AddedDamageMax"}, tctx);
            // Weapon attacks: added damage effectiveness equals the hit component % (confirmed).
            raw[index(t)] = {w.damage[index(t)].min * pct / 100.0 + addMin * pct / 100.0,
                             w.damage[index(t)].max * pct / 100.0 + addMax * pct / 100.0};
            // The Sheet's damage ranges: the main hand's flat damage of each type with its bonuses and
            // additional bonuses, at 100% weapon damage (no conversion, crit or enemy).
            if (log && &w == &weapons.front()) {
                const double scale = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, tctx) / 100.0) *
                                     db.more({"Damage", "HitDamage"}, tctx);
                r.sheetRanges[index(t)] = {(w.damage[index(t)].min + addMin) * scale, (w.damage[index(t)].max + addMax) * scale};
            }
        }
        // The hit's range for the Dummy simulator: each portion's lowest and highest roll after its own type's multipliers
        // ("additional Min / Max Damage" in), added up.
        double rangeLo = 0.0, rangeHi = 0.0;
        // Crit damage of the types each portion has been ("+21% Fire Critical Strike Damage").
        double hit = 0.0, erosion = 0.0, critHit = 0.0, critErosion = 0.0;
        // Law of Trinity: no conversion, and each type's hit and crit hit kept apart to weigh them below.
        std::array<double, kDamageTypeCount> typeHit{}, typeCrit{};
        for (const DamagePortion& p : withGained(applyConversions(raw, trinity > 0.0 ? std::vector<Conversion>{} : conversions))) {
            const DamageType taken = mitigatedAs(p.type);
            EvalContext finalCtx = hctx, historyCtx = hctx, originCtx = hctx;
            finalCtx.damageTypes = bit(taken);
            historyCtx.damageTypes = p.history;
            // "additional Min / Max <type> Damage" go by the type the slice started as, not the ones it was converted or
            // gained as (owner, 2026-11-26: Thunder Manipulator's Max Lightning misses Gale Slash's Physical converted to
            // Lightning and works on Chain Lightning; Impermanence's Min / Max Physical still reach it). ASSUMED for
            // gained damage, taken as converted.
            originCtx.damageTypes = bit(p.origin);
            double v = rollAverage(p.damage.min, p.damage.max, originCtx) * (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, historyCtx) / 100.0) *
                       db.more({"Damage", "HitDamage"}, historyCtx) * db.more({"DamageTaken", "HitDamageTaken"}, finalCtx);
            if (cfg.flag("frostbitten") && taken == DamageType::Cold)
                v *= 1.0 + r.frostbiteRating / 100.0 * frostbiteEffect(finalCtx);
            if (taken != DamageType::Physical)
                v *= 1.0 - (enemyRes(db, finalCtx)) / 100.0;
            v *= 1.0 - enemyArmor(db, taken, finalCtx) / 100.0;
            if (const double roll = rollAverage(p.damage.min, p.damage.max, originCtx); roll > 0.0) {
                const double lo = p.damage.min * db.more({"MinDamage"}, originCtx);
                rangeLo += lo * v / roll;
                rangeHi += std::max(lo, p.damage.max * db.more({"MaxDamage"}, originCtx)) * v / roll;
            }
            const double onCritV = noCritDamage ? v
                                                : v * (1.0 + (constants::kBaseCritDamagePct + db.sum(ModType::Base, {"CritDamage"}, historyCtx)) / 100.0) *
                                                      db.more({"CritHitDamage", "CritDamageTaken"}, historyCtx);
            hit += v;
            critHit += onCritV;
            typeHit[index(p.type)] += v;
            typeCrit[index(p.type)] += onCritV;
            if (p.type == DamageType::Erosion) {
                erosion += v;
                critErosion += onCritV;
            }
        }
        if (trinity > 0.0) {
            const auto [hitT, critT] = trinityHit(raw, typeHit, typeCrit, trinity);
            hit = hitT;
            critHit = critT;
            erosion = critErosion = 0.0;
            // One Elemental type a hit at 5x: the flat range, Min / Max Damage in (its types' multipliers apart).
            rangeLo = rangeHi = 0.0;
            for (const DamageRange& d : raw) {
                rangeLo += d.min * db.more({"MinDamage"}, hctx);
                rangeHi += std::max(d.min * db.more({"MinDamage"}, hctx), d.max * db.more({"MaxDamage"}, hctx));
            }
        }
        const double spread = rangeHi + rangeLo > 0.0 ? std::clamp((rangeHi - rangeLo) / (rangeHi + rangeLo), 0.0, 1.0) : 0.0;
        const double plainHit = hit;   // this hand's non-crit hit
        // Attacks start from the weapon's crit rating; global crit rating applies on top (confirmed).
        const double uncapped =
            std::max(0.0, (w.critRating + db.sum(ModType::Base, {"CritRating"}, hctx)) * critInc * critMore * constants::kCritChancePerRating);
        if (&w == &weapons.front()) r.critChanceUncapped = uncapped;
        double chance = std::min(uncapped, constants::kMaxCritChance);
        chance = luckyCrit(chance);
        if (flagSet("GuaranteedCrit")) chance = 1.0;
        if (flagSet("CannotCrit")) chance = 0.0;
        if (&w == &weapons.front()) st.critChance = chance;
        hands.push_back({plainHit, spread, chance});
        const double elemental =
            trinity > 0.0 ? hit
                          : typeHit[index(DamageType::Fire)] + typeHit[index(DamageType::Cold)] + typeHit[index(DamageType::Lightning)];
        const double elementalCrit =
            trinity > 0.0 ? critHit
                          : typeCrit[index(DamageType::Fire)] + typeCrit[index(DamageType::Cold)] + typeCrit[index(DamageType::Lightning)];
        hit = common * ((1.0 - chance) * hit + chance * critHit);
        erosion = common * ((1.0 - chance) * erosion + chance * critErosion);
        st.elemental += common * ((1.0 - chance) * elemental + chance * elementalCrit) / static_cast<double>(weapons.size());

        // Attack Sentries (Einherjars): the weapons' attack speed is their base, sped up by Cast Frequency.
        // Wrathful Vault's jumps take whole frames; the sheet shows the rate before them (Speed.cpp).
        const double handRate = sentry ? 0.0 : std::min(kMaxActionsPerSecond, handAttackRate(handSpeedInc, speedMore));
        const double jumps = jumpRate(handRate);
        if (&w == &weapons.front()) jumpFrameScale = jumps > 0.0 && jumps != handRate ? handRate / jumps : 1.0;
        const double aps =
            sentry ? sentries * std::min(kMaxActionsPerSecond, weaponSpeed * sentryFrequency(hctx, handSpeedInc, speedMore))
                   : jumps * loopShare;
        if (log) {
            r.breakdown.add("Attack", std::format("{}: {:.4g} per hit, {:.2f} attacks/s, {:.1f}% crit", w.slot, hit, aps, chance * 100.0));
            if (&w == &weapons.front()) r.critChance = chance;
            r.critMultiplier = critMultiplier;
            r.critHitRatio = critMultiplier * critHitMore;
        }
        st.damage += hit / static_cast<double>(weapons.size());
        st.erosion += erosion / static_cast<double>(weapons.size());
        st.time += aps > 0 ? 1.0 / aps / static_cast<double>(weapons.size()) : 0.0;
    }
    if (!hands.empty()) {   // the Dummy simulator's hits, hand by hand in turn
        r.hitSpread = hands.front().spread;
        r.hitRollShare = rollShare(ctx, true);
        r.hitExtremes = db.flag("Extremity", ctx);
        double mean = 0.0;
        for (const auto& h : hands) mean += h.share / static_cast<double>(hands.size());
        for (auto& h : hands) h.share = mean > 0.0 ? h.share / mean : 1.0;
        if (hands.size() > 1) r.hands = std::move(hands);
        else r.hands.clear();
    }
    return st;
}

// Multistrike (owner, confirmed): each full 100% chance is a guaranteed extra attack, the rest is the
// chance of one more; the count does not grow between uses. The k-th extra attack deals
// 1 + k x increment as its own multiplier (multistrikeMultiplier), where additional increment multiplies the increment, and
// gets +20% increased attack speed (flat, not growing per strike). Moving interrupts it; the dummy is
// fought standing still: with Config "standing still while attacking" off there is no Multistrike (owner, engine
// rule). The increment does not apply to ailments (owner's best guess, untested).
// Increment mods from several sources add (owner's sheet: talent +16 and slate +32 = 48%).
void CalcContext::multistrike() {
    // The damage multipliers of a chain's attacks at its max Multistrike Count, summed (on average): Ghost Blade
    // explodes on each (owner, 2026-10-30; one, the last, without an initial count).
    // Sentries cannot Multistrike unless a line lets them (Ghost Blade Einherjar's card, "Sentries can perform
    // Multistrike"); they never move.
    const TagMask noMultistrike = bit(SkillTag::Mobility) | bit(SkillTag::Channeled) |
                                  (flagSet("SentryMultistrike") ? TagMask{0} : bit(SkillTag::Sentry));
    // A skill only a trigger casts cannot Multistrike (owner, 2026-11-26: Thunder Spike on Activation Medium: Rhythm).
    // ASSUMED: the same for the other triggers that alone cast a skill (Focus strikes).
    const bool triggerOnly = build.config.var("triggered casts per second").has_value();
    msChance = (s.tags & noMultistrike) || triggerOnly || (!sentry && !cfg.flag("standing still while attacking"))
                   ? 0.0
                   : std::max(0.0, base("MultistrikeChance") / 100.0);
    increment = base("MultistrikeIncrement") / 100.0 * db.more({"MultistrikeIncrement"}, ctx);
    // Thunder Slash: "+2% additional damage increment for every +1% Steep Strike chance", the chance in full.
    if (const double perChance = base("MultistrikeIncrementPerSteepChance"); perChance != 0.0)
        increment *= 1.0 + perChance / 100.0 * std::max(0.0, base("SteepStrikeChance"));
    msFull = std::floor(msChance);
    msExtraChance = msChance - msFull;
    if (msChance > 0.0) {
        // Each attack's Multistrike Count also sets Corrosive Throw's extra projectiles and Swift Strike's bonuses
        // (multistrikeCountShot, multistrikeCountSpeed), so a chain's time is summed attack by attack.
        msTime += (1.0 - msExtraChance) * multistrikeChainTime(msFull + 1.0) + msExtraChance * multistrikeChainTime(msFull + 2.0);
        // A chain is its guaranteed attacks, or one more at the leftover chance. Each attack's Multistrike Count is
        // its place in the chain (the first 0) plus Cat's Punches' initial count, up to the chain's last (owner,
        // 2026-10-30: at 200% with +1, "Multistrike 1, 2, 2"); it deals 1 + count x increment, and attacks with a
        // count of 1 or more take "during Multistrike" damage (Stalker, "when they Multistrike"). Cat Dive gives
        // those a chance to deal the chain's last count's damage (ASSUMED: not the first attack at count 0).
        const double initial = std::max(0.0, std::floor(base("MultistrikeInitialCount")));
        const double dive = std::clamp(base("MultistrikeMaxCountChance") * movementSpeed / 100.0, 0.0, 1.0);
        // Devouring Tide (owner, 2026-11-05): "Adds 30% of Physical Damage as Fire Damage during Multistrike" counts on
        // the same attacks: only the extra ones, or every one when an initial count moves the chain up.
        const double during = db.more({"MultistrikeExtraDamage"}, ctx) * multistrikeGain(plain.damage);
        auto attack = [&](double count, double last) {
            const double at = multistrikeMultiplier(increment, count) * (count >= 1 ? during : 1.0) * multistrikeCountShot(count);
            if (count < 1 || count >= last) return at;
            return (1.0 - dive) * at + dive * multistrikeMultiplier(increment, last) * during;
        };
        auto chain = [&](double length) {
            double total = 0.0, atMax = 0.0;
            for (double k = 0; k < length; ++k) {
                const double count = std::min(k + initial, length - 1.0);
                total += attack(count, length - 1.0);
                if (count == length - 1.0) atMax += attack(count, length - 1.0);
            }
            return std::pair{total, atMax};
        };
        const auto [shortTotal, shortAtMax] = chain(msFull + 1.0);
        const auto [longTotal, longAtMax] = chain(msFull + 2.0);
        msDamage = (1.0 - msExtraChance) * shortTotal + msExtraChance * longTotal;
        if (const double every = base("SteepEveryMultistrikes"); every >= 1.0) msSteepShare = multistrikeSteepShare(every, attack);
        msAtMax = (1.0 - msExtraChance) * shortAtMax + msExtraChance * longAtMax;
        if (initial > 0.0 || dive > 0.0)
            r.breakdown.add("Multistrike", std::format("counts start at {:g}, {:.0f}% chance of a max-count attack",
                                                       initial, dive * 100.0));
        r.multistrikeAttacks = 1.0 + msChance;
        r.breakdown.add("Multistrike", std::format("{:.2f} attacks per chain, +{:.1f}% increment: x{:.3f} damage over x{:.3f} time",
                                                   r.multistrikeAttacks, increment * 100.0, msDamage, msTime));
        // Ghost Blade Einherjar: "can only attack again 1 s after launching a Multistrike", the interval shortened by
        // Cast Frequency (its card): each Sentry's chain takes at least that long (ASSUMED: counted from the chain's
        // start).
        if (const double lockout = flagSet("SentryUnbroken") ? 0.0 : base("SentryMultistrikeLockout");
            sentry && lockout > 0.0 && r.castsPerSecond > 0.0) {
            const double perSentry = r.castsPerSecond / sentries;   // attacks a second outside Multistrike
            const double wait = lockout / sentryFrequency(ctx, db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, ctx),
                                                          db.more({"AttackSpeed", "Speed"}, ctx));
            if (wait > msTime / perSentry) {
                msTime = wait * perSentry;
                r.breakdown.add("Multistrike", std::format("each Sentry waits {:.3f} s from one chain to the next", wait));
            }
        }
    }

    // Added flat damage for attacks' ailments is the weapon's damage plus flat added damage (tlidb); the
    // main-hand weapon is used.
    allTypes = ctx;
    allTypes.damageTypes = kAllDamageTypesMask;
    allTypes.config = &mainCfg;
    flat = (db.sum(ModType::Base, {"AddedDamageMin"}, allTypes) + db.sum(ModType::Base, {"AddedDamageMax"}, allTypes)) / 2.0;
    for (const DamageRange& d : weapons.front().damage) flat += d.avg();
}

// Thunder Slash: "Gains a Steep Strike for every 2 Multistrikes performed during Sweep Slash" (owner, 2026-11-26): the cast
// counts, so a chain goes Sweep, Sweep, Steep, Sweep, Sweep, Steep; an attempt gained on a chain's last attack makes the
// next cast a Steep Strike. ASSUMED: the Sweep count carries over to the next chain as the attempt does, and a cast with no
// Multistrike counts nothing. Returns the Steep Strikes' share of a chain's damage multipliers (each attack weighted by
// its Multistrike Count's), in the steady run of chains.
TOB_NOINLINE double CalcContext::multistrikeSteepShare(double every, const std::function<double(double, double)>& attack) {
    const double initial = std::max(0.0, std::floor(base("MultistrikeInitialCount")));
    const int need = static_cast<int>(std::lround(every));
    // State between chains: Sweeps counted so far (0 .. need-1) and an attempt held (0 / 1).
    std::vector<double> state(static_cast<std::size_t>(2 * need), 0.0);
    state[0] = 1.0;
    double steep = 0.0, total = 0.0;
    // The states can cycle (at 100%: S S | T S | S T), so each step keeps half of the old distribution: the steady
    // distribution is the same and the steps settle on it. The last pass counts the shares from it.
    for (int round = 0; round <= 400; ++round) {
        std::vector<double> next(state.size(), 0.0);
        steep = total = 0.0;
        for (std::size_t from = 0; from < state.size(); ++from) {
            if (state[from] <= 0.0) continue;
            for (const auto& [length, chance] : {std::pair{msFull + 1.0, 1.0 - msExtraChance}, std::pair{msFull + 2.0, msExtraChance}}) {
                if (chance <= 0.0) continue;
                const double p = state[from] * chance;
                int counted = static_cast<int>(from) % need;
                bool held = from >= static_cast<std::size_t>(need);
                for (double k = 0; k < length; ++k) {
                    const double count = std::min(k + initial, length - 1.0);
                    const double w = attack(count, length - 1.0);
                    total += p * w;
                    if (held) {
                        steep += p * w;
                        held = false;
                    } else if (length >= 2.0 && ++counted >= need) {
                        counted = 0;
                        held = true;
                    }
                }
                next[static_cast<std::size_t>(counted + (held ? need : 0))] += p;
            }
        }
        if (round < 400)
            for (std::size_t i = 0; i < state.size(); ++i) state[i] = 0.5 * state[i] + 0.5 * next[i];
    }
    const double share = total > 0.0 ? steep / total : 0.0;
    r.breakdown.add("Multistrike", std::format("a Steep Strike after every {:g} Sweep Slashes: {:.1f}% of the damage multipliers", every, share * 100.0));
    return share;
}

// A hit with the "during Multistrike" gains, over the same hit without them.
double CalcContext::multistrikeGain(double without) {
    if (without <= 0.0 || std::ranges::none_of(db.mods(), [&](const Mod& m) { return m.stat == "MultistrikeGainAs" && db.applies(m, ctx); }))
        return 1.0;
    duringMultistrike = true;
    const double with = strike(false).damage;
    duringMultistrike = false;
    return with / without;
}

// Corrosive Throw's card (owner's clips, 2026-12-03): "+1 Projectile Quantity for each stack of the buff, up to 3 ...
// affected by the Multistrike Count of the current skill": each attack fires one more projectile per Multistrike Count,
// up to 3 (at 70% Multistrike with Preemptive Strike's +1 initial count a lone attack fired 3, both attacks of a chain 4;
// at 158%, chains of 4, 4 and 4, 5, 5). They reach the dummy only with a Shotgun Effect (Blitz Strike's); returned:
// the attack's hits over a count-0 attack's. Swift Strike: "Buffs gained from Multistrikes ... also +6% additional
// damage" per stack, up to 3 (owner); ASSUMED: the stacks are the attack's Multistrike Count, as the projectiles are.
// Corrosive Throw: Augmentation's "+3 buff stack upper limit" raises that cap to 6 (owner, 2026-12-04).
double CalcContext::multistrikeCountStacks(double count) {
    const double cap = base("ProjectilesPerMultistrikeCountMax");
    return std::clamp(count, 0.0, (cap > 0.0 ? cap : 3.0) + base("SkillBuffMaxStacksBonus"));
}

double CalcContext::multistrikeCountShot(double count) {
    const double stacks = multistrikeCountStacks(count);
    double factor = 1.0 + base("MultistrikeBuffDamage") / 100.0 * stacks;
    const double perCount = base("ProjectilesPerMultistrikeCount");
    if (perCount > 0.0 && projectiles > 1.0 && projectiles >= firedProjectiles) {
        double landing = projectiles + perCount * stacks;
        if (const auto cap = cfg.var("projectiles hitting the dummy")) landing = std::min(landing, std::max(*cap, projectiles));
        factor *= (1.0 + (landing - 1.0) * laterHit) / (1.0 + (projectiles - 1.0) * laterHit);
    }
    return factor;
}

// A chain of `length` attacks' time past one normal attack's (msTime starts at 1), in normal attacks' time, each attack
// at its Multistrike Count's Swift Strike speed ("+10% additional Attack Speed" per stack, owner: up to 3). Attacking
// without pause, the chains run back to back and every attack takes the Multistrike speed (extraTime), the chain's
// first too (owner, 2026-12-03, Clean_Iris2 clips: 30 frames between every throw at the +20%, 36 with Preemptive
// Strike's -20%; the 158% GRosa2 clip throws 6.75 a second, 6.72 this way). Sentries keep their first cast at Cast
// Frequency (ASSUMED: untested).
double CalcContext::multistrikeChainTime(double length) {
    const double initial = std::max(0.0, std::floor(base("MultistrikeInitialCount")));
    const double perStack = base("MultistrikeBuffAttackSpeed") / 100.0;
    auto speedTime = [&](double count) { return 1.0 / (1.0 + perStack * multistrikeCountStacks(std::min(count, length - 1.0))); };
    const double each = extraTime(plain.speedInc);
    double total = (sentry ? 1.0 : each) * speedTime(initial) - 1.0;
    for (double k = 1; k < length; ++k) total += each * speedTime(k + initial);
    return total;
}

// Time of an extra attack relative to an attack outside Multistrike.
double CalcContext::extraTime(double speedInc) {
    const double extraInc = speedInc + kMultistrikeAttackSpeed + base("MultistrikeAttackSpeed");
    // Gale Slash's falloff takes the bonus with Multistrike's in it.
    const double ratio = attackSpeedFallsOff() ? increasedAttackSpeed(speedInc) / increasedAttackSpeed(extraInc)
                                               : (1.0 + speedInc / 100.0) / (1.0 + extraInc / 100.0);
    // "additional Attack Speed when performing Multistrikes" multiplies the extra attacks' speed.
    return ratio / db.more({"MultistrikeAttackSpeed"}, ctx);
}

// Seconds an attack of the combo takes to play, given its Attack Speed's. Gale Slash plays each attack as parts, each
// rounded up to whole frames (owner's clips, 2026-11-25): Starter 1 as 20.75% and 79.25% of its time, Starter 2 as 21.5%
// and 78.5%, the combo's last Finisher as 0.625%, 18.75% and 80.625%, its earlier ones (extra Finisher charges) as 3.5%,
// 34.5% and 62%. ASSUMED parts: fitted to 54 of the owner's readings from 4.4 to 10.4 attacks a second (29 of the 31 at
// full Realm of Mercury within 0.6 frames, the two others 5.39 and 5.54/s without Finisher Combo, 24.1 read and 25
// given), and for Multistrike's extra attacks and for the falloff without Soaring taken to be the same. Berserking
// Blade, Spectral Slash, Crescent Slash and Serpent Beam take their Attack Speed's time
// (docs/mechanics/needs-dummy-testing.md, Gale Slash attack timing).
double CalcContext::playedTime(const std::string& stage, bool lastFinisher, double seconds) const {
    if (s.name != "Gale Slash") return seconds;
    const std::array<double, 3> parts = stage == "combo starter 1"         ? std::array{0.2075, 0.7925, 0.0}
                                        : stage.starts_with("combo starter") ? std::array{0.215, 0.785, 0.0}
                                        : lastFinisher                       ? std::array{0.00625, 0.1875, 0.80625}
                                                                             : std::array{0.035, 0.345, 0.62};
    double frames = 0.0;
    for (const double share : parts) frames += std::ceil(share * seconds * kFramesPerSecond - 1e-9);
    return frames / kFramesPerSecond;
}

// Combo Points the Starters gain besides their own (Gale Slash's supports, owner 2026-11-20):
// - Dominance: "Gains 2 Combo Point(s) on Critical Strikes from the Combo Starter ... Each skill cast can only trigger
//   this effect once": each Starter that lands a crit with any of its hits.
// - Brutality: "Gains 3 Combo Point(s) after casting the Combo Starter 1 ... Cooldown: 4 s": every combo when a combo
//   takes the cooldown or longer, else that share of the combos (a combo's stages timed at their attack speed).
// ASSUMED: the points are averaged over the combos, as Heart of Animitta's are.
TOB_NOINLINE double CalcContext::extraComboPoints(int starters) {
    double out = 0.0;
    if (const double onCrit = base("ComboPointsOnStarterCrit"); onCrit > 0.0)
        for (const auto& st : s.attackComponents)
            if (st.name.starts_with("combo starter")) out += onCrit * (1.0 - std::pow(1.0 - r.critChance, std::max(1.0, st.hits)));
    for (const Mod& m : db.mods()) {
        if (m.stat != "ComboPointsAfterStarter1" || !db.applies(m, ctx) || starters <= 0) continue;
        const double points = db.effectiveValue(m, ctx), cooldown = std::stod(m.group);
        double combo = 0.0;
        for (const auto& st : s.attackComponents) {
            cfg.flags[st.name.starts_with("combo starter") ? "combo starter" : "combo finisher"] = true;
            cfg.flags[st.name] = true;
            combo += playedTime(st.name, true, strike(false).time);
            cfg.flags.erase("combo starter");
            cfg.flags.erase("combo finisher");
            cfg.flags.erase(st.name);
        }
        const double share = cooldown > 0.0 && combo > 0.0 ? std::min(1.0, combo / cooldown) : 1.0;
        out += points * share;
        r.breakdown.add("Combo", std::format("{}: +{:g} points every {:.3g} s combo, {:.0f}% of the combos ({:g} s cooldown)", m.source,
                                             points, combo, share * 100.0, cooldown));
        break;
    }
    return out;
}

// --- Combo skills (owner): Starter 1 -> Starter 2 -> Finisher, over and over; starters are never
// repeated, and the dummy is hit without pauses, so Combo Points never fall off. Each Starter gains
// Combo Points; the Finisher consumes them all and deals one more hit per point, up to the card's cap.
// Combo Finisher Amplification multiplies the Finisher only, its sources adding together. Combo Damage
// Enhancement is a bucket of its own, applied through the mods (they require the Combo tag).
// A Multistrike's extra attacks advance the combo: each one is the next stage.
SkillDpsResult CalcContext::comboAttack() {
    const std::vector<MainSkill::AttackComponent>& stages = s.attackComponents;
    const std::size_t stageCount = stages.size();
    int starters = 0;
    for (const auto& st : stages) starters += st.name.starts_with("combo starter") ? 1 : 0;
    // Each Starter gains 1 Combo Point before "+N Combo Points gained from Combo Starters" (owner: a plain
    // Crescent Slash Finisher shows exactly 3 damage numbers, 1 + 2 points).
    const double points = starters * (1.0 + base("ComboPointsPerStarter")) + extraComboPoints(starters);
    // Heart of Animitta (owner, 2026-11-05): a Finisher's Critical Strike puts Combo Points into the next Finisher, so
    // that share of the Finishers has them, averaged in below. Any of its hits can crit, once a cast (owner, 2026-11-06).
    // The point lands at once (owner's counter clip, 2026-11-20: 0, +1 carried, Starters to 9, then 10 and 11 at the two
    // Finishers): a combo's later Finisher charges have the earlier charges' points too, and the last one's carries into
    // the next combo's first.
    const double finisherPoints = base("ComboPointOnFinisherCrit");
    const int finisherCasts = 1 + std::max(0, static_cast<int>(base("ComboFinisherCharges")));
    double finisherChance = 0.0;
    if (finisherPoints > 0.0)
        for (const auto& st : stages)
            if (!st.name.starts_with("combo starter")) {
                const double more = st.hitsPerPointCap > 0 ? st.baseExtraHits + std::min(points, static_cast<double>(st.hitsPerPointCap)) : 0.0;
                finisherChance = 1.0 - std::pow(1.0 - r.critChance, st.hits + more);
            }
    cfg.vars["combo points consumed"] = points + finisherChance * finisherPoints * (1.0 + (finisherCasts - 1) / 2.0);

    // Mark (Spectral Slash, owner's tooltip): +30% additional damage taken from this skill for 5 s, put on by
    // a stage's hit and removed when the combo ends, so it covers the later stages of every combo.
    // ASSUMED: the hit that inflicts it does not benefit from it.
    std::size_t markedFrom = stageCount;
    for (std::size_t i = 0; i < stageCount; ++i)
        if (stages[i].inflictsMark) {
            markedFrom = i + 1;
            break;
        }
    if (markedFrom < stageCount) {
        Mod m = builtin("DamageTaken", ModType::Additional, kMarkDamageTaken, "Spectral Slash's Mark");
        m.conditions.push_back({"spectral slash mark"});
        db.add(m);
    }
    const bool markedAnyway = cfg.flag("marked");   // plain or Enhanced Mark from another source

    std::vector<double> damage(stageCount), time(stageCount), hits(stageCount), extra(stageCount), gained(stageCount, 1.0);
    std::vector<double> earlyTime(stageCount), earlyExtra(stageCount);   // of a Finisher that is not the combo's last
    std::vector<SkillDpsResult::ComboStage> plan(stageCount);   // each stage's own Triple / Double Damage, for the window cap
    for (std::size_t i = 0; i < stageCount; ++i) {
        const auto& st = stages[i];
        const bool starter = st.name.starts_with("combo starter");
        const std::string stageFlag = starter ? "combo starter" : "combo finisher";
        cfg.flags[stageFlag] = true;
        cfg.flags[st.name] = true;
        cfg.flags["spectral slash mark"] = i >= markedFrom;
        cfg.flags["marked"] = markedAnyway || i >= markedFrom;
        const Strike one = strike(false);
        gained[i] = multistrikeGain(one.damage);
        plan[i].tripled = std::clamp(base("TripleDamageChance") / 100.0, 0.0, 1.0);
        plan[i].doubled = std::min(1.0, base("DoubleDamageChance") / 100.0);
        plan[i].quadShare = flagSet("QuadrupleFromOverflow") ? std::clamp(base("DoubleDamageChance") / 100.0 - 1.0, 0.0, 1.0) : 0.0;
        hits[i] = st.hits * (starter ? 1.0 : 1.0 + base("ComboFinisherRepeat"));
        // The stage's weapon damage times its hits with these points, and the hits gained from them.
        auto withPoints = [&](double consumed) {
        double perHit = st.hits, gainedHits = 0.0;
        if (st.hitsPerPointCap > 0) {
            // Spectral Slash (owner's dummy numbers 268, ~268, 80, 81 with 2 points): the base Clone hits as hard
            // as the Finisher; the Clones gained from points hit for (100 - falloff)% (30% at 70%). The card's
            // cap counts only the Clones from points (recording with 4 points: 455, 455 and four 136/137s).
            const double always = st.baseExtraHits;
            const double more = std::min(consumed, static_cast<double>(st.hitsPerPointCap));
            gainedHits = always + more;
            perHit += always + more * (1.0 - st.extraHitFalloffPct / 100.0);
        }
        double scale = st.weaponDamagePct / 100.0 * perHit;
        // Combo Finisher Amplification counts once per Combo Point consumed (owner's dummy: Spectral Slash's
        // Finisher hit for 268 = 167.3 x (1 + 30% x 2 points)).
        if (!starter) scale *= 1.0 + base("ComboFinisherAmplification") / 100.0 * consumed;
        // Gale Slash: Soaring's Finisher "deals an instance of damage again after a brief delay": the same hit again
        // (owner, 2026-11-20).
        if (!starter) scale *= 1.0 + base("ComboFinisherRepeat");
        return std::pair{scale, gainedHits};
        };
        auto [scale, gainedHits] = withPoints(points);
        if (!starter && finisherChance > 0.0) {
            // Charge k (from 0) holds the carried point and the k earlier charges' points, each there with the crit
            // chance: j of them with the binomial chance of k + 1 tries, averaged over the charges.
            double sumScale = 0.0, sumHits = 0.0;
            for (int k = 0; k < finisherCasts; ++k) {
                const int tries = k + 1;
                double ways = 1.0;   // tries choose j
                for (int j = 0; j <= tries; ++j) {
                    if (j > 0) ways = ways * (tries - j + 1) / j;
                    const double chance = ways * std::pow(finisherChance, j) * std::pow(1.0 - finisherChance, tries - j);
                    const auto [moreScale, moreHits] = withPoints(points + finisherPoints * j);
                    sumScale += chance * moreScale;
                    sumHits += chance * moreHits;
                }
            }
            scale = sumScale / finisherCasts;
            gainedHits = sumHits / finisherCasts;
        }
        hits[i] += gainedHits;
        damage[i] = one.damage * scale * r.hitsPerCast * r.tangles;
        const double repeat = one.time * extraTime(one.speedInc);   // a Multistrike's extra attack
        time[i] = playedTime(st.name, true, one.time);
        extra[i] = time[i] > 0.0 ? playedTime(st.name, true, repeat) / time[i] : 1.0;
        earlyTime[i] = playedTime(st.name, false, one.time);
        earlyExtra[i] = earlyTime[i] > 0.0 ? playedTime(st.name, false, repeat) / earlyTime[i] : 1.0;
        cfg.flags.erase(stageFlag);
        cfg.flags.erase(st.name);
        cfg.flags.erase("spectral slash mark");
        cfg.flags["marked"] = markedAnyway;
        r.breakdown.add("Combo", std::format("{}: {:.0f}% x {:.4g} hit(s){} = {:.4g} per attack, {:.3f} s",
                                             st.name, st.weaponDamagePct, hits[i],
                                             starter ? "" : std::format(", {:.0f} points consumed", points),
                                             damage[i], time[i]));
    }

    // The sequence: each stage once, and "+N Combo Finisher charge(s)" casts the Finisher N more times, each
    // consuming the same points (tlidb Combo manual).
    const int finisherCharges = std::max(0, static_cast<int>(base("ComboFinisherCharges")));
    std::vector<std::size_t> order;
    std::vector<bool> early;   // a Finisher with another after it
    for (std::size_t i = 0; i < stageCount; ++i) {
        const int times = stages[i].name.starts_with("combo starter") ? 1 : 1 + finisherCharges;
        for (int c = 0; c < times; ++c) {
            order.push_back(i);
            early.push_back(c + 1 < times);
        }
    }
    const std::size_t len = order.size();

    // Chains of 1 + Multistrike attacks walk through the sequence. Which step a chain starts on is averaged
    // over a long fight that opens on Starter 1 (a Cesaro average, so chains that always line up count).
    std::vector<std::pair<int, double>> lengths{{1 + static_cast<int>(msFull), 1.0 - msExtraChance}};
    if (msExtraChance > 0.0) lengths.push_back({2 + static_cast<int>(msFull), msExtraChance});
    std::vector<double> at(len, 0.0), share(len, 0.0);
    at[0] = 1.0;
    constexpr int kChains = 600;
    for (int c = 0; c < kChains; ++c) {
        std::vector<double> next(len, 0.0);
        for (std::size_t i = 0; i < len; ++i) {
            share[i] += at[i] / kChains;
            for (auto [chain, p] : lengths) next[(i + static_cast<std::size_t>(chain)) % len] += at[i] * p;
        }
        at = std::move(next);
    }
    double chainTime = 0.0, chainAttacks = 0.0, chainHits = 0.0, chainDamage = 0.0;
    const int initialCount = static_cast<int>(std::max(0.0, std::floor(base("MultistrikeInitialCount"))));
    // Unstoppable Force (a prism's core, owner 2026-12-04): "When a Combo Finisher is in Multistrike, it is guaranteed to
    // deal damage equal to the Max Multistrike Count": a Finisher at count 1 or more deals the chain's last count's damage.
    const bool finisherAtMax = flagSet("FinisherMaxMultistrike");
    std::vector<double> stageDamage(stageCount, 0.0);
    for (std::size_t i = 0; i < len; ++i) {
        for (auto [chain, p] : lengths) {
            for (int k = 0; k < chain; ++k) {
                const std::size_t step = (i + static_cast<std::size_t>(k)) % len, j = order[step];
                const double w = share[i] * p;
                // Its Multistrike Count: its place in the chain plus the initial count, up to the chain's last, as
                // for other attacks (owner, 2026-10-30: "Multistrike 1, 2, 2"; Preemptive Strike's +1 on Gale Slash,
                // BMlegolas 2026-11-21, raised only the "during Multistrike" gains here).
                int count = std::min(k + initialCount, chain - 1);
                if (finisherAtMax && count >= 1 && !stages[j].name.starts_with("combo starter")) count = chain - 1;
                stageDamage[j] += w * damage[j] * multistrikeMultiplier(increment, count) * (count >= 1 ? gained[j] : 1.0);
                chainTime += w * (early[step] ? earlyTime[j] * (k == 0 ? 1.0 : earlyExtra[j]) : time[j] * (k == 0 ? 1.0 : extra[j]));
                chainHits += w * hits[j];
                chainAttacks += w;
            }
        }
    }
    for (std::size_t i = 0; i < stageCount; ++i) {
        const double dps = chainTime > 0 ? stageDamage[i] / chainTime : 0.0;
        r.components.push_back({stages[i].name, dps, true});
        r.breakdown.add("DPS", std::format("{}: {:.4g} DPS", stages[i].name, dps));
        r.dps += dps;
        chainDamage += stageDamage[i];
    }
    r.castsPerSecond = chainTime > 0 ? chainAttacks / chainTime : 0.0;
    if (msChance > 0.0) r.multistrikeAttacks = 1.0 + msChance;   // attacks per chain, as for other attacks
    // The hits in order for the window cap: what each attack deals on average, split over its hits.
    for (std::size_t i = 0; i < stageCount; ++i) {
        plan[i].damage = damage[i];
        plan[i].time = time[i];
        plan[i].extraTime = extra[i];
        plan[i].gained = gained[i];
        plan[i].hits = std::max(1, static_cast<int>(std::lround(hits[i] * r.hitsPerCast * r.tangles)));
    }
    // An earlier Finisher with a time of its own is a stage of its own in the plan.
    r.combo.order = order;
    for (std::size_t step = 0; step < len; ++step) {
        const std::size_t j = order[step];
        if (!early[step] || (earlyTime[j] == time[j] && earlyExtra[j] == extra[j])) continue;
        if (plan.size() == stageCount) {
            plan.push_back(plan[j]);
            plan.back().time = earlyTime[j];
            plan.back().extraTime = earlyExtra[j];
        }
        r.combo.order[step] = stageCount;
    }
    r.combo.stages = std::move(plan);
    r.combo.chains = lengths;
    r.combo.initialCount = initialCount;
    r.combo.countMultiplier.clear();
    for (int c = 0; c <= lengths.back().first; ++c) r.combo.countMultiplier.push_back(multistrikeMultiplier(increment, c));
    r.averageHit = chainAttacks > 0 ? chainDamage / chainAttacks / (r.hitsPerCast * r.tangles) : 0.0;
    r.hitDps = r.dps;
    mercuryBaptism();
    // Every hit of every stage rolls for ailments.
    const double chainHitsPerSecond = chainTime > 0 ? chainHits / chainTime : 0.0;
    addDeterioration(plain.damage > 0 ? r.hitDps * plain.erosion / plain.damage : 0.0, chainHitsPerSecond * projectiles * r.tangles);
    addAilments(chainHitsPerSecond * projectiles * r.tangles, flat, r.hitsPerCast / projectiles);
    r.breakdown.add("DPS", std::format("combo of {} casts, {:.2f} attacks/s, {:.2f} hits/s, total {:.4g}",
                                       len, r.castsPerSecond, chainHitsPerSecond, r.dps));
    fillSheet();   // Combo skills have a Sheet as other attacks do
    return r;
}

void CalcContext::attackRate() {
    attacksPerSecond = r.castsPerSecond;   // outside Multistrike
    // "The supported skill's Attack Speed is fixed at 3" (Marked Rain of Arrows: Rainfall, owner 2026-12-04): that many
    // attacks a second, whatever the Attack Speed bonuses.
    if (const double fixed = base("AttackSpeedFixed"); fixed > 0.0) {
        attacksPerSecond = r.castsPerSecond = fixed;
        r.breakdown.add("Speed", std::format("Attack Speed fixed at {:g}", fixed));
    }
    // Escapist's bombs: each bomb is a use of the skill, at the throwing rate in place of the attack rate (owner,
    // 2026-11-07). Multistrike repeats the throw, and the repeats' bombs take the chain's damage increment like
    // any Multistrike (owner's dummy test, 2026-11-07).
    if (throwsBombs) {
        const double throws = bombThrowsPerSecond(ctx), perThrow = bombsPerThrow(ctx);
        const auto [spare, spareDamage] = spareBombs(ctx);
        // A Spare Bomb is a use at its damage factor: counted as that share of a use (its ailments too, ASSUMED).
        attacksPerSecond = throws * perThrow * (1.0 + spare * spareDamage);
        r.breakdown.add("Speed", std::format("Bombs: {:.3f} throws a second x {:.2f} bombs = {:.3f} bombs a second, each a use of the skill",
                                             throws, perThrow, throws * perThrow));
        if (spare > 0.0)
            r.breakdown.add("Speed", std::format("Spare Bombs: {:.3f} per bomb ({:.1f}% crit), at x{:.2f} damage: {:.3f} uses' worth a second",
                                                 spare, bombCritChance * 100.0, spareDamage, attacksPerSecond));
    }
    // Triggered casts of the main skill (owner, 2026-12-04: they reach attacks too): each a full attack beside your own.
    // ASSUMED: Multistrike repeats them as it does yours.
    // Not cast by hand (its slot's box): the triggered attacks alone.
    if (s.neverByHand)
        attacksPerSecond = r.multistrikeAttacks > 0.0 ? std::min(kMaxActionsPerSecond, triggeredMainCasts(false)) * msTime / r.multistrikeAttacks : 0.0;
    else if (const double own = attacksPerSecond * r.multistrikeAttacks / msTime; own > 0.0)
        if (const double triggered = triggeredMainCasts(false); triggered > 0.0)
            attacksPerSecond *= std::min(kMaxActionsPerSecond, own + triggered) / own;
    r.castsPerSecond = attacksPerSecond * r.multistrikeAttacks / msTime;
    // An attack only a trigger casts (a Focus strike, Build.cpp): the trigger's rate, whatever the Attack Speed.
    if (const auto rate = build.config.var("triggered casts per second")) {
        r.castsPerSecond = std::min(kMaxActionsPerSecond, *rate);
        // The damage below reads the attack rate: the trigger's (Rhythm, owner 2026-11-11: never attacked by hand).
        if (r.multistrikeAttacks > 0.0) attacksPerSecond = r.castsPerSecond * msTime / r.multistrikeAttacks;
        r.breakdown.add("Speed", std::format("Cast only by its trigger: {:.3g} a second", r.castsPerSecond));
    }
    // ASSUMED: each Shadow hits once a use. A triggered skill's Shadows come on its triggers, not at its Attack Speed.
    r.shadowHitsPerSecond = shadowCount * r.castsPerSecond;
    // Mirage (owner): the Shadows alone attack once per interval, shortened by the skill's Attack Speed bonuses.
    // ASSUMED: Multistrike does not repeat these attacks.
    if (const Mod* mi = db.findOverride("MirageInterval", ctx); mi && mi->value > 0.0 && shadowShare > 0.0 &&
                                                                  attacksPerSecond > 0.0) {
        const double rate = (1.0 + db.sum(ModType::Increased, {"AttackSpeed", "Speed"}, ctx) / 100.0) *
                            db.more({"AttackSpeed", "Speed"}, ctx) / mi->value;
        const double perAttack = rate / (attacksPerSecond * r.multistrikeAttacks / msTime);
        mirage = 1.0 + perAttack * shadowShare;
        mirageHits = 1.0 + perAttack * shadowCount / (1.0 + shadowCount);
        r.shadowHitsPerSecond += rate * shadowCount;   // Thunder Spike: Numb rolls on these too (owner's clip, 2026-11-10)
        r.breakdown.add("Shadows", std::format("Mirage: the Shadows attack alone {:.3f} times/s: x{:.3f} damage", rate, mirage));
    }
    // Nether King's Shadow Strike effect: each Attack Mobility cast triggers the main Shadow Strike skill (full
    // casts, owner). ASSUMED: Multistrike does not repeat them. Not cast by hand, triggeredMainCasts counts them; cast only by
    // a trigger's rate, that rate is what it is.
    if (const double triggers = base("MobilityShadowTriggers");
        triggers > 0.0 && mobilityInterval > 0.0 && !s.neverByHand && !build.config.var("triggered casts per second") && cfg.flag("used attack mobility skill recently") && attacksPerSecond > 0.0) {
        const double extra = triggers / mobilityInterval / (attacksPerSecond * r.multistrikeAttacks / msTime);
        mirage += extra;
        mirageHits += extra;
        r.breakdown.add("Speed", std::format("Each Attack Mobility cast triggers {:g} casts: +{:.3f} casts/s", triggers,
                                             triggers / mobilityInterval));
    }
    dpsAt100 =
        plain.damage * r.hitsPerCast * attacksPerSecond * msDamage / msTime * r.tangles * mirage;
}

// Multi-part attacks (e.g. Ice Shot's lances and explosion) each get their own DPS; whether a
// part hits the main target depends on the situation, so each can be excluded from the total.
void CalcContext::attackParts() {
    std::vector<MainSkill::AttackComponent> parts = s.attackComponents;
    if (parts.empty()) parts.push_back({"hit", 100.0});
    // Slash-Strike (tlidb manual): each cast is a Sweep Slash, or a Steep Strike at the Steep Strike chance (Icy
    // Blade's Explosion is part of the Steep Strike). Whirlwind (owner) sweeps every round, and the round at max,
    // where it spends its stacks, also has the chance of a Steep Strike.
    const bool slashStrike = s.tags & bit(SkillTag::SlashStrike);
    // "For every +6% Steep Strike chance" (Blazing Sun) counts the skill's chance, above 100% too; Config can set it.
    if (!cfg.var("steep strike chance")) cfg.vars["steep strike chance"] = std::max(0.0, base("SteepStrikeChance"));
    // A Steep Strike attempt makes the next cast a Steep Strike whatever the chance: Icy Blade gains one when a hit
    // lands on a Frozen enemy (ASSUMED: every cast hits, so the attempt's chance is the share of casts it turns).
    const double attempt = cfg.flag("frozen") ? std::clamp(base("SteepStrikeAttemptOnFrozen") / 100.0, 0.0, 1.0) : 0.0;
    const double fromChance =
        base("NoSteepStrikeChance") > 0 ? 0.0 : std::clamp(base("SteepStrikeChance") / 100.0, 0.0, 1.0);
    const double steepChance = base("NoSteepStrike") > 0 ? 0.0
                               : msSteepShare >= 0.0 ? msSteepShare   // Thunder Slash's Steep Strikes from Multistrikes
                                                     : attempt + (1.0 - attempt) * fromChance;
    const double steepShare = spendsChannel ? steepChance / channelRounds : steepChance;
    const double sweepShare = spendsChannel ? 1.0 : 1.0 - steepChance;
    if (slashStrike)
        r.breakdown.add("DPS", std::format("Slash-Strike: {:.0f}% Steep Strike chance, {:.3g} Steep Strikes per cast",
                                           steepChance * 100.0, steepShare));
    // Channelled attacks released at max (owner): Inexhaustible Barrage, Savage Charge and Charged Pummel channel
    // their rounds, release, and start again. ASSUMED: the release takes one attack, so a cycle is (max - Min)
    // rounds + 1. Savage Charge's Charge hits every round and its Savage Strike on release; Barrage drops 1 wave
    // plus one per stack on release, each wave 1 projectile plus Projectile Quantity (ASSUMED all hit the dummy);
    // Charged Pummel deals nothing while channelling, its Pummel on release.
    static const std::set<std::string> kReleased = {"Inexhaustible Barrage", "Savage Charge", "Charged Pummel"};
    const bool released = channelled && kReleased.contains(s.name);
    const double cycleAttacks = released ? channelRounds + 1.0 : 1.0;
    const double releaseStacks = cfg.varOr("channeled stacks", maxChannel);
    // Inexhaustible Barrage's waves land on the release, one by one on the Dummy (the Barrage rule, owner 2026-12-02).
    if (released && r.barrageWaves.fixed >= 1.0) {
        r.barrageWaves.releaseEvery = cycleAttacks;
        r.barrageWaves.gap = flagSet("BarrageWavesTogether") ? 0.0 : waveGap();
    }
    // Demolisher Charge: consumed at the start of a cast or channel when there is one; a channel that started
    // without one consumes it on release if it has come back by then (owner). "When consuming Demolisher Charge"
    // bonuses apply to the share of casts (or releases) that consume one.
    double demoShare = 0.0, demoScale = 1.0;
    if (const double interval = base("DemolisherInterval"); interval > 0.0 && attacksPerSecond > 0.0) {
        const double restore = interval / demolisherSpeed();
        r.demolisherEvery = restore;
        demoShare = demolisherShare(restore, cycleAttacks / attacksPerSecond, released);
        Config demoCfg = cfg;
        demoCfg.flags["consuming demolisher charge"] = true;
        EvalContext demoCtx = ctx;
        demoCtx.config = &demoCfg;
        demoScale = (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, demoCtx) / 100.0) /
                    (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, ctx) / 100.0) *
                    db.more({"Damage", "HitDamage"}, demoCtx) / db.more({"Damage", "HitDamage"}, ctx);
        r.breakdown.add("DPS", std::format("Demolisher Charge every {:.2f} s: consumed by {:.0f}% of {}, hits x{:.3f} then",
                                           restore, demoShare * 100.0, released ? "releases" : "casts", demoScale));
    }
    const double charged = (1.0 - demoShare + demoShare * demoScale) * sentryDemolisher(attacksPerSecond);   // a consuming hit's average factor
    auto partShare = [&](const std::string& name) {
        if (released) {
            if (name == "charge") return channelRounds / cycleAttacks;
            if (name == "savage strike") return charged / cycleAttacks;
            if (name == "inexhaustible barrage")
                return barrageWaves * (1.0 + std::max(0.0, base("ProjectileQuantity"))) / cycleAttacks;
            if (name == "pummel")
                return (1.0 - demoShare + demoShare * demoScale *
                                              (1.0 + base("PummelDemolisherDamage") / 100.0 * releaseStacks)) /
                       cycleAttacks;
            // The Electric Field only comes with a charge (owner): one tick every 0.3 s for 2 s + 0.2 s per stack.
            if (name == "electric field")
                return demoShare * (kElectricFieldSeconds + kElectricFieldPerStack * releaseStacks) /
                       kElectricFieldTick / cycleAttacks;
            return 1.0 / cycleAttacks;
        }
        // Ghost Blade's Explosion: on each attack at the chain's max Multistrike Count (msTime attacks' time).
        // Unbroken: none.
        if (name == s.chainEndComponent) return flagSet("SentryUnbroken") ? 0.0 : charged * msAtMax / msDamage;
        // Groundshaker's card (owner, 2026-12-04): the fissure expands, and deals its 1135% again at its max, only when a
        // cast consumes a Demolisher Charge. ASSUMED: the dummy is within Wrathful Vault's 8 m, so a jump consumes one.
        if (name == "fissure secondary damage") return demoShare * demoScale * sentryDemolisher(attacksPerSecond);
        if (!slashStrike) return charged;
        if (name == "sweep slash") return sweepShare * charged;
        if (name == "steep strike" || name == "explosion") return steepShare * charged;
        return charged;
    };
    if (released)
        r.breakdown.add("Channelling", std::format("released every {:g} attacks at {:g} stacks", cycleAttacks, releaseStacks));
    // Each form's own additional damage (owner): "+X% additional Steep Strike Damage" on the Steep Strike and its
    // explosions, "Sweep Slash Damage" on the Sweep Slash; Hidden Edge adds per 1% of Steep Strike chance, uncapped.
    // Rampage: N% of the Skill Area bonuses as additional Steep Strike Damage. ASSUMED: N% of the summed increased
    // Skill Area is one additional bonus and N% of each additional Skill Area line is another (they multiply).
    double rampage = 1.0;
    if (const double share = base("SkillAreaToSteepStrike") / 100.0; share > 0.0) {
        rampage = 1.0 + share * db.sum(ModType::Increased, {"SkillArea"}, ctx) / 100.0;
        for (const auto& c : db.contributions(ModType::Additional, {"SkillArea"}, ctx)) rampage *= 1.0 + share * c.value / 100.0;
        r.breakdown.add("Rampage", std::format("{:g}% of Skill Area: x{:.3f} Steep Strike damage", share * 100.0, rampage));
    }
    const double steepScale = db.more({"SteepStrikeDamage"}, ctx) * rampage *
                              (1.0 + base("SteepStrikeDamagePerChance") / 100.0 * std::max(0.0, base("SteepStrikeChance")));
    const double sweepScale = db.more({"SweepSlashDamage"}, ctx);
    // Prestige: additional damage on the Explosion per 1% of the Sentry's Multistrike chance, up to its cap.
    double detonation = 1.0;
    for (const Mod& m : db.mods())
        if (m.stat == "DetonationDamagePerChance" && db.applies(m, ctx))
            detonation += m.value / 100.0 * std::min(msChance * 100.0, std::stod(m.group));
    auto partScale = [&](const std::string& name) {
        if (name == s.chainEndComponent) return detonation;
        if (!slashStrike) return 1.0;
        if (name == "steep strike" || name == "explosion") return steepScale;
        if (name == "sweep slash") return sweepScale;
        return 1.0;
    };
    double includedPct = 0.0;
    for (const auto& part : parts) {
        const bool included = !cfg.flag("exclude " + part.name);
        const double share = partShare(part.name) * part.hits * (part.name == s.projectiles.component ? partProjectileHits : 1.0);
        const double scale = partScale(part.name);
        const double dps = dpsAt100 * part.weaponDamagePct / 100.0 * share * scale;
        r.components.push_back({part.name, dps, included});
        r.breakdown.add("DPS", std::format("{}: {:.0f}% weapon damage{}{}, {:.4g} DPS{}", part.name, part.weaponDamagePct,
                                           share != 1.0 ? std::format(" x{:.3g}", share) : "",
                                           scale != 1.0 ? std::format(", x{:.3f} additional for this form", scale) : "", dps,
                                           included ? "" : " (excluded)"));
        if (included) {
            r.dps += dps;
            includedPct += part.weaponDamagePct * share * scale;
            includedHits += share;
        }
    }
    r.averageHit = plain.damage * includedPct / 100.0;
    r.hitDps = r.dps;
}

// Mercury Baptism (tlidb hover): inside Realm of Mercury it records X% of the non-Channeled Attack Elemental Hit
// Damage dealt and deals it as True Damage every 0.5 s, so X% of that damage while Realm is up. Combo skills too
// (owner, 2026-11-23: Legolas_V2's Gale Slash clip shows its purple numbers every 0.5 s).
void CalcContext::mercuryBaptism() {
    if (const double record = base("BaptismRecord"); record > 0.0 && r.realmUptime > 0.0 && plain.damage > 0.0 &&
                                                     !(s.tags & bit(SkillTag::Channeled))) {
        const double elementalDps = r.hitDps * plain.elemental / plain.damage;
        r.baptismDps = elementalDps * record / 100.0 * r.realmUptime;
        r.dps += r.baptismDps;
        r.breakdown.add("Mercury Baptism", std::format("{:g}% of {:.4g} Elemental hit DPS, Realm up {:.0f}%: {:.4g} True DPS",
                                                       record, elementalDps, r.realmUptime * 100.0, r.baptismDps));
    }
}

void CalcContext::attackResults() {
    mercuryBaptism();
    addDeterioration(plain.damage > 0 ? r.hitDps * plain.erosion / plain.damage : 0.0,
                     r.castsPerSecond * projectiles * r.tangles);

    // Every included part's hit rolls for ailments (a Slash-Strike form only when it is cast).
    addAilments(r.castsPerSecond * projectiles * r.tangles * includedHits * mirageHits, flat, r.hitsPerCast / projectiles);

    addTurbulence();
    addIllOmen();
    addDepravity();   // IllOmen.cpp
    r.breakdown.add("DPS", std::format("{:.2f} attacks/s, hits {:.4g}, total {:.4g}", r.castsPerSecond, r.hitDps, r.dps));
    fillSheet();
}

} // namespace tob::calc
