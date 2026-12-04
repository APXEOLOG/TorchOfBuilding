// Skills: the slots, the main skill and its supports, triggered and granted skills, Empower buffs, Elixirs,
// passives and auras, Focus strikes, the other skills Spell Burst casts.
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

#include "tob/SkillDps.h"
#include "tob/Upgrades.h"

namespace tob::load {

namespace {

// `base` is the gem's own level (20 unless the build says otherwise), before "+X Skill Level" mods.
// "+N Minion Skill Level" is the level of skills that summon Minions (tlidb /cn/: 召唤召唤物的技能等级), so a Summon skill
// takes the Minion lines too. Not a Summon skill that summons nothing: Dark Gate, Machine Army and Radical Order stay at
// their own level in game with +3 Minion Skill Level (owner, 2026-11-04).
// The Activation Medium among a skill's supports (it only goes in the first slot), or "".
std::string mediumOf(const nlohmann::json& supports) {
    for (const auto& sup : supports)
        if (sup.is_object() && sup.value("name", "").starts_with("Activation Medium:")) return sup.value("name", "");
    return {};
}

// Terrain of Malice: "The supported Curse Skill becomes an instant-cast skill" (owner, 2026-11-25: no cast time).
bool instantCast(const nlohmann::json& supports) {
    return std::ranges::any_of(supports, [](const nlohmann::json& s) { return s.is_object() && s.value("name", "") == "Terrain of Malice"; });
}

// A line's shape, its numbers left out ("+10% additional cold damage taken" -> "+#% additional cold damage taken").
std::string lineShape(const std::string& line) {
    static const std::regex kNumber(R"(\d+(?:\.\d+)?)");
    return std::regex_replace(normalizeText(line), kNumber, "#");
}

// Debuffs a card inflicts on hit (Blizzard, owner 2026-12-02: "The skill inflicts debuff on hit: +10% additional Cold
// Damage taken for 6s", always up): the level line of that shape is the enemy's, so it is read as "Enemies take ...", a
// debuff every skill's hits take (Build.cpp addLine), not the damage you take. Freezing Point's "Debuffs inflicted when
// the supported skill hits are now affected by Empower Effect" scales it by the skill's Empower Effect (its supports are
// loaded before). Returns the shapes of the level lines it read.
std::set<std::string> inflictedDebuffs(BuildState& b, const nlohmann::json& card, const nlohmann::json& lines,
                                       const std::string& name, const std::string& source) {
    std::set<std::string> read;
    if (!card.contains("description") || !card["description"].is_array() || card["description"].empty()) return read;
    static const std::regex kInflicts(R"(the skill inflicts debuff on hit: (.+?) for [\d.]+ ?s\.?$)");
    static const std::regex kTaken(R"(^([+-]?[\d.]+% additional (?:[a-z]+ )?damage) taken$)");
    const bool empower = std::ranges::any_of(b.mods.mods(), [&](const Mod& m) {
        return m.stat == "DebuffsTakeEmpowerEffect" && m.skillScope == name;
    });
    for (const auto& summary : card["description"][0]) {
        std::smatch m;
        const std::string text = summary.is_string() ? normalizeText(summary.get<std::string>()) : "";
        if (!std::regex_search(text, m, kInflicts)) continue;
        const std::string shape = lineShape(m[1].str());
        for (const auto& l : lines) {
            const std::string line = l.is_string() ? normalizeText(l.get<std::string>()) : "";
            std::smatch tm;
            if (lineShape(line) != shape || !std::regex_match(line, tm, kTaken)) continue;
            addLine(b, "Enemies take " + tm[1].str(), source,
                    {.scope = name, .effectStat = empower ? "EmpowerEffect" : "", .effectScope = empower ? name : ""});
            read.insert(shape);
        }
    }
    return read;
}

int skillLevel(const BuildState& b, TagMask tags, int base = kBaseSkillLevel) {
    constexpr TagMask kSummonsNothing = bit(SkillTag::Support) | bit(SkillTag::Empower) | bit(SkillTag::Aura);
    if ((tags & bit(SkillTag::Summon)) && !(tags & kSummonsNothing)) tags |= bit(SkillTag::Minion);
    EvalContext ctx{tags, 0, &b.config};
    double levels = b.mods.sum(ModType::Base, {"SkillLevel"}, ctx);
    // The Three Saints: "Cold, Lightning, and Fire Skill Levels no longer provide Skill Level bonuses".
    if (b.mods.flag("ElementalLevelsNoBonus", ctx)) {
        constexpr TagMask kElements = bit(SkillTag::Fire) | bit(SkillTag::Cold) | bit(SkillTag::Lightning);
        for (const Mod& m : b.mods.mods())
            if (m.stat == "SkillLevel" && m.type == ModType::Base && ((m.requiredTags | m.anyTags) & kElements) && b.mods.applies(m, ctx))
                levels -= b.mods.effectiveValue(m, ctx);
    }
    return base + static_cast<int>(levels);
}

// "Cooldown cannot be reduced below 0.2s" (Supreme Descent) / "Cooldown cannot be increased above 24s" (Selves of All
// Realms), anywhere on the card: the cooldown after Cooldown Recovery Speed stays within them (owner, 2026-11-03).
std::pair<double, double> cooldownLimits(const nlohmann::json& card) {
    static const std::regex kFloor(R"(cooldown cannot be reduced below (\d+(?:\.\d+)?) ?s)");
    static const std::regex kCeiling(R"(cooldown cannot be increased above (\d+(?:\.\d+)?) ?s)");
    double floor = 0.0, ceiling = 0.0;
    auto scan = [&](const nlohmann::json& lines) {
        for (const auto& l : lines) {
            if (!l.is_string()) continue;
            const std::string text = normalizeText(l.get<std::string>());
            std::smatch m;
            if (std::regex_search(text, m, kFloor)) floor = std::stod(m[1].str());
            if (std::regex_search(text, m, kCeiling)) ceiling = std::stod(m[1].str());
        }
    };
    for (const auto& block : arr(card, "description"))
        if (block.is_array()) scan(block);
    return {floor, ceiling};
}

double limitCooldown(double cooldown, double floor, double ceiling) {
    if (floor > 0.0) cooldown = std::max(cooldown, floor);
    if (ceiling > 0.0) cooldown = std::min(cooldown, ceiling);
    return cooldown;
}

void loadMainSkillCard(BuildState& b, const nlohmann::json& card) {
    MainSkill& s = b.main;
    const auto& stats = obj(card, "stats");
    if (stats.contains("Cast Speed")) s.baseCastSpeed = std::stod(stats["Cast Speed"].get<std::string>());
    if (stats.contains("Main Stat")) {
        std::string ms = stats["Main Stat"].get<std::string>();
        static const std::regex kWord(R"([A-Za-z]+)");
        for (auto it = std::sregex_iterator(ms.begin(), ms.end(), kWord); it != std::sregex_iterator(); ++it)
            s.mainStats.push_back(it->str());
    }

    // Facts read from the skill's own row up to level 20; damaging skills repeat the level-20 row above 20 and
    // scale with the per-level multiplier instead.
    const int row = std::clamp(s.level, 1, kBaseSkillLevel);
    if (card.contains("level_damage_step") && card["level_damage_step"].is_number())
        s.levelDamageStep = card["level_damage_step"].get<double>() / 100.0;
    const auto& levels = arr(card, "levels");
    if (static_cast<int>(levels.size()) >= row && levels[row - 1].contains("added_damage_effectiveness") &&
        levels[row - 1]["added_damage_effectiveness"].is_number())
        s.addedDamageEffectiveness = levels[row - 1]["added_damage_effectiveness"].get<double>() / 100.0;
    std::string text;
    for (const auto& l : levelText(card, row)) text += normalizeText(l.get<std::string>()) + "\n";
    std::smatch m;
    static const std::regex kDeals(R"(deals (\d+(?:\.\d+)?)-(\d+(?:\.\d+)?) (?:spell |attack |hit )?(\w+) damage)");
    {
        std::string part;
        for (const auto& l : levelText(card, row)) {
            const std::string line = normalizeText(l.get<std::string>());
            std::smatch pm;
            if (!line.empty() && line.back() == ':') part = line.substr(0, line.size() - 1);
            else if (std::regex_search(line, pm, kDeals))
                s.spellParts.push_back({part.empty() ? "hit" : part, std::stod(pm[1].str()), std::stod(pm[2].str())});
        }
    }
    // Damage over time skills: "Deals 932 Persistent Fire Damage every second", "Deals 981 Spell Erosion Damage every
    // second", "... every second for 2s".
    static const std::regex kDot(R"(deals (\d+(?:\.\d+)?) (?:persistent |spell |attack )*(\w+) damage (?:every|per) second)");
    if (std::regex_search(text, m, kDot)) {
        s.dotPerSecond = std::stod(m[1].str());
        if (auto mask = damageTypeMaskFromString(m[2].str())) {
            for (DamageType t : kAllDamageTypeList)
                if (*mask == bit(t)) s.damageType = t;
        }
    }
    if (std::regex_search(text, m, kDeals)) {
        s.baseMin = std::stod(m[1].str());
        s.baseMax = std::stod(m[2].str());
        if (auto mask = damageTypeMaskFromString(m[3].str())) {
            for (DamageType t : kAllDamageTypeList)
                if (*mask == bit(t)) s.damageType = t;
        }
    }
    // Attack hit components: a "Name:" line names the component whose "Deals X% Weapon Attack Damage" follows; some
    // cards leave out "Deals" (Berserking Blade's "Sweep Slash:" / "Steep Strike:" then "421% Weapon Attack Damage").
    static const std::regex kWeaponPct(R"((?:^|deals )(\d+(?:\.\d+)?)% weapon attack damage)");
    // Combo stages (owner): "Deals 6 hit(s) of damage in total"; the Finisher deals one more hit per Combo Point
    // consumed, up to a cap (Crescent Slash), or one more Clone per point with its own falloff (Spectral Slash).
    static const std::regex kHits(R"(deals (\d+) hit(?:\(s\)|s)? of damage in total)");
    static const std::regex kPerPoint(R"(deals an additional hit of damage for every combo point consumed, up to (\d+))");
    // Spectral Slash (owner's test): the Finisher always makes 1 Clone, and 2 points made 2 more; each Clone hit
    // showed 30% of the Finisher's own hit. "Up to 4 Clone(s)" caps the Clones from points, not the base one.
    static const std::regex kPerPointClone(R"(generates 1 additional clone for every combo point consumed, up to (\d+))");
    static const std::regex kCloneFalloff(R"(falloff coefficient of the clones' shotgun effect is (\d+(?:\.\d+)?)%)");
    std::string component;
    for (const auto& l : levelText(card, row)) {
        const std::string line = normalizeText(l.get<std::string>());
        std::smatch pm;
        if (!line.empty() && line.back() == ':') component = line.substr(0, line.size() - 1);
        else if (std::regex_search(line, pm, kWeaponPct))
            s.attackComponents.push_back({component.empty() ? "hit" : component, std::stod(pm[1].str())});
        else if (s.attackComponents.empty()) continue;
        else if (line.starts_with("fires ") && line.find("in its base state") != std::string::npos)
            s.projectiles.component = s.attackComponents.back().name;
        else if (std::regex_search(line, pm, kHits)) s.attackComponents.back().hits = std::stod(pm[1].str());
        else if (std::regex_search(line, pm, kPerPoint)) s.attackComponents.back().hitsPerPointCap = std::stoi(pm[1].str());
        else if (line.starts_with("on hit, inflicts mark")) s.attackComponents.back().inflictsMark = true;
        else if (std::regex_search(line, pm, kPerPointClone)) {
            s.attackComponents.back().hitsPerPointCap = std::stoi(pm[1].str());
            s.attackComponents.back().baseExtraHits = 1;
        }
        else if (std::regex_search(line, pm, kCloneFalloff)) s.attackComponents.back().extraHitFalloffPct = std::stod(pm[1].str());
    }
    // Double Thrusts (its description: "thrusts forward twice"): each thrust is a hit.
    for (const auto& block : arr(card, "description"))
        for (const auto& l : block)
            if (l.is_string() && normalizeText(l.get<std::string>()).find("thrusts forward twice") != std::string::npos)
                for (auto& c : s.attackComponents)
                    if (c.name == "thrust") c.hits = 2.0;
    static const std::regex kExtra(R"(generates 1 additional .*? for every \+(\d+) projectile quantity, up to \+(\d+))");
    if (std::regex_search(text, m, kExtra)) {
        s.projectiles.extraPer = std::stod(m[1].str());
        s.projectiles.extraCap = std::stoi(m[2].str());
    }
    // Terra (tlidb manual, owner 2026-10-28): "Frost Terra lasts for 6s", "The maximum stacks of Terra Charge are 1",
    // "Gain 1 stack of Terra Charge per 0.5s"; eruptions "Rains down a wave of Comets every 0.8s. This interval is
    // affected by Cast Speed" with "Each wave rains down 3 Comet(s)". Haunting Abomination's interval also takes
    // additional Cast Speed ("Bonuses and additional bonuses for Cast Speed are also applied to the Interval").
    static const std::regex kTerraLasts(R"((?:^|\n)(?:[\w ]*? )?(?:terra|thornfield) lasts (?:for )?(\d+(?:\.\d+)?) ?s)");
    static const std::regex kTerraMax(R"(the maximum stacks? of terra charge (?:are|is) (\d+))");
    static const std::regex kTerraRestore(R"(gain 1 stack of terra charge (?:per|every) (\d+(?:\.\d+)?) ?s)");
    static const std::regex kEruption(
        R"((?:rains down a wave of \w+ every|erupts every|currents generation interval:) (\d+(?:\.\d+)?) ?s\.? (?:this interval is affected by cast speed|\(affected by cast speed\)))");
    static const std::regex kEruptionMore(
        R"(every (\d+(?:\.\d+)?) ?s\. bonuses and additional bonuses for cast speed are also applied to the interval)");
    static const std::regex kEruptionHits(R"(each (?:wave rains down|eruption fires) (\d+) \w+)");
    if (std::regex_search(text, m, kTerraLasts)) s.terra.duration = std::stod(m[1].str());
    if (std::regex_search(text, m, kTerraMax)) s.terra.chargeMax = std::stod(m[1].str());
    if (std::regex_search(text, m, kTerraRestore)) s.terra.chargeRestore = std::stod(m[1].str());
    if (std::regex_search(text, m, kEruption)) s.terra.eruptionInterval = std::stod(m[1].str());
    if (std::regex_search(text, m, kEruptionMore)) {
        s.terra.eruptionInterval = std::stod(m[1].str());
        s.terra.eruptionMoreCastSpeed = true;
    }
    if (std::regex_search(text, m, kEruptionHits)) s.terra.eruptionHits = std::stod(m[1].str());
    static const std::regex kWaveToHit(R"((\d+(?:\.\d+)?)% of the damage increase per barrage wave of this skill is also applied to \w+'s hit damage)");
    if (std::regex_search(text, m, kWaveToHit)) s.terra.barrageWaveToHit = std::stod(m[1].str()) / 100.0;
    // Sentries: "Deals damage once every 1s" / "deals damage 1 time every 1s", "Base Sentry Cast Frequency is 100% of
    // average Weapon Attack Speed", "Skill's max base Sentry quantity is 1".
    if (s.tags & bit(SkillTag::Sentry)) {
        static const std::regex kSentryInterval(R"(deals damage (?:once|1 time) every (\d+(?:\.\d+)?) ?s)");
        static const std::regex kSentryWeapon(R"(base sentry cast frequency is (?:equal to )?100% of average weapon attack speed)");
        static const std::regex kSentryQuantity(R"(max base sentry quantity is (\d+))");
        if (std::regex_search(text, m, kSentryInterval)) s.sentry.interval = std::stod(m[1].str());
        s.sentry.weaponSpeed = std::regex_search(text, kSentryWeapon);
        if (std::regex_search(text, m, kSentryQuantity)) s.sentry.baseQuantity = std::stod(m[1].str());
    }
    if (static const std::regex kJumpsRepeat(R"(can jump at the same enemy repetitively)"); std::regex_search(text, kJumpsRepeat))
        s.projectiles.jumpsRepeat = true;
    // Ghost Blade Einherjar: "Upon reaching the max Multistrike Count, this attack causes an explosion": its Explosion
    // part comes on each attack at the max count (owner, 2026-10-30: the max count is wherever the chain ends, so the
    // last attack, and with an initial count every attack that starts there).
    // (The card's summary, not its level rows.)
    if (card.contains("description") && !card["description"].empty() && card["description"][0].is_array()) {
        static const std::regex kChainEnd(R"(upon reaching the max multistrike count, this attack causes an? (\w+))");
        for (const auto& l : card["description"][0]) {
            const std::string summary = normalizeText(l.get<std::string>());
            if (std::regex_search(summary, m, kChainEnd)) s.chainEndComponent = m[1].str();
        }
    }
    // Forking Thunder (owner, 2026-10-30): "Electric spear forks up to 2 time(s)", "Forks into 2 projectile(s) by
    // default", "Bonuses to Projectile Quantity apply to the number of Secondary Projectiles for each fork, up to +6".
    {
        static const std::regex kForks(R"(forks up to (\d+) times?)");
        static const std::regex kForkInto(R"(forks into (\d+) projectiles?(?:\(s\))? by default)");
        static const std::regex kForkCap(R"(secondary projectiles for each fork, up to \+(\d+))");
        if (std::regex_search(text, m, kForkInto)) {
            s.projectiles.forkProjectiles = std::stod(m[1].str());
            if (std::regex_search(text, m, kForks)) s.projectiles.forks = std::stoi(m[1].str());
            if (std::regex_search(text, m, kForkCap)) s.projectiles.forkQuantityCap = std::stod(m[1].str());
        }
    }
    if (stats.contains("Cooldown")) {
        static const std::regex kNumber(R"((\d+(?:\.\d+)?))");
        const std::string cd = stats["Cooldown"].get<std::string>();
        if (std::smatch cm; std::regex_search(cd, cm, kNumber)) s.cardCooldown = std::stod(cm[1].str());
    }
    std::tie(s.cooldownFloor, s.cooldownCeiling) = cooldownLimits(card);
    // Flame Jet (owner): each eruption fires 2 Fire Bombs and both hit the dummy; ASSUMED the eruption's own hit lands
    // too. Storm Field: a Thunderstrike when the Currents hit 3 or more targets. Nether Grasp: a hit every 0.5 s that
    // Cast Speed does not shorten (owner). Voltaic Ripple: its damage rolls 50%-150% (average 100%, Lucky 116.7%).
    auto part = [&](const std::string& name) -> const MainSkill::SpellPart* {
        for (const auto& p : s.spellParts)
            if (p.name == name) return &p;
        return nullptr;
    };
    static const std::regex kFireBombs(R"(erupts (\d+) fire bomb(?:\(s\)|s)? every (\d+(?:\.\d+)?) ?s\. this interval is affected by cast speed)");
    if (std::regex_search(text, m, kFireBombs)) {
        s.terra.eruptionInterval = std::stod(m[2].str());
        if (const auto* bomb = part("fire bomb"))
            s.extraHits.push_back({"Fire Bomb", bomb->min, bomb->max, std::stod(m[1].str()), 0.0});
    }
    if (const auto* strike = part("thunderstrike"); strike && s.spellParts.size() >= 2)
        s.extraHits.push_back({"Thunderstrike", strike->min, strike->max, 1.0, 3.0});
    static const std::regex kGrasp(
        R"(creates a nether grasp to hit enemies every (\d+(?:\.\d+)?) ?s, dealing (\d+(?:\.\d+)?)-(\d+(?:\.\d+)?) spell)");
    if (std::regex_search(text, m, kGrasp)) {
        s.terra.eruptionInterval = std::stod(m[1].str());
        s.terra.eruptionFixed = true;
        s.baseMin = std::stod(m[2].str());
        s.baseMax = std::stod(m[3].str());
    }
    if (text.find("this damage changes randomly between 50% and 150%") != std::string::npos) s.dotRandomRoll = true;
    // True Flame Immolation (in-game tooltip, owner 2026-10-28): 233 per Focus or Tenacity Blessing stack consumed, and
    // "For every 1% Cooldown Recovery Speed, grants Focus Blessing and Tenacity Blessing with 2.5% Max Stacks after this
    // skill is cast", which makes the skill a source of both.
    if (text.find("for each stack of focus blessing or tenacity blessing consumed") != std::string::npos)
        s.damagePerBlessingConsumed = true;
    static const std::regex kRefill(
        R"(for every (\d+(?:\.\d+)?)% cooldown recovery speed, grants focus blessing and tenacity blessing with (\d+(?:\.\d+)?)% max stacks)");
    if (std::regex_search(text, m, kRefill)) {
        s.blessingRefillPerRecovery = std::stod(m[2].str()) / std::stod(m[1].str());
        for (const char* stat : {"FocusBlessingSource", "TenacityBlessingSource"}) {
            Mod source;
            source.stat = stat;
            source.type = ModType::Flag;
            source.value = 1.0;
            source.source = "Skill: " + s.name;
            b.mods.add(source);
        }
    }
    static const std::regex kFalloff(
        R"((?:shotgun effect falloff coefficient|shotgun effect falloff coefficient of this skill) is (\d+(?:\.\d+)?)%)");
    // "In general, the Projectiles shot by this skill cannot hit the same enemy" (Corrosive Throw, Split Shot, Ice Lances):
    // the card's falloff is only for what grants a Shotgun Effect (issue #8, 2026-12-03: Corrosive Throw's 5 projectiles
    // all hit the dummy).
    static const std::regex kNoSameEnemy(R"(projectiles (?:shot|fired) by this skill cannot hit the same enemy)");
    if (std::regex_search(text, m, kFalloff)) {
        s.projectiles.shotgunFalloffPct = std::stod(m[1].str());
        s.projectiles.hasShotgun = !std::regex_search(text, kNoSameEnemy);
    }
    // Projectile count (owner): the card's base, +1 per +1 Projectile Quantity unless the card rules it out. Skills that
    // count their own projectiles are left alone: Homing Frost Bolt (bolts per 2 Quantity), Ring of Blades (blades
    // per round), Icebound Beam (Icy Blades at max), Inexhaustible Barrage (per wave), Forking Thunder and Moon's
    // Dawn (forks).
    static const std::regex kBaseProjectiles(R"(fires (\d+) projectile(?:s|\(s\))? (?:in its base state|in a row))");
    if (std::regex_search(text, m, kBaseProjectiles)) s.projectiles.base = std::stod(m[1].str());
    static const std::regex kCannotReturn(
        R"((?:projectiles|projectiles fired by this skill|projectiles of this skill) cannot (?:penetrate, jump, (?:or )?)?return|)"
        R"(projectiles launched by this skill are not affected by penetrate, jump, or return effects|)"
        R"(the projectiles fired by this skill cannot return|projectiles from this skill cannot return)");
    s.projectiles.cannotReturn = std::regex_search(text, kCannotReturn);
    static const std::regex kCannotRecall(R"((?:projectiles|projectiles fired by this skill|projectiles of this skill) cannot [a-z, ]*\brecall\b)");
    s.projectiles.cannotRecall = std::regex_search(text, kCannotRecall);
    static const std::regex kBeamsHitSame(R"(the beams fired (?:and explosions caused )?by the skill can hit the same enemy)");
    static const std::regex kBaseBeams(R"(fires (\d+) beams? in its base state)");
    if (std::regex_search(text, kBeamsHitSame)) {
        s.projectiles.beamsHitSame = true;
        if (std::regex_search(text, m, kBaseBeams)) s.projectiles.base = std::stod(m[1].str());
    }
    static const std::regex kNoQuantity(
        R"(not affected by projectile quantity bonuses|projectile quantity is not affected by bonuses|)"
        R"(projectile quantity of this skill is not affected|projectile quantity does not increase)");
    // Corrosion Focus: "Orb Quantity is not affected by Projectile Quantity" (its summary).
    static const std::set<std::string> kOwnCount = {"Ring of Blades", "Icebound Beam", "Inexhaustible Barrage",
                                                    "Forking Thunder", "Moon's Dawn", "Corrosion Focus",
                                                    "Precise: Corrosion Focus"};
    s.projectiles.quantityApplies = (s.tags & bit(SkillTag::Projectile)) && !std::regex_search(text, kNoQuantity) &&
                                  !kOwnCount.contains(s.name);
    static const std::regex kCondense(R"(base condensation time: (\d+(?:\.\d+)?)s)");
    if (std::regex_search(text, m, kCondense)) s.projectiles.condensationTime = std::stod(m[1].str());
    static const std::regex kEfficiency(R"(cast speed affects .*?condensation time at (\d+(?:\.\d+)?)% efficiency)");
    if (std::regex_search(text, m, kEfficiency)) s.projectiles.condensationCastSpeedEfficiency = std::stod(m[1].str()) / 100.0;
}

// A canvas support's fixed lines (owner's 1-star Blitz Strike tooltip, 2026-12-03): every star shows all of the card's
// lines (tlidb's first description block), but a saved support holds only the first of them and its star's tier line.
// The card's "+20% additional damage" is the 5-star bonus the star count already gives (kCanvasStarDamage); lines the
// support already holds (by shape, numbers left out) are not added twice.
void canvasFixedLines(BuildState& b, const nlohmann::json& card, const nlohmann::json& sup, const std::string& source,
                      const std::string& skill, int minions) {
    const auto& description = card.value("description", nlohmann::json::array());
    if (!description.is_array() || description.empty() || !description[0].is_array()) return;
    static const std::regex kRange(R"(\(#–#\))");
    auto shape = [](const std::string& line) { return std::regex_replace(lineShape(line), kRange, "#"); };
    std::set<std::string> held;
    // A saved line may join several of the card's lines with a line break or a literal "\n" (Freezing Point).
    static const std::regex kJoin(R"(\\n|\n)");
    for (const auto& l : arr(sup, "lines")) {
        if (!l.is_string()) continue;
        const std::string text = l.get<std::string>();
        for (std::sregex_token_iterator it(text.begin(), text.end(), kJoin, -1), end; it != end; ++it) held.insert(shape(*it));
    }
    static const std::regex kStarBonus(R"(^\+\d+% additional damage for the supported skill$)", std::regex::icase);
    for (const auto& l : description[0]) {
        if (!l.is_string()) continue;
        const std::string line = l.get<std::string>();
        if (line.starts_with("Supports ") || line.starts_with("This skill can only be installed") ||
            std::regex_match(line, kStarBonus) || held.contains(shape(line)))
            continue;
        addLine(b, line, source, {.scope = skill, .minions = minions});
    }
}

void loadSupports(BuildState& b, const GameData& data, const nlohmann::json& supports, const std::string& skill,
                  int minions = 1) {
    // A support gains the levels of every tag on its card, besides Support Skill Level and All Skills' levels: "+1
    // Fire Skill Level" raises Fire Explosion, "+1 Spell Skill Level" Overload (owner, 2026-10-29), and so does gear's
    // "Main Skill is supported by Lv. 39 Cataclysm" (owner, 2026-11-03). A support marked fixed_level keeps its level.
    auto levelOf = [&](const nlohmann::json& sup) {
        const nlohmann::json* card = data.skill(sup.value("name", ""));
        return sup.value("fixed_level", false) ? sup.value("level", kBaseSkillLevel)
                                               : skillLevel(b, bit(SkillTag::Support) | (card ? cardTags(*card) : 0),
                                                            sup.value("level", kBaseSkillLevel));
    };
    // The same support twice on one skill (a socketed gem and gear's "Main Skill is supported by"): only the copy with
    // the higher level applies (owner, 2026-11-01); the first one on a tie. A support and its Precise version are the
    // same support (owner, 2026-11-22: they cannot be on together).
    std::map<std::string, std::size_t> kept;
    for (std::size_t i = 0; i < supports.size(); ++i) {
        const auto& sup = supports[i];
        if (!sup.is_object() || sup.value("name", "").empty() || sup.contains("stars")) continue;
        auto [at, fresh] = kept.try_emplace(skillFamily(data.skills, sup.value("name", "")), i);
        if (!fresh && levelOf(sup) > levelOf(supports[at->second])) at->second = i;
    }
    for (std::size_t i = 0; i < supports.size(); ++i) {
        const auto& sup = supports[i];
        if (!sup.is_object() || sup.value("name", "").empty()) continue;   // empty support slot
        const std::string name = sup.value("name", "");
        if (auto at = kept.find(skillFamily(data.skills, name)); at != kept.end() && at->second != i) {
            const std::string other = supports[at->second].value("name", "");
            b.lines.push_back({"Support: " + name + " (" + skill + ")", "Lv. " + std::to_string(levelOf(sup)) + " " + name,
                               true, true,
                               other == name ? "inactive: a higher-level copy of this support is on the skill (only one applies)"
                                             : "inactive: " + other + " is on the skill (only one of the two applies)"});
            continue;
        }
        const nlohmann::json* card = data.skill(name);
        const int supportLevel = levelOf(sup);
        b.skillLevels[skill + "|" + name] = supportLevel;
        b.skillLevelMakeup[skill + "|" + name] = {sup.value("level", kBaseSkillLevel),
                                                 bit(SkillTag::Support) | (card ? cardTags(*card) : 0), sup.value("fixed_level", false)};
        const std::string source = "Support: " + name + " (" + skill + ")";
        // Activation Media cast the skill for the player, except Still Attack and Motionless, which attack while the
        // player stands still (owner).
        if (skill == b.main.name && name.starts_with("Activation Medium:") && name != "Activation Medium: Still Attack" &&
            name != "Activation Medium: Motionless")
            b.main.autoCast = true;
        // Triggered skills cannot activate Spell Burst, except through Burst Activation, which "attempts to trigger the
        // supported skill's Spell Burst" (owner, 2026-10-30).
        if (skill == b.main.name && name == "Activation Medium: Burst Activation") b.main.triggerCanBurst = true;
        if (skill == b.main.name && name.starts_with("Activation Medium:")) b.main.medium = name;
        // A main skill a support triggers counts as a Triggered Skill (owner, 2026-11-01), for "when this skill is
        // triggered" and "for Triggered Skills". Only a card that triggers the supported skill itself: "trigger
        // Multistrike" (Multistrike), double casting, marks and the like do not (owner, 2026-12-04: Multistrike turned
        // it on for Rehan2 Spectral Slash).
        if (skill == b.main.name && card && card->contains("description")) {
            static const std::regex kTriggersSkill(
                R"(triggers? the supported skill|supported skill can now be triggered|triggers? a base or enhanced skill|triggers the ultimate)",
                std::regex::icase);
            if (std::regex_search((*card)["description"].dump(), kTriggersSkill)) b.config.flags["skill triggered"] = true;
        }
        // Spell Tangle: "The supported skill is cast as a Spell Tangle" (owner, 2026-11-01): 2 Tangles at base, each
        // casting at your Cast Speed, + Max Tangle Quantity up to 4. Its "+25% additional damage" is read below.
        // A skill whose card says "cannot_tangle" (owner, 2026-11-08: True Flame Immolation) is never cast as a
        // Tangle; only Spell Tangle's additional damage line works on it.
        const nlohmann::json* skillCard = data.skill(skill);
        const bool canTangle = !(skillCard && skillCard->value("cannot_tangle", false));
        if (name == "Spell Tangle" && skill == b.main.name && canTangle) {
            b.main.spellTangle = true;
            b.main.tags |= bit(SkillTag::Tangle);
        }
        if (name == "Clockwork Core") {
            if (skill == b.main.name) {
                b.main.clockworkCore = true;
                b.main.tags |= bit(SkillTag::Tangle) | bit(SkillTag::ClockworkCore);
            }
            continue;
        }
        if (sup.contains("stars")) {
            int stars = std::clamp(sup.value("stars", 1), 1, 5);
            if (kCanvasStarDamage[stars] > 0)
                addLine(b, "+" + std::to_string(static_cast<int>(kCanvasStarDamage[stars])) +
                               "% additional damage for the supported skill",
                        source, {.scope = skill});
            addLines(b, arr(sup, "lines"), source, {.scope = skill, .minions = minions});
            if (card) canvasFixedLines(b, *card, sup, source, skill, minions);
            continue;
        }
        // Canvas supports (Noble, Magnificent) have tiers too, but keep their lines in the build ("stars" above).
        if (card && card->contains("tiers") && !name.ends_with("(Noble)") && !name.ends_with("(Magnificent)")) {
            for (const std::string& line : activationMediumLines(*card, sup)) addLine(b, line, source, {.scope = skill});
            continue;
        }
        // A support with fixed lines and no level table on tlidb (Thrive in Adversity): its card's lines, the second
        // block of its description.
        if (card && card->value("levels", nlohmann::json::array()).empty() && card->contains("description") &&
            (*card)["description"].is_array() && (*card)["description"].size() >= 2) {
            addLines(b, (*card)["description"][1], source, {.scope = skill, .minions = minions});
            continue;
        }
        if (!card || card->value("levels", nlohmann::json::array()).empty()) {
            b.lines.push_back({source, name, false, false, "no level table for this support"});
            continue;
        }
        // Periodic Burst: "Gains a stack of buff when using the supported skill every 6s: +30% Attack and Cast Speed
        // after using a Mobility Skill" and "The buff lasts 2s": not always up (owner, 2026-11-02). ASSUMED: up for its
        // duration once per interval (2 s of every 6 s), Skill Effect Duration and Cooldown Recovery Speed not counted.
        static const std::regex kStackEvery(R"(gains a stack of buff when using the supported skill every ([\d.]+) ?s)",
                                            std::regex::icase);
        static const std::regex kBuffLasts(R"(^the buff lasts ([\d.]+) ?s$)", std::regex::icase);
        double stackUptime = 1.0;
        {
            double every = 0.0, lasts = 0.0;
            std::smatch m;
            for (const auto& l : levelText(*card, supportLevel)) {
                const std::string line = l.get<std::string>();
                if (std::regex_search(line, m, kStackEvery)) every = std::stod(m[1].str());
                if (std::regex_match(line, m, kBuffLasts)) lasts = std::stod(m[1].str());
            }
            if (every > 0.0 && lasts > 0.0) stackUptime = std::min(1.0, lasts / every);
        }
        for (const auto& l : levelText(*card, supportLevel)) {
            std::string line = l.get<std::string>();
            if (stackUptime < 1.0 && std::regex_search(line, kStackEvery)) {
                addLine(b, line, source, {.scope = skill, .multiplier = stackUptime, .minions = minions});
                continue;
            }
            // "while the supported skill lasts" buffs everything while that skill is active.
            static const std::regex kLasts(R"(while the supported skill lasts)", std::regex::icase);
            if (std::regex_search(line, kLasts)) {
                addLine(b, std::regex_replace(line, kLasts, "while " + skill + " is active"), source);
                continue;
            }
            addLine(b, line, source, {.scope = skill, .minions = minions});
        }
    }
}

// Returns whether the skill is an Aura (for "when affected by 5 or more Auras").
bool loadAura(BuildState& b, const GameData& data, const std::string& name, int level, const std::string& source) {
    const nlohmann::json* card = data.skill(name);
    if (!card) {
        b.lines.push_back({source, name, false, false, "unknown aura skill"});
        return false;
    }
    const std::string auraName = card->value("name", name);
    // Precise: Cruelty's "+2.5% additional Aura Effect per stack of the buff ... (Not affected by Aura Effects)" raises only
    // Cruelty's own buff (owner, 2026-10-31), so it is scoped to the aura; so is its chance to gain stacks, which Aura
    // Effect does not scale.
    static const std::regex kOwnAuraEffect(R"(additional aura effect per stack of the buff|stack(?:s|\(s\))? of buffs when hitting an elite)",
                                           std::regex::icase);
    nlohmann::json shared = nlohmann::json::array();
    for (const auto& l : levelText(*card, level)) {
        if (l.is_string() && std::regex_search(l.get<std::string>(), kOwnAuraEffect)) addLine(b, l.get<std::string>(), source, {.scope = auraName});
        else shared.push_back(l);
    }
    for (auto [it, end] = b.auraExtras.equal_range(looseKey(auraName)); it != end; ++it) shared.push_back(it->second);
    addLines(b, shared, source, {.effectStat = "AuraEffect", .effectScope = auraName});
    return (cardTags(*card) & bit(SkillTag::Aura)) != 0;
}

// A Focus skill's card (tlidb Focus manual): "Activates Focus and gains a buff:" heads the buff's lines, which Focus
// Effect scales; they end at the first line about Focus Pts or a "Name:" heading. The card's other lines ("+4% additional
// damage for this skill", Thunder Focus's conversion) are the skill's own. The Focus Pts lines are read by focusStrike.
void loadFocus(BuildState& b, const nlohmann::json& card, int level, const std::string& source, bool buffOnly = false) {
    const std::string name = card.value("name", "");
    nlohmann::json buff = nlohmann::json::array(), own = nlohmann::json::array();
    bool inBuff = false;
    for (const auto& l : levelText(card, level)) {
        const std::string norm = normalizeText(l.get<std::string>());
        if (norm == "activates focus and gains a buff:") {
            inBuff = true;
            continue;
        }
        if ((!norm.empty() && norm.back() == ':') || norm.find("focus pts") != std::string::npos) inBuff = false;
        (inBuff ? buff : own).push_back(l);
    }
    addLines(b, buff, source, {.effectStat = "FocusEffect", .effectScope = name});
    if (!buffOnly) addLines(b, own, source, {.scope = name});
    b.config.flags.try_emplace("affected by focus", true);
}

// A Spirit Magus summon's Origin: the lines under "Origin of Spirit Magus:" up to the next heading (the parser scales them
// by Origin of Spirit Magus Effect when worded "Gains Origin of ..."; the others get it here).
void loadOrigin(BuildState& b, const nlohmann::json& card, int level, const std::string& source) {
    nlohmann::json origin = nlohmann::json::array();
    bool in = false;
    for (const auto& l : levelText(card, level)) {
        const std::string norm = normalizeText(l.get<std::string>());
        if (norm == "origin of spirit magus:") {
            in = true;
            continue;
        }
        if (!norm.empty() && norm.back() == ':') in = false;
        if (in) origin.push_back(l);
    }
    addLines(b, origin, source, {.effectStat = "OriginEffect"});
    b.config.flags.try_emplace("affected by origin of spirit magus", true);
}

// How a Focus skill gains and spends its Focus Pts, from its card (owner, 2026-11-03, from the cards):
// Acuteness: 25 Pts per Melee hit at most every 0.2 s; the next Melee hit at 100 Pts strikes.
// Ice: 30 Pts every 0.4 s while hitting a Frostbitten enemy; at 100 Pts its storm spends 45 every 0.5 s on Glacial Spikes.
// Corrosion: 6.5 Pts every 0.1 s; at 100 Pts each cast of another skill spends 50 on an orb explosion, at most every 0.15 s.
// Thunder: 5 Pts per 2 m moved; at 100 Pts a non-Mobility Attack spends 100 on a Thunderstrike.
// Flame: only a defeat sets it off, so it never strikes the dummy (none returned).
std::optional<BuildState::FocusStrike> focusStrike(const nlohmann::json& card, int level) {
    std::string text;
    for (const auto& l : levelText(card, level)) text += normalizeText(l.get<std::string>()) + "\n";
    BuildState::FocusStrike f;
    f.name = card.value("name", "");
    std::smatch m;
    static const std::regex kMelee(R"(gains ([\d.]+) focus pts on melee hits\. interval: ([\d.]+) ?s)");
    static const std::regex kFrostbitten(R"(gains ([\d.]+) focus pts when dealing damage to frostbitten enemies\. interval: ([\d.]+) ?s)");
    static const std::regex kStorm(R"(consumes ([\d.]+) focus pts every ([\d.]+) ?s)");
    static const std::regex kCap(R"(for every 1% focus speed, \+1% focus pts gained, up to \+([\d.]+)%)");
    static const std::regex kTime(R"(every ([\d.]+) ?s, the skill gains ([\d.]+) focus pts)");
    static const std::regex kOrb(R"(casting other skills will consume ([\d.]+) focus pts.*?interval: ([\d.]+) ?s)");
    static const std::regex kMoving(R"(for every ([\d.]+) ?m moved, the skill gains ([\d.]+) focus pts)");
    static const std::regex kIgnite(R"(gains ([\d.]+) focus pts when inflicting ignite)");
    static const std::regex kTriggerCap(R"(can be triggered up to (\d+) time(?:\(s\))? every ([\d.]+) ?s)");
    if (std::regex_search(text, m, kMelee)) {
        f.gain = f.trigger = "melee hit";
        f.pts = std::stod(m[1].str());
        f.per = std::stod(m[2].str());
    } else if (std::regex_search(text, m, kFrostbitten)) {
        f.gain = "frostbitten hit";
        f.pts = std::stod(m[1].str());
        f.per = std::stod(m[2].str());
        if (!std::regex_search(text, m, kStorm)) return std::nullopt;
        f.trigger = "storm";
        f.cost = std::stod(m[1].str());
        f.minInterval = std::stod(m[2].str());
        if (std::regex_search(text, m, kCap)) f.gainCap = std::stod(m[1].str()) / 100.0;
    } else if (std::regex_search(text, m, kTime)) {
        f.gain = "time";
        f.per = std::stod(m[1].str());
        f.pts = std::stod(m[2].str());
        if (!std::regex_search(text, m, kOrb)) return std::nullopt;
        f.trigger = "cast";
        f.cost = std::stod(m[1].str());
        f.minInterval = std::stod(m[2].str());
    } else if (std::regex_search(text, m, kMoving)) {
        f.gain = "moving";
        f.per = std::stod(m[1].str());
        f.pts = std::stod(m[2].str());
        f.trigger = "attack";
    } else if (std::regex_search(text, m, kIgnite)) {
        // Flame Focus: a defeat sets it off, which the dummy never gives (Flint's "on hit" changes it, loadBuild).
        f.gain = "ignite";
        f.pts = std::stod(m[1].str());
        f.trigger = "defeat";
        if (std::regex_search(text, m, kTriggerCap)) f.minInterval = std::stod(m[2].str()) / std::stod(m[1].str());
    } else {
        return std::nullopt;
    }
    return f;
}

} // namespace

// Skills last: their levels depend on every "+X Skill Level" mod loaded above.
void LoadContext::skillSlots() {
    skills = build.value("skills", nlohmann::json::object());
    // Necklace of Inverse: 5 active and 4 passive skill slots, less the ones with a skill in them.
    for (const auto& [part, slots] : {std::pair{"active", 5}, {"passive", 4}}) {
        int filled = 0;
        for (const auto& s : skills.value(part, nlohmann::json::array())) filled += s.is_object() && !s.value("name", "").empty() ? 1 : 0;
        b.config.vars.try_emplace(std::string("empty ") + part + " skill slot", static_cast<double>(std::max(0, slots - filled)));
    }
    // Immolating World: "Replaces the Main Skill with Lv. 23 True Flame Immolation". That skill takes the main skill's
    // slot (slot 1 when there is none) at that level, keeping the slot's supports; level mods add to it as usual.
    for (const Mod& m : b.mods.mods()) {
        if (m.stat != "ReplaceMainSkill") continue;
        const nlohmann::json* card = data.skill(m.group);
        if (!card || !skills.contains("active") || !skills["active"].is_array() || skills["active"].empty()) break;
        auto& active = skills["active"];
        const std::string replaced = skills.value("real_main", skills.value("main", ""));
        std::size_t slot = 0;
        for (std::size_t i = 0; i < active.size(); ++i)
            if (active[i].is_object() && !replaced.empty() && active[i].value("name", "") == replaced) slot = i;
        if (!active[slot].is_object()) active[slot] = {{"supports", nlohmann::json::array()}};
        const std::string name = card->value("name", m.group);
        active[slot]["name"] = name;
        active[slot]["level"] = static_cast<int>(m.value);
        if (skills.value("main", "") == replaced) skills["main"] = name;
        if (skills.contains("real_main")) skills["real_main"] = name;
        break;
    }
    b.main.name = skills.value("main", "");
}

// Full DPS works out other skills in the main skill's place; "Main Skill" lines stay with the build's own main skill
// (owner, 2026-11-01): its Main tag, gear supports and triggers.
void LoadContext::realMainSkill() {
    realMain = skills.value("real_main", b.main.name);
}

// Empower Skills (tlidb Empower manual): "Casts the skill and gains Euphoria:" and the lines up to the next label are
// a buff on the caster, scaled by the skill's Empower Effect. Applied at the end, once the build's Cooldown Recovery
// Speed and Skill Effect Duration are known.
auto LoadContext::readEmpower(const nlohmann::json& card, int level, const std::string& name, TagMask tags) -> EmpowerBuff {
    // Other Euphoria labels (owner, 2026-11-02): Ice Bond's "The Ice Sentry grants Euphoria to the character:",
    // Arcane Circle's "Gains Euphoria when an enemy enters the Arcane Circle for the first time:", Speed Phantom's
    // "Euphoria:". Mana Boil's "Gains Euphoria upon casting the skill:" (BMlegolas, 2026-11-21: its +Spell Damage
    // reached no other skill). Thunderlight Bond's "The Thunderlight Sentry grants Euphoria to allies:", Archery Bond's
    // "Sentry grants Euphoria to Nearby allies within 4m:", Star Stalker's "While inside the area, the character gains
    // Euphoria:" (owner, 2026-11-21).
    static const std::regex kGains(
        R"(^(?:casts (?:the|this) skill and (?:gains? [^:]+|lets out a warcry)|at the end of the skill channeling, .* gain euphoria|)"
        R"((?:the [^:]+|sentry) grants euphoria to (?:the character|(?:nearby )?allies[^:]*)|gains euphoria (?:when|upon) [^:]+|)"
        R"(while inside the area, the character gains euphoria|euphoria):$)",
        std::regex::icase);
    // Speed Phantom: its buff's own "lasting for 1.2s", not the Remnant's "lasts 0.65s" before it.
    static const std::regex kLasting(R"(lasting for (\d+(?:\.\d+)?) ?s)", std::regex::icase);
    static const std::regex kPerStack(R"(^\+?([\d.]+)% additional empower effect for this skill for every 1 channeled stack$)");
    static const std::regex kAtMax(R"(stops at max channeled stacks, \+([\d.]+) ?s duration)");
    static const std::regex kLabel(R"(^[^:]+:$)");
    static const std::regex kLasts(R"(lasts (?:for )?(\d+(?:\.\d+)?) ?s)", std::regex::icase);
    EmpowerBuff buff{name, tags, nlohmann::json::array(), 0.0, 0.0, ""};
    bool inBuff = false;
    for (const auto& l : levelText(card, level)) {
        const std::string line = l.get<std::string>();
        std::smatch m;
        if (std::regex_search(line, m, kLasts) && buff.duration == 0.0) buff.duration = std::stod(m[1].str());
        const std::string lower = normalizeText(line);
        if (std::regex_match(lower, m, kPerStack)) buff.effectPerStack = std::stod(m[1].str());
        else if (std::regex_search(lower, m, kAtMax)) buff.durationAtMax = std::stod(m[1].str());
        else if (std::regex_match(line, kGains)) inBuff = true;
        else if (std::regex_match(line, kLabel)) inBuff = false;
        else if (inBuff) {
            if (std::regex_search(line, m, kLasting)) buff.duration = std::stod(m[1].str());
            buff.lines.push_back(line);
        }
        // Fixate: "Casts the skill and Marks enemies within 10m" (a Mark source, owner: always up).
        else if (normalizeText(line).starts_with("casts the skill and marks enemies")) addLine(b, line, "Skill: " + name);
    }
    // Dark Gate: its "Lasts 3s" is only on the card's summary, "Casts this skill and gains Euphoria: ... Lasts 3s".
    if (buff.duration == 0.0)
        for (const auto& block : arr(card, "description"))
            for (const auto& l : block)
                if (const std::string line = l.is_string() ? l.get<std::string>() : ""; line.find("Euphoria") != std::string::npos)
                    if (std::smatch m; std::regex_search(line, m, kLasts)) buff.duration = std::stod(m[1].str());
    // Nourishment of Life: "Casts the skill and creates an area that follows the caster for 6s."
    static const std::regex kAreaFor(R"(creates an area that follows the caster for ([\d.]+) ?s)");
    if (buff.duration == 0.0)
        for (const auto& l : levelText(card, level))
            if (const std::string line = l.is_string() ? l.get<std::string>() : ""; !line.empty())
                if (std::smatch m; std::regex_search(line, m, kAreaFor)) buff.duration = std::stod(m[1].str());
    static const std::regex kNumber(R"((\d+(?:\.\d+)?))");
    const std::string cd = obj(card, "stats").value("Cooldown", "");
    if (std::smatch m; std::regex_search(cd, m, kNumber)) buff.cooldown = std::stod(m[1].str());
    std::tie(buff.cooldownFloor, buff.cooldownCeiling) = cooldownLimits(card);
    return buff;
}

// Gear-triggered curses ("Triggers Lv. 20 Timid Curse upon dealing damage to enemies"): the curse at that level
// (owner, 2026-10-31: Skill Level mods such as +2 to All Skills' Levels do not raise gear-given skills), scaled
// by Curse Effect. Gear-triggered Empower skills ("Triggers
// Lv. 20 Aim while standing still. Interval: 1 s"): the skill's own cooldown still holds the buff back, shortened by
// Cooldown Recovery Speed and lengthened by Skill Effect Duration like a slotted one (owner, 2026-10-29), and only
// while the trigger's condition holds. Other triggered skills are not modelled yet.
// Other gear-triggered skills (owner, 2026-11-01): a Warcry's buff like a slotted Warcry's; Defensive skills and
// skills that only deal damage add nothing (their own damage is not counted). A trigger's cooldown or interval holds
// the buff back no sooner than that.
// "when Minions deal damage" triggers (a curse from gear): the build has Minions while it has a Summon skill.
// "The nearest Synthetic Troop Minion" lines need a Synthetic Troop skill (its card's "Synthetic Troop" tag).
void LoadContext::gearCurses() {
    for (const auto& s : skills.value("active", nlohmann::json::array()))
        if (const nlohmann::json* card = s.is_object() ? data.skill(s.value("name", "")) : nullptr;
            card && (cardTags(*card) & bit(SkillTag::Summon))) {
            b.config.flags.try_emplace("has minions", true);
            for (const auto& tag : card->value("tags", nlohmann::json::array()))
                if (tag.is_string() && tag.get<std::string>() == "Synthetic Troop")
                    b.config.flags.try_emplace("has synthetic troops", true);
        }
}

// Allies an aura affects ("+5% Aura Effect for each ally affected", Precise: Safety in Numbers): your minions and
// your follower (owner, 2026-11-02). A Summon skill's "summons up to N Minions" or "Summons N ...", else 1.
// Config "allies affected" sets it.
void LoadContext::auraAllies() {
    {
        double allies = build.contains("follower") && !build["follower"].value("name", "").empty() ? 1.0 : 0.0;
        static const std::regex kSummons(R"(summons (?:up to )?(\d+) )", std::regex::icase);
        for (const auto& s : skills.value("active", nlohmann::json::array())) {
            const nlohmann::json* card = s.is_object() ? data.skill(s.value("name", "")) : nullptr;
            if (!card || !(cardTags(*card) & bit(SkillTag::Summon))) continue;
            int count = 1;
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& l : block.is_array() ? block : nlohmann::json::array({block})) {
                    std::smatch sm;
                    const std::string text = l.is_string() ? l.get<std::string>() : "";
                    if (std::regex_search(text, sm, kSummons)) count = std::max(count, std::stoi(sm[1].str()));
                }
            allies += troops(*card, count);
        }
        b.config.vars.try_emplace("allies affected", allies);
    }
    // "Triggers ... while standing still": the player stops now and then to trigger it (owner, 2026-11-02).
    b.config.flags.try_emplace("stands still to trigger gear skills", true);
    // Flags the gear triggers and Blur sources read (owner, 2026-11-03): a Terra skill in the build ("chance to gain Blur
    // when casting a Terra Skill"), a way to gain Tenacity Blessing ("Gaining Tenacity Blessing triggers Lv. 25 Scorch"),
    // being Ignited yourself (Dragon Breath Armor), and moving: "moved recently" is on when a line reads it, as below.
    for (const auto& s : skills.value("active", nlohmann::json::array()))
        if (const nlohmann::json* card = s.is_object() ? data.skill(s.value("name", "")) : nullptr;
            card && (cardTags(*card) & bit(SkillTag::Terra)))
            b.config.flags.try_emplace("has terra skill", true);
    for (const Mod& m : b.mods.mods()) {
        if (m.stat.starts_with("TenacityBlessingSource") && !m.stat.ends_with("OffDummy"))
            b.config.flags.try_emplace("gains tenacity blessing", true);
        if (m.stat == "SelfIgnited") b.config.flags.try_emplace("you are ignited", true);
        // Gemma's Purgatory follows you: the dummy is in it while it is up (SkillDps blends its uptime).
        if (m.stat == "PurgatorySource") b.config.flags.try_emplace("in purgatory", true);
        // Selena's Tides (owner, 2026-11-10): you and the dummy are on one unless the Config says not.
        if (m.stat == "TideSource") {
            b.config.flags.try_emplace("on the tide", true);
            b.config.flags.try_emplace("enemy on the tide", true);
        }
        // Rosa's Holy Domain (owner, 2026-11-10): up with you and the dummy inside, Murderous Intent at its max 100,
        // unless the Config says not (HolyDomain.cpp; set here so Defences sees them too). Desperation's No Guard
        // counts the channeled stacks lost: its max 2 plus Max Channeled Stacks lines.
        if (m.stat == "HolyDomainSource") {
            b.config.flags.try_emplace("inside the holy domain", true);
            b.config.vars.try_emplace("murderous intent", 100.0);
            b.config.vars.try_emplace("holy domain up", 1.0);
            b.config.vars.try_emplace("improvision stacks", 0.0);   // Improvision: no Block on a dummy unless set
        }
        if (m.stat == "DesperationStacks") {
            const EvalContext ctx{0, 0, &b.config, "", nullptr};
            b.config.vars.try_emplace("no guard stacks lost",
                                      m.value + std::max(0.0, b.mods.sum(ModType::Base, {"MaxChanneledStacks"}, ctx)));
        }
        if (m.stat == "TriggeredSkill" &&
            std::ranges::any_of(m.conditions, [](const Condition& c) { return c.flag == "moved recently"; }))
            b.config.flags.try_emplace("moved recently", true);
    }
}

