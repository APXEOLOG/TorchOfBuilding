#include "ModParserInternal.h"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <optional>
#include <regex>
#include <string>
#include <unordered_map>
#include <vector>

namespace tob::parser {

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '.' || s.back() == ',')) s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    return s;
}

bool contains(const std::string& s, std::string_view part) {
    return s.find(part) != std::string::npos;
}

// Removes every occurrence of `part`; returns true if anything was removed.
bool strip(std::string& s, std::string_view part) {
    bool any = false;
    for (std::size_t pos; (pos = s.find(part)) != std::string::npos;) {
        s.erase(pos, part.size());
        any = true;
    }
    return any;
}

bool stripPrefix(std::string& s, std::string_view prefix) {
    if (s.rfind(prefix, 0) != 0) return false;
    s.erase(0, prefix.size());
    return true;
}

// Applies qualifier words such as "attack", "spell", "fire", "elemental", "hit" to a mod.
// With "skill(s)" present ("Cold Skill Critical Strike Damage"), damage type words mean the
// skill's tag rather than the damage type of the portion being scaled.
bool applyQualifiers(const std::string& words, Mod& mod, std::string& error) {
    const bool skillQualified = (' ' + words).find(" skill") != std::string::npos;
    std::size_t i = 0;
    while (i < words.size()) {
        std::size_t end = words.find(' ', i);
        if (end == std::string::npos) end = words.size();
        std::string w = words.substr(i, end - i);
        i = end + 1;
        if (w.empty()) continue;

        if (w == "hit") {
            if (mod.stat == "Damage") mod.stat = "HitDamage";
            if (mod.stat == "DamageTaken") mod.stat = "HitDamageTaken";   // hits only, not damage over time
            continue;
        }
        // "Attack and Spell Critical Strike Rating": either kind of skill.
        if (w == "attack" && words.compare(i, 9, "and spell") == 0) {
            mod.anyTags |= bit(SkillTag::Attack) | bit(SkillTag::Spell);
            i += 10;
            continue;
        }
        if (w == "skill" || w == "skills" || w == "all" || w == "and" || w == "the") continue;
        // Anger's Burst (owner, 2026-11-09): "+110% additional Burst Damage", "Burst Cooldown Recovery Speed": only in Burst's
        // own pass (SkillDps sets "burst skill"). "Spell Burst" is another thing.
        if (w == "burst" && !words.starts_with("spell")) {
            mod.conditions.push_back({"burst skill"});
            continue;
        }
        // Seething Silhouette's Spirit (owner, 2026-11-09): "+40% additional Seething Spirit Damage" only in the Spirit's
        // pass (SkillDps sets "seething spirit").
        if (w == "seething" && words.compare(i, 6, "spirit") == 0) {
            mod.conditions.push_back({"seething spirit"});
            i += 7;
            continue;
        }
        // "Shadow Strike (Skill) Damage" is the skill's tag (two words); "Shadow Damage" reaches only the Shadows'
        // hits (owner).
        // "Spirit Magus Skill Level", as "Synthetic Troop Skill Level" (owner, 2026-11-04).
        if (w == "spirit" && words.compare(i, 5, "magus") == 0) {
            mod.requiredTags |= bit(SkillTag::SpiritMagus);
            i += 6;
            continue;
        }
        // "Synthetic Troop Skill Level": the skill's tag (two words).
        if (w == "synthetic" && words.compare(i, 5, "troop") == 0) {
            mod.requiredTags |= bit(SkillTag::SyntheticTroop);
            i += 6;
            continue;
        }
        if (w == "shadow") {
            if (words.compare(i, 6, "strike") == 0) {
                mod.requiredTags |= bit(SkillTag::ShadowStrike);
                i += 7;
            } else if (mod.stat == "Damage") {
                mod.stat = "ShadowDamage";
            } else {
                error = "'shadow' qualifier only works on damage";
                return false;
            }
            continue;
        }
        if (auto mask = damageTypeMaskFromString(w)) {
            if (!skillQualified) {
                mod.damageTypes |= *mask;
                continue;
            }
            // "Elemental Skill" means any of the Fire/Cold/Lightning tags (confirmed), which needs
            // any-of tag matching. No such mod exists in the current game, so it stays unsupported.
            if (auto tag = skillTagFromString(w)) {
                mod.requiredTags |= bit(*tag);
                continue;
            }
            error = "'" + w + " skill' qualifier not supported yet";
            return false;
        }
        // Plural forms used in game text: "attacks", "spells", "projectiles", "minions".
        std::string singular = (w.size() > 1 && w.back() == 's') ? w.substr(0, w.size() - 1) : w;
        if (auto tag = skillTagFromString(w)) {
            mod.requiredTags |= bit(*tag);
            continue;
        }
        if (auto tag = skillTagFromString(singular)) {
            mod.requiredTags |= bit(*tag);
            continue;
        }
        error = "unknown qualifier '" + w + "'";
        return false;
    }
    return true;
}

Mod make(std::string stat, ModType type, double value) {
    Mod m;
    m.stat = std::move(stat);
    m.type = type;
    m.value = value;
    return m;
}

