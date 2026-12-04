// The character sheet: the totals the in-game sheet shows, each with every source behind it.
// Steps of CalcContext::run (SkillDps.cpp), in its order; CalcContext.h holds what they share.

#include "CalcContext.h"
#include "DpsOnly.h"

namespace tob::calc {

// A spell's damage ranges as the sheet shows them ("Total Spell Damage", "Lightning Spell Damage"): its base and added
// damage, per hit, with the skill level and main stat, then each type it ends as (conversion and gains) with the bonuses
// and additional bonuses of every type that portion has been, and its additional Min / Max Damage. Before crit and the
// enemy, as the attacks' ranges.
TOB_NOINLINE void CalcContext::spellSheetRanges() {
    r.sheetRanges = {};
    if (trinity > 0.0) return;   // one element a hit, not a range of each
    const double lo = s.baseMin * perHitBase + addedMin, hi = s.baseMax * perHitBase + addedMax;
    const double common = skillLevelDamageMultiplier(s.level) * (1.0 + mainStatPerPoint * mainStat / 100.0);
    DamageByType unit{};
    unit[index(s.damageType)] = {1.0, 1.0};
    for (const DamagePortion& p : withGained(applyConversions(unit, conversions))) {
        EvalContext hc = ctx;
        hc.damageTypes = p.history;
        const double scale = p.damage.min * common * (1.0 + db.sum(ModType::Increased, {"Damage", "HitDamage"}, hc) / 100.0) *
                             db.more({"Damage", "HitDamage"}, hc);
        const double pLo = lo * scale * db.more({"MinDamage"}, hitCtx);
        DamageRange& d = r.sheetRanges[index(p.type)];
        d.min += pLo;
        d.max += std::max(pLo, hi * scale * db.more({"MaxDamage"}, hitCtx));
    }
}

// --- Character sheet: the totals the in-game sheet shows, each with every source behind it -------------
// Filled from the same sums the DPS uses (with the engine's buffs and debuffs), for the main skill. Called at
// both exits, once crit and speed are known.
TOB_NOINLINE void CalcContext::fillSheet() {
    if (tDpsOnly) return;   // DpsOnly.h
    // Groups and order as the in-game sheet's tabs (owner's screenshots, 2026-10-26): Overall, Damage, Defense,
    // Other; then what the engine uses that the sheet does not show.
    const bool spell = (s.tags & bit(SkillTag::Spell)) != 0;
    const std::string kind = spell ? "Spell" : "Attack";
    const char* speedStat = spell ? "CastSpeed" : "AttackSpeed";
    const std::string speedName = spell ? "Cast Speed" : "Attack Speed";
    auto typedCtx = [&](DamageType t) {
        EvalContext c = ctx;
        c.damageTypes = bit(t);
        return c;
    };
    const EvalContext typed = typedCtx(s.damageType);
    // The damage types the skill deals: its own, converted to and gained as.
    std::vector<DamageType> types{s.damageType};
    auto addType = [&types](DamageType t) {
        if (std::find(types.begin(), types.end(), t) == types.end()) types.push_back(t);
    };
    for (const Conversion& c : conversions) addType(c.to);
    for (const Mod& m : db.mods())
        if (m.stat == "GainAs" && db.applies(m, ctx))
            if (const auto to = damageTypeMaskFromString(m.group.substr(m.group.find('>') + 1)))
                for (DamageType t : kAllDamageTypeList)
                    if (*to == bit(t)) addType(t);

    using Filter = std::function<bool(const Mod&)>;
    const Filter generic = [](const Mod& m) { return m.damageTypes == 0; };
    auto ofType = [](DamageType t) -> Filter { return [t](const Mod& m) { return (m.damageTypes & bit(t)) != 0; }; };
    auto num = [](double v, int decimals) { return std::format("{:.{}f}", v, decimals); };
    // Like the sheet: "534%", "119883%", "17.5%".
    auto pctText = [](double v) { return std::abs(v) >= 1000.0 ? std::format("{:.0f}%", v) : std::format("{:.4g}%", v); };
    // Like the sheet's damage ranges: "20.3M".
    auto compact = [](double v) {
        static const std::pair<double, const char*> kUnits[] = {{1e12, "T"}, {1e9, "B"}, {1e6, "M"}, {1e3, "K"}};
        for (const auto& [unit, suffix] : kUnits)
            if (std::abs(v) >= unit) return std::format("{:.1f}{}", v / unit, suffix);
        return std::format("{:.0f}", v);
    };
    auto add = [&](const std::string& group, const std::string& name, const std::string& value) -> SheetStat& {
        r.sheet.push_back({group, name, value, {}});
        return r.sheet.back();
    };
    SheetRows w{r.sheet};   // the sections in functions of their own (below)
    // Lists the sources and returns the total of their values (Base and Increased add).
    auto sources = [&](SheetStat& row, ModType type, std::initializer_list<std::string_view> stats, const EvalContext& c,
                       bool percent, const Filter& only = {}) {
        double total = 0.0;
        for (const auto& x : db.contributions(type, stats, c)) {
            if (only && !only(*x.mod)) continue;
            total += x.value;
            std::string v = type == ModType::Increased ? std::format("{:+.4g}%", x.value)
                            : type == ModType::Base     ? (percent ? std::format("{:+.4g}%", x.value) : std::format("{:+.4g}", x.value))
                                                        : std::format("{:+.4g}% additional", x.value);
            // Sources that add up before multiplying (a special bucket like Tangle Damage Enhancement, or one line's
            // parts) name their bucket, so a subtotal adds them instead of multiplying (ModDB::more).
            if ((type == ModType::Additional || type == ModType::Bucket) && !x.mod->group.empty() &&
                !(x.mod->per && x.mod->per->multiplies))
                v += " (" + x.mod->group + ")";
            row.sources.push_back({x.mod->source, std::move(v)});
        }
        return total;
    };
    // A percentage the sheet shows as one bonus: the sum of its Increased (or Base) sources.
    auto bonusRow = [&](const std::string& group, const std::string& name, ModType type,
                        std::initializer_list<std::string_view> stats, const EvalContext& c, const Filter& only = {}) {
        SheetStat& row = add(group, name, "");
        row.value = pctText(sources(row, type, stats, c, true, only));
    };
    // An additional bonus: the product of its Additional and Bucket sources, shown as a percentage like the sheet.
    auto additionalRow = [&](const std::string& group, const std::string& name, std::initializer_list<std::string_view> stats,
                             const EvalContext& c, const Filter& only = {}) {
        SheetStat& row = add(group, name, pctText((db.more(stats, c, only) - 1.0) * 100.0));
        sources(row, ModType::Additional, stats, c, true, only);
        sources(row, ModType::Bucket, stats, c, true, only);
    };

    // Overall.
    add("Overall", kind + " DPS", std::format("{:.4g}", r.dps));
    add("Overall", "Main skill", std::format("{} (level {})", s.name, s.level));
    for (const std::string& a : s.mainStats) {   // only the skill's own main stats add damage
        SheetStat& row = add("Overall", a, num(attribute(a), 0));
        sources(row, ModType::Base, {a}, ctx, false);
        sources(row, ModType::Increased, {a}, ctx, false);
    }
    const std::size_t firstOptional = r.sheet.size();

    // Damage.
    bonusRow("Damage", "Damage Bonus", ModType::Increased, {"Damage", "HitDamage"}, typed, generic);
    // Every damage type, not only the skill's own (Law of Trinity hits with each element); rows at 0 are left out below.
    for (DamageType t : kAllDamageTypeList)
        bonusRow("Damage", std::format("{} Damage Bonus", toString(t)), ModType::Increased, {"Damage", "HitDamage"},
                 typedCtx(t), ofType(t));
    additionalRow("Damage", "Additional Damage Bonus", {"Damage", "HitDamage"}, typed, generic);
    // The main stats' +0.5% a point is on this row (owner's sheet, 2026-11-22: 33% at 0 Strength and Dexterity, 47% at 10
    // each for Gale Slash: 1.33 x 1.10).
    if (const double points = mainStatPoints(s.mainStats); points > 0.0 && mainStatPerPoint > 0.0) {
        SheetStat& row = r.sheet.back();
        const double main = 1.0 + mainStatPerPoint * points / 100.0;
        row.value = pctText((db.more({"Damage", "HitDamage"}, typed, generic) * main - 1.0) * 100.0);
        row.sources.push_back({std::format("Main stats ({:.0f})", points), std::format("+{:g}% additional", (main - 1.0) * 100.0)});
    }
    for (DamageType t : kAllDamageTypeList) {
        additionalRow("Damage", std::format("Additional {} Damage", toString(t)), {"Damage", "HitDamage"}, typedCtx(t), ofType(t));
        // Law of Trinity's 5x is on the sheet's Elemental rows (owner's sheet, 2026-10-31: Trinity's +20% and Mystic
        // Mercury's +25% read +650%).
        if (trinity > 0.0 && t != DamageType::Physical && t != DamageType::Erosion) {
            SheetStat& row = r.sheet.back();
            row.value = pctText((db.more({"Damage", "HitDamage"}, typedCtx(t), ofType(t)) * trinity - 1.0) * 100.0);
            row.sources.push_back({"Law of Trinity", std::format("x{:g}", trinity)});
        }
    }
    if (spell && !(s.tags & bit(SkillTag::Attack))) {
        // As the game's sheet: the whole hit, then each type it deals (Killer_Sage_forking's sheet, 2026-11-11).
        spellSheetRanges();
        double totalLo = 0.0, totalHi = 0.0;
        for (const DamageRange& d : r.sheetRanges) {
            totalLo += d.min;
            totalHi += d.max;
        }
        if (totalHi > 0.0) {
            const char* note = "before crit and the enemy, with bonuses and additional bonuses";
            add("Damage", "Total Spell Damage", std::format("{} - {}", compact(totalLo), compact(totalHi))).sources.push_back({"One hit", note});
            for (DamageType t : kAllDamageTypeList)
                if (const DamageRange& d = r.sheetRanges[index(t)]; d.max > 0.0)
                    add("Damage", std::format("{} Spell Damage", toString(t)), std::format("{} - {}", compact(d.min), compact(d.max)))
                        .sources.push_back({"One hit", note});
        }
    }
    if (s.tags & bit(SkillTag::Attack))
        for (DamageType t : kAllDamageTypeList) {
            const DamageRange& d = r.sheetRanges[index(t)];
            if (d.max <= 0.0) continue;
            // "You can only deal Cold Damage" (Extreme Coldness): the game's sheet leaves out the types that are lost
            // (owner's sheet, 2026-11-22: a 178 Physical sword shows Main-Hand Cold only).
            if (std::ranges::any_of(db.mods(), [&](const Mod& m) {
                    if (m.stat != "OnlyDealDamage" || !db.applies(m, ctx)) return false;
                    const auto only = damageTypeMaskFromString(m.group);
                    return only && !(bit(t) & *only);
                }))
                continue;
            SheetStat& row = add("Damage", std::format("{} Damage", toString(t)),
                                 std::format("{} - {}", compact(d.min), compact(d.max)));
            row.sources.push_back({"Main hand, at 100% weapon damage, with bonuses and additional bonuses", "before crit and the enemy"});
        }
    {
        SheetStat& row = add("Damage", "Projectile Quantity Bonus", "");
        row.value = num(sources(row, ModType::Base, {"ProjectileQuantity"}, ctx, false), 0);
    }
    {
        // The character's speed, as the game's sheet shows it: without the time spent on Mobility casts.
        // A triggered skill's sheet shows its hand-cast speed, not the trigger's rate (Mia's sheet, 2026-10-29).
        const double shown = triggerTiming ? std::min(kMaxActionsPerSecond, s.baseCastSpeed * (1.0 + castInc / 100.0) * castMore)
                             : (loopShare > 0.0 ? r.castsPerSecond / loopShare : r.castsPerSecond) * jumpFrameScale;
        SheetStat& row = add("Damage", spell ? "Spells cast per second" : "Attacks per second", num(shown, 2) + " /s");
        if (spell) row.sources.push_back({"Skill base", num(s.baseCastSpeed, 3) + " /s"});
        if (triggerTiming) row.sources.push_back({"Cast by Immolating World's trigger instead", num(r.castsPerSecond, 2) + " /s"});
        if (loopShare < 1.0)
            row.sources.push_back({"Time left after Mobility casts and channels", num(loopShare * 100.0, 1) + "%"});
        if (jumpFrameScale != 1.0 && !triggerTiming)
            row.sources.push_back({"Wrathful Vault's jumps in whole frames", num(shown / jumpFrameScale, 2) + " /s"});
    }
    // As the game's sheet: before Gale Slash's Mobility falloff (owner's shots, 2026-11-20); its speed row shows it.
    bonusRow("Damage", speedName + " Bonus", ModType::Increased, {speedStat, "Speed"}, ctx);
    additionalRow("Damage", speedName + " Additional Bonus", {speedStat, "Speed"}, ctx);
    if (s.tags & bit(SkillTag::Attack)) sheetMultistrike(w);
    {
        // Past the cap the game's sheet shows both: "100% (107%)" (as Vendetta's row).
        const bool over = r.critChanceUncapped > constants::kMaxCritChance && !flagSet("GuaranteedCrit") && !flagSet("CannotCrit");
        SheetStat& row = add("Damage", kind + " Critical Strike Chance",
                             num(r.critChance * 100.0, 2) + "%" + (over ? " (" + num(r.critChanceUncapped * 100.0, 2) + "%)" : ""));
        if (spell) row.sources.push_back({"Skill base rating", num(kBaseSpellCritRating, 0)});
        sources(row, ModType::Base, {"CritRating"}, ctx, false);
    }
    {
        SheetStat& row = add("Damage", kind + " Critical Strike Rating Bonus", "");
        row.value = pctText(sources(row, ModType::Increased, {"CritRating"}, ctx, true));
        sources(row, ModType::Additional, {"CritRating"}, ctx, true);
    }
    {
        SheetStat& row = add("Damage", kind + " Critical Strike Damage", num(r.critMultiplier * 100.0, 0) + "%");
        row.sources.push_back({"Base", num(100.0 + kBaseCritDamagePct, 0) + "%"});
        sources(row, ModType::Base, {"CritDamage"}, ctx, true);
        sources(row, ModType::Additional, {"CritHitDamage"}, ctx, true);
    }
    for (DamageType t : kAllDamageTypeList)
        if (t != DamageType::Physical)
            bonusRow("Damage", std::format("{} Penetration", toString(t)), ModType::Base, {"Penetration"}, typedCtx(t));
    bonusRow("Damage", "Armor DMG Mitigation Penetration", ModType::Base, {"ArmorPenetration"}, typed);
    bonusRow("Damage", "Double Damage Chance", ModType::Base, {"DoubleDamageChance"}, ctx);
    bonusRow("Damage", "Triple Damage Chance", ModType::Base, {"TripleDamageChance"}, ctx);   // rolled before Double Damage
    if (s.tags & bit(SkillTag::SlashStrike))
        bonusRow("Damage", "Steep Strike Chance", ModType::Base, {"SteepStrikeChance"}, ctx);
    {
        // Effects of the build's auras and curses, whichever skill they are on.
        EvalContext any = ctx;
        any.skillTags = ~TagMask{0};
        bonusRow("Damage", "Aura Effect", ModType::Increased, {"AuraEffect"}, any);
        bonusRow("Damage", "Curse Effect", ModType::Increased, {"CurseEffect"}, any);
    }
    if (s.tags & bit(SkillTag::Projectile))
        bonusRow("Damage", "Projectile Speed", ModType::Increased, {"ProjectileSpeed"}, ctx);
    if (flagSet("InflictFrostbite") || cfg.flag("frostbitten")) {
        // The sheet shows the uncapped total (owner); 120 still applies in combat.
        SheetStat& row = add("Damage", "Max Frostbite Rating", num(kBaseFrostbiteRating + base("FrostbiteRating"), 0));
        row.sources.push_back({"Base", num(kBaseFrostbiteRating, 0)});
        sources(row, ModType::Base, {"FrostbiteRating"}, ctx, false);
    }
    if (tangled) {
        SheetStat& row = add("Damage", "Max Tangle Quantity", num(r.tangles, 0));
        row.sources.push_back({"Base", num(kBaseMaxTangles, 0)});
        sources(row, ModType::Base, {"MaxTangle"}, ctx, false);
        // As tangleCount reads it: no limit with I Am the Ultimate One or on minions.
        if (!build.tanglesAlwaysAttach && !(flagSet("TangleOnMinions") && cfg.flag("has minions"))) {
            SheetStat& attach = add("Damage", "Additional Tangle Attach Quantity", "");
            attach.value = num(sources(attach, ModType::Base, {"TangleAttach"}, ctx, false), 0);
        }
    }

    // Defense and Other: only what a damage line reads.
    bool readsBlock = false, readsSealedMana = false;
    for (const Mod& m : db.mods())
        if (m.per && db.applies(m, ctx)) {
            readsBlock = readsBlock || m.per->var.find("block chance") != std::string::npos;
            readsSealedMana = readsSealedMana || m.per->var.find("sealed mana") != std::string::npos;
        }
    if (readsBlock) {
        bonusRow("Defense", "Attack Block Chance", ModType::Base, {"AttackBlock"}, ctx);
        bonusRow("Defense", "Spell Block Chance", ModType::Base, {"SpellBlock"}, ctx);
    }
    sheetAdventure(w, readsSealedMana);
    sheetBattle(w);

    // Immolating World's trigger (Mia's dummy runs, 2026-10-29): its interval in frames, and how far the character's
    // own total Cast Speed is from the breakpoints either side. Frames for hand casts and attacks are untested.
    if (triggerTiming) {
        const BlessingTriggerTiming& t = *triggerTiming;
        const double perFrame = t.timer * kFramesPerSecond;   // frames = perFrame / speed, to the nearest frame
        SheetStat& row = add("Immolating World trigger", "Trigger interval",
                             std::format("{:.3f} s ({:g} frames), {:.2f} /s", t.frames / kFramesPerSecond, t.frames,
                                         r.castsPerSecond));
        row.sources.push_back({"Timer", std::format("{:g} s", t.timer)});
        row.sources.push_back({"Your total Cast Speed (supports' Cast Speed does not count)", std::format("x{:.3f}", t.speed)});
        row.sources.push_back({"Raw interval", std::format("{:.3f} s = {:.2f} frames", t.interval, t.interval * kFramesPerSecond)});
        row.sources.push_back({"Rounded to the nearest frame", std::format("{:g} frames of 1/{} s", t.frames, kFramesPerSecond)});
        SheetStat& next = add("Immolating World trigger", "Next breakpoint", "");
        if (t.frames <= 1.0) {
            next.value = "none (1 frame, the fastest)";
        } else {
            const double needed = perFrame / (t.frames - 0.5);
            const double incNeeded = (needed / triggerMore - 1.0) * 100.0 - triggerInc;
            next.value = std::format("x{:.3f} total Cast Speed (+{:.1f}%): {:g} frames, {:.2f} /s", needed,
                                     (needed / t.speed - 1.0) * 100.0, t.frames - 1.0,
                                     std::min(kMaxActionsPerSecond, kFramesPerSecond / (t.frames - 1.0)));
            next.sources.push_back({"As Cast Speed Bonus, with your additional unchanged", std::format("{:+.1f}%", incNeeded)});
        }
        const double below = perFrame / (t.frames + 0.5);
        next.sources.push_back({std::format("Below x{:.3f} it drops to {:g} frames", below, t.frames + 1.0),
                                std::format("{:.2f} /s, {:.1f}% Cast Speed to spare", kFramesPerSecond / (t.frames + 1.0),
                                            (t.speed / below - 1.0) * 100.0)});
    }

    // Used by the engine, not on the in-game sheet.
    const std::string engineOnly = "Not on the in-game sheet";
    additionalRow(engineOnly, "Enemy damage taken", {"DamageTaken", "HitDamageTaken"}, typed);
    if (!db.contributions(ModType::Additional, {"CritDamageTaken"}, ctx).empty())
        additionalRow(engineOnly, "Enemy Critical Strike Damage taken", {"CritDamageTaken"}, typed);
    if (!db.contributions(ModType::Additional, {"DotDamageTaken"}, ctx).empty())
        additionalRow(engineOnly, "Enemy Damage over Time taken", {"DotDamageTaken"}, typed);
    if (flagSet("InflictFrostbite") || cfg.flag("frostbitten"))
        bonusRow(engineOnly, "Frostbite Effect", ModType::Increased, {"FrostbiteEffect"}, typed);
    sheetEngineOnly(w, engineOnly);
    if (tenacity > 0) {
        SheetStat& row = add(engineOnly, "Max Tenacity Blessing", num(fixedMax ? fixedMax->value : maxTenacity + base("AdditionalTenacityBlessing"), 0));
        row.sources.push_back({"Base", num(kBaseMaxBlessings, 0)});
        sources(row, ModType::Base, {"MaxTenacityBlessing", "AdditionalTenacityBlessing"}, ctx, false);
    }
    if (focus > 0) {
        SheetStat& row = add(engineOnly, "Max Focus Blessing", num(fixedMax ? fixedMax->value : maxFocus + base("AdditionalFocusBlessing"), 0));
        row.sources.push_back({"Base", num(kBaseMaxBlessings, 0)});
        sources(row, ModType::Base, {"MaxFocusBlessing", "AdditionalFocusBlessing"}, ctx, false);
        if (flagSet("TenacityMaxBonusToFocus") && tenacityBonus != 0)
            row.sources.push_back({"Tenacity Blessing's max stack bonuses", num(tenacityBonus, 0)});
        if (flagSet("BiggestMaxBonusToFocus") && std::max(agilityBonus, tenacityBonus) != 0)
            row.sources.push_back({"The bigger of Agility's and Tenacity's max stack bonuses",
                                   num(std::max(agilityBonus, tenacityBonus), 0)});
    }
    if (agility > 0) {
        SheetStat& row = add(engineOnly, "Max Agility Blessing", num(fixedMax ? fixedMax->value : maxAgility + base("AdditionalAgilityBlessing"), 0));
        row.sources.push_back({"Base", num(kBaseMaxBlessings, 0)});
        sources(row, ModType::Base, {"MaxAgilityBlessing", "AdditionalAgilityBlessing"}, ctx, false);
    }
    if (spell) {
        SheetStat& row = add(engineOnly, "Max Spell Burst", "");
        row.value = num(sources(row, ModType::Base, {"MaxSpellBurst"}, ctx, false), 0);
        bonusRow(engineOnly, "Spell Burst Charge Speed", ModType::Increased, {"SpellBurstChargeSpeed"}, ctx);
    }
    // Vendetta's Skill Area (owner, 2026-11-08: shown, no DPS effect): its own bonuses plus its share of your Skill Area
    // bonuses, up to the line's cap. ASSUMED: the share takes the Skill Area bonus the sheet sums (increased).
    // A Vendetta section (owner, 2026-11-08): its timing, crit (Feline Fury reads it), Incisive, area and radius.
    if (build.vendetta.cooldown > 0.0) {
        const EvalContext vendetta{bit(SkillTag::Attack) | bit(SkillTag::Melee) | bit(SkillTag::Area), 0, ctx.config, "Vendetta", nullptr};
        const std::string group = "Vendetta";
        {
            const bool endless = build.vendetta.endlessRepeats > 0;
            const double card = endless ? build.vendetta.endlessCooldown : build.vendetta.cooldown;
            const bool none = flagSet("VendettaNoCooldown");
            SheetStat& cd = add(group, "Cooldown", none ? std::string("none") : std::format("{:.2f} s", card / std::max(0.01, characterRecovery)));
            if (none) cd.sources.push_back({"Leisurely Stroll, with Hasten", ""});
            else {
                cd.sources.push_back({endless ? "Endless Vendetta's card" : "Vendetta's card", std::format("{:g} s", card)});
                cd.sources.push_back({"Cooldown Recovery Speed", std::format("x{:.3f}", characterRecovery)});
            }
            if (endless)
                add(group, "Endless Vendetta burst", std::format("{} casts in {:.2f} s", r.endlessCasts, r.endlessBurst))
                    .sources.push_back({"Endless Vendetta's card", std::format("{:+g}% additional Attack Speed, {:+g}% a repeat",
                                                                               build.vendetta.endlessStart, build.vendetta.endlessStep)});
            if (r.vendettaPhantoms > 0.0)
                add(group, "Phantom Vendettas per Vendetta", std::format("{:.3f}", r.vendettaPhantoms))
                    .sources.push_back({"Their triggered casts' damage", std::format("x{:.2f}", r.vendettaPhantomFactor)});
            SheetStat& cast = add(group, "Cast time", std::format("{:.3f} s", r.vendettaCastTime));
            cast.sources.push_back({"1 a second (its card's Cast Speed 1) x your Attack Speed bonuses", ""});
            add(group, "Cast every", std::format("{:.2f} s", r.vendettaInterval))
                .sources.push_back({"The longer of the cooldown and the cast time", ""});
            SheetStat& crit = add(group, "Critical Strike Chance",
                                  r.vendettaCrit > constants::kMaxCritChance
                                      ? std::format("{} ({})", pctText(constants::kMaxCritChance * 100.0), pctText(r.vendettaCrit * 100.0))
                                      : pctText(r.vendettaCrit * 100.0));
            crit.sources.push_back({"The main hand's rating with your Critical Strike Rating bonuses (an attack's)", ""});
            SheetStat& trig = add(group, "Main skill casts per Vendetta", std::format("{:.3f}", r.vendettaTriggers));
            trig.sources.push_back({"Base", "1"});
            if (r.vendettaTriggers > 1.0)
                trig.sources.push_back({"Feline Fury, from its Effective Critical Strike Chance", std::format("{:+.3f}", r.vendettaTriggers - 1.0)});
            if (r.vendettaExcessFactor > 1.0) {
                SheetStat& ex = add(group, "Excess crit damage (average)", std::format("x{:.3f}", r.vendettaExcessFactor));
                ex.sources.push_back({"Feline Fury, from its Excess Critical Strike Chance", ""});
            }
            add(group, "Triggered casts per second", std::format("{:.3f}", r.vendettaTriggers / std::max(0.01, r.vendettaInterval)));
            if (const auto up = cfg.var("incisive uptime"); up && flagSet("IncisiveSource"))
                add(group, "Incisive uptime", pctText(*up * 100.0)).sources.push_back({"Its duration / the time between Vendettas, at most 100%", ""});
        }
        SheetStat& row = add(group, "Vendetta Skill Area", "");
        double total = sources(row, ModType::Increased, {"VendettaArea"}, vendetta, true);
        const double area = db.sum(ModType::Increased, {"SkillArea"}, vendetta);
        for (const Mod& m : db.mods())
            if (m.stat == "VendettaAreaShare" && db.applies(m, vendetta)) {
                const double cap = m.group.empty() ? 1e9 : std::stod(m.group);
                const double shared = std::min(cap, m.value / 100.0 * area);
                total += shared;
                row.sources.push_back({m.source, std::format("{:+.4g}% ({:g}% of {:+.4g}% Skill Area, up to {:g}%)", shared, m.value, area, cap)});
            }
        row.value = pctText(total);
        // Its radius: the card's 9 m (owner) for Skill Area x (1 + bonuses) x additional (tlidb's Area manual).
        // Skill Area scales the radius directly (owner, 2026-11-08).
        if (build.vendetta.radius > 0.0) {
            const double scale = (1.0 + total / 100.0) * db.more({"VendettaArea"}, vendetta);
            SheetStat& radius = add(group, "Vendetta Radius", std::format("{:.2f} m", build.vendetta.radius * std::max(0.0, scale)));
            radius.sources.push_back({"Base (Vendetta's card)", std::format("{:g} m", build.vendetta.radius)});
            radius.sources.push_back({"Skill Area", std::format("x{:.3f}", scale)});
        }
    }
    // Skill levels: the skill's and each of its supports', the gem level and every "+X Skill Level" line that
    // reaches it, asked with the tags Build.cpp used (BuildState::skillLevelMakeup).
    auto levelRow = [&](const std::string& key, const std::string& label) {
        const auto made = build.skillLevelMakeup.find(key);
        const auto level = build.skillLevels.find(key);
        if (made == build.skillLevelMakeup.end() || level == build.skillLevels.end()) return;
        SheetStat& row = add(engineOnly, label, num(level->second, 0));
        row.sources.push_back({"Gem level", num(made->second.gem, 0)});
        if (made->second.fixed) {
            row.sources.push_back({"Level set by the gear line that gives it; Skill Level lines do not raise it", ""});
            return;
        }
        const EvalContext levelCtx{made->second.tags, 0, &build.config, "", nullptr};
        sources(row, ModType::Base, {"SkillLevel"}, levelCtx, false);
    };
    levelRow(s.name, "Skill Level: " + s.name);
    for (const auto& [key, level] : build.skillLevels)
        if (key.starts_with(s.name + "|")) levelRow(key, "Support Level: " + key.substr(s.name.size() + 1));

    // Only stats the build has: a row with nothing behind it (or only its base) is left out. Crit chance, crit
    // damage and casts per second always stay.
    std::vector<SheetStat> kept(r.sheet.begin(), r.sheet.begin() + static_cast<std::ptrdiff_t>(firstOptional));
    for (std::size_t i = firstOptional; i < r.sheet.size(); ++i) {
        const SheetStat& row = r.sheet[i];
        const bool always = row.name.ends_with("Critical Strike Chance") || row.name.ends_with("Critical Strike Damage") ||
                            row.name.ends_with("per second");
        // A percentage that sums to 0 is left out too (owner, 2026-10-31: no clutter for types a build does not use).
        const bool zero = row.value == "0%" || row.value == "-0%";
        if (always || (!zero && std::any_of(row.sources.begin(), row.sources.end(), [](const SheetSource& x) { return x.source != "Base"; })))
            kept.push_back(row);
    }
    r.sheet = std::move(kept);
}

bool CalcContext::appliesStat(std::string_view stat) {
    return std::ranges::any_of(db.mods(), [&](const Mod& m) { return m.stat == stat && db.applies(m, ctx); });
}

bool CalcContext::appliedLineReads(std::string_view name) {
    return std::ranges::any_of(db.mods(), [&](const Mod& m) {
        const bool per = m.per && m.per->var.find(name) != std::string::npos;
        const bool condition = std::ranges::any_of(m.conditions, [&](const Condition& c) { return c.var.find(name) != std::string::npos; });
        return (per || condition) && db.applies(m, ctx);
    });
}

// Multistrike (owner, 2026-11-22: after the speed rows), as multistrike() reads it: its chance, the increment, the counts
// a chain starts at, the extra attacks' speed and Cat Dive's max-count chance. Only when the skill Multistrikes.
TOB_NOINLINE void CalcContext::sheetMultistrike(SheetRows& w) {
    if (msChance <= 0.0) return;
    const std::string group = "Damage";
    {
        SheetStat& row = w.add(group, "Multistrike Chance", SheetRows::pct(msChance * 100.0));
        w.sources(row, db, ModType::Base, {"MultistrikeChance"}, ctx, true);
    }
    {
        // The increments add; an additional increment multiplies their sum (owner's sheet: talent +16 and slate +32 = 48%).
        SheetStat& row = w.add(group, "Multistrike Increment", SheetRows::pct(increment * 100.0));
        w.sources(row, db, ModType::Base, {"MultistrikeIncrement"}, ctx, true);
        w.sources(row, db, ModType::Additional, {"MultistrikeIncrement"}, ctx, true);
    }
    {
        SheetStat& row = w.add(group, "Initial Multistrike Count", "");
        row.value = std::format("{:.0f}", std::max(0.0, std::floor(w.sources(row, db, ModType::Base, {"MultistrikeInitialCount"}, ctx, false))));
    }
    {
        // The extra attacks' increased Attack Speed: the built-in +20% and the lines that add to it (extraTime).
        SheetStat& row = w.add(group, "Multistrike Attack Speed Bonus", "");
        row.sources.push_back({"Base", std::format("{:+g}%", kMultistrikeAttackSpeed)});
        row.value = SheetRows::pct(kMultistrikeAttackSpeed + w.sources(row, db, ModType::Base, {"MultistrikeAttackSpeed"}, ctx, true));
    }
    w.additional(group, "Multistrike Attack Speed Additional Bonus", db, {"MultistrikeAttackSpeed"}, ctx);
    if (const double per = base("MultistrikeMaxCountChance"); per > 0.0) {
        // Cat Dive: a chance a Movement Speed point that an extra attack deals the chain's last count's damage.
        SheetStat& row = w.add(group, "Max Multistrike Count Chance",
                               SheetRows::pct(std::clamp(per * movementSpeed / 100.0, 0.0, 1.0) * 100.0));
        for (const auto& x : db.contributions(ModType::Base, {"MultistrikeMaxCountChance"}, ctx))
            row.sources.push_back({x.mod->source, std::format("{:g}% for every 1% Movement Speed", x.value)});
        row.sources.push_back({"Movement Speed", SheetRows::pct(movementSpeed)});
    }
}

// The in-game sheet's Other tab, Adventure section, in its order. Each row only when a damage line reads it.
TOB_NOINLINE void CalcContext::sheetAdventure(SheetRows& w, bool readsSealedMana) {
    const std::string group = "Other";
    // Movement Speed: Cat Dive, Interest's and Wind Rhythm's shares, Rhythm's metres moved, "per % Movement Speed" lines.
    const bool rhythm = appliesStat("RhythmMoveDamage") && base("TriggerEvery") > 0.0 && cfg.flag("skill triggered") &&
                        !cfg.flag("standing still while attacking");
    if (rhythm || (msChance > 0.0 && base("MultistrikeMaxCountChance") > 0.0) || appliesStat("MovementSpeedAttackDamageShare") ||
        appliesStat("MovementSpeedAttackSpeedShare") || appliedLineReads("movement speed")) {
        w.bonus(group, "Movement Speed Bonus", db, ModType::Increased, {"MovementSpeed"}, ctx);
        w.additional(group, "Movement Speed Additional Bonus", db, {"MovementSpeed"}, ctx);
    }
    if (!build.buffUptimes.empty()) {   // they set the uptime of timed buffs
        w.bonus(group, "Skill Effect Duration", db, ModType::Increased, {"SkillEffectDuration"}, ctx);
        w.bonus(group, "Cooldown Recovery Speed", db, ModType::Increased, {"CooldownRecoverySpeed"}, ctx);
    }
    // Skill Area: Rampage's share as Steep Strike damage, Undersea Ballad's Tide Effect, "per % Skill Area" lines.
    if (((s.tags & bit(SkillTag::SlashStrike)) && base("SkillAreaToSteepStrike") > 0.0) || appliesStat("UnderseaBallad") ||
        appliedLineReads("skill area")) {
        w.bonus(group, "Skill Area Bonus", db, ModType::Increased, {"SkillArea"}, ctx);
        w.additional(group, "Skill Area Additional Bonus", db, {"SkillArea"}, ctx);
    }
    if (readsSealedMana) w.bonus(group, "Sealed Mana Compensation", db, ModType::Increased, {"SealedManaCompensation"}, ctx);
}

// The Other tab's Battle section: the chance to inflict each damaging ailment (as the game's Frostbite Chance), and Max
// Sentry Quantity for a Sentry skill (the game lists its troop and Magus caps there).
TOB_NOINLINE void CalcContext::sheetBattle(SheetRows& w) {
    const std::string group = "Other";
    for (const auto& [name, label] : {std::pair{"ignite", "Ignite Chance"}, {"wilt", "Wilt Chance"}, {"trauma", "Trauma Chance"}}) {
        if (groupSum("AilmentChance", name) <= 0.0) continue;
        SheetStat& row = w.add(group, label, "");
        const std::string g = name;
        row.value = SheetRows::pct(w.sources(row, db, ModType::Base, {"AilmentChance"}, ctx, true, [&g](const Mod& m) { return m.group == g; }));
    }
    if (sentry) {
        const double card = std::max(1.0, s.sentry.baseQuantity);
        SheetStat& row = w.add(group, "Max Sentry Quantity", "");
        row.sources.push_back({"Base", std::format("{:g}", card)});
        row.value = std::format("{:g}", card + w.sources(row, db, ModType::Base, {"MaxSentryQuantity"}, ctx, false));
    }
}

// Not on the in-game sheet: the damage-over-time and ailment bonuses (with the contexts Ailments.cpp sums them in),
// Affliction, Reaping Recovery Speed and Numbed Effect. Each only when the build has the mechanic.
TOB_NOINLINE void CalcContext::sheetEngineOnly(SheetRows& w, const std::string& group) {
    // The ailments that deal damage here, and their types; ailments are not Spell damage (Ailments.cpp).
    EvalContext ailmentCtx = ctx;
    ailmentCtx.damageTypes = 0;
    ailmentCtx.skillTags &= ~bit(SkillTag::Spell);
    std::vector<const AilmentDef*> dealt;
    for (const AilmentDef& a : kAilments)
        if (std::ranges::any_of(r.ailments, [&](const AilmentDps& x) { return x.name == a.name; })) {
            dealt.push_back(&a);
            ailmentCtx.damageTypes |= bit(a.type);
        }
    if (s.dotPerSecond > 0.0 || !dealt.empty()) {
        EvalContext dotCtx = s.dotPerSecond > 0.0 ? ctx : ailmentCtx;
        dotCtx.damageTypes = (s.dotPerSecond > 0.0 ? bit(s.damageType) : 0) | ailmentCtx.damageTypes;
        w.bonus(group, "Damage over Time Bonus", db, ModType::Increased, {"DotDamage"}, dotCtx);
        w.additional(group, "Additional Damage over Time", db, {"DotDamage"}, dotCtx);
    }
    if (!dealt.empty()) {
        w.bonus(group, "Ailment Damage Bonus", db, ModType::Increased, {"AilmentDamage"}, ailmentCtx);
        w.additional(group, "Additional Ailment Damage", db, {"AilmentDamage"}, ailmentCtx);
        for (const AilmentDef* a : dealt) {
            EvalContext c = ailmentCtx;
            c.damageTypes = bit(a->type);
            std::string label = a->name;
            label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
            w.bonus(group, label + " Damage Bonus", db, ModType::Increased, {a->damageStat}, c);
            w.additional(group, "Additional " + label + " Damage", db, {a->damageStat}, c);
        }
    }
    if (const double rate = base("AfflictionPerSecond"); rate > 0.0 || cfg.var("affliction")) {
        w.bonus(group, "Affliction Effect", db, ModType::Increased, {"AfflictionEffect"}, ctx);
        w.additional(group, "Additional Affliction Effect", db, {"AfflictionEffect"}, ctx);
        if (rate > 0.0) {
            SheetStat& row = w.add(group, "Affliction gained a second", "");
            row.value = std::format("{:g}", w.sources(row, db, ModType::Base, {"AfflictionPerSecond"}, ctx, false));
        }
    }
    if (hasReaping) {
        w.bonus(group, "Reaping Recovery Speed", db, ModType::Increased, {"ReapingRecoverySpeed"}, ctx);
        w.additional(group, "Reaping Recovery Speed Additional Bonus", db, {"ReapingRecoverySpeed"}, ctx);
    }
    if (ailments.contains("Numbed")) {
        w.bonus(group, "Numbed Effect", db, ModType::Increased, {"NumbedEffect"}, ctx);
        w.additional(group, "Additional Numbed Effect", db, {"NumbedEffect"}, ctx);
    }
    // Each Empower skill whose buff reaches the main skill, its effect as ModDB::effectScale reads it (the main skill's
    // context named after the Empower skill).
    std::vector<std::string> empowers;
    for (const Mod& m : db.mods())
        if (m.effectStat == "EmpowerEffect" && m.stat != m.effectStat && !m.effectScope.empty() && db.applies(m, ctx) &&
            std::ranges::find(empowers, m.effectScope) == empowers.end())
            empowers.push_back(m.effectScope);
    for (const std::string& skill : empowers) {
        EvalContext c = ctx;
        c.skillName = skill;
        c.damageTypes = 0;
        w.bonus(group, "Empower Effect: " + skill, db, ModType::Increased, {"EmpowerEffect"}, c);
        w.additional(group, "Additional Empower Effect: " + skill, db, {"EmpowerEffect"}, c);
    }
}

} // namespace tob::calc
