#include "ConfigCatalog.h"

#include <map>
#include <set>
#include <string_view>

namespace {

using G = ConfigGroup;
using K = ConfigKind;

struct Row {
    const char* name;
    const char* label;
    G group;
    K kind;
    bool advanced = false;
    double step = 1.0;
};

// The wording each name shows (owner, 2026-11-11: "certain wordings aren't very good"). Switches read as statements
// with Off / On beside them; values say what they count. Game terms keep the game's capitals.
const Row kRows[] = {
    // General
    {"damage cap", "Game's damage cap (15T per second)", G::General, K::Flag},
    {"damage cap per window", "Damage cap per 0.2 s window (3T)", G::General, K::Flag},
    {"fight duration", "Fight length (s, 0 = endless)", G::General, K::Number},
    {"character level", "Character level", G::General, K::Count},
    {"weakness infiltration minion bug", "Weakness Infiltration minion bug", G::General, K::Flag},
    {"cast spread frames", "Frames between Tangle casts", G::General, K::Count, true},

    // You, in combat
    {"standing still while attacking", "Standing still while attacking", G::Combat, K::Flag},
    {"moved recently", "Moved recently", G::Combat, K::Flag},
    {"recently moved more than 5 m", "Moved more than 5 m recently", G::Combat, K::Flag},
    {"metres moved recently", "Metres moved recently", G::Combat, K::Number},
    {"metres moved per second", "Metres moved per second", G::Combat, K::Number},
    {"used mobility skill recently", "Used a Mobility Skill recently", G::Combat, K::Flag},
    {"mobility skills cast recently", "Mobility Skills cast recently", G::Combat, K::Count},
    {"mobility cast time", "Mobility Skill cast time (s)", G::Combat, K::Number, false, 0.05},
    {"dual wielding", "Dual wielding", G::Combat, K::Flag},
    {"low life", "On Low Life", G::Combat, K::Flag},
    {"life lost", "Life lost (%)", G::Combat, K::Percent},
    {"missing life", "Missing Life (%)", G::Combat, K::Percent, true},
    {"lost life recently", "Lost Life recently", G::Combat, K::Flag},
    {"taken damage recently", "Taken damage recently", G::Combat, K::Flag},
    {"blocked recently", "Blocked recently", G::Combat, K::Flag},
    {"dealt a critical strike recently", "Dealt a Critical Strike recently", G::Combat, K::Flag},
    {"defeated an enemy recently", "Defeated an enemy recently", G::Combat, K::Flag},
    {"used restoration skill recently", "Used a Restoration Skill recently", G::Combat, K::Flag},
    {"sentry skill cast recently", "Cast a Sentry Skill recently", G::Combat, K::Flag},
    {"you are ignited", "You are Ignited", G::Combat, K::Flag},
    {"elixir skill active", "An Elixir Skill is active", G::Combat, K::Flag},
    {"elixir skills cast recently", "Elixir Skills cast recently", G::Combat, K::Count},
    {"focus blessing", "Focus Blessing stacks", G::Combat, K::Count},
    {"agility blessing", "Agility Blessing stacks", G::Combat, K::Count},
    {"tenacity blessing", "Tenacity Blessing stacks", G::Combat, K::Count},
    {"fervor", "Fervor", G::Combat, K::Flag},
    {"fervor rating", "Fervor Rating", G::Combat, K::Count},
    {"blur rating", "Blur Rating", G::Combat, K::Count},
    {"hasten", "Hasten", G::Combat, K::Flag},
    {"attack aggression", "Attack Aggression", G::Combat, K::Flag},
    {"has minions", "You have Minions", G::Combat, K::Flag},
    {"sealed mana and life", "Mana and Life sealed", G::Combat, K::Flag},
    {"selves of all realms active", "Selves of All Realms active", G::Combat, K::Flag},
    {"frost shield is active", "Frost Shield active", G::Combat, K::Flag},
    {"pure heart is active", "Pure Heart active", G::Combat, K::Flag},
    {"energy shield is active", "Energy Shield active", G::Combat, K::Flag},
    {"stands still to trigger gear skills", "Standing still for gear-triggered skills", G::Combat, K::Flag},
    {"auras", "Auras affecting you", G::Combat, K::Count},
    {"warcries cast recently", "Warcries cast recently", G::Combat, K::Count},
    {"skill casts recently", "Skills cast recently", G::Combat, K::Count, true},
    {"hits recently", "Hits recently", G::Combat, K::Count, true},
    {"life consumed recently", "Life consumed recently", G::Combat, K::Number},
    {"life points consumed recently", "Life points consumed recently", G::Combat, K::Number},
    {"mana consumed recently", "Mana consumed recently", G::Combat, K::Number},
    {"focus pts gained recently", "Focus Pts gained recently", G::Combat, K::Count},
    {"projectiles generated recently", "Projectiles fired recently", G::Combat, K::Count, true},
    {"breeze stacks", "Breeze stacks", G::Combat, K::Count},
    {"stalker active", "Stalker active", G::Combat, K::Flag},
    {"stalker stacks", "Stalker stacks", G::Combat, K::Count},
    {"renown stacks", "Renown stacks", G::Combat, K::Count},
    {"pure heart stacks", "Pure Heart stacks", G::Combat, K::Count},
    {"feline stimulant stacks", "Feline Stimulant stacks", G::Combat, K::Count},
    {"evasions in the last 10 s", "Evasions in the last 10 s", G::Combat, K::Count},
    {"reconjuring life restoration", "Reconjuring Life restored (% a second)", G::Skills, K::Percent},

    // The enemy
    {"enemy level", "Enemy level", G::Enemy, K::Count},
    {"enemy accuracy", "Enemy Accuracy", G::Enemy, K::Count, false, 10.0},
    {"enemy count", "Enemies in the fight", G::Enemy, K::Count},
    {"not fighting an elite", "Enemy is not an Elite", G::Enemy, K::Flag},
    {"metres from the dummy", "Distance to the enemy (m)", G::Enemy, K::Number, false, 0.5},
    {"not nearby the enemy", "Farther than 6 m (not Nearby)", G::Enemy, K::Flag},
    {"not in proximity of the enemy", "Farther than 4 m (not in Proximity)", G::Enemy, K::Flag},
    {"enemy not at close range", "Farther than 3 m (close-range bonuses off)", G::Enemy, K::Flag},
    {"enemy not at the center", "Not at the center of the skill's area", G::Enemy, K::Flag},
    {"distant", "Enemy is Distant", G::Enemy, K::Flag},
    {"enemy at low life", "Enemy on Low Life", G::Enemy, K::Flag},
    {"enemy at full life", "Enemy on full Life", G::Enemy, K::Flag},
    {"enemy low life uptime", "Enemy on Low Life (% of the fight)", G::Enemy, K::Percent},
    {"enemy outside the solar ring", "Enemy outside the Solar Ring", G::Enemy, K::Flag},
    {"enemies nearby", "Enemies Nearby", G::Enemy, K::Count},
    {"enemies in proximity", "Enemies in Proximity", G::Enemy, K::Count},
    {"enemies affected by warcry", "Enemies hit by your Warcry", G::Enemy, K::Count},
    {"projectiles hitting the dummy", "Projectiles hitting the enemy", G::Enemy, K::Count},
    {"icy blades hitting the dummy", "Icy Blades hitting the enemy", G::Enemy, K::Count},
    {"bomb projectiles hitting the dummy", "Bomb Projectiles hitting the enemy", G::Enemy, K::Count},
    {"sweeping fury projectiles hitting dummy", "Sweeping Fury ring projectiles hitting the enemy", G::Enemy, K::Count},
    {"ring of blades hits per blade", "Ring of Blades hits per blade", G::Enemy, K::Count},
    {"currents targets", "Targets the Currents reach", G::Enemy, K::Count, true},

    // Debuffs on the enemy
    {"cursed", "Enemy is Cursed", G::Debuffs, K::Flag},
    {"curses on enemy", "Curses on the enemy", G::Debuffs, K::Count},
    {"numbed", "Enemy is Numbed", G::Debuffs, K::Flag},
    {"numbed stacks", "Numbed stacks", G::Debuffs, K::Count},
    {"ignited", "Enemy is Ignited", G::Debuffs, K::Flag},
    {"ignite stacks", "Ignite stacks", G::Debuffs, K::Count},
    {"paralyzed", "Enemy is Paralyzed", G::Debuffs, K::Flag},
    {"blinded", "Enemy is Blinded", G::Debuffs, K::Flag},
    {"slowed", "Enemy is Slowed", G::Debuffs, K::Flag},
    {"slow stacks", "Slow stacks", G::Debuffs, K::Count},
    {"weakened", "Enemy is Weakened", G::Debuffs, K::Flag},
    {"intimidated", "Enemy is Intimidated", G::Debuffs, K::Flag},
    {"taunted", "Enemy is Taunted", G::Debuffs, K::Flag},
    {"knocked back", "Enemy is Knocked Back", G::Debuffs, K::Flag},
    {"frostbite rating", "Frostbite Rating", G::Debuffs, K::Count},
    {"affliction", "Affliction", G::Debuffs, K::Count},
    {"laceration stacks", "Laceration stacks", G::Debuffs, K::Count},
    {"wilt stacks", "Wilt stacks", G::Debuffs, K::Count},
    {"wilt stacks recently", "Wilt stacks applied recently", G::Debuffs, K::Count},
    {"trauma stacks", "Trauma stacks", G::Debuffs, K::Count},
    {"electrify stacks", "Electrify stacks", G::Debuffs, K::Count},
    {"deterioration stacks", "Deterioration stacks", G::Debuffs, K::Count},
    {"tenacity blessing on enemy", "Tenacity Blessing on the enemy", G::Debuffs, K::Count},
    {"infiltration effects", "Infiltration effects on the enemy", G::Debuffs, K::Count},
    {"crowd control types", "Crowd Control types on the enemy", G::Debuffs, K::Count, true},

    // Skills and heroes
    {"always berserk", "Always in Berserk", G::Skills, K::Flag},
    {"inside divine realm", "Standing in the Divine Realm", G::Skills, K::Flag},
    {"eternal sleep", "Eternal Sleep", G::Skills, K::Flag},
    {"ill omen", "Ill Omen in the DPS", G::Skills, K::Flag},
    {"onset of depravity", "Onset of Depravity in the DPS", G::Skills, K::Flag},
    {"sacrificial pawn", "Sacrificial Pawn", G::Skills, K::Flag},
    {"desecration stacks", "Desecration stacks", G::Skills, K::Count},
    {"stasis vault active", "Stasis Vault active", G::Skills, K::Flag},
    {"purgatory uptime", "Purgatory uptime (%)", G::Skills, K::Percent},
    {"frostfire rampage uptime", "Frostfire Rampage uptime (%)", G::Skills, K::Percent},
    {"loud song", "Loud Song (not Bard Song)", G::Skills, K::Flag},
    {"on the tide", "You are on the Tide", G::Skills, K::Flag},
    {"enemy on the tide", "Enemy is on the Tide", G::Skills, K::Flag},
    {"no guard stacks lost", "No Guard stacks lost", G::Skills, K::Count},
    {"inside the holy domain", "Standing in the Holy Domain", G::Skills, K::Flag},
    {"entered or left the holy domain recently", "Entered or left the Holy Domain recently", G::Skills, K::Flag},
    {"murderous intent", "Murderous Intent stacks", G::Skills, K::Count},
    {"improvision stacks", "Improvisation stacks", G::Skills, K::Count},
    {"chains of enslavement linked", "Chains of Enslavement linked", G::Skills, K::Flag},
    {"chains linked enemies", "Enemies linked by Chains", G::Skills, K::Count},
    {"realm of mercury uptime", "Realm of Mercury uptime (%)", G::Skills, K::Percent},
    {"max mercury pts", "Base Max Mercury Pts", G::Skills, K::Count},
    {"mercury pts", "Mercury Pts", G::Skills, K::Count, true},
    {"spirit magus growth", "Spirit Magus Growth", G::Skills, K::Count},
    {"extra magus growth", "Extra Spirit Magus Growth", G::Skills, K::Count},
    {"merged magus life regeneration", "Merged Magus extra Regeneration (% a second)", G::Skills, K::Number},
    {"troop life lost", "Synthetic Troop Life lost (%)", G::Skills, K::Percent},
    {"synthetic troop max life", "Synthetic Troop Max Life", G::Skills, K::Count, false, 100.0},
    {"synthetic troop max energy shield", "Synthetic Troop Max Energy Shield", G::Skills, K::Count, false, 100.0},
    {"recast troop skills at cast speed", "Recast troop skills at Cast Speed", G::Skills, K::Flag},
    {"command", "Command", G::Skills, K::Count},
    {"follower max spell burst", "Follower's Max Spell Burst", G::Skills, K::Count},
    {"follower hits recently", "Follower hits recently", G::Skills, K::Count},
    {"follower steep strikes recently", "Follower Steep Strikes recently", G::Skills, K::Count},
    {"follower sweep slashes recently", "Follower Sweep Slashes recently", G::Skills, K::Count},
    {"squidnova", "Squidnova", G::Skills, K::Flag},
    {"mystic spread stacks", "Mystic Spread stacks", G::Skills, K::Count},
    {"remaining forks", "Forks left on hit", G::Skills, K::Count},
    {"cold pulse hits recently", "Cold Pulse hits recently", G::Skills, K::Count},
    {"double damage hits recently", "Double-damage hits recently", G::Skills, K::Count},
    {"beam reaps per second", "Beam Reaps per second", G::Skills, K::Number},
    {"terra recast interval", "Terra recast interval (s)", G::Skills, K::Number, false, 0.1},
    {"cast terra at full charges", "Cast Terra at full charges", G::Skills, K::Flag},
    {"having bond", "Bond", G::Skills, K::Flag},
    {"stack of bond", "Bond stacks", G::Skills, K::Count},
    {"frost-seal uptime", "Frost Seal uptime (0-1)", G::Skills, K::Number, false, 0.1},
    {"enhanced by obliterate", "Enhanced by Obliterate", G::Skills, K::Flag},
    {"sentries", "Sentries", G::Skills, K::Count},
    {"sentries per cast", "Sentries per cast", G::Skills, K::Count},
    {"remnant stacks", "Remnant stacks", G::Skills, K::Count},
    {"channeled stacks", "Channeled stacks", G::Skills, K::Count},
    {"troops summoned", "Troops summoned", G::Skills, K::Count},
    {"minions on the field", "Minions on the field", G::Skills, K::Count},
    {"savage growth extra", "Savage Growth extra stacks", G::Skills, K::Count},
    {"two attributes equal", "Two attributes equal", G::Values, K::Count, true},
    {"unfired bolts", "Unfired bolts", G::Skills, K::Count, true},
    {"additional beams", "Additional Beams", G::Skills, K::Count, true},
    {"jumps", "Jumps", G::Skills, K::Count, true},
    {"spirit magus stage", "Spirit Magus stage", G::Skills, K::Count, true},
    {"max sentry quantity", "Max Sentry Quantity", G::Skills, K::Count, true},
    {"max sentry quantity bonus", "Max Sentry Quantity bonus", G::Skills, K::Count, true},
    {"sentries with follower", "Sentries with your follower's", G::Skills, K::Count, true},
    {"aura stack uses", "Aura stack uses per second", G::Skills, K::Number, true},
    {"overload up", "Overload (0 down, 1 up, 2 a troop's first)", G::Skills, K::Count, true},
    {"troop skill casts per second", "Troop skill casts per second", G::Skills, K::Number, true},
    {"other summon skill casts per second", "Other Summon casts per second", G::Skills, K::Number, true},

    // Values the engine works out from the build ("Show all configurations")
    {"armor", "Armor", G::Values, K::Count, true, 100.0},
    {"evasion", "Evasion", G::Values, K::Count, true, 100.0},
    {"max life", "Max Life", G::Values, K::Count, true, 100.0},
    {"max mana", "Max Mana", G::Values, K::Count, true, 100.0},
    {"max energy shield", "Max Energy Shield", G::Values, K::Count, true, 100.0},
    {"strength", "Strength", G::Values, K::Count, true, 10.0},
    {"dexterity", "Dexterity", G::Values, K::Count, true, 10.0},
    {"intelligence", "Intelligence", G::Values, K::Count, true, 10.0},
    {"stats", "All attributes", G::Values, K::Count, true, 10.0},
    {"block ratio", "Block Ratio (%)", G::Values, K::Percent, true},
    {"casts per second", "Casts per second", G::Values, K::Number, true, 0.1},
    {"hits per second", "Hits per second", G::Values, K::Number, true, 0.1},
    {"triggered casts per second", "Triggered casts per second", G::Values, K::Number, true, 0.1},
    {"crit chance", "Critical Strike chance (0-1)", G::Values, K::Number, true, 0.05},
    {"crit rolls per second", "Critical Strike rolls per second", G::Values, K::Number, true, 0.1},
    {"life sealed", "Life sealed (%)", G::Values, K::Percent, true},
    {"mana sealed", "Mana sealed (%)", G::Values, K::Percent, true},
    {"fire resistance", "Fire Resistance", G::Values, K::Percent, true},
    {"cold resistance", "Cold Resistance", G::Values, K::Percent, true},
    {"lightning resistance", "Lightning Resistance", G::Values, K::Percent, true},
    {"erosion resistance", "Erosion Resistance", G::Values, K::Percent, true},
    {"movement speed", "Movement Speed (%)", G::Values, K::Percent, true},
    {"channeled stack bonuses", "Channeled stack bonuses", G::Values, K::Count, true},
    {"projectile penetrations", "Projectile Penetrations", G::Values, K::Count, true},
    {"projectile amplification", "Projectile Amplification", G::Values, K::Count, true},
    {"damage types dealt", "Damage types dealt", G::Values, K::Count, true},
    {"elemental ailment types", "Elemental Ailment types", G::Values, K::Count, true},
    {"types of resistance with identical values", "Resistances with the same value", G::Values, K::Count, true},
    {"types of elemental resistance with identical values", "Elemental Resistances with the same value", G::Values, K::Count, true},
    {"mana consumed per second", "Mana consumed per second", G::Values, K::Number, true},
};

// Situational state the engine works out itself (each pass, each hit, a cycle's parts): editing it would do nothing.
const std::set<std::string, std::less<>> kInternalFlags = {
    "frostbitten", "frozen", "focus blessing active", "tenacity blessing active", "night feather", "blur", "spell aggression",
    "affected by ailments", "cast by spell burst", "consuming demolisher charge", "agility blessing active", "focus blessing at max",
    "agility blessing at max", "tenacity blessing at max", "focus blessing max highest", "agility blessing max highest",
    "tenacity blessing max highest", "agility equals focus blessing", "divine realm active", "outside divine realm",
    "moving while attacking", "throws bombs", "main hand", "off hand", "crimson tide", "marked", "spectral slash mark",
    "enemy at low life or full life", "focus skill in passive slot", "focus skill in active slot",
    "affected by focus", "affected by origin of spirit magus", "only 1 ring equipped",
    "focus blessing consumed recently", "agility blessing consumed recently", "tenacity blessing consumed recently",
    "blank firing", "burning red", "special ammo consumed", "reloading", "channeling this skill",
    "berserk", "burst skill", "seething spirit", "disarmed",
};
const std::set<std::string, std::less<>> kInternalVars = {
    "stacks", "activated tangles", "ailment types", "ailment types without freeze", "projectile speed", "attack or spell block chance",
    "cooldown recovery speed", "skill effect duration", "sealed mana compensation", "skill effect duration scale",
    "knockback distance", "additional max channeled stacks", "seconds channeling", "excess min channeled stacks", "explosions recently",
    "energy", "energy spent", "remaining energy", "own projectile quantity",
    "heat up stacks", "special ammo consumed", "rage", "night feather", "purgatory seconds", "ill omen stacks", "holy domain up",
    "frostfire rampage up", "frostfire radiance", "incisive uptime", "mechanical part recently uptime",
};

const std::map<std::string, const Row*, std::less<>>& table() {
    static const auto rows = [] {
        std::map<std::string, const Row*, std::less<>> m;
        for (const Row& r : kRows) m.emplace(r.name, &r);
        return m;
    }();
    return rows;
}

bool has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

// A name the table lacks: worded from the name ("used a fire skill recently" -> "Used a fire skill recently") and
// put in the box its words point to.
ConfigEntry fromName(const std::string& name, bool isFlag) {
    ConfigEntry e;
    e.kind = isFlag ? K::Flag : K::Count;
    QString label = QString::fromStdString(name);
    if (name.starts_with("exclude ")) {
        label = "Leave " + label.mid(8) + " out of the DPS";
        e.group = G::Skills;
    } else if (has(name, "uptime")) {
        e.group = G::Skills;
        e.kind = K::Number;   // a share of the time, 0-1
        e.step = 0.1;
        label += " (0-1)";
    } else if (has(name, "enemy") || has(name, "enemies") || has(name, "dummy")) {
        e.group = G::Enemy;
    } else if (has(name, "recently") || has(name, "you ") || name.starts_with("you")) {
        e.group = G::Combat;
    } else if (has(name, "stacks") || has(name, "follower") || has(name, "troop") || has(name, "magus")) {
        e.group = G::Skills;
    }
    if (!label.isEmpty()) label[0] = label[0].toUpper();
    e.label = label;
    return e;
}

} // namespace

QString configGroupTitle(ConfigGroup group) {
    switch (group) {
        case G::General: return "General";
        case G::Combat:  return "You, in combat";
        case G::Enemy:   return "Enemy";
        case G::Debuffs: return "Enemy debuffs";
        case G::Skills:  return "Skills and hero";
        case G::Values:  return "Worked out from the build";
    }
    return {};
}

ConfigEntry describeConfig(const std::string& name, bool isFlag) {
    if (const auto it = table().find(name); it != table().end()) {
        const Row& r = *it->second;
        return {QString::fromUtf8(r.label), r.group, r.kind, r.advanced, r.step, true, static_cast<int>(&r - kRows)};
    }
    return fromName(name, isFlag);
}

bool configNameIsInternal(const std::string& name, bool isFlag) {
    return isFlag ? kInternalFlags.contains(name) : kInternalVars.contains(name);
}