// Rule for "<num>% [additional] <qualifiers> <stat words>" style lines.
Rule qualifiedRule(const std::string& suffix, std::string stat, ModType type, bool percent) {
    std::string pattern = std::string("^") + kNum + (percent ? "%" : "") +
                          (type == ModType::Additional ? " additional " : " ") + kQual + suffix + "$";
    return Rule{re(pattern), [stat, type](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                    Mod mod = make(stat, type, std::stod(m[1].str()));
                    if (!applyQualifiers(m[2].str(), mod, err)) return false;
                    out.push_back(std::move(mod));
                    return true;
                }};
}

std::string capitalised(std::string s) {
    s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

// Exact (normalized) lines that set a flag stat.
const std::unordered_map<std::string, std::string>& flagLines() {
    static const std::unordered_map<std::string, std::string> k = {
        {"inflicts frostbite when dealing hit cold damage", "InflictFrostbite"},
        {"inflicts frostbite when this skill deals damage", "InflictFrostbite"},   // a skill card's own line
        {"converts physical damage taken by enemies within 10m to lightning damage", "PhysicalTakenAsLightning"},   // Shadowdancer's Dirge
        // Belt, Captain Kitty of the Furious Sea (owner, 2026-12-04): a Warcry takes no cast animation.
        {"warcry is cast immediately", "WarcryInstant"},
        {"immediately casts warcry", "WarcryInstant"},
        {"inflicts frostbite", "InflictFrostbite"},   // Prophet's Dirge: "Upon inflicting damage, inflicts Frostbite"
        {"inflicts frostbite when this skill deals hit cold damage", "InflictFrostbite"},
        {"inflicts frostbite when the supported skill deals hit cold damage", "InflictFrostbite"},
        // Lifts the block on cooldown, triggered and Combo skills activating Spell Burst (SkillDps).
        {"sentries can activate spell burst", "SentrySpellBurst"},
        // Youga (owner, 2026-10-30): Spacetime Illusion's base trait, Eeeendless Mana, I'm an Illusion; Spacetime
        // Elapse's Twisted Spacetime (cast by dealing Damage Over Time, so always up for a build that deals it) and
        // Spacetime Cutting's Torment.
        {"own spacetime illusion", "SpacetimeIllusion"},
        {"spacetime illusion no longer has cast frequency limitations", "IllusionUnlimited"},
        {"unable to cast the main skill", "CannotCastMainSkill"},
        {"clicking the trait skill or dealing damage over time to an enemy casts twisted spacetime", "TwistedSpacetime"},
        {"gains a stack of torment when dealing damage over time", "TormentSource"},
        // Torment (tlidb hover: +5% additional Damage Over Time per stack, 3 stacks, 4 s) also from Reaping, while the
        // build reaps (SkillDps).
        {"gains a stack of torment when reaping", "TormentOnReap"},
        // Ghost Blade Einherjar's Unbroken: no wait after a chain, no Explosion (SkillDps).
        {"sentries deployed no longer stop after performing a multistrike and no longer cause explosions", "SentryUnbroken"},
        // Wind Stalker: "Gains 1 stack of Stalker for every 1 m of movement": Stalker at max stacks (owner, 2026-10-30).
        {"gains 1 stack of stalker", "StalkerSource"},
        {"gains 1 stack of stalker for every 1 m of movement", "StalkerSource"},
        {"sentries can perform multistrike", "SentryMultistrike"},
        {"sentries placed by this skill can multistrike", "SentryMultistrike"},
        {"can activate spell burst", "CanActivateSpellBurst"},
        // Ominous: "Cursed enemies can gain Ill Omen" (SkillDps).
        {"enemies can gain ill omen", "IllOmen"},
        {"cursed enemies can gain ill omen", "IllOmen"},
        {"the supported skill can activate spell burst", "CanActivateSpellBurst"},
        {"inflicts fire infiltration on hit", "InflictFireInfiltration"},
        {"inflicts fire infiltration when this skill hits", "InflictFireInfiltration"},
        {"inflicts lightning infiltration on hit", "InflictLightningInfiltration"},
        {"inflicts lightning infiltration when this skill hits", "InflictLightningInfiltration"},
        {"inflicts cold infiltration when this skill hits", "InflictColdInfiltration"},
        // Spell Tangle: the main skill is cast as Tangles (Build.cpp, SkillDps).
        {"is cast as a spell tangle", "SpellTangle"},
        {"deems the enemy at low life", "DeemEnemyLowLife"},
        {"has dormant entanglement", "DormantEntanglement"},
        {"tangle attaches to minions instead of enemies", "TangleOnMinions"},
        {"loses fervor", "LosesFervor"},
        {"non-full life state will be considered as low life", "NonFullLifeIsLow"},
        // On Critical Strike: up while the skill can crit (as Mark on crit).
        {"inflicts lightning infiltration on critical strike", "InflictLightningInfiltrationOnCrit"},
        {"inflicts lightning infiltration when this skill lands a critical strike", "InflictLightningInfiltrationOnCrit"},
        {"cannot inflict ignite", "CannotInflictIgnite"},
        {"cannot inflict frostbite", "CannotInflictFrostbite"},
        // Restrictions (owner, 2026-11-03): each removes what it names.
        {"the supported skill cannot inflict wilt", "CannotInflictWilt"},
        {"this skill cannot inflict wilt", "CannotInflictWilt"},
        {"cannot inflict wilt", "CannotInflictWilt"},
        {"cannot inflict critical strike", "CannotCrit"},
        // "Critical Strikes cannot deal additional damage": a crit hits for x1 (owner, 2026-11-03).
        {"critical strikes cannot deal additional damage", "NoCritDamage"},
        // The Coward's Counterfire: the dummy is an Elite, so its armor is ignored (owner, 2026-11-05).
        {"ignores armor when an elite is nearby", "IgnoreEnemyArmor"},
        {"physical damage can't be converted to other types of damage", "NoPhysicalConversion"},
        {"physical damage cannot be converted to other types of damage", "NoPhysicalConversion"},
        {"unable to use empower skills", "NoEmpowerSkills"},
        {"unable to trigger empower skills", "NoEmpowerSkills"},
        {"cannot inflict reap", "CannotReap"},
        // Unlucky: the damage roll is made twice and the lower one kept.
        {"unlucky damage", "UnluckyDamage"},
        {"inflicts cold infiltration when dealing damage", "InflictColdInfiltration"},
        // Grasp of Truth: each Infiltration for the damage types the skill deals (SkillDps).
        {"when dealing fire, lightning, or cold damage, inflicts fire infiltration, lightning infiltration, or cold infiltration respectively", "InflictDealtInfiltration"},
        {"[penetrating] when dealing fire, lightning, or cold damage, inflicts fire infiltration, lightning infiltration, or cold infiltration respectively", "InflictDealtInfiltration"},
        {"inflicts frostbites when dealing cold damage", "InflictFrostbite"},   // Chaotic Ending
        {"inflicts fire infiltration when dealing damage", "InflictFireInfiltration"},
        {"inflicts lightning infiltration when dealing damage", "InflictLightningInfiltration"},
        // The gear wording the other way round ("When dealing damage, inflicts Fire Infiltration").
        {"when dealing damage, inflicts cold infiltration", "InflictColdInfiltration"},
        {"when dealing damage, inflicts fire infiltration", "InflictFireInfiltration"},
        {"when dealing damage, inflicts lightning infiltration", "InflictLightningInfiltration"},
        // Every hit of a Frostbite build Frostbites the target first (Frostbite applies at once).
        {"inflicts cold infiltration when dealing damage to frostbitten enemies", "InflictColdInfiltration"},
        // Warlord's node: only while the target is Ignited (tryFixed adds the condition).
        {"inflicts fire infiltration when dealing fire damage to ignited enemies", "InflictFireInfiltration"},
        // Counted as an ailment on the target only when the main skill deals Lightning Damage.
        {"inflicts numbed when dealing hit lightning damage", "InflictNumbedOnLightningHit"},
        // Youga's Thunderbolt Overload, while Selves of All Realms is active: the skill's own Numb (owner, 2026-11-10).
        {"this skill is guaranteed to inflict 1 stack of numbed on hit", "InflictNumbedOnLightningHit"},
        {"inflicts numbed when this skill deals hit lightning damage", "InflictNumbedOnLightningHit"},
        {"inflicts numbed when the supported skill deals hit lightning damage", "InflictNumbedOnLightningHit"},
        // Chaotic Ending: Numbs while the main skill can crit with Lightning Damage (owner).
        {"critical strikes are guaranteed to inflict numbed.", "InflictNumbedOnCrit"},
        {"critical strikes are guaranteed to inflict numbed", "InflictNumbedOnCrit"},
        // Burning Shot: Through Fire.
        {"no longer causes explosions on hit", "NoExplosion"},
        // Elemental Fusion ("The supported skill cannot inflict ..."): other sources still apply them (owner).
        {"cannot inflict ignite, frostbite or numbed", "CannotInflictElementalAilments"},
        // A Spirit Magus' projectiles (Target Projection): the enemy takes more Projectile Damage.
        {"inflicts enhanced mark when the supported skill hits", "InflictEnhancedMark"},
        // Ferocity (tlidb): +10% additional Physical Damage. The follower's Double Thrusts and God of War keep it up.
        {"this unit and nearby allies gain ferocity for 4s when this skill deals damage", "Ferocity"},
        {"gains ferocity when dealing physical damage", "Ferocity"},
        // Selena (Dance of the Deep), owner 2026-10-28: the Main Terra Skill follows you, so the dummy is always inside
        // it. Silencing Severance's Activation Medium: Terra recasts it at max Terra Charge (+30% additional damage, seals
        // 20% Mana); Dreambreaker's Gyre's Crimson Tide is always up; The Paradise I Curse curses the dummy.
        {"the main terra skill is supported by activation medium: terra", "TerraMedium"},
        {"creates a crimson tide while the main terra skill lasts", "CrimsonTide"},
        {"enemies within the main terra skill's area are cursed with lv. 1 ominous", "TerraCurse"},
        // Dance of the Deep: another Terra skill ticked for Full DPS deals nothing (SkillDps.cpp runSteps).
        {"non-main terra skill cannot deal damage", "NonMainTerraNoDamage"},
        // Utmost Devotion: skill costs take no Mana below 10% (Rosa.cpp mercuryCycle).
        {"the cost is fixed at 0 when mana is lower than 10%", "CostFreeBelowTenthMana"},
        // No Loose Ends (core talent): Energy Shield is 0 whatever adds to it (Defence.cpp).
        {"your max energy shield is fixed at 0", "EnergyShieldFixedZero"},
        // Immolating World: the max stack bonuses (not the base 4) of Tenacity also raise Focus.
        {"bonuses to max stacks of tenacity blessing also apply to focus blessing", "TenacityMaxBonusToFocus"},
        // Predicted Justice: Focus gets the bigger of Agility's and Tenacity's max stack bonuses as well.
        {"the biggest max stack bonus of agility blessing or tenacity blessing is also applied to the max stack bonus of focus blessing",
         "BiggestMaxBonusToFocus"},
        {"unable to gain agility blessing", "CannotGainAgilityBlessing"},
        {"gains 1 stack of focus blessing when tangle casts a skill", "FocusBlessingSourceTangle"},
        {"gains 1 stack of focus blessing when consuming spell burst", "FocusBlessingSourceSpellBurst"},
        // Heart of Magic, rewritten in preprocessing: stacks build while you keep landing Critical Strikes.
        {"gains focus blessing over time", "FocusBlessingSource"},
        {"inflicts frail when dealing spell damage", "InflictFrail"},
        {"gains spell aggression when casting a spell skill", "GainSpellAggression"},
        {"gains attack aggression when casting an attack skill", "GainAttackAggression"},
        // Coverage pass, 2026-11-03: the same Aggression worded otherwise (the dummy is hit).
        {"has spell aggression", "GainSpellAggression"},
        {"gains attack aggression on hit", "GainAttackAggression"},
        // Kitty Express: its Feline Stimulant is at max on the dummy (owner, 2026-10-31).
        {"has attack aggression when reaching max feline stimulant stacks", "GainAttackAggression"},
        {"has hasten", "Hasten"},
        // Ishtar's Chant of Conquest (follower): Spell Aggression for you too.
        {"the follower and allies have spell aggression", "GainSpellAggression"},
        // Nether King's Divinity (Killer_Sage_forking, 2026-11-11: it was read as inert).
        {"you and your minions have spell aggression", "GainSpellAggression"},
        {"gains 1 stack of night feather entanglement for every 1 active tangle", "NightFeatherSource"},
        {"gains 1 stack of focus blessing every 1 s when night feather entanglement reaches max stacks",
         "FocusBlessingSource"},
        {"lucky critical strike", "LuckyCrit"},
        {"unlucky critical strike", "UnluckyCrit"},
        {"this skill is guaranteed to land critical strikes", "GuaranteedCrit"},
        {"guaranteed to land critical strikes", "GuaranteedCrit"},   // God of War's Dirge
        {"the base main attribute no longer additionally increases damage", "NoMainStatDamage"},   // Goddess of Knowledge's Dirge
        // Off-hand does not attack; its damage is added to the main-hand weapon's base damage.
        {"conspire", "Conspire"},
        // Same, with 60% of the off-hand's damage.
        {"joined forces", "JoinedForces"},
        {"gains fervor when this skill hits", "FervorSource"},
        {"have fervor", "FervorSource"},
        {"has blur", "BlurSource"},
        {"gains blur when the supported skill deals damage over time", "BlurSource"},
        {"grants you blur when the shadows of this skill hit", "BlurSource"},
        // Lucky damage: the damage roll is made twice and the higher one kept.
        {"lucky damage", "LuckyDamage"},
        {"deals lucky damage", "LuckyDamage"},
        {"damage triggers lucky", "LuckyDamage"},
    };
    return k;
}

} // namespace tob::parser