void LoadContext::triggeredSkills() {
    std::vector<std::tuple<std::string, int, std::string>> triggered;
    std::map<std::string, double> triggerInterval;
    std::vector<std::pair<std::string, std::pair<const nlohmann::json*, int>>> curseTriggers;   // in the order first met
    std::map<std::string, double> curseCooldown;   // each triggered curse's line cooldown (s)
    for (const Mod& m : b.mods.mods()) {
        if (m.stat == "TriggeredSkill")
            triggered.emplace_back(m.group, static_cast<int>(m.value), m.conditions.empty() ? "" : m.conditions.front().flag);
        if (m.stat == "TriggeredSkillInterval") triggerInterval[m.group] = std::max(triggerInterval[m.group], m.value);
    }
    for (const auto& [skill, level, condition] : triggered) {
        const nlohmann::json* card = data.skill(skill);
        const std::string name = card ? card->value("name", skill) : skill;
        const TagMask tags = card ? cardTags(*card) : 0;
        const double interval = triggerInterval.contains(skill) ? triggerInterval[skill] : 0.0;
        if (card && (tags & (bit(SkillTag::Empower) | bit(SkillTag::Warcry)))) {
            EmpowerBuff buff = readEmpower(*card, level, name, tags);
            buff.condition = condition;
            buff.minInterval = interval;
            if (tags & bit(SkillTag::Warcry)) {
                buff.warcry = true;
                static const std::regex kEach(R"(\b((?:for each|per) enemy affected)\b)", std::regex::icase);
                for (auto& l : buff.lines) l = std::regex_replace(l.get<std::string>(), kEach, "$1 by warcry");
            }
            if (!buff.lines.empty()) empowerBuffs.push_back(std::move(buff));
            continue;
        }
        if (card && !(tags & bit(SkillTag::Curse))) {
            b.lines.push_back({"Triggered: " + name, "Triggers " + name, true, true, ""});   // its own damage is not counted
            continue;
        }
        if (!card) {
            b.lines.push_back({"Triggered: " + name, "Triggers " + name, false, false, "no skill card for " + name});
            continue;
        }
        // Only while its condition holds (Onslaughter's Dirge: "while you are wielding a Two-Handed weapon").
        // The Config's switched-off flags are applied at the end, so they are checked here too.
        const bool switchedOff = std::ranges::any_of(arr(cfg, "flags_off"), [&](const nlohmann::json& f) { return f == condition; });
        if (!condition.empty() && (!b.config.flag(condition) || switchedOff)) {
            b.lines.push_back({"Triggered curse: " + name, "Curses enemies with " + name, true, true, "inactive: needs " + condition});
            continue;
        }
        // One curse on the enemy however many lines trigger it (a Vorax Neck's Timid on your damage and on your Minions'
        // damage, 2026-11-11): the highest level among the lines whose condition holds.
        const auto known = std::ranges::find(curseTriggers, name, &std::pair<std::string, std::pair<const nlohmann::json*, int>>::first);
        if (known == curseTriggers.end()) curseTriggers.push_back({name, {card, level}});
        else known->second.second = std::max(known->second.second, level);
        // The shortest cooldown among its lines renews it most often (a line with none: as often as hits come).
        if (!curseCooldown.contains(name) || interval < curseCooldown[name]) curseCooldown[name] = interval;
    }
    for (const auto& [name, cardLevel] : curseTriggers) {
        addLines(b, levelText(*cardLevel.first, cardLevel.second), "Triggered curse: " + name,
                 {.scope = name, .effectStat = "CurseEffect", .effectScope = name});
        b.config.flags["cursed"] = true;
        triggeredCurseTiming(name, *cardLevel.first, cardLevel.second, curseCooldown[name]);
        if (std::ranges::find(b.curses, name) == b.curses.end()) b.curses.push_back(name);
    }
    // "When an Attack Skill is equipped in the second slot": the active skill slots in order (owner, 2026-11-01).
    {
        static const char* kOrdinals[] = {"first", "second", "third", "fourth", "fifth"};
        const nlohmann::json active = skills.value("active", nlohmann::json::array());
        for (std::size_t i = 0; i < active.size() && i < std::size(kOrdinals); ++i) {
            if (!active[i].is_object()) continue;
            const nlohmann::json* card = data.skill(active[i].value("name", ""));
            const TagMask tags = card ? cardTags(*card) : 0;
            for (const auto& [tag, kind] : {std::pair{SkillTag::Attack, "attack"}, std::pair{SkillTag::Spell, "spell"},
                                            std::pair{SkillTag::Empower, "empower"}})
                if (tags & bit(tag)) b.config.flags[std::string(kind) + " skill in " + kOrdinals[i] + " slot"] = true;
        }
    }
}

