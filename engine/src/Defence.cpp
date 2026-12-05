#include "tob/Defence.h"
#include "tob/SkillDps.h"

#include <algorithm>
#include <array>
#include <limits>
#include <cctype>
#include <cmath>
#include <format>
#include <string>

namespace tob {

namespace {

// tlidb: players have 50 Max Life and 40 Max Mana, +13 and +5 for every level gained.
constexpr double kBaseLife = 50.0, kLifePerLevel = 13.0;
constexpr double kBaseMana = 40.0, kManaPerLevel = 5.0;
constexpr double kEvasionPerLevel = 2.0;
// tlidb Armor, Evade, Resistance and Block.
constexpr double kArmorCap = 0.8, kArmorNonPhysicalRate = 60.0, kArmorLevelCap = 90.0;
constexpr double kEvadeCap = 0.75;
constexpr double kSpellEvasionShare = 0.6;   // owner: spells reduce your Evasion by 40% by default
constexpr double kAvoidCap = 0.6;            // tlidb Chance to Avoid Damage
constexpr double kBaseMaxResistance = 60.0, kMaxResistanceCap = 90.0;
constexpr double kBaseBlockRatio = 30.0, kBaseMaxBlockRatio = 60.0, kBlockRatioCap = 80.0, kBlockChanceCap = 100.0;
constexpr double kRegainCap = 30.0, kBaseRegainInterval = 0.5;   // tlidb Regain
constexpr double kDefaultEnemyLevel = 90.0;

// A monster's Accuracy at levels 1-90 (680 from 90 on): tli-dps-calc's monster table, from its CC0 data
// (data/derived/npc-reference.json, https://github.com/SheF1k/tli-dps-calc; 2026-12-02). It spans tlidb's 130-680.
constexpr std::array<double, 90> kMonsterAccuracy = {
    130, 140, 150, 160, 170, 180, 180, 180, 180, 200, 200, 200, 200, 220, 220, 220, 220, 250, 250, 250,
    250, 270, 270, 270, 270, 290, 290, 290, 290, 320, 320, 320, 320, 350, 350, 350, 350, 370, 370, 370,
    370, 390, 390, 390, 390, 420, 420, 420, 420, 440, 440, 440, 440, 460, 460, 460, 460, 490, 490, 490,
    490, 510, 510, 510, 510, 530, 530, 530, 530, 560, 560, 560, 560, 580, 580, 580, 580, 600, 600, 600,
    600, 630, 630, 630, 630, 660, 660, 660, 660, 680};

double monsterAccuracy(double level) {
    const int whole = std::clamp(static_cast<int>(std::lround(level)), 1, static_cast<int>(kMonsterAccuracy.size()));
    return kMonsterAccuracy[static_cast<std::size_t>(whole - 1)];
}

double scaled(const ModDB& db, const char* stat, double base, const EvalContext& ctx) {
    return (base + db.sum(ModType::Base, {stat}, ctx)) * (1.0 + db.sum(ModType::Increased, {stat}, ctx) / 100.0) *
           db.more({stat}, ctx);
}

// The Config with the three attributes and their sum ("per 40 stats", owner 2026-11-06) set where it leaves them unset.
Config withAttributes(const ModDB& db, Config config) {
    const EvalContext plain{0, 0, &config, "", nullptr};
    double sum = 0.0;
    for (const auto& [var, stat] : {std::pair{"strength", "Strength"}, {"dexterity", "Dexterity"}, {"intelligence", "Intelligence"}}) {
        const double value = scaled(db, stat, 0.0, plain);
        sum += value;
        if (!config.var(var)) config.vars[var] = value;
    }
    if (!config.var("stats")) config.vars["stats"] = sum;
    return config;
}

} // namespace

std::vector<std::string> namedCompensationStats(const std::string& skillName) {
    // Lines naming the skill ("for Steadfast") carry its lower-cased name in the stat. An item naming an aura works
    // for its Precise version too (owner), so "Precise: Steadfast" also reads the "steadfast" lines.
    std::string lower = skillName;
    std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.starts_with("precise: ")) lower.erase(0, 9);
    std::vector<std::string> stats{"SealedManaCompensationFor:" + lower};
    // "for Spirit Magus Skills": the "Summon ... Magus" skills (owner).
    if (lower.starts_with("summon ") && lower.ends_with(" magus")) stats.push_back("SealedManaCompensationFor:spirit magus");
    return stats;
}