namespace tob {

using namespace parser;

std::string canonicalVar(std::string v) {
    v = trim(normalizeText(v));
    if (v.size() > 6 && v.compare(v.size() - 6, 6, " owned") == 0) v.resize(v.size() - 6);
    // Precise: Safety in Numbers: "for each ally affected by the supported skill" (Build.cpp counts minions and the
    // follower).
    if (v.starts_with("ally affected") || v.starts_with("allies affected")) return "allies affected";
    // Prophet's Dirge: "for each damage type among Physical/Elemental/Erosion dealt recently" (SkillDps counts them).
    if (v == "damage type among physical/elemental/erosion dealt recently") return "damage types dealt";
    // Elemental Conversion: "for each type of Non-Physical Damage dealt recently" (SkillDps counts them).
    if (v == "type of non-physical damage dealt recently") return "non-physical damage types dealt";
    // Enemies around or affected right now ("for each enemy affected", "for each enemy within 8 m", "for every enemy in
    // Proximity"): an Elite counts as 5 (owner), set in SkillDps. Defeats, enemies with an ailment and the like are not
    // this count.
    static const Re kEnemyCount = re(
        R"(^enem(?:y|ies) (?:affected(?: by (?:warcry|this skill|the skill))?|the skill affects|affected by this skill|)"
        R"(within [\d.]+ ?m(?: nearby)?|in the area of effect|hit(?: with this skill| by .+)?|in the holy domain|)"
        R"(inside realm of mercury|nearby|in proximity|inside the nether terra's central area)$)");
    // Warcry counts the dummy (5) plus "+N to the minimum number of enemies affected by Warcry" (owner, 2026-10-30).
    if (v == "enemy affected by warcry" || v == "enemies affected by warcry") return "enemies affected by warcry";
    // Divineshot's Heat Up (SkillDps sets the stacks in each pass of its cycle).
    if (v == "stack of heat up" || v == "stacks of heat up") return "heat up stacks";
    // Rehan's Rage (SkillDps sets it in each part of the Berserk cycle): "for every 1 Rage you have", "every 5 points of Rage".
    if (v == "rage" || v == "rage you have" || v == "points of rage" || v == "points of rage you have") return "rage";
    // Warrior's "0.3% Attack Speed for every 1% of Life lost": the same Life lost as Desperation's "every 5% Life lost".
    if (v == "of life lost") return "life lost";
    // Rage Infusion: the Rage gained in the last 4 s (owner, 2026-11-09), set for each part of the cycle.
    if (v == "rage gained recently" || v == "points of rage gained recently") return "rage gained recently";
    // "For every stack of Max Spell Burst" (SkillDps reads Max Spell Burst).
    if (v == "stack of max spell burst" || v == "stacks of max spell burst") return "max spell burst";
    // Sentries (SkillDps): the ones up, the Max Sentry Quantity bonus, and how many one cast places.
    // Forking Thunder (SkillDps): "for each Projectile generated by this skill recently", "for each remaining fork".
    if (contains(v, "projectile generated by this skill recently") || contains(v, "projectiles generated by this skill recently"))
        return "projectiles generated recently";
    if (v == "remaining fork" || v == "remaining forks") return "remaining forks";
    if (v == "total max sentry quantity") return "max sentry quantity";
    if (contains(v, "max sentry quantity")) return "max sentry quantity bonus";
    if (contains(v, "deployable sentry quantity")) return "sentries per cast";
    static const Re kSentries =
        re(R"(^(?:\d+ )?(?:nearby )?sentr(?:y|ies|y\(ies\))(?: within [\d.]+ ?m| deployed by this skill| placed by this skill)?$)");
    if (rxMatch(v, kSentries)) return "sentries";
    if (v == "nearby" || v == "enemies nearby" || v == "enemy nearby") return "enemies nearby";
    // "Recently" counts from the build's own rates (owner, 2026-11-01): Mobility Skills (SkillDps), Warcries (Build.cpp),
    // the supported skill's hits (SkillDps).
    if (v == "mobility skill cast recently" || v == "mobility skills cast recently") return "mobility skills cast recently";
    if (v == "warcry cast recently" || v == "warcries cast recently") return "warcries cast recently";
    if (v == "hit by the supported skill recently") return "hits recently";
    // A follower's Steep Strikes and Sweep Slashes (its editor counts them, owner 2026-11-01).
    if (v == "follower steep strike recently") return "follower steep strikes recently";
    if (v == "follower sweep slash recently") return "follower sweep slashes recently";
    // Omni-Elixir Notes: "for every Elixir Skill cast recently" (SkillDps counts the casts of the last 4 s).
    if (v == "elixir skill cast recently" || v == "elixir skills cast recently") return "elixir skills cast recently";
    // Forking Thunder: Swift Bolt: "for each time it was cast recently" (SkillDps: the skill's casts of the last 4 s).
    if (v == "time it was cast recently" || v == "time this skill was cast recently") return "skill casts recently";
    if (v == "in proximity" || v == "enemies in proximity" || v == "enemy in proximity") return "enemies in proximity";
    if (rxMatch(v, kEnemyCount)) return "enemy count";
    // Channelling: "for every +1 additional Max Channeled Stack(s)", "for every channeled stack", "for every 1 s spent
    // channeling".
    if (contains(v, "additional max channeled stack")) return "additional max channeled stacks";
    // "for every 1 excess stack of Min Channeled Stacks", "at least 3 excess stack(s) of Min Channeled Stacks".
    if (contains(v, "excess stack") && contains(v, "min channeled stack")) return "excess min channeled stacks";
    // Defences worked out by Defence.cpp: "for every 100 Max Mana", "for every 1000 Max Mana you have".
    for (const char* stat : {"max life", "max mana", "max energy shield"})
        if (v == stat || v == std::string(stat) + " you have") return stat;
    // Scorching Beam: Shockwave: "for every explosion generated by the supported skill recently".
    if (contains(v, "explosion generated by the supported skill recently")) return "explosions recently";
    if (v == "channeled stack" || v == "channeled stacks" || contains(v, "channeled stack of the supported skill"))
        return "channeled stacks";
    if (contains(v, "spent channeling")) return "seconds channeling";
    if (contains(v, "highest blessing")) return "highest blessing";
    // Prophecy of Revelation (owner, 2026-11-10): "for each stack of Max Focus Blessing" counts the max stacks, and
    // "for each time Agility Blessing was consumed recently" the stacks spent in the last 4 s (Blessings.cpp).
    for (const char* type : {"focus", "agility", "tenacity"}) {
        if (contains(v, std::string("max ") + type + " blessing")) return std::string("max ") + type + " blessing";
        if (contains(v, std::string(type) + " blessing was consumed recently")) return std::string(type) + " blessing consumed recently times";
    }
    if (contains(v, "focus blessing")) return "focus blessing";
    if (contains(v, "agility blessing")) return "agility blessing";
    if (contains(v, "tenacity blessing")) return "tenacity blessing";
    if (contains(v, "fervor rating")) return "fervor rating";
    if (contains(v, "blur rating")) return "blur rating";
    // "for every 5 m moved recently", "for every 8 m of movement made recently".
    static const Re kMovedRecently = re(R"(^m (?:moved|of movement(?: made)?) recently$)");
    if (rxMatch(v, kMovedRecently)) return "metres moved recently";
    if (contains(v, "elemental ailment") && contains(v, "type")) return "elemental ailment types";
    // Ailment Termination ("for every type of Ailment on enemy", the only card worded so) does not count Freeze:
    // owner's dummy runs, 2026-11-08 (asdasd: x1.09 with Frostbite alone and with Frostbite + Freeze; Dirty Tricks
    // counts Freeze, x1.246 for two types).
    if (v == "type of ailment on enemy") return "ailment types without freeze";
    if (contains(v, "ailment") && contains(v, "type")) return "ailment types";
    if (contains(v, "unfired frost bolt")) return "unfired bolts";
    if (contains(v, "tangle") && (contains(v, "activ"))) return "activated tangles";
    if (contains(v, "aura")) return "auras";
    if (v == "evasion you have") return "evasion";
    if (contains(v, "different warcry")) return "different warcries cast";
    if (v == "levels" || v == "level") return "character level";
    if (v == "type of infiltration effect the enemy has") return "infiltration effects";
    // "for every 3300 Life consumed recently" (Blade-dancer's Fingers): Life points, not the % of Max Life the threshold
    // lines read (owner, 2026-12-04: it read 0 stacks before).
    if (v == "life consumed recently") return "life points consumed recently";
    if (contains(v, "combo point") && contains(v, "consumed")) return "combo points consumed";
    if (contains(v, "terra charge") && contains(v, "consumed")) return "terra charges consumed";
    if (v == "stack of buffs" || v == "stack of buff" || v == "stacks of buffs") return "skill buff stacks";
    if (v == "stack(s) of stalker" || v == "stacks of stalker" || v == "stack of stalker") return "stalker stacks";
    if (v == "jump" || v == "jumps") return "jumps";
    if (v == "sentry you and your followers have") return "sentries with follower";
    if (v == "curse affecting them" || v == "curses affecting them") return "curses on enemy";
    if (contains(v, "remaining energy")) return "remaining energy";
    // Mass Effect: "for every +1 Charge" counts the skill's +Max Charges bonuses (its own, talents), not its base
    // charge (owner, 2026-10-25).
    if (v == "charge" || v == "charges") return "max charges";
    return v;
}

std::string canonicalFlag(std::string f) {
    f = trim(normalizeText(f));
    if (contains(f, "frozen")) return "frozen";
    if (contains(f, "cursed") || contains(f, "curse")) return "cursed";
    if (contains(f, "affected by ailment")) return "affected by ailments";
    for (const char* type : {"focus", "agility", "tenacity"}) {
        if (!contains(f, std::string(type) + " blessing")) continue;
        if (contains(f, "the highest")) return std::string(type) + " blessing max highest";
        if (contains(f, "at max")) return std::string(type) + " blessing at max";
        return std::string(type) + " blessing active";
    }
    if (contains(f, "fervor")) return "fervor";
    if (f == "berserk is active" || f == "berserk" || f == "in the berserk state") return "berserk";
    // "while you are wielding a Two-Handed weapon" (Onslaughter's Dirge): the worn weapon's switch.
    if (f == "you are wielding a two-handed weapon" || f == "wielding a two-handed weapon") return "holding a two-handed weapon";
    if (f == "blur" || f == "blur is active" || f == "having blur") return "blur";
    if (contains(f, "spell aggression")) return "spell aggression";
    if (contains(f, "night feather")) return "night feather";
    if (contains(f, "sealed mana") && contains(f, "life")) return "sealed mana and life";
    if (contains(f, "selves of all realms")) return "selves of all realms active";
    if (contains(f, "stasis vault")) return "stasis vault active";
    if (contains(f, "elixir skill") && contains(f, "active")) return "elixir skill active";
    if (contains(f, "blocked recently")) return "blocked recently";
    // "after using a Mobility Skill", "if you have used a Mobility Skill recently": one Config switch (owner); an
    // Attack Mobility Skill is set from it when the equipped Mobility Skill is an Attack.
    if (contains(f, "attack mobility skill")) return "used attack mobility skill recently";
    if (contains(f, "mobility skill") && (contains(f, "used") || contains(f, "recently"))) return "used mobility skill recently";
    // Movement (owner, 2026-10-27): two Config switches, "standing still while attacking" and "moved recently".
    if (contains(f, "standing still")) return "standing still while attacking";
    if (contains(f, "moved recently") || contains(f, "moving recently")) return "moved recently";
    if (f == "moving" || f == "you are moving" || f.starts_with("moving for more than")) return "moving while attacking";
    if (contains(f, "no elite") || contains(f, "non-elite")) return kNotElite;
    if (contains(f, "elite")) return "an elite is nearby";
    return f;
}

// Lines for the minions a skill summons (owner, 2026-11-03: player lines reach minions only when they say so). The text
// the line has without its minion words, or nothing: "+15% additional Physical Damage for Minions summoned by this
// skill" is its minions' "+15% additional Physical Damage", "Converts 100% of Physical Damage dealt by Minions summoned
// by this skill to Fire Damage" their conversion, "+29% Minion Max Life" their Max Life.
static std::optional<std::string> minionLine(const std::string& s) {
    static const Re kConvert =
        re(R"(^converts ([\d.]+)% of (\w+) damage dealt by (?:the )?minions summoned by (?:this|the supported) skill to (\w+) damage$)");
    static const Re kSummoned = re(R"(^(.+) for (?:the )?minions summoned by (?:this|the supported) skill((?: .+)?)$)");
    static const Re kLife = re(R"(^([+-]?[\d.]+% (?:additional )?)minion max life$)");
    static const Re kDouble = re(R"(^(\+?[\d.]+%) chance for (?:synthetic troop )?minions to deal double damage(.*)$)");
    static const Re kWhenDeal = re(R"(^when minions (?:summoned by this skill )?deal damage, ([+-]?[\d.]+% .+)$)");
    // Lines for every minion: their Penetration, added and converted damage, "+30% additional damage for Minions when ...".
    static const Re kForMinions = re(R"(^(.+ (?:penetration|additional damage|as \w+ damage)) for minions((?: when .+)?)$)");
    static const Re kMinionConvert = re(R"(^(converts [\d.]+% of )minion (\w+ damage to \w+ damage)((?: and adds .+ as \w+ damage)?)(?: for minions)?$)");
    std::smatch m;
    if (rxMatch(s, m, kMinionConvert)) return m[1].str() + m[2].str() + m[3].str();
    // Banishment: Provision: affected while an Elixir is up. Vortex Heart: the full value, as your own line of this wording.
    static const Re kElixirMinions = re(R"(^(.+ additional damage) for minions affected by elixir effect$)");
    static const Re kMinionArea = re(R"(^minions' (area skills deal up to .+)$)");
    if (rxMatch(s, m, kElixirMinions)) return m[1].str() + " while an elixir skill is active";
    if (rxMatch(s, m, kMinionArea)) return m[1].str();
    if (rxMatch(s, m, kForMinions)) return m[1].str() + m[2].str();
    if (rxMatch(s, m, kConvert)) return "converts " + m[1].str() + "% of " + m[2].str() + " damage to " + m[3].str() + " damage";
    if (rxMatch(s, m, kSummoned)) {
        // "14.75% additional Life" is their Max Life; "Attack, Cast, and Movement Speed" their speeds (Movement does
        // nothing on the dummy).
        static const Re kOwnLife = re(R"(^\+?([\d.]+)% (additional )?life$)");
        std::string own = m[1].str() + m[2].str();
        if (std::smatch lm; rxMatch(own, lm, kOwnLife)) own = "+" + lm[1].str() + "% " + lm[2].str() + "max life";
        static const Re kSpeeds = re(R"(attack, cast, and movement speed)");
        own = rxReplace(own, kSpeeds, "attack and cast speed");
        return own;
    }
    if (rxMatch(s, m, kLife)) return m[1].str() + "max life";
    if (rxMatch(s, m, kDouble)) return m[1].str() + " chance to deal double damage" + m[2].str();
    if (rxMatch(s, m, kWhenDeal)) return m[1].str();
    return std::nullopt;
}

namespace {

// Parsing is a pure function of the line text, and the UI reloads the whole build on every edit, so
// results are cached by line; only the source label differs between uses.
struct ParseCache {
    std::mutex mutex;
    std::unordered_map<std::string, ParseResult> results;
};

ParseCache& parseCache() {
    static ParseCache cache;
    return cache;
}

} // namespace

void parser::clearParseCache() {
    ParseCache& c = parseCache();
    std::lock_guard lock(c.mutex);
    c.results.clear();
}

ParseResult parseModLine(std::string_view line, const std::string& source) {
    std::mutex& mutex = parseCache().mutex;
    std::unordered_map<std::string, ParseResult>& cache = parseCache().results;
    ParseResult result;
    const std::string key(line);
    bool cached = false;
    {
        std::lock_guard lock(mutex);
        if (const auto it = cache.find(key); it != cache.end()) {
            result = it->second;
            cached = true;
        }
    }
    if (!cached) {   // parsed outside the lock, so threads ranking builds do not wait on each other's lines
        result = parseUncached(line, {});
        // A minion line's mods need the Minion tag, which only the minions' skills carry (SkillDps).
        if (const std::optional<std::string> own = minionLine(normalizeText(key))) {
            // Illusory Chimera's "Converts ... and adds ... for Minions" is two lines in one.
            const std::size_t joined = own->find(" and adds ");
            ParseResult minion = parseUncached(own->substr(0, joined), {});
            if (joined != std::string::npos && minion.ok) {
                const ParseResult added = parseUncached(own->substr(joined + 5), {});
                minion.ok = added.ok;
                minion.mods.insert(minion.mods.end(), added.mods.begin(), added.mods.end());
            }
            if (minion.ok && !minion.inert) {
                for (Mod& mod : minion.mods) mod.requiredTags |= bit(SkillTag::Minion);
                minion.line = result.line;
                result = std::move(minion);
            }
        }
        // "... you and your Minions" / "you or your Minions" (Radiation Field): yours, and your minions' with the auras
        // affecting them (owner, 2026-11-04; ASSUMED: the auras affecting you).
        if (const std::string text = normalizeText(key); result.ok && !result.inert &&
                                                          (text.find("you and your minions") != std::string::npos ||
                                                           text.find("you or your minions") != std::string::npos)) {
            const std::size_t n = result.mods.size();
            for (std::size_t i = 0; i < n; ++i) {
                // Its damage and speed lines; a trigger "when you or your Minions deal damage" is yours once.
                if (result.mods[i].stat != "Damage" && result.mods[i].stat != "AttackSpeed" && result.mods[i].stat != "CastSpeed") continue;
                Mod mod = result.mods[i];
                mod.requiredTags |= bit(SkillTag::Minion);
                result.mods.push_back(std::move(mod));
            }
        }
        // A cut to the enemy's resistance read as Penetration ("-35% Elemental Resistance for enemies within 20m") is a
        // debuff on the enemy, so it reaches minions' hits too (owner, 2026-11-03); "Damage penetrates ..." is yours.
        if (const std::string text = normalizeText(key); text.find("resistance") != std::string::npos &&
                                                          text.find("penetrat") == std::string::npos &&
                                                          (text.find("enem") != std::string::npos || text.find("the target") != std::string::npos))
            for (Mod& mod : result.mods)
                if (mod.stat == "Penetration" && mod.group.empty()) mod.group = kEnemyDebuffGroup;
        // The per clause in front, when nothing reads the line as written: "For every +40% Spell Burst Charge Speed,
        // +30% additional Hit Damage for skills cast by Spell Burst, up to +180%" is read as "+30% additional ... for
        // every +40% spell burst charge speed, up to +180%"; a cap that repeats the stat ("up to +16% additional Spell
        // Damage") keeps its number.
        static const Re kForEveryFirst =
            re(R"(^for every ([^,]+?) ?, ([+-]?[\d.]+% [^,]+?)(?: ?, up to ([+-]?[\d.]+%)(?: [a-z ]+)?)?\.?$)");
        const std::string text = normalizeText(key);
        // "+50% Critical Strike Rating and Critical Strike Damage if ...": one line, two stats, the same qualifiers.
        if (const auto both = text.find("critical strike rating and critical strike damage");
            !result.ok && both != std::string::npos) {
            const std::string head = text.substr(0, both), tail = text.substr(both + 49);
            ParseResult rating = parseUncached(head + "critical strike rating" + tail, {});
            ParseResult damage = parseUncached(head + "critical strike damage" + tail, {});
            if (rating.ok && damage.ok) {
                rating.mods.insert(rating.mods.end(), damage.mods.begin(), damage.mods.end());
                result = rating;
            }
        }
        // Keep It Up: "When triggering a Critical Strike, gains the following buff for the next 4s: +7% additional damage
        // and -25% Critical Strike Rating on Critical Strike. Interval: 0.5s". tlidb /cn/: 暴击时，在接下来的 4 秒内获得增益：
        // 暴击时额外 +7% 伤害，-25% 暴击值 ("on crit" belongs to the damage). Each crit, at most one per interval, adds a
        // stack with its own 4 s, and the stacks add into one multiplier (owner, 2026-11-01): up to 8 stacks, x1.56.
        static const Re kCritBuffPair =
            re(R"(^when triggering a critical strike, gains the following buff for the next ([\d.]+) ?s: (.+?) and (.+?) on critical strike)"
               R"((?:\.? ?interval: ?([\d.]+) ?s)?(?: ?\(max active divinity: \d+\))?\.?$)");
        if (std::smatch cm; !result.ok && rxMatch(text, cm, kCritBuffPair)) {
            const std::string buff = "gains a buff on critical strike: ", seconds = " for " + cm[1].str() + " s";
            ParseResult first = parseUncached(buff + cm[2].str() + " on critical strike" + seconds, {});
            ParseResult second = parseUncached(buff + cm[3].str() + seconds, {});
            if (first.ok && second.ok) {
                first.mods.insert(first.mods.end(), second.mods.begin(), second.mods.end());
                if (cm[4].matched)
                    for (Mod& mod : first.mods) mod.critBuffInterval = std::stod(cm[4].str());
                first.line = result.line;
                result = first;
            }
        }
        if (std::smatch fm; !result.ok && rxMatch(text, fm, kForEveryFirst)) {
            ParseResult moved = parseUncached(fm[2].str() + " for every " + fm[1].str() +
                                                  (fm[3].matched ? ", up to " + fm[3].str() : ""), {});
            if (moved.ok) result = moved;
        }
        std::lock_guard lock(mutex);
        cache.emplace(key, result);
    }
    for (Mod& mod : result.mods) mod.source = source;
    return result;
}

std::vector<ParseResult> parseModText(std::string_view text, const std::string& source) {
    std::vector<ParseResult> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!normalizeText(line).empty()) out.push_back(parseModLine(line, source));
        start = end + 1;
    }
    return out;
}

} // namespace tob