// A curse a gear or talent line triggers: its card's duration, renewed on that line's cooldown or as hits come (owner,
// 2026-11-22; SkillDps.cpp curseUptime).
void LoadContext::triggeredCurseTiming(const std::string& name, const nlohmann::json& card, int level, double cooldown) {
    static const std::regex kLasts(R"(lasts ([\d.]+) ?s)", std::regex::icase);
    BuildState::CurseTiming timing{name, cardTags(card)};
    std::smatch m;
    for (const auto& l : levelText(card, level)) {
        const std::string line = l.get<std::string>();
        if (std::regex_search(line, m, kLasts)) timing.duration = std::stod(m[1].str());
    }
    timing.by = BuildState::CurseTiming::By::Trigger;
    timing.triggerCooldown = cooldown;
    b.curseTimings.push_back(std::move(timing));
}

void LoadContext::activeSkillCards() {
    for (const auto& s : skills.value("active", nlohmann::json::array())) {
        if (!s.is_object() || s.value("name", "").empty()) continue;   // empty skill slot
        const std::string name = s.value("name", "");
        b.activeSkills.push_back(name);
        const nlohmann::json* card = data.skill(name);
        // A Focus skill worked out for its strike stays a Passive skill. So does a Spirit Magus in an Active slot (Iris's
        // base traits): the game's tooltip counts "+1 Passive Skill Level" for it there (owner, 2026-11-07: Lv. 13+5).
        const bool passiveMagus = card && card->value("category", "") == "passive" &&
                                  (cardTags(*card) & bit(SkillTag::SpiritMagus)) && (cardTags(*card) & bit(SkillTag::Summon));
        TagMask tags = (card ? cardTags(*card) : 0) |
                       bit(s.value("passive", false) || passiveMagus ? SkillTag::Passive : SkillTag::Active);
        if (name == realMain) tags |= bit(SkillTag::Main);
        if ((tags & bit(SkillTag::Focus)) && !s.value("passive", false)) b.config.flags.try_emplace("focus skill in active slot", true);
        // Iris puts a Spirit Magus in an Active slot (her base traits): its Origin counts there as in a Passive slot.
        if (card && (tags & bit(SkillTag::SpiritMagus)) && (tags & bit(SkillTag::Summon)) && !s.value("passive", false))
            loadOrigin(b, *card, skillLevel(b, tags, s.value("level", kBaseSkillLevel)), "Origin: " + name);
        // "The supported skill gains the Cold Tag" (Chromatic Shot: Condensed Cold and its Fire, Lightning and Erosion
        // forms), "now has the Projectile tag" (Whirling Blade), "becomes an Empower Skill", "Removes the Area tag from
        // the supported skill" (owner, 2026-12-04): on the support's card, so read from there. The tag counts for the
        // skill's level ("+3 Cold Skill Level"), every tag-scoped line and which supports fit.
        for (const auto& sup : s.value("supports", nlohmann::json::array())) {
            const nlohmann::json* supCard = sup.is_object() ? data.skill(sup.value("name", "")) : nullptr;
            if (!supCard) continue;
            const TagChange change = supportTagChange(*supCard);
            tags = (tags | change.add) & ~change.remove;
        }
        const int level = s.value("fixed_level", false) ? s.value("level", kBaseSkillLevel)
                                                        : skillLevel(b, tags, s.value("level", kBaseSkillLevel));
        b.skillLevels[name] = level;
        b.skillLevelMakeup[name] = {s.value("level", kBaseSkillLevel), tags, false};
        // The slot's "Cast by hand" box (owner, 2026-12-04): off, you never cast the skill yourself; an Activation Medium,
        // Preparation or a trigger still does. Its buff, curse and debuffs then come only from those.
        const bool byHand = s.value("hand_cast", true);
        const bool otherwiseCast = !mediumOf(s.value("supports", nlohmann::json::array())).empty();
        if (byHand && name != b.main.name && (tags & bit(SkillTag::Mobility)) &&
            (!b.mobility || ((tags & bit(SkillTag::Attack)) && !(b.mobility->tags & bit(SkillTag::Attack))))) {
            BuildState::MobilitySkill m{name, tags, 1.0};
            const auto stats = card ? card->value("stats", nlohmann::json::object()) : nlohmann::json::object();
            if (stats.contains("Cast Speed")) m.castSpeed = std::stod(stats["Cast Speed"].get<std::string>());
            b.mobility = m;
        }

        if (name == b.main.name) {
            b.main.tags = tags;
            b.main.level = level;
            // Still Attack and Motionless keep attacking while you stand still (owner, 2026-12-04): with the box off (you
            // never press the button) the skill is still cast by you, as with the box on. ASSUMED: at the same rate.
            // Motionless casts attacks and spells, Still Attack only attacks (owner).
            const std::string medium = mediumOf(s.value("supports", nlohmann::json::array()));
            const bool standingMedium = medium == "Activation Medium: Motionless" ||
                                        (medium == "Activation Medium: Still Attack" && (tags & bit(SkillTag::Attack)));
            if (!byHand && !standingMedium) b.main.neverByHand = b.main.autoCast = true;
            if (card) loadMainSkillCard(b, *card);
        }
        nlohmann::json supports = s.value("supports", nlohmann::json::array());
        // Gear: "Main Skill is supported by Lv. 39 Cataclysm" adds that support to the main skill. It gains level bonuses
        // as a socketed support does (owner, 2026-11-03, tested in game; granted auras do not).
        // "Demolisher Skills are supported by Lv. 35 Quick Return": every skill with that tag (owner, 2026-11-03: with
        // level bonuses). Lonesome's line holds only with one Ring worn.
        for (const Mod& m : b.mods.mods()) {
            const bool forMain = m.stat == "SupportMainSkill" && name == realMain;
            const bool forTag = m.stat == "SupportTaggedSkills" && (tags & m.requiredTags) == m.requiredTags;
            if (!(forMain || forTag) || !b.mods.applies(m, EvalContext{tags, 0, &b.config, name, nullptr})) continue;
            if (const nlohmann::json* sup = data.skill(m.group))
                supports.push_back({{"name", sup->value("name", m.group)}, {"level", static_cast<int>(m.value)}});
        }
        stillAttackWillpower(supports);
        // A Module's card: "This skill summons up to 4 Minions".
        int minions = 1;
        if (card && (tags & bit(SkillTag::Summon))) {
            static const std::regex kUpTo(R"(summons up to (\d+) minions)", std::regex::icase);
            std::smatch mm;
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& l : block) {
                    const std::string text = l.is_string() ? l.get<std::string>() : "";
                    if (std::regex_search(text, mm, kUpTo)) minions = std::max(minions, std::stoi(mm[1].str()));
                }
            minions = troops(*card, minions);
        }
        loadSupports(b, data, supports, name, name.starts_with("Module:") ? minions : 1);
        // A Synthetic Troop Module's affixes (set in the Skills tab; tlidb hover text in module_affixes.json): what its
        // minions give you and their Infiltration on the enemy count for you, and the minions' own stats count for this
        // skill's troops (SkillDps).
        nlohmann::json moduleAffixes = s.value("module_affixes", nlohmann::json::array());
        if (moduleAffixes.empty() && data.moduleAffixes.is_object())   // straight from a game import: the log's ids
            for (const auto& id : s.value("module_affix_ids", nlohmann::json::array()))
                for (auto it = data.moduleAffixes.begin(); it != data.moduleAffixes.end(); ++it)
                    if (it->is_object() && id.is_number() && it->value("id", 0LL) == id.get<long long>())
                        moduleAffixes.push_back(it.key());
        for (const auto& affix : moduleAffixes) {
            const std::string affixName = affix.is_string() ? affix.get<std::string>() : std::string();
            if (affixName.empty()) continue;
            const auto it = data.moduleAffixes.is_object() ? data.moduleAffixes.find(affixName) : data.moduleAffixes.end();
            if (!data.moduleAffixes.is_object() || it == data.moduleAffixes.end()) {
                b.lines.push_back({"Module: " + affixName, affixName, false, false, "unknown Module affix"});
                continue;
            }
            for (const auto& l : it->value("lines", nlohmann::json::array())) {
                const std::string line = l.get<std::string>(), n = normalizeText(line);
                const bool forYou = n.find("you and allies") != std::string::npos || n.find("the summoner") != std::string::npos ||
                                    n.find("infiltration") != std::string::npos;
                // The minions' own stats count for this skill's minions (owner, 2026-11-03).
                addLine(b, line, "Module: " + affixName, forYou ? LineOptions{} : LineOptions{.scope = name});
            }
        }

        if (!card) continue;
        const std::string source = "Skill: " + name;
        // Another active skill's ailments stay on the dummy for the skill being worked out (owner, 2026-10-31: Thunder
        // Spike's Numbed and its Glacial Freeze's Frostbite count for Berserking Blade), from its card and its supports.
        // As for a main skill, Numbed needs Lightning hits (a Lightning card) and Frostbite is taken as inflicted. Its
        // other debuffs count too (owner, 2026-11-01: every source of an enemy debuff, not only the main skill's), and its
        // Ignite, Wilt and Trauma when it has the chance and base damage for them (its own, or the build's).
        if (name != b.main.name && !(tags & bit(SkillTag::Curse)) && (byHand || otherwiseCast)) {
            bool numbs = false, frosts = false, noElemental = false;
            std::set<std::string> chance, baseDamage;
            auto note = [&](const Mod& m) {
                numbs = numbs || m.stat == "InflictNumbedOnLightningHit";
                frosts = frosts || m.stat == "InflictFrostbite";
                noElemental = noElemental || m.stat == "CannotInflictElementalAilments" || m.stat == "CannotInflictFrostbite";
                if (m.stat.starts_with("Inflict") && m.value > 0.0 && m.stat != "InflictFrostbite" &&
                    !m.stat.starts_with("InflictNumbed"))
                    b.externalDebuffs.insert(m.stat);
                if (m.stat == "AilmentChance" && m.value > 0.0) chance.insert(m.group);
                if ((m.stat == "AilmentBaseMin" || m.stat == "AilmentFromFlatMin") && m.value > 0.0) baseDamage.insert(m.group);
            };
            for (const auto& l : levelText(*card, level))
                for (const Mod& m : parseModLine(l.get<std::string>(), source).mods) note(m);
            for (const Mod& m : b.mods.mods()) {
                if (m.skillScope == name) note(m);
                else if (m.skillScope.empty() && (m.stat == "AilmentBaseMin" || m.stat == "AilmentFromFlatMin") && m.value > 0.0)
                    baseDamage.insert(m.group);
            }
            inflictedDebuffs(b, *card, levelText(*card, level), name, source);
            if (!noElemental && numbs && (tags & bit(SkillTag::Lightning))) b.externalAilments.push_back("Numbed");
            if (!noElemental && frosts) b.externalAilments.push_back("Frostbite");
            for (const auto& [ailment, label] : {std::pair{"ignite", "Ignite"}, {"wilt", "Wilt"}, {"trauma", "Trauma"}})
                if (chance.contains(ailment) && baseDamage.contains(ailment) && !(noElemental && label == std::string("Ignite")))
                    b.externalAilments.push_back(label);
        }
        if (name == b.main.name) {
            // "Gains a buff when casting this skill:" heads the next line (the buff): read them as one. Wilting Beam's
            // "Cooldown: 1.25s." belongs to its "Reaps ..." line above it.
            static const std::regex kCardCooldown(R"(^\s*cooldown: ?[\d.]+ ?s\.?\s*$)", std::regex::icase);
            nlohmann::json text = nlohmann::json::array();
            for (const auto& l : levelText(*card, level)) {
                const std::string line = l.get<std::string>();
                if (!text.empty() && (normalizeText(text.back().get<std::string>()) == "gains a buff when casting this skill:" ||
                                      (std::regex_match(line, kCardCooldown) &&
                                       normalizeText(text.back().get<std::string>()).starts_with("reaps "))))
                    text.back() = text.back().get<std::string>() + " " + line;
                else text.push_back(line);
            }
            const std::set<std::string> debuffs = inflictedDebuffs(b, *card, text, name, source);
            if (!debuffs.empty()) {
                nlohmann::json rest = nlohmann::json::array();
                for (const auto& l : text)
                    if (!debuffs.contains(lineShape(l.get<std::string>()))) rest.push_back(l);
                text = std::move(rest);
            }
            addLines(b, text, source, {.scope = name});
        } else if ((tags & bit(SkillTag::Curse)) &&
                   (byHand || otherwiseCast || std::ranges::find(b.curseTimings, name, &BuildState::CurseTiming::name) != b.curseTimings.end())) {
            // Curses: their enemy debuff scales with Curse Effect.
            addLines(b, levelText(*card, level), source,
                     {.scope = name, .effectStat = "CurseEffect", .effectScope = name});
            b.config.flags["cursed"] = true;
            b.installedCurses.push_back(name);
            {
                static const std::regex kLasts(R"(lasts ([\d.]+) ?s)", std::regex::icase);
                BuildState::CurseTiming timing{name, tags};
                std::smatch m;
                for (const auto& l : levelText(*card, level)) {
                    const std::string line = l.get<std::string>();
                    if (std::regex_search(line, m, kLasts)) timing.duration = std::stod(m[1].str());
                }
                if (card->contains("stats") && (*card)["stats"].contains("Cooldown"))
                    timing.cooldown = std::atof((*card)["stats"]["Cooldown"].get<std::string>().c_str());
                // Terrain of Malice: "CD of the supported skill is changed to 8s" (curses' own is 0.5 s: owner, 2026-12-03).
                if (instantCast(supports)) timing.cooldown = 8.0;
                timing.medium = mediumOf(supports);
                if (!timing.medium.empty()) timing.by = BuildState::CurseTiming::By::Medium;
                if (!instantCast(supports) && card->value("cast_animation", true) && obj(*card, "stats").contains("Cast Speed") &&
                    (*card)["stats"]["Cast Speed"].is_string())
                    timing.cardCastSpeed = std::atof((*card)["stats"]["Cast Speed"].get<std::string>().c_str());
                // Also triggered by a line (loaded before): cast by hand it stays up; on a Medium the line's renewal stays.
                const auto triggered = std::ranges::find(b.curseTimings, name, &BuildState::CurseTiming::name);
                if (triggered == b.curseTimings.end()) b.curseTimings.push_back(std::move(timing));
                else if (timing.by == BuildState::CurseTiming::By::Hand) *triggered = std::move(timing);
            }
            if (std::ranges::find(b.curses, name) == b.curses.end()) b.curses.push_back(name);
        } else if (tags & bit(SkillTag::Empower)) {
            EmpowerBuff buff = readEmpower(*card, level, name, tags);
            handCastOf(buff, *card, supports);
            if (!buff.lines.empty() && (byHand || !buff.handCast)) empowerBuffs.push_back(std::move(buff));
            b.installedEmpowers.push_back(name);
        } else if ((tags & bit(SkillTag::Warcry)) && name != b.main.name) {
            // A Warcry's buff: its stacks count the enemies it affects, the dummy's 5 plus "+N to the minimum number
            // of enemies affected by Warcry" (owner, 2026-10-30).
            EmpowerBuff buff = readEmpower(*card, level, name, tags);
            buff.warcry = true;
            handCastOf(buff, *card, supports);
            static const std::regex kEach(R"(\b((?:for each|per) enemy affected)\b)", std::regex::icase);
            for (auto& l : buff.lines) l = std::regex_replace(l.get<std::string>(), kEach, "$1 by warcry");
            if (!buff.lines.empty() && (byHand || !buff.handCast)) empowerBuffs.push_back(std::move(buff));
        }
    }
}