double sealedManaCompensation(const ModDB& db, const std::string& skillName, const EvalContext& skillCtx) {
    double total = db.sum(ModType::Increased, {"SealedManaCompensation"}, skillCtx);
    for (const std::string& stat : namedCompensationStats(skillName)) total += db.sum(ModType::Increased, {stat}, skillCtx);
    return total;
}

// Life Regeneration (tlidb: Life Restoration Over Time; no base rate for you): "% Life per second" of Max Life plus flat
// Life a second, times Life Regeneration Speed (increased, then each additional), as the Spirit Magi read it (owner,
// 2026-11-07). Minion lines are not yours. ASSUMED: no base regeneration.
double lifeRegeneration(const ModDB& db, const EvalContext& ctx, double maxLife) {
    double pct = 0.0, flat = 0.0, inc = 0.0, more = 1.0;
    for (const Mod& m : db.mods()) {
        if (m.stat != "LifeRegenPct" && m.stat != "LifeRegenFlat" && m.stat != "LifeRegenSpeed") continue;
        if ((m.requiredTags & bit(SkillTag::Minion)) || !db.applies(m, ctx)) continue;
        const double v = db.effectiveValue(m, ctx);
        if (m.stat == "LifeRegenPct") pct += v;
        else if (m.stat == "LifeRegenFlat") flat += v;
        else if (m.type == ModType::Increased) inc += v;
        else if (m.type == ModType::Additional) more *= 1.0 + v / 100.0;
    }
    return std::max(0.0, (pct / 100.0 * maxLife + flat) * (1.0 + inc / 100.0) * more);
}

std::string resistanceText(const Defences::Resistance& res) {
    std::string text = std::format("{:.0f}%", res.effective);
    if (res.total > res.effective) text += std::format(" ({:.0f}%)", res.total);
    return text;
}