void LoadContext::mainSkillTags() {
    {
        // Kragol's Roar counts each different Warcry; Mad Doctor's Silver-Plated Lung (owner, 2026-11-06) averages its effect,
        // which falls evenly to 0, over the Defensive Skill's cooldown. ASSUMED: the shortest one, cast whenever ready.
        std::set<std::string> warcries;
        double defensiveCooldown = 0.0;
        // Keen Intellect: "For every Active Empower / Curse / Defensive / Mobility Skill equipped" counts the enabled skills
        // in the active slots with that tag, the main skill too (Config "active defensive skill equipped" etc. sets it).
        std::map<std::string, double> activeKinds;
        for (const auto& s : skills.value("active", nlohmann::json::array())) {
            if (!s.is_object()) continue;
            const std::string name = s.value("name", "");
            const nlohmann::json* card = data.skill(name);
            if (!card || !s.value("enabled", true)) continue;
            const TagMask tags = cardTags(*card);
            if (tags & bit(SkillTag::Warcry)) warcries.insert(name);
            const nlohmann::json tagNames = card->value("tags", nlohmann::json::array());
            for (const char* kind : {"Empower", "Curse", "Defensive", "Mobility"})
                if (std::ranges::find(tagNames, nlohmann::json(kind)) != tagNames.end())
                    activeKinds["active " + normalizeText(kind) + " skill equipped"] += 1.0;
            // Enamor: "For every Attack Skill equipped in a non-Main Skill slot".
            if (name != b.main.name)
                for (const char* kind : {"Attack", "Spell", "Mobility", "Defensive", "Restoration"})
                    if (std::ranges::find(tagNames, nlohmann::json(kind)) != tagNames.end())
                        b.config.vars[normalizeText(kind) + " skill equipped in a non-main skill slot"] += 1.0;
            if (std::ranges::find(tagNames, nlohmann::json("Defensive")) == tagNames.end()) continue;
            const EvalContext own{tags, 0, &b.config, name, nullptr};
            const nlohmann::json stats = card->value("stats", nlohmann::json::object());
            const double cooldown = (stats.contains("Cooldown") ? std::atof(stats["Cooldown"].get<std::string>().c_str()) : 0.0) /
                                    ((1.0 + b.mods.sum(ModType::Increased, {"CooldownRecoverySpeed"}, own) / 100.0) *
                                     b.mods.more({"CooldownRecoverySpeed"}, own));
            if (cooldown > 0.0 && (defensiveCooldown <= 0.0 || cooldown < defensiveCooldown)) defensiveCooldown = cooldown;
        }
        b.config.vars.try_emplace("different warcries cast", static_cast<double>(warcries.size()));
        for (const auto& [var, count] : activeKinds) b.config.vars.try_emplace(var, count);
        if (defensiveCooldown > 0.0) {
            std::vector<Mod> falling;
            for (const Mod& line : b.mods.mods()) {
                if (line.stat != "DefensiveCastEffect") continue;
                const double fades = std::stod(line.group);
                const double average = defensiveCooldown >= fades ? fades / (2.0 * defensiveCooldown) : 1.0 - defensiveCooldown / (2.0 * fades);
                for (const char* stat : {"EmpowerEffect", "ElixirEffect"}) {
                    Mod m;
                    m.stat = stat;
                    m.type = ModType::Increased;
                    m.value = line.value * average;
                    m.source = line.source;
                    falling.push_back(std::move(m));
                }
            }
            for (Mod& m : falling) b.mods.add(std::move(m));
        }
    }
    if (b.main.clockworkCore) b.main.tags |= bit(SkillTag::Tangle) | bit(SkillTag::ClockworkCore);
    if (b.main.spellTangle) b.main.tags |= bit(SkillTag::Tangle);
}

// An Ingredient's base effect "(not affected by the effects of Elixir Skills)" (Licorice Tincture Blend's Special
// Ingredients): its sentences as lines of their own, up while the Elixir Effect is, with no Elixir Skill Effect on them.
// ASSUMED: up for the Elixir Effect's uptime, as the other base effects.
static void fixedIngredient(BuildState& b, BuildState::ElixirSkill& e, const std::string& source, const std::string& text) {
    std::string rest = text.substr(text.find(':') + 2);
    if (const auto cut = rest.find(" (not affected by the effects of Elixir Skills)"); cut != std::string::npos) rest.resize(cut);
    static const std::regex kSpacedPlus(R"(\+ (\d))");
    rest = std::regex_replace(rest, kSpacedPlus, "+$1");   // "+ 5% additional damage" (tlidb's spacing)
    for (std::size_t from = 0; from < rest.size();) {
        std::size_t to = rest.find(". ", from);
        // "dealing True Damage equal to 6 of their Max Life" keeps no number-ending sentence apart; split on ". " only.
        std::string line = rest.substr(from, to == std::string::npos ? std::string::npos : to - from);
        from = to == std::string::npos ? rest.size() : to + 2;
        if (line.empty()) continue;
        ParseResult pr = parseModLine(line, source);
        b.lines.push_back({source, line, pr.ok, pr.inert, pr.error});
        if (pr.ok) e.fixedEffects.insert(e.fixedEffects.end(), pr.mods.begin(), pr.mods.end());
    }
}