Defences calculateDefences(const BuildState& build) {
    Defences d;
    const ModDB& db = build.mods;
    // "+1% Evasion per 24 Dexterity" (Marksman): the attributes after their bonuses, as the DPS reads them
    // (Context.cpp); they read 0 here before (Killer_Sage_forking's sheet, 2026-11-11).
    const Config config = withAttributes(db, build.config);
    // Lone Walker's "+2% Aura Effect per +3% Sealed Mana Compensation" is asked as each aura (its effect scope): that
    // aura's own compensation, as the DPS reads it (Context.cpp). Without it the line scaled no aura's defences.
    const VarResolver resolver = [&](const std::string& name, const EvalContext& c) -> std::optional<double> {
        if (name != "sealed mana compensation") return std::nullopt;
        for (const BuildState::SealedSkill& sealed : build.sealedSkills)
            if (sealed.name == c.skillName) {
                EvalContext skillCtx = c;
                skillCtx.skillTags = sealed.tags;
                return sealedManaCompensation(db, sealed.name, skillCtx);
            }
        return db.sum(ModType::Increased, {"SealedManaCompensation"}, c);
    };
    const EvalContext ctx{0, 0, &config, "", &resolver};
    const double levels = std::max(0, build.characterLevel - 1);
    d.strength = config.varOr("strength", 0.0);
    d.dexterity = config.varOr("dexterity", 0.0);
    d.intelligence = config.varOr("intelligence", 0.0);
    d.movementSpeed = config.varOr("movement speed", db.sum(ModType::Increased, {"MovementSpeed"}, ctx));

    d.maxLife = scaled(db, "MaxLife", kBaseLife + kLifePerLevel * levels, ctx);
    d.maxMana = scaled(db, "MaxMana", kBaseMana + kManaPerLevel * levels, ctx);
    // Off The Beaten Track: every support's Mana Multiplier is this % instead of its card's.
    const double fixedMultiplier = db.sum(ModType::Base, {"FixedSupportManaMultiplier"}, ctx);

    for (const BuildState::SealedSkill& s : build.sealedSkills) {
        const EvalContext skillCtx{s.tags, 0, &config, s.name, nullptr};
        double multiplier = 1.0;
        for (double m : s.supportMultipliers) multiplier *= fixedMultiplier > 0.0 ? fixedMultiplier / 100.0 : m;
        const std::vector<std::string> named = namedCompensationStats(s.name);
        const double increased = sealedManaCompensation(db, s.name, skillCtx);
        const double more = named.size() > 1 ? db.more({"SealedManaCompensation", named[0], named[1]}, skillCtx)
                                             : db.more({"SealedManaCompensation", named[0]}, skillCtx);
        const double compensation = (1.0 + increased / 100.0) * more;
        const double percent = compensation > 0.0 ? s.sealedPct * multiplier / compensation : 0.0;
        const bool life = db.sum(ModType::Base, {"SealsLife"}, skillCtx) > 0.0;
        d.seals.push_back({s.name, percent, life});
        (life ? d.sealedLifePercent : d.sealedManaPercent) += percent;
    }
    // Seals from gear (Law of Greed), each source its own row.
    for (const auto& [stat, life] : {std::pair{"GearSealsMana", false}, {"GearSealsLife", true}})
        for (const auto& c : db.contributions(ModType::Base, {stat}, ctx)) {
            d.seals.push_back({c.mod->source, c.value, life});
            (life ? d.sealedLifePercent : d.sealedManaPercent) += c.value;
        }
    d.manaSealNeeded = d.sealedManaPercent;
    d.lifeSealNeeded = d.sealedLifePercent;
    d.sealedManaPercent = std::min(d.sealedManaPercent, 100.0);
    d.sealedLifePercent = std::min(d.sealedLifePercent, 100.0);
    d.sealedMana = d.maxMana * d.sealedManaPercent / 100.0;
    d.sealedLife = d.maxLife * d.sealedLifePercent / 100.0;
    d.unsealedMana = d.maxMana - d.sealedMana;
    d.unsealedLife = d.maxLife - d.sealedLife;

    // "Adds 20% of Max Life to Energy Shield" and Ward's "Adds 13% of Sealed Mana/Life as Energy Shield": shares of
    // the final values, added after Energy Shield's own scaling (ASSUMED for Ward).
    d.maxEnergyShield = scaled(db, "MaxEnergyShield", 0.0, ctx) +
                        d.maxLife * db.sum(ModType::Base, {"LifeToEnergyShield"}, ctx) / 100.0 +
                        d.sealedMana * db.sum(ModType::Base, {"SealedManaToEnergyShield"}, ctx) / 100.0 +
                        d.sealedLife * db.sum(ModType::Base, {"SealedLifeToEnergyShield"}, ctx) / 100.0;
    // No Loose Ends: "Your Max Energy Shield is fixed at 0" (GRosa2_Mana, 2026-12-05).
    if (db.flag("EnergyShieldFixedZero", ctx)) d.maxEnergyShield = 0.0;

    // Armor and Evasion against the attacker in Config.
    const double enemyLevel = build.config.varOr("enemy level", kDefaultEnemyLevel);
    const double accuracy = build.config.varOr("enemy accuracy", monsterAccuracy(enemyLevel));
    d.armor = std::max(0.0, scaled(db, "Armor", 0.0, ctx));
    // The 80% cap comes after the non-Physical share (owner): high enough Armor reaches it against both.
    const double armorShare = d.armor / (0.9 * d.armor + 3000.0 + 300.0 * std::min(enemyLevel, kArmorLevelCap));
    d.armorReduction = std::min(kArmorCap, armorShare);
    d.armorReductionNonPhysical = std::min(
        kArmorCap, armorShare * (kArmorNonPhysicalRate + db.sum(ModType::Base, {"ArmorNonPhysicalRate"}, ctx)) / 100.0);
    d.evasion = std::max(0.0, scaled(db, "Evasion", kEvasionPerLevel * levels, ctx));
    auto evade = [&](double evasion) {
        return accuracy > 0.0
                   ? std::clamp(1.0 - accuracy * 1.15 / (accuracy + 0.5 * std::pow(evasion, 0.75)), 0.0, kEvadeCap)
                   : 0.0;
    };
    d.evadeChance = evade(d.evasion);
    const bool noSpellPenalty = db.sum(ModType::Base, {"NoSpellEvasionPenalty"}, ctx) > 0.0;
    d.spellEvadeChance = evade(d.evasion * (noSpellPenalty ? 1.0 : kSpellEvasionShare) * db.more({"SpellEvasion"}, ctx));
    d.avoidChance = std::clamp(db.sum(ModType::Base, {"AvoidDamage"}, ctx) / 100.0, 0.0, kAvoidCap);

    // "0.5% Elemental Resistance per 3000 Armor" reads the Armor and Evasion above.
    Config withDefences = config;
    if (!withDefences.var("armor")) withDefences.vars["armor"] = d.armor;
    if (!withDefences.var("evasion")) withDefences.vars["evasion"] = d.evasion;
    const EvalContext resistCtx{0, 0, &withDefences, "", nullptr};
    auto resistance = [&](const char* kind) {
        Defences::Resistance r;
        r.total = db.sum(ModType::Base, {std::string(kind) + "Resistance"}, resistCtx);
        r.max = std::min(kMaxResistanceCap, kBaseMaxResistance + db.sum(ModType::Base, {"Max" + std::string(kind) + "Resistance"}, ctx));
        r.effective = std::min(r.total, r.max);
        return r;
    };
    d.fire = resistance("Fire");
    d.cold = resistance("Cold");
    d.lightning = resistance("Lightning");
    d.erosion = resistance("Erosion");

    // Dual wielding's +30% Attack Block (SkillDps adds it for the calculation; Build.cpp sets the switch from the weapons),
    // unless Twinblade Onslaught replaces it.
    const bool dualWielding = build.config.flag("dual wielding");
    const double dualWield = dualWielding && !db.flag("NoDualWieldBlock", ctx) ? constants::kDualWieldAttackBlock : 0.0;
    // Regain, and Twinblade Onslaught's share of it as Restoration Over Time.
    const double toRestoration = std::clamp(db.sum(ModType::Base, {"RegainToRestoration"}, ctx), 0.0, 100.0) / 100.0;
    const double lifeRegain = std::clamp(db.sum(ModType::Base, {"LifeRegain"}, ctx), 0.0, kRegainCap);
    const double shieldRegain = std::clamp(db.sum(ModType::Base, {"ShieldRegain"}, ctx), 0.0, kRegainCap);
    d.lifeRegain = lifeRegain * (1.0 - toRestoration);
    d.shieldRegain = shieldRegain * (1.0 - toRestoration);
    d.lifeRegainAsRestoration = lifeRegain * toRestoration;
    d.shieldRegainAsRestoration = shieldRegain * toRestoration;
    d.lifeRegainInterval = kBaseRegainInterval * db.more({"RegainInterval", "LifeRegainInterval"}, ctx);
    d.shieldRegainInterval = kBaseRegainInterval * db.more({"RegainInterval", "ShieldRegainInterval"}, ctx);
    d.lifeRegenPerSecond = lifeRegeneration(db, ctx, d.maxLife);
    d.attackBlock = std::clamp(db.sum(ModType::Base, {"AttackBlock"}, ctx) + dualWield, 0.0, kBlockChanceCap);
    // "100% of Attack Block Chance bonuses also applies to Spell Block Chance" (The Brave, Prophecy of Revelation): the
    // Attack Block lines, not dual wielding's.
    d.spellBlock = std::clamp(db.sum(ModType::Base, {"SpellBlock"}, ctx) +
                                  db.sum(ModType::Base, {"AttackBlock"}, ctx) * db.sum(ModType::Base, {"AttackBlockToSpell"}, ctx) / 100.0,
                              0.0, kBlockChanceCap);
    const double maxRatio = std::min(kBlockRatioCap, kBaseMaxBlockRatio + db.sum(ModType::Base, {"MaxBlockRatio"}, ctx));
    d.blockRatio = std::clamp(kBaseBlockRatio + db.sum(ModType::Base, {"BlockRatio"}, ctx), 0.0, maxRatio);
    if (const Mod* set = db.findOverride("BlockRatio", ctx)) d.blockRatio = std::clamp(set->value, 0.0, maxRatio);   // Last Stand

    // EHP. Lines that read the character's defences ("when having at least 50000 Armor") see the values above.
    Config cfg = config;
    for (const auto& [var, value] : {std::pair{"armor", d.armor}, {"evasion", d.evasion}, {"max life", d.maxLife},
                                     {"max mana", d.maxMana}, {"max energy shield", d.maxEnergyShield},
                                     {"block ratio", d.blockRatio}})
        if (!cfg.var(var)) cfg.vars[var] = value;
    const EvalContext ectx{0, 0, &cfg, "", nullptr};

    const double life = std::max(0.0, d.unsealedLife), shield = std::max(0.0, d.maxEnergyShield);
    const double bypass = std::clamp(db.sum(ModType::Base, {"EnergyShieldBypass"}, ectx) / 100.0, 0.0, 1.0);
    const double beforeMana = bypass > 0.0 ? std::min(life / bypass, life + shield) : life + shield;
    const double manaFirst = std::clamp(db.sum(ModType::Base, {"ManaBeforeLife"}, ectx) / 100.0, 0.0, 1.0);
    const double mana = std::max(0.0, d.unsealedMana);
    d.ehpPool = manaFirst >= 1.0 ? beforeMana + mana
                                 : std::min(beforeMana / (1.0 - manaFirst), beforeMana + mana);

    enum Type { Physical, Fire, Cold, Lightning, Erosion, kTypes };
    static constexpr const char* kNames[kTypes] = {"physical", "fire", "cold", "lightning", "erosion"};
    static constexpr DamageType kDamage[kTypes] = {DamageType::Physical, DamageType::Fire, DamageType::Cold,
                                                   DamageType::Lightning, DamageType::Erosion};
    const double resistances[kTypes] = {0.0, d.fire.effective, d.cold.effective, d.lightning.effective, d.erosion.effective};

    // Damage taken per 1 damage of type u, after mitigation: hits meet Armor, damage over time does not.
    auto mitigated = [&](int u, bool hit) {
        EvalContext tctx = ectx;
        tctx.damageTypes = bit(kDamage[u]);
        const double armor = !hit ? 0.0 : u == Physical ? d.armorReduction : d.armorReductionNonPhysical;
        const char* specific = hit ? "IncomingHitDamage" : "IncomingDotDamage";
        const double plain = 1.0 + db.sum(ModType::Increased, {"IncomingDamage", specific}, tctx) / 100.0;
        return (1.0 - armor) * (1.0 - resistances[u] / 100.0) * std::max(0.0, plain) *
               db.more({"IncomingDamage", specific}, tctx);
    };
    // Where 1 damage of type t goes: "Converts X% of Physical Damage taken to Fire Damage". Over 100% in total is
    // scaled down to 100%.
    auto shares = [&](int t) {
        std::array<double, kTypes> to{};
        for (const Mod& m : db.mods()) {
            if (m.stat != "TakenConversion" || !db.applies(m, ectx)) continue;
            const auto arrow = m.group.find('>');
            if (arrow == std::string::npos || m.group.substr(0, arrow) != kNames[t]) continue;
            const std::string target = m.group.substr(arrow + 1);
            const double v = db.effectiveValue(m, ectx) / 100.0;
            if (target == "random elemental")
                for (int u : {Fire, Cold, Lightning}) to[u] += v / 3.0;
            else
                for (int u = 0; u < kTypes; ++u)
                    if (target == kNames[u]) to[u] += v;
        }
        double moved = 0.0;
        for (double v : to) moved += v;
        if (moved > 1.0)
            for (double& v : to) v /= moved;
        to[t] += std::max(0.0, 1.0 - moved);
        return to;
    };
    auto taken = [&](int t, bool hit, bool convert) {
        if (!convert) return mitigated(t, hit);
        const auto to = shares(t);
        double sum = 0.0;
        for (int u = 0; u < kTypes; ++u)
            if (to[u] > 0.0) sum += to[u] * mitigated(u, hit);
        return sum;
    };
    const double attackAvoid =
        (1.0 - d.evadeChance) * (1.0 - d.avoidChance) * (1.0 - d.attackBlock / 100.0 * d.blockRatio / 100.0);
    const double spellAvoid =
        (1.0 - d.spellEvadeChance) * (1.0 - d.avoidChance) * (1.0 - d.spellBlock / 100.0 * d.blockRatio / 100.0);
    auto ehp = [&](int t) {
        Defences::TypeEhp e;
        e.taken = taken(t, true, true);
        e.maxHit = e.taken > 0.0 ? d.ehpPool / e.taken : std::numeric_limits<double>::infinity();
        e.attackEhp = attackAvoid > 0.0 ? e.maxHit / attackAvoid : std::numeric_limits<double>::infinity();
        e.spellEhp = spellAvoid > 0.0 ? e.maxHit / spellAvoid : std::numeric_limits<double>::infinity();
        const double dot = taken(t, false, true);
        e.dotEhp = dot > 0.0 ? d.ehpPool / dot : std::numeric_limits<double>::infinity();
        return e;
    };
    d.physicalEhp = ehp(Physical);
    d.fireEhp = ehp(Fire);
    d.coldEhp = ehp(Cold);
    d.lightningEhp = ehp(Lightning);
    d.erosionEhp = ehp(Erosion);
    return d;
}

} // namespace tob