void LoadContext::elixirSkills() {
    // Elixir skills (Sage, owner 2026-10-28): the Elixir Effect's lines and, for the Basic Scent Bottle's skill, its
    // Ingredients (kept in the build: the game log does not record them), read at the trait levels the build has.
    {
        const nlohmann::json traits = build.value("traits", nlohmann::json::object());
        const nlohmann::json* tree = data.traitTree(traits.value("tree", ""));
        auto ingredientText = [&](const std::string& ingredient) -> std::string {
            if (!tree) return {};
            for (const auto& node : (*tree)["nodes"]) {
                int level = 0;
                for (const auto& want : traits.value("nodes", nlohmann::json::array()))
                    if (want.value("name", "") == node.value("name", "")) level = want.value("level", 1);
                if (level == 0) continue;
                for (const auto& lv : node["levels"])
                    if (lv.value("level", 0) == level)
                        for (const auto& ing : lv.value("ingredients", nlohmann::json::array()))
                            if (looseKey(ing.value("name", "")) == looseKey(ingredient)) return ing.value("text", "");
            }
            return {};
        };
        int bottleSlot = 0, specialSlot = 0;
        for (const Mod& m : b.mods.mods()) {
            if (m.stat == "ScentBottleSlot") bottleSlot = static_cast<int>(m.value);
            if (m.stat == "SpecialScentBottleSlot") specialSlot = static_cast<int>(m.value);
        }
        static const std::regex kLasts(R"(^lasts(?: for)? \+?(\d+(?:\.\d+)?) ?s$)");
        static const std::regex kSpore(
            R"(^\+?(\d+(?:\.\d+)?)% additional damage taken by enemies within [\d.]+ ?m when casting this skill\. stacks up to (\d+) times?\. lasts for (\d+(?:\.\d+)?) ?s$)");
        static const std::regex kHusk(R"(^this skill gains (\d+(?:\.\d+)?) charging progress on critical strike\. interval: (\d+(?:\.\d+)?) ?s.*$)");
        const auto& active = skills.value("active", nlohmann::json::array());
        for (std::size_t i = 0; i < active.size(); ++i) {
            const auto& entry = active[i];
            if (!entry.is_object()) continue;
            const std::string name = entry.value("name", "");
            const nlohmann::json* card = data.skill(name);
            if (!card || !(cardTags(*card) & bit(SkillTag::Elixir))) continue;
            // Its slot's "Cast by hand" box off (owner, 2026-12-04): only a Medium casts it.
            if (!entry.value("hand_cast", true) && mediumOf(entry.value("supports", nlohmann::json::array())).empty()) continue;
            BuildState::ElixirSkill e;
            e.name = name;
            e.tags = cardTags(*card);
            e.scentBottle = bottleSlot == static_cast<int>(i) + 1;
            e.specialBottle = specialSlot == static_cast<int>(i) + 1;
            if (const auto stats = card->value("stats", nlohmann::json::object()); stats.contains("Cooldown")) {
                static const std::regex kNumber(R"((\d+(?:\.\d+)?))");
                const std::string cd = stats["Cooldown"].get<std::string>();
                if (std::smatch cm; std::regex_search(cd, cm, kNumber)) e.cooldown = std::stod(cm[1].str());
            }
            const std::string source = "Elixir: " + name;
            auto addEffect = [&](const std::string& line) {
                ParseResult pr = parseModLine(line, source);
                b.lines.push_back({source, line, pr.ok, pr.inert, pr.error});
                if (pr.ok) e.effects.insert(e.effects.end(), pr.mods.begin(), pr.mods.end());
            };
            bool inEffect = false;
            // At the gem's level plus "+X Skill Level" lines that reach it (Mia's Fallen Starlight, "+2 to All Skills' Levels": level 22, owner).
            for (const auto& l : levelText(*card, skillLevel(b, e.tags, entry.value("level", kBaseSkillLevel)))) {
                const std::string line = normalizeText(l.get<std::string>());
                std::smatch m;
                if (line == "casts this skill and gains an elixir effect:") inEffect = true;
                else if (std::regex_match(line, m, kLasts)) {
                    e.duration = std::stod(m[1].str());
                    inEffect = false;
                } else if (inEffect) addEffect(l.get<std::string>());
            }
            if (e.scentBottle || e.specialBottle)
                for (const auto& ing : entry.value("ingredients", nlohmann::json::array())) {
                    const std::string ingName = ing.is_string() ? ing.get<std::string>() : std::string();
                    if (ingName.empty()) continue;   // an empty Ingredient slot
                    std::string text = ingredientText(ingName);
                    if (text.empty()) {
                        b.lines.push_back({source, "Ingredient: " + ingName, false, false, "not an Ingredient of the build's traits"});
                        continue;
                    }
                    static const std::string kBase = "this skill gains an additional base effect: ";
                    std::string norm = normalizeText(text);
                    const std::string rest = norm.starts_with(kBase) ? norm.substr(kBase.size()) : std::string();
                    std::smatch m;
                    if (std::regex_match(norm, m, kHusk)) {
                        e.huskProgress = std::stod(m[1].str());
                        e.huskInterval = std::stod(m[2].str());
                        b.lines.push_back({source + " (" + ingName + ")", text, true, false, ""});
                    } else if (!rest.empty() && std::regex_match(rest, m, kSpore)) {
                        e.sporeValue = std::stod(m[1].str());
                        e.sporeStacks = std::stod(m[2].str());
                        e.sporeDuration = std::stod(m[3].str());
                        b.lines.push_back({source + " (" + ingName + ")", text, true, false, ""});
                    } else if (norm.starts_with(kBase) && norm.find("not affected by the effects of elixir skills") == std::string::npos) {
                        // Any other base effect is part of the Elixir Effect.
                        addEffect(text.substr(text.find(':') + 2));
                    } else if (norm.starts_with(kBase)) {
                        fixedIngredient(b, e, source + " (" + ingName + ")", text);
                    } else {
                        b.lines.push_back({source + " (" + ingName + ")", text, false, false, "this Ingredient is not modelled yet"});
                    }
                }
            b.elixirs.push_back(std::move(e));
        }
    }
}

void LoadContext::passiveSkills() {
    // Headless Crown (owner, 2026-11-03): "The first 2 / last 2 / All Passive Skill slots are supported by Lv. 40
    // Precise: Restrain", by the Skills tab's slot order, with level bonuses.
    const nlohmann::json passiveSlots = skills.value("passive", nlohmann::json::array());
    std::vector<nlohmann::json> slotSupports(passiveSlots.size(), nlohmann::json::array());
    for (const Mod& m : b.mods.mods()) {
        if (m.stat != "SupportPassiveSlots") continue;
        const auto bar = m.group.find('|');
        const std::string which = m.group.substr(0, bar);
        const nlohmann::json* sup = data.skill(m.group.substr(bar + 1));
        if (!sup) continue;
        const std::size_t n = passiveSlots.size();
        std::size_t from = 0, to = n;
        if (which.starts_with("first ")) to = std::min<std::size_t>(n, std::stoul(which.substr(6)));
        else if (which.starts_with("last ")) from = n - std::min<std::size_t>(n, std::stoul(which.substr(5)));
        for (std::size_t i = from; i < to; ++i)
            slotSupports[i].push_back({{"name", sup->value("name", m.group)}, {"level", static_cast<int>(m.value)}});
    }
    // Skills granted by items ("You have a Lv. 20 Precise Spell Amplification") keep their fixed level (owner,
    // 2026-11-03, tested in game: level bonuses do not reach them, unlike gear-granted supports).
    // "You have a Lv. 22 Spell Amplification when at Full Mana": the aura's lines keep the condition. ASSUMED: it still
    // counts toward "affected by N Auras".
    std::vector<std::tuple<std::string, int, std::vector<Condition>>> granted;
    for (const Mod& m : b.mods.mods())
        if (m.stat == "GrantSkill") granted.emplace_back(m.group, static_cast<int>(m.value), m.conditions);
    // The same aura twice (owner, 2026-11-22: a slotted Precise: Cruelty and Lone Walker's Boots' one) counts once, the
    // stronger copy. Supports reach an aura by its name, so the copies differ by level: the highest wins, a slotted one
    // on a tie; a slotted copy that loses is left out with its supports.
    // A skill and its Precise version are one (owner, 2026-11-22: Precise: Cruelty and Cruelty cannot be on together).
    auto cardName = [&](const std::string& name) {
        const nlohmann::json* card = data.skill(name);
        return skillFamily(data.skills, card ? card->value("name", name) : name);
    };
    // Copies under different conditions are each one copy (GRosa2_Mana, 2026-12-04: Phantom's "Lv. 20 Spell Amplification
    // when at Full Mana" and Compensatory Life's "Lv. 28 ... when not at Full Mana"): the strongest of each condition loads
    // with its condition, and the aura counts once toward "affected by N Auras".
    auto conditionKey = [](const std::vector<Condition>& conditions) {
        std::string key;
        for (const Condition& c : conditions)
            key += std::format("{}{}|{}>={};", c.negate ? "!" : "", c.flag, c.var, c.atLeast);
        return key;
    };
    std::map<std::string, int> bestGranted;   // card name -> the highest granted level, unconditional copies only
    std::map<std::string, int> bestByCondition;   // card name + conditions -> the highest granted level
    for (const auto& [name, level, conditions] : granted) {
        int& best = bestByCondition.try_emplace(cardName(name) + "#" + conditionKey(conditions), level).first->second;
        best = std::max(best, level);
        if (!conditions.empty()) continue;
        int& any = bestGranted.try_emplace(cardName(name), level).first->second;
        any = std::max(any, level);
    }
    std::map<std::string, int> slottedAura;   // card name -> the level of the slotted copy that counts
    std::map<std::string, std::string> slottedFamily;   // card name -> the passive skill that has it
    std::size_t passiveIndex = 0;
    for (nlohmann::json p : passiveSlots) {
        const std::size_t slot = passiveIndex++;
        if (!p.is_object() || p.value("name", "").empty()) continue;   // empty skill slot
        if (!slotSupports[slot].empty()) {
            if (!p["supports"].is_array()) p["supports"] = nlohmann::json::array();
            for (const auto& sup : slotSupports[slot]) p["supports"].push_back(sup);
        }
        const std::string name = p.value("name", "");
        const nlohmann::json* card = data.skill(name);
        // Passive skills are tagged Passive, not Active: "+X Active Skill Level" does not reach them (owner).
        TagMask tags = (card ? cardTags(*card) : 0) | bit(SkillTag::Passive);
        b.skillLevels[name] = skillLevel(b, tags, p.value("level", kBaseSkillLevel));
        b.skillLevelMakeup[name] = {p.value("level", kBaseSkillLevel), tags, false};
        if (!p.value("enabled", true)) continue;
        if (const auto [at, fresh] = slottedFamily.try_emplace(cardName(name), name); !fresh) {
            b.lines.push_back({"Passive: " + name, name, true, true, "inactive: " + at->second + " is slotted (only one of the two applies)"});
            continue;
        }
        if (const double sealed = percentStat(card, "Sealed Mana", 0.0); sealed > 0.0) {
            std::vector<double> multipliers;
            for (const auto& sup : p.value("supports", nlohmann::json::array()))
                if (sup.is_object() && !sup.value("name", "").empty())
                    multipliers.push_back(percentStat(data.skill(sup.value("name", "")), "Mana Cost Multiplier", 100.0) / 100.0);
            b.sealedSkills.push_back({card ? card->value("name", name) : name, tags, sealed, multipliers});
        }
        const int level = skillLevel(b, tags, p.value("level", kBaseSkillLevel));
        if (card && (tags & bit(SkillTag::Focus))) {
            b.config.flags.try_emplace("focus skill in passive slot", true);
            loadFocus(b, *card, level, "Focus: " + name);
            if (auto strike = focusStrike(*card, level)) focusPassives.push_back({p, level, *strike});
            // Worked out for its strike (below), its supports come with it as the skill's.
            if (card->value("name", name) == b.main.name) continue;
        } else if (const auto item = bestGranted.find(cardName(name)); item != bestGranted.end() && item->second > level) {
            b.lines.push_back({"Aura: " + name, name, true, true,
                               "inactive: an item's Lv. " + std::to_string(item->second) + " copy is stronger"});
            continue;
        } else if (loadAura(b, data, name, level, "Aura: " + name)) {
            slottedAura[cardName(name)] = level;
            ++auras;
        }
        if (card && card->value("tags", nlohmann::json::array()).dump().find("Spirit Magus") != std::string::npos) {
            b.config.flags.try_emplace("affected by origin of spirit magus", true);
            // Worked out for its damage (Full DPS), its supports come with it as the skill's.
            if (card->value("name", name) == b.main.name) continue;
        }
        loadSupports(b, data, p.value("supports", nlohmann::json::array()), card ? card->value("name", name) : name);
    }
    // Granted Focus buffs and Spirit Magus Origins (owner, 2026-11-03): the card's buff (no strikes) or Origin lines at
    // the line's level, which stays fixed like a granted skill's.
    std::vector<std::pair<std::string, int>> grantedFocus, grantedOrigins;
    for (const Mod& m : b.mods.mods()) {
        if (m.stat == "GrantFocusBuff") grantedFocus.emplace_back(m.group, static_cast<int>(m.value));
        else if (m.stat == "GrantOrigin") grantedOrigins.emplace_back(m.group, static_cast<int>(m.value));
    }
    for (const auto& [name, level] : grantedFocus) {
        if (const nlohmann::json* card = data.skill(name)) loadFocus(b, *card, level, "Granted: " + name + " Buff", true);
        else b.lines.push_back({"Granted", name + " Buff", false, false, "unknown Focus skill"});
    }
    for (const auto& [name, level] : grantedOrigins) {
        if (const nlohmann::json* card = data.skill(name)) loadOrigin(b, *card, level, "Granted: " + card->value("name", name) + " Origin");
        else b.lines.push_back({"Granted", name, false, false, "unknown Spirit Magus"});
    }
    std::set<std::string> grantedLoaded, grantedCounted;
    for (const auto& [name, level, conditions] : granted) {
        const std::string card = cardName(name), key = card + "#" + conditionKey(conditions);
        if (slottedAura.contains(card) || level < bestByCondition[key] || grantedLoaded.contains(key)) {
            b.lines.push_back({"Granted: " + name, name, true, true,
                               slottedAura.contains(key) ? "inactive: the slotted copy counts (the same aura counts once)"
                                                         : "inactive: the same aura counts once"});
            continue;
        }
        grantedLoaded.insert(key);
        const std::size_t first = b.mods.mods().size();
        if (loadAura(b, data, name, level, "Granted: " + name) && grantedCounted.insert(card).second) ++auras;
        for (std::size_t i = first; i < b.mods.mods().size(); ++i)
            b.mods.mutableMods()[i].conditions.insert(b.mods.mutableMods()[i].conditions.end(), conditions.begin(), conditions.end());
    }
    // Multi-Coupling Equation (owner, 2026-11-07): Empower and Defensive skills affecting you, those in the skill slots
    // and those items and other sources grant. Config "empower or defensive skills affecting you" sets the count.
    if (!b.config.var("empower or defensive skills affecting you")) {
        auto empowerOrDefensive = [&](const std::string& name) {
            const nlohmann::json* card = data.skill(name);
            if (!card) return false;
            const nlohmann::json tagNames = card->value("tags", nlohmann::json::array());
            return std::ranges::find(tagNames, nlohmann::json("Empower")) != tagNames.end() ||
                   std::ranges::find(tagNames, nlohmann::json("Defensive")) != tagNames.end();
        };
        std::set<std::string> affecting;
        for (const auto& s : skills.value("active", nlohmann::json::array()))
            if (s.is_object() && s.value("enabled", true) && empowerOrDefensive(s.value("name", "")))
                affecting.insert(s.value("name", ""));
        for (const auto& [name, level, conditions] : granted)
            if (empowerOrDefensive(name)) affecting.insert(name);
        b.config.vars["empower or defensive skills affecting you"] = static_cast<double>(affecting.size());
    }
}

// "When affected by 5 or more Auras" counts all Auras (owner, 2026-11-05): those of the passive slots and items here,
// Precise: Rejuvenation once the Config's flags are in (below). No follower's skill pool has an Aura; one a follower's
// line grants counts as an item's. Config "auras" sets the count.
void LoadContext::auraCount() {
    aurasSet = b.config.var("auras").has_value();
    if (!aurasSet) b.config.vars["auras"] = auras;
}

// A slotted Empower Skill or Warcry is cast by hand unless an Activation Medium (any trigger) or Preparation supports it
// (owner, 2026-11-10); a hand cast takes its card's Cast Speed unless the skill has no cast animation (Dark Gate, Bull's Rage;
// cast_animation_owner.json).
void LoadContext::handCastOf(EmpowerBuff& buff, const nlohmann::json& card, const nlohmann::json& supports) {
    buff.medium = mediumOf(supports);
    buff.handCast = buff.medium.empty() && std::ranges::none_of(supports, [](const nlohmann::json& s) {
        return s.is_object() && s.value("name", "") == "Preparation";
    });
    const nlohmann::json stats = obj(card, "stats");
    if (card.value("cast_animation", true) && stats.contains("Cast Speed") && stats["Cast Speed"].is_string())
        buff.cardCastSpeed = std::atof(stats["Cast Speed"].get<std::string>().c_str());
}

// Miraculous Gain's first pick (owner, 2026-12-04): "Triggers a Lv. 20 Empower Skill or Defensive Skill that might be
// useful" is any Empower or Defensive skill with a card, at random. Each one's buff lines are timed effects: up for its
// duration (x Skill Effect Duration) once every 1 / (Gains a second x 1/4 x 1/N) s, at most all the time; the calc sets
// the interval from the Gains a second (CalcContext::miraculousSkills). ASSUMED: each buff lasts its own duration, and
// Empower Effect scales an Empower's lines as for a slotted one.
void LoadContext::miraculousGainSkills() {
    if (!b.mods.flag("MiraculousGain", EvalContext{0, 0, &b.config, "", nullptr}) || !data.skills.is_object()) return;
    auto defensive = [](const nlohmann::json& card) {
        const nlohmann::json tags = card.value("tags", nlohmann::json::array());
        return std::ranges::find(tags, nlohmann::json("Defensive")) != tags.end();
    };
    std::vector<std::pair<std::string, const nlohmann::json*>> pool;
    for (const auto& [name, card] : data.skills.items()) {
        const TagMask tags = cardTags(card);
        if ((tags & bit(SkillTag::Empower)) == 0 && !defensive(card)) continue;
        if ((tags & bit(SkillTag::Support)) || card.value("minion_skill", false)) continue;
        pool.emplace_back(name, &card);
    }
    if (pool.empty()) return;
    const double pick = 0.25 / static_cast<double>(pool.size());
    for (const auto& [name, card] : pool) {
        const TagMask tags = cardTags(*card);
        const EmpowerBuff buff = readEmpower(*card, 20, name, tags);
        if (buff.lines.empty() || buff.duration <= 0.0) continue;
        const bool empower = (tags & bit(SkillTag::Empower)) != 0;
        const std::size_t from = b.mods.mods().size(), linesFrom = b.lines.size();
        addLines(b, buff.lines, "Miraculous Gain: " + name, {.effectStat = empower ? "EmpowerEffect" : "", .effectScope = empower ? name : ""});
        // Only lines that add up can be averaged over time: Increased and additional bonuses, flat ratings and added damage.
        // Flags and set values (a fixed Projectile Quantity, a set cooldown) would hold all the time, so they are left out.
        static const std::set<std::string> kAddingBase = {"CritRating", "AddedDamageMin", "AddedDamageMax", "Penetration",
                                                          "CritDamage", "Armor", "Evasion", "MaxLife", "MaxEnergyShield"};
        auto& mods = b.mods.mutableMods();
        for (std::size_t i = mods.size(); i-- > from;) {
            Mod& m = mods[i];
            const bool adds = m.type == ModType::Increased || m.type == ModType::Additional ||
                              (m.type == ModType::Base && kAddingBase.contains(m.stat));
            if (!adds) {
                mods.erase(mods.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            m.timedSeconds = buff.duration;
            m.timedCooldown = 1.0 / pick;   // at one Gain a second
        }
        // The pool's cards are not the build's lines: what the parser cannot read there is not listed as left out.
        std::erase_if(b.lines, [&, i = std::size_t{0}](const auto& l) mutable { return i++ >= linesFrom && !l.ok; });
    }
}

// Empower buffs are up for duration / (cooldown / recovery) of the time, with the character's own Cooldown
// Recovery Speed and Skill Effect Duration (owner), as the Follower tab works out follower skills. Each line
// counts at that share of its value (the time-averaged effect). Config var "<skill> uptime" overrides it.
void LoadContext::empowerUptime() {
    double warcriesRecently = 0.0;
    // "Unable to use Empower Skills" / "Unable to trigger Empower Skills" (Tyrant's Smoldering Hold): no Empower buffs
    // (owner, 2026-11-03: a restriction removes what it names). Warcries are not Empower skills.
    const bool noEmpower = b.mods.flag("NoEmpowerSkills", EvalContext{0, 0, &b.config, "", nullptr});
    for (const EmpowerBuff& buff : empowerBuffs) {
        const EvalContext ctx{buff.tags, 0, &b.config, buff.name, nullptr};
        if (noEmpower && !buff.warcry) {
            b.lines.push_back({"Empower: " + buff.name, buff.name, true, true, "inactive: unable to use Empower Skills"});
            continue;
        }
        if (buff.effectPerStack > 0.0) {
            const double stacks = 5.0 + b.mods.sum(ModType::Base, {"MaxChanneledStacks"}, ctx);
            addLines(b, nlohmann::json::array({std::format("+{:g}% additional Empower Effect", buff.effectPerStack * stacks)}),
                     "Empower: " + buff.name, {.scope = buff.name});
        }
        double duration = (buff.duration + buff.durationAtMax) *
                          (1.0 + b.mods.sum(ModType::Increased, {"SkillEffectDuration"}, ctx) / 100.0) *
                          b.mods.more({"SkillEffectDuration"}, ctx);
        // "+1% additional duration for the current Warcry for each enemy affected by Warcry" (owner, 2026-11-01): the
        // enemies it affects as SkillDps counts them (an Elite dummy is 5, plus the minimum), or the Config's.
        if (buff.warcry)
            if (const double perEnemy = b.mods.sum(ModType::Base, {"WarcryDurationPerEnemy"}, ctx); perEnemy != 0.0) {
                const double enemies = b.config.var("enemies affected by warcry")
                                           .value_or(b.config.var("enemy count")
                                                         .value_or(b.config.flag("not fighting an elite") ? 1.0 : constants::kEliteEnemyCount) +
                                                     b.mods.sum(ModType::Base, {"WarcryMinEnemies"}, ctx));
                duration *= std::max(0.0, 1.0 + perEnemy / 100.0 * enemies);
            }
        // A Warcry also takes Warcry Cooldown Recovery Speed (ASSUMED: in the same sum).
        const double recovery =
            (1.0 + b.mods.sum(ModType::Increased, {"CooldownRecoverySpeed"}, ctx) / 100.0 +
             (buff.warcry ? b.mods.sum(ModType::Increased, {"WarcryCooldownRecoverySpeed"}, ctx) / 100.0 : 0.0)) *
            b.mods.more({"CooldownRecoverySpeed"}, ctx);
        double uptime = 1.0;
        const double cycle = std::max(
            recovery > 0.0 ? limitCooldown(buff.cooldown / recovery, buff.cooldownFloor, buff.cooldownCeiling) : 0.0, buff.minInterval);
        if (duration > 0.0 && cycle > 0.0) uptime = std::clamp(duration / cycle, 0.0, 1.0);
        uptime = std::clamp(b.config.varOr(normalizeText(buff.name) + " uptime", uptime), 0.0, 1.0);
        // A trait that prepares the installed Empower Skills (Pungent Stimulant Salt; owner, 2026-11-10: Mia's Secret Origin
        // Unleash is cast by it) casts them, not you.
        const bool handCast = buff.handCast && (buff.warcry || std::ranges::none_of(b.mods.mods(), [](const Mod& m) {
                                                    return m.stat == "PreparesSkill" && m.value > 0.0;
                                                }));
        // Its cast animation (owner, 2026-11-10): the card's Cast Speed with your Cast Speed (ASSUMED: as a spell's).
        double castSeconds = 0.0;
        // "Warcry is cast immediately" (Belt, Captain Kitty; owner, 2026-12-04): no cast animation for a Warcry.
        const bool instant = buff.warcry && b.mods.flag("WarcryInstant", ctx);
        if (handCast && !instant && buff.cardCastSpeed > 0.0) {
            const double speed = buff.cardCastSpeed * (1.0 + b.mods.sum(ModType::Increased, {"CastSpeed"}, ctx) / 100.0) * b.mods.more({"CastSpeed"}, ctx);
            if (speed > 0.0) castSeconds = 1.0 / speed;
        }
        b.buffUptimes.push_back({buff.name, uptime, duration, cycle, handCast, castSeconds, buff.medium});
        // ASSUMED: Empower Effect scales the Command gained, as it does the Euphoria's other lines.
        if (!buff.warcry && cycle > 0.0) {
            static const std::regex kGainsCommand(R"(^gains ([\d.]+) command$)");
            const double effect = (1.0 + b.mods.sum(ModType::Increased, {"EmpowerEffect"}, ctx) / 100.0) * b.mods.more({"EmpowerEffect"}, ctx);
            for (const auto& l : buff.lines) {
                const std::string text = l.is_string() ? normalizeText(l.get<std::string>()) : "";
                if (std::smatch cm; std::regex_match(text, cm, kGainsCommand)) commandBursts.push_back({std::stod(cm[1].str()) * effect, cycle, buff.name});
            }
        }
        // A Summon skill cast on its cooldown (Dark Gate, Machine Army) gives Moto's Order Calling Overload (owner,
        // 2026-11-04: any minion skill's cast, SkillDps).
        if (!buff.warcry && cycle > 0.0 && (buff.tags & bit(SkillTag::Summon))) {
            b.summonCycles.push_back(cycle);
            b.summonSkills.push_back(buff.name);
        }
        // "For each time Warcry has been cast recently" (owner, 2026-11-01): each Warcry's casts of the last 4 s.
        if (buff.warcry && cycle > 0.0) warcriesRecently += constants::kRecentlySeconds / cycle;
        if (buff.warcry)
            addLines(b, buff.lines, "Warcry: " + buff.name,
                     {.multiplier = uptime, .effectStat = "WarcryEffect", .effectScope = buff.name, .condition = buff.condition});
        else
            addLines(b, buff.lines, "Empower: " + buff.name,
                     {.multiplier = uptime, .effectStat = "EmpowerEffect", .effectScope = buff.name, .condition = buff.condition});
    }

    b.config.vars.try_emplace("warcries cast recently", warcriesRecently);

    // The main skill's Mana Cost, for "consumed ... of Max Life recently" (Awakening Skull).
    for (const auto& s : skills.value("active", nlohmann::json::array())) {
        const nlohmann::json* card = s.is_object() ? data.skill(s.value("name", "")) : nullptr;
        if (!card || card->value("name", "") != b.main.name) continue;
        const nlohmann::json stats = card->value("stats", nlohmann::json::object());
        double cost = stats.contains("Mana Cost") ? std::atof(stats["Mana Cost"].get<std::string>().c_str()) : 0.0;
        for (const auto& sup : s.value("supports", nlohmann::json::array()))
            if (sup.is_object() && !sup.value("name", "").empty())
                cost *= percentStat(data.skill(sup.value("name", "")), "Mana Cost Multiplier", 100.0) / 100.0;
        b.main.manaCost = cost;
    }

    // Selena (owner, 2026-10-28). Silencing Severance: the Main Terra Skill is supported by Activation Medium: Terra
    // (+30% additional damage, seals 20% Mana, or Life with Drenched Hem). The Terra follows you, so the dummy is always
    // in it: Crimson Tide is up and The Paradise I Curse's Ominous curses it.
    if (b.main.tags & bit(SkillTag::Terra)) {
        const EvalContext mainCtx{b.main.tags, 0, &b.config, b.main.name, nullptr};
        if (b.mods.flag("TerraMedium", mainCtx)) {
            addLine(b, "+30% additional damage for the supported skill", "Activation Medium: Terra", {.scope = b.main.name});
            b.sealedSkills.push_back({"Activation Medium: Terra", b.main.tags, 20.0, {}});
        }
        if (b.mods.flag("CrimsonTide", mainCtx)) b.config.flags["crimson tide"] = true;
        if (b.mods.flag("TerraCurse", mainCtx)) b.config.flags["cursed"] = true;
    }
}

// Focus strikes (owner, 2026-11-03: "part of the focus skill's damage"): each worked out like a Full DPS skill, the
// Focus skill in the main skill's place with its own level and supports, cast only by its Focus Pts (SkillDps).
// Flame Focus: Flint (tlidb hover): "other skills consume 100 Focus Pts on hit and trigger the supported skill",
// which casts Melting Strike: "Rains down 1 meteor on enemies, dealing 20 - 20 Spell Fire Damage ..., then dealing
// 498 Fire Damage Over Time per second to them for 1s. The skill's Base Critical Strike Rating is 0." ASSUMED: those
// are its Lv. 20 values, scaled by level as a card's are, and a new strike refreshes the 1 s of damage over time.
void LoadContext::focusStrikeSkills() {
    if (b.mods.flag("MeltingStrike", EvalContext{b.main.tags, 0, &b.config, b.main.name, nullptr})) {
        b.main.spellParts = {{"melting strike", 20.0, 20.0}};
        b.main.baseMin = b.main.baseMax = 20.0;
        b.main.damageType = DamageType::Fire;
        b.main.dotPerSecond = 498.0;
        b.main.dotDuration = 1.0;
    }
    if (!skills.contains("real_main"))
        for (FocusPassive& fp : focusPassives) {
            if (fp.strike.trigger == "defeat" &&
                std::ranges::any_of(b.mods.mods(), [&](const Mod& m) { return m.stat == "FocusOnHit" && m.skillScope == fp.strike.name; })) {
                fp.strike.trigger = "hit";
                fp.strike.cost = 100.0;
            }
            nlohmann::json strike = build;
            strike["skills"] = skills;
            strike["skills"]["main"] = fp.strike.name;
            strike["skills"]["real_main"] = realMain;
            if (!strike["skills"]["active"].is_array()) strike["skills"]["active"] = nlohmann::json::array();
            strike["skills"]["active"].push_back({{"name", fp.strike.name}, {"level", fp.level}, {"fixed_level", true},
                                                  {"passive", true}, {"supports", fp.slot.value("supports", nlohmann::json::array())}});
            strike["config"]["vars"]["triggered casts per second"] = 0.0;   // set by SkillDps
            auto state = std::make_shared<BuildState>(loadBuild(data, strike));
            state->main.autoCast = true;
            state->config.flags["skill triggered"] = true;
            BuildState::FocusStrike f = fp.strike;
            f.state = std::move(state);
            b.focusStrikes.push_back(std::move(f));
        }
}

// Other skills' own Numbing (owner, 2026-11-11): each skill ticked for Full DPS (and the build's main skill, in another
// skill's pass) gets its own calculation, and publishes the Numbed stacks its own lines keep up with their strength.
// Only skills with lines of their own that Numb or raise Numbed Effect are worked out. Not in those passes themselves.
void LoadContext::fullDpsNumbed() {
    if (skills.value("debuffs_only", false) || skills.value("uses_only", false)) return;
    const std::string buildMain = realMain.empty() ? b.main.name : realMain;
    std::vector<std::string> others;
    if (buildMain != b.main.name) others.push_back(buildMain);
    for (const auto& slot : skills.value("active", nlohmann::json::array())) {
        if (!slot.is_object() || !slot.value("full_dps", false)) continue;
        const std::string name = slot.value("name", "");
        if (!name.empty() && name != b.main.name && std::ranges::find(others, name) == others.end()) others.push_back(name);
    }
    static const std::set<std::string> kOwnNumbing = {"NumbedOwnStacks", "ShadowNumbChance", "NumbedPerInterval", "NumbedPerFocus"};
    for (const std::string& name : others) {
        nlohmann::json other = build;
        other["skills"] = skills;
        other["skills"]["main"] = name;
        other["skills"]["real_main"] = buildMain;
        other["skills"]["debuffs_only"] = true;
        const BuildState state = loadBuild(data, other);
        if (std::ranges::none_of(state.mods.mods(), [&](const Mod& m) { return m.skillScope == name && kOwnNumbing.contains(m.stat); }))
            continue;
        const SkillDpsResult r = calculateMainSkillDps(state);
        if (r.ownNumbStacks > 0.0) b.fullDpsNumbed.push_back({name, r.ownNumbStacks, r.ownNumbPerStack, r.ownNumbHitStacks, r.ownNumbLightningOnly, r.ownNumbCycle});
    }
}

// The main skill's "Cast by hand" box off with a Mobility skill cast by hand (owner, 2026-12-04): you cast only that, all the
// time (Groundshaker: Wrathful Vault's jumps), and the main skill only by what its casts trigger (Banishment: Shadow Strike's
// "Triggers the Main Shadow Strike Skill 2 time(s) when casting an Attack Mobility Skill"). The Mobility skill is worked out
// as the skill, as a Full DPS part is (its own hits; the main skill's "Main Skill" lines are not its); SkillDps adds it.
void LoadContext::handMobilitySkill() {
    if (!b.main.neverByHand || !b.mobility || skills.contains("real_main") ||
        (b.main.tags & bit(SkillTag::Mobility)))
        return;
    nlohmann::json jumps = build;
    jumps["skills"] = skills;
    jumps["skills"]["main"] = b.mobility->name;
    jumps["skills"]["real_main"] = realMain;
    b.handMobility = std::make_shared<BuildState>(loadBuild(data, jumps));
}

// An Activation Medium that triggers the skill every N s (Rhythm): the skill is never cast by hand (owner, 2026-11-11), so
// it is cast once an interval whatever its Attack or Cast Speed. Synthetic Troop and Spirit Magus skills read the interval
// as their resummons instead (Troops.cpp). Config "triggered casts per second" still sets the rate.
void LoadContext::intervalMedium() {
    if (b.main.tags & (bit(SkillTag::SyntheticTroop) | bit(SkillTag::SpiritMagus))) return;
    const EvalContext skillCtx{b.main.tags, 0, &b.config, b.main.name, nullptr};
    if (const double every = b.mods.sum(ModType::Base, {"TriggerEvery"}, skillCtx); every > 0.0)
        b.config.vars.try_emplace("triggered casts per second", 1.0 / every);
    // Wind Rhythm (owner, 2026-11-22): cast on its cooldown, 0.6 s / (1 + Cooldown Recovery Speed), which also takes 85% of
    // the Cast Speed bonuses. ASSUMED: 85% of the increased bonus adds to the increased Cooldown Recovery Speed, and 85%
    // of the additional bonus (their product less 1) is one more additional bonus.
    if (const double cooldown = b.mods.sum(ModType::Base, {"TriggerCooldown"}, skillCtx); cooldown > 0.0) {
        const double share = b.mods.sum(ModType::Base, {"CastSpeedAsTriggerRecovery"}, skillCtx) / 100.0;
        const double recovery =
            (1.0 + (b.mods.sum(ModType::Increased, {"CooldownRecoverySpeed"}, skillCtx) +
                    share * b.mods.sum(ModType::Increased, {"CastSpeed", "Speed"}, skillCtx)) / 100.0) *
            b.mods.more({"CooldownRecoverySpeed"}, skillCtx) * (1.0 + share * (b.mods.more({"CastSpeed", "Speed"}, skillCtx) - 1.0));
        if (recovery > 0.0) b.config.vars.try_emplace("triggered casts per second", recovery / cooldown);
    }
}

// Activation Medium: Still Attack: "The supported skill is supported by Lv. 20 Willpower" (its rolled tier): Willpower is
// added to the skill's supports at that level (ASSUMED: with level bonuses, as a gear-granted support's).
void LoadContext::stillAttackWillpower(nlohmann::json& supports) {
    static const std::regex kWillpower(R"(supported by lv\. (\d+) willpower)", std::regex::icase);
    for (const auto& sup : supports) {
        if (!sup.is_object() || sup.value("name", "") != "Activation Medium: Still Attack") continue;
        const nlohmann::json* card = data.skill(sup.value("name", ""));
        if (!card) return;
        std::smatch m;
        for (const std::string& line : activationMediumLines(*card, sup))
            if (std::regex_search(line, m, kWillpower)) {
                supports.push_back({{"name", "Willpower"}, {"level", std::stoi(m[1].str())}});
                return;
            }
    }
}

// Activation Medium: Instruction (owner, 2026-11-22): the main skill, triggered every interval, gains the damage of the
// Instructions it received in that interval, up to the cap, as additional damage. They come from the skills on
// Activation Medium: Critical Strike (N for a crit, at most once an interval: its own calculation's crits a second) or
// Channel (1 for every 2 stacks channeled; ASSUMED: each channelled round is a stack, so its rounds a second). Config
// "instructions per trigger" sets the count. Not in the senders' own passes.
void LoadContext::instructions() {
    if (skills.value("instructions_only", false)) return;
    const EvalContext skillCtx{b.main.tags, 0, &b.config, b.main.name, nullptr};
    double per = 0.0, cap = 0.0;
    for (const Mod& m : b.mods.mods())
        if (m.stat == "InstructionDamage" && b.mods.applies(m, skillCtx)) {
            per += m.value;
            cap = std::max(cap, std::atof(m.group.c_str()));
        }
    const double every = b.mods.sum(ModType::Base, {"TriggerEvery"}, skillCtx);
    if (per <= 0.0) return;
    std::optional<double> count = b.config.var("instructions per trigger");
    std::string from;
    if (!count) {
        double perSecond = 0.0;
        for (const auto& slot : skills.value("active", nlohmann::json::array())) {
            const std::string name = slot.is_object() ? slot.value("name", "") : "";
            const std::string medium = slot.is_object() ? mediumOf(slot.value("supports", nlohmann::json::array())) : "";
            if (name.empty() || name == b.main.name ||
                (medium != "Activation Medium: Critical Strike" && medium != "Activation Medium: Channel"))
                continue;
            nlohmann::json other = build;
            other["skills"] = skills;
            other["skills"]["main"] = name;
            other["skills"]["real_main"] = realMain.empty() ? b.main.name : realMain;
            other["skills"]["instructions_only"] = true;
            const BuildState state = loadBuild(data, other);
            const SkillDpsResult r = calculateMainSkillDps(state);
            const EvalContext senderCtx{state.main.tags, 0, &state.config, name, nullptr};
            double sent = 0.0;
            for (const Mod& m : state.mods.mods()) {
                if (!state.mods.applies(m, senderCtx)) continue;
                if (m.stat == "InstructionsOnCrit") {
                    const double crits = r.castsPerSecond * r.hitsPerCast * r.tangles * std::clamp(r.critChance, 0.0, 1.0);
                    const double interval = std::atof(m.group.c_str());
                    sent += m.value * (interval > 0.0 ? std::min(crits, 1.0 / interval) : crits);
                } else if (m.stat == "InstructionsPerChannelStack") {
                    sent += m.value * r.castsPerSecond;
                }
            }
            if (sent > 0.0) from += (from.empty() ? "" : ", ") + std::format("{} {:.2f}/s", name, sent);
            perSecond += sent;
        }
        count = perSecond * every;
    }
    const double bonus = std::min(cap > 0.0 ? cap : per * *count, per * *count);
    b.config.vars["instructions per trigger"] = *count;
    if (bonus > 0.0)
        addLine(b, std::format("+{:g}% additional damage for the supported skill", bonus),
                "Activation Medium: Instruction (" + std::format("{:.2f}", *count) + " Instructions" + (from.empty() ? "" : ": " + from) + ")",
                {.scope = b.main.name});
}

void LoadContext::spellBurstSkillUses() {
    if (!skills.value("uses_only", false) &&
        std::ranges::any_of(b.mods.mods(), [](const Mod& m) { return m.stat == "SpellBurstChargeOnCast"; })) {
        std::vector<std::string> others;
        if (!realMain.empty() && realMain != b.main.name) others.push_back(realMain);
        for (const auto& slot : skills.value("active", nlohmann::json::array())) {
            if (!slot.is_object() || !slot.value("full_dps", false)) continue;
            const std::string name = slot.value("name", "");
            if (!name.empty() && name != b.main.name && std::ranges::find(others, name) == others.end()) others.push_back(name);
        }
        for (const std::string& name : others) {
            nlohmann::json other = build;
            other["skills"] = skills;
            other["skills"]["main"] = name;
            other["skills"]["real_main"] = realMain;
            other["skills"]["uses_only"] = true;
            b.otherSkillUses.push_back(std::make_shared<BuildState>(loadBuild(data, other)));
        }
    }
}

} // namespace tob::load
