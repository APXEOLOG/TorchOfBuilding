// Worn gear: the weapons and their conditions, the items' lines and Energy, Realm Beyond Reach.
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

namespace tob::load {

namespace {

bool isWeaponSlot(const std::string& slot) {
    const std::string k = looseKey(slot);
    return k == "mainhand" || k == "offhand" || k == "mainhandweapon" || k == "offhandweapon" || k == "weapon";
}

// Weapon items: local ("gear") modifiers build the weapon; everything else is global.
void loadWeaponItem(BuildState& b, const nlohmann::json& lines, const std::string& slot, const std::string& source) {
    DamageByType base{}, added{};
    std::array<double, kDamageTypeCount> damageInc{};
    double speedBase = 0.0, speedInc = 0.0, critBase = 0.0, critInc = 0.0;
    // "Weapon Attack Speed is fixed at 1.35" (Demons' Touch), "The Critical Strike Rating is fixed at 500 for the Weapon"
    // (Death's Touch): the weapon's base, still scaled by its bonuses (owner, 2026-11-03).
    std::optional<double> fixedSpeed, fixedCrit;
    // The weapon's implicit crit is written without a sign ("500 Critical Strike Rating"); global
    // crit rating on the same item always has one ("+55 Spell Critical Strike Rating").
    static const std::regex kBaseCrit(R"(^\s*(\d+(?:\.\d+)?) critical strike rating\s*$)", std::regex::icase);

    for (const auto& l : lines) {
        const std::string line = l.get<std::string>();
        std::smatch m;
        if (std::regex_match(line, m, kBaseCrit)) {
            critBase += std::stod(m[1].str());
            b.lines.push_back({source, line, true, false, ""});
            continue;
        }
        ParseResult pr = parseModLine(line, source);
        b.lines.push_back({source, line, pr.ok, pr.inert, pr.error});
        if (!pr.ok) continue;
        for (const Mod& mod : pr.mods) {
            if (mod.stat.rfind("Weapon", 0) != 0) {
                b.mods.add(mod);
                continue;
            }
            if (mod.stat == "WeaponAttackSpeed") (mod.type == ModType::Base ? speedBase : speedInc) += mod.value;
            if (mod.stat == "WeaponCritRating") (mod.type == ModType::Base ? critBase : critInc) += mod.value;
            if (mod.stat == "WeaponFixedAttackSpeed") fixedSpeed = mod.value;
            if (mod.stat == "WeaponFixedCritRating") fixedCrit = mod.value;
            // "Elemental" adds the same roll to each of fire, cold and lightning (confirmed).
            for (DamageType t : kAllDamageTypeList) {
                if (!(mod.damageTypes & bit(t))) continue;
                const std::size_t i = index(t);
                if (mod.stat == "WeaponBaseMin") base[i].min += mod.value;
                if (mod.stat == "WeaponBaseMax") base[i].max += mod.value;
                if (mod.stat == "WeaponAddedMin") added[i].min += mod.value;
                if (mod.stat == "WeaponAddedMax") added[i].max += mod.value;
                if (mod.stat == "WeaponDamage") damageInc[i] += mod.value;   // "% Gear <type> Damage" (confirmed)
            }
        }
    }
    if (speedBase <= 0.0) return;   // not a weapon base (e.g. only modifiers were entered)
    if (fixedSpeed) speedBase = *fixedSpeed;
    if (fixedCrit) critBase = *fixedCrit;

    WeaponStats w;
    w.slot = slot;
    for (std::size_t i = 0; i < kDamageTypeCount; ++i) {
        const double f = std::max(0.0, 1.0 + damageInc[i] / 100.0);   // "-100% gear physical damage" removes it
        w.damage[i] = {(base[i].min + added[i].min) * f, (base[i].max + added[i].max) * f};
        w.gearDamageScale[i] = f;
    }
    w.attackSpeed = speedBase * (1.0 + speedInc / 100.0);
    w.baseAttackSpeed = speedBase;
    w.gearAttackSpeedInc = speedInc;
    w.critRating = critBase * (1.0 + critInc / 100.0);
    b.weapons.push_back(w);
}

// The item lines each of a Vorax limb's grafts put there, by graft: its saved "resolved" lines, or for older saves its
// range text ("+1% additional damage per (2–3) Fervor Rating") with any number in each range.
std::vector<std::vector<std::size_t>> graftLines(const nlohmann::json& item) {
    std::vector<std::vector<std::size_t>> out;
    const nlohmann::json organ = item.value("craft", nlohmann::json::object()).value("organ", nlohmann::json::object());
    if (!organ.is_object()) return out;
    const nlohmann::json lines = arr(item, "lines");
    std::vector<bool> taken(lines.size(), false);
    static const std::regex kRange(R"(\(([+-]?[\d.]+)(?:–|-)([+-]?[\d.]+)\))");
    static const std::regex kSpecial(R"([.^$|()\[\]{}*+?\\])");
    for (const auto& graft : arr(organ, "lines")) {
        std::vector<std::regex> wanted;
        if (graft.contains("resolved"))
            for (const auto& r : graft["resolved"]) wanted.emplace_back(std::regex_replace(r.get<std::string>(), kSpecial, "\\$&"));
        else {
            std::string text = graft.value("text", "");
            for (std::size_t bar; !text.empty();) {
                bar = text.find(" | ");
                const std::string part = text.substr(0, bar);
                std::string pattern;
                std::sregex_iterator it(part.begin(), part.end(), kRange), end;
                std::size_t last = 0;
                for (; it != end; ++it) {
                    pattern += std::regex_replace(part.substr(last, it->position() - last), kSpecial, "\\$&") + R"([+-]?[\d.]+)";
                    last = it->position() + it->length();
                }
                wanted.emplace_back(pattern + std::regex_replace(part.substr(last), kSpecial, "\\$&"));
                text = bar == std::string::npos ? std::string() : text.substr(bar + 3);
            }
        }
        std::vector<std::size_t> found;
        for (const std::regex& w : wanted)
            for (std::size_t i = 0; i < lines.size(); ++i)
                if (!taken[i] && lines[i].is_string() && std::regex_match(lines[i].get<std::string>(), w)) {
                    taken[i] = true;
                    found.push_back(i);
                    break;
                }
        out.push_back(found);
    }
    return out;
}

constexpr double kMaxChestEnergy = 122.0;

} // namespace

// "When holding a one-handed weapon / a two-handed weapon / a shield" from the worn weapons' types (a crafted item's
// "craft.type", e.g. "One-Handed Sword", "STR Shield"); without a type the Config switches stay as set.
void LoadContext::weaponConditions() {
    bool offHandWorn = false;
    std::set<std::string> weaponTypes;   // Bladerunner's Dirge: "each unique type of weapon equipped" (owner, 2026-11-07)
    std::vector<std::string> handTypes;  // Feline Fury: both hands' weapon types (shields left out)
    for (const auto& item : build.value("items", nlohmann::json::array())) {
        const std::string slot = item.value("slot", "");
        if (slot != "Main Hand" && slot != "Off Hand") continue;
        offHandWorn = offHandWorn || slot == "Off Hand";
        std::string type = item.value("type", "");
        if (type.empty() && item.contains("craft") && item["craft"].is_object()) type = item["craft"].value("type", "");
        if (!type.empty() && !type.ends_with("Shield")) {
            weaponTypes.insert(type);
            handTypes.push_back(type);
        }
        static const std::set<std::string> kOneHanded = {"Claw", "Dagger", "Wand", "Rod", "Scepter", "Cane", "Pistol"};
        static const std::set<std::string> kTwoHanded = {"Tin Staff", "Bow", "Crossbow", "Musket", "Fire Cannon"};
        if (type.starts_with("One-Handed") || kOneHanded.contains(type)) b.config.flags["holding a one-handed weapon"] = true;
        else if (type.starts_with("Two-Handed") || kTwoHanded.contains(type)) b.config.flags["holding a two-handed weapon"] = true;
        else if (type.ends_with("Shield")) b.config.flags["holding a shield"] = true;
        // "... while wielding a Sword / an Axe / a Hammer / a Dagger / Claws" (Bladerunner's Dirge): the weapon's kind.
        for (const auto& [kind, flag] : {std::pair{"Sword", "wielding a sword"}, {"Axe", "wielding an axe"},
                                         {"Hammer", "wielding a hammer"}, {"Dagger", "wielding a dagger"}, {"Claw", "wielding claws"}})
            if (type.ends_with(kind)) b.config.flags[flag] = true;
        if (type.ends_with("Wand") || type.ends_with("Tin Staff")) b.config.flags["wielding a wand or tin staff"] = true;
        // "... when using a gun / a cannon" (Inexhaustible Barrage; tlidb keeps "guns and cannons" apart). ASSUMED: Pistols
        // and Muskets are the guns.
        if (type == "Pistol" || type == "Musket") b.config.flags["wielding a gun"] = true;
        if (type == "Fire Cannon") b.config.flags["wielding a cannon"] = true;
    }
    b.config.vars.try_emplace("unique type of weapon equipped", static_cast<double>(weaponTypes.size()));
    // "When Dual Wielding the same type of weapons" / "different types" (Feline Fury; owner, 2026-11-08): from the two
    // hands' types when both are known; otherwise the Config switches stay as set.
    if (handTypes.size() == 2) b.config.flags[handTypes[0] == handTypes[1] ? "dual wielding the same type of weapons"
                                                                              : "dual wielding different types of weapons"] = true;
    if (!offHandWorn) b.config.flags["off-hand slot empty"] = true;   // "when your off-hand weapon slot is empty"
    // Lonesome: "If only 1 Ring is equipped".
    if (std::ranges::count_if(build.value("items", nlohmann::json::array()), [](const nlohmann::json& item) {
            return item.value("slot", "").starts_with("Ring");
        }) == 1)
        b.config.flags["only 1 ring equipped"] = true;
}

// Energy (owner's character sheet): +1 per character level plus each worn item's Energy (up to 61, 122 on
// chests and two-handed weapons, rolled by Gear Empowerment), plus "Max Energy" mods added at the end.
// The level is the Config tab's, else the build's own (the Talents tab and the game-log import set that one).
void LoadContext::wornGear() {
    energy = b.config.varOr("character level", build.value("character_level", 0.0));
    b.characterLevel = static_cast<int>(b.config.varOr("character level", build.value("character_level", 100.0)));
    // "+5 Max Life per 1 levels" (Born in Fire) is read wherever a sum is asked, also without the calculation's
    // resolver (the defences, a Magus's owner): the level is a value every query sees.
    b.config.vars["character level"] = b.characterLevel;
    wornItems = build.value("items", nlohmann::json::array());
    int plainRings = 0;
    for (const auto& item : wornItems) {
        // Almighty ("Own massive Energy"): the chest's Energy at its max (owner, 2026-11-05).
        const nlohmann::json itemLines = item.value("lines", nlohmann::json::array());
        const bool almighty = std::ranges::any_of(itemLines, [](const nlohmann::json& l) { return l.is_string() && l.get<std::string>() == "Almighty"; });
        energy += almighty ? kMaxChestEnergy : item.value("energy", 0.0);
        const std::string slot = item.value("slot", "");
        const int ringSlotSide = slot == "Ring 1" ? 1 : slot == "Ring 2" ? 2 : slot == "Ring" ? ++plainRings : 0;
        const std::string source = "Gear: " + slot + ": " + item.value("name", "");   // "Gear: Main Hand: Headless Cleric Wand"
        // A line that is just a named effect (a Vorax graft's "Wield My Sword") stands for that effect's lines.
        // A belt's Blending Ritual named after a core talent ("[Bunch] +1 to Max Focus Blessing Stacks | +3% ...") is
        // that core talent: its lines (the labelled one and the parts after it) drop out when it is already in effect.
        std::size_t skipFrom = 0, skipCount = 0;
        const std::string blend = item.value("craft", nlohmann::json::object())
                                      .value("blending", nlohmann::json::object())
                                      .value("text", "");
        if (blend.starts_with("[") && blend.find(']') != std::string::npos) {
            const std::string core = blend.substr(1, blend.find(']') - 1);
            const auto& all = arr(item, "lines");
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].get<std::string>().starts_with("[" + core + "]") && data.coreTalent(core) &&
                    !firstCore(b, core, source, false)) {
                    skipFrom = i;
                    skipCount = 1;
                    for (std::size_t at = blend.find(" | "); at != std::string::npos; at = blend.find(" | ", at + 3)) ++skipCount;
                    for (std::size_t k = i; k < i + skipCount && k < all.size(); ++k)
                        b.lines.push_back({source, all[k].get<std::string>(), true, true,
                                           "inactive: core talent " + core + " already in effect (core talents do not stack)"});
                }
        }
        // A Vorax limb's grafts whose legendary is worn add nothing (see inactiveGrafts).
        std::set<std::size_t> deadGrafts;
        if (const auto inactive = inactiveGrafts(wornItems, item); !inactive.empty()) {
            const std::string from = item["craft"]["organ"].value("legendary", "");
            const auto placed = graftLines(item);
            for (std::size_t g = 0; g < placed.size() && g < inactive.size(); ++g) {
                if (!inactive[g]) continue;
                for (const std::size_t i : placed[g]) {
                    deadGrafts.insert(i);
                    b.lines.push_back({source, arr(item, "lines")[i].get<std::string>(), true, true,
                                       "inactive: grafted from " + from + ", which is worn"});
                }
            }
        }
        nlohmann::json lines = nlohmann::json::array();
        std::size_t index = 0;
        for (const auto& l : arr(item, "lines")) {
            if ((skipCount > 0 && index >= skipFrom && index < skipFrom + skipCount) || deadGrafts.contains(index)) {
                ++index;
                continue;
            }
            ++index;
            // A Corroded Pantheon's Elegy names its Dirge and adds a line after it ("God of War's Dirge +18% additional
            // damage on Critical Strike", as the game log has it): the Dirge's lines, then that line.
            static const std::regex kDirgeAndLine(R"(^(.+?'s Dirge) (.+)$)");
            const std::string text = l.get<std::string>();
            std::smatch dm;
            nlohmann::json expanded = nlohmann::json::array();
            if (const nlohmann::json* k = data.keystone(text)) {
                expanded = *k;
            } else if (std::regex_match(text, dm, kDirgeAndLine) && data.keystone(dm[1].str())) {
                expanded = *data.keystone(dm[1].str());
                expanded.push_back(dm[2].str());
            } else if (static const std::regex kAndGains(R"(^(.+)\. Gains (.+)$)");
                       std::regex_match(text, dm, kAndGains) && data.keystone(dm[2].str())) {
                // Law of Greed: "Seals 10% Max Mana. Gains Insatiable Greed": the line, then the named effect's lines.
                expanded.push_back(dm[1].str());
                for (const auto& k : *data.keystone(dm[2].str())) expanded.push_back(k);
            } else if (const std::size_t bar = text.find(" | "); bar != std::string::npos && data.keystone(text.substr(0, bar))) {
                // A named effect with a line joined on ("Stray Bird | +50% additional Returning Projectile Damage").
                expanded = *data.keystone(text.substr(0, bar));
                expanded.push_back(text.substr(bar + 3));
            } else {
                expanded.push_back(l);
            }
            // "... when equipped in the right Ring slot" (Folklore of Locking Fingers): only in that slot. ASSUMED: Ring 1
            // is the left ring and Ring 2 the right (two plain "Ring" slots: the first is the left).
            static const std::regex kRingSide(R"(^(.+?) when equipped in the (left|right) ring slot$)", std::regex::icase);
            // Legless Bird's Lament: "... when equipped with Boots" counts only with Boots worn.
            static const std::regex kWithBoots(R"(^(.+?) when equipped with boots$)", std::regex::icase);
            for (const auto& e : expanded) {
                const std::string line = e.get<std::string>();
                if (std::smatch rm; std::regex_match(line, rm, kWithBoots)) {
                    const bool boots = std::ranges::any_of(wornItems, [](const nlohmann::json& w) { return w.value("slot", "") == "Boots"; });
                    if (boots) lines.push_back(rm[1].str());
                    else b.lines.push_back({source, line, true, true, "inactive: only with Boots equipped"});
                    continue;
                }
                if (std::smatch rm; std::regex_match(line, rm, kRingSide)) {
                    const bool right = normalizeText(rm[2].str()) == "right";
                    if (ringSlotSide != (right ? 2 : 1)) {
                        b.lines.push_back({source, line, true, true, std::format("inactive: only in the {} ring slot", rm[2].str())});
                        continue;
                    }
                    lines.push_back(rm[1].str());
                    continue;
                }
                if (!auraExtra(b, data, line, source)) lines.push_back(e);
            }
        }
        if (isWeaponSlot(slot)) loadWeaponItem(b, lines, slot, source);
        else addLines(b, lines, source);
        {
            // "+120 gear Energy Shield" lines are local (owner): the item's Energy Shield is their sum x (1 + its own
            // "+X% gear Energy Shield"), added to Max Energy Shield like a flat line. An Off Hand shield's too
            // (Killer_Sage_forking's sheet, 2026-11-11: its Magic Shield's +146 was left out).
            double flat = 0.0, pct = 0.0;
            GearDefence& own = gearDefence[slot];
            own.source = source;
            for (const auto& l : lines) {
                const std::string text = l.get<std::string>();
                const bool gearLine = normalizeText(text).find("gear ") != std::string::npos;
                for (const Mod& m : parseModLine(text, source).mods) {
                    if (m.stat == "GearEnergyShield" && m.conditions.empty())
                        (m.type == ModType::Base ? flat : pct) += m.value;
                    // "+1615 gear Evasion", "+800 gear Armor": the item's own, for gearSlotDefence.
                    if (gearLine && m.type == ModType::Base && m.conditions.empty())
                        (m.stat == "Armor" ? own.armor : m.stat == "Evasion" ? own.evasion : own.unused) += m.value;
                }
            }
            own.energyShield = flat;
            own.energyShieldPct = pct;
            if (flat > 0.0) {
                Mod es{};
                es.stat = "MaxEnergyShield";
                es.type = ModType::Base;
                es.value = flat * (1.0 + pct / 100.0);
                es.source = source;
                b.mods.add(es);
            }
        }
        for (const auto& core : arr(item, "blend_core")) {
            if (!firstCore(b, core.get<std::string>(), source)) continue;
            if (const nlohmann::json* c = data.coreTalent(core.get<std::string>())) addLines(b, (*c)["mods"], source);
            else b.lines.push_back({source, core.get<std::string>(), false, false, "unknown core talent"});
        }
    }
    std::stable_sort(b.weapons.begin(), b.weapons.end(), [](const WeaponStats& a, const WeaponStats& c) {
        return looseKey(a.slot).rfind("main", 0) == 0 && looseKey(c.slot).rfind("main", 0) != 0;
    });
}

// "+30% additional Helmet, Glove, and Boot Defense", "-50% Helmet Defense" (Dual Kismet: Heartless, Headless): the Energy
// Shield, Armor and Evasion of the item in that slot ("Chest Armor" is the Chest). An item's gear Energy Shield is its sum
// x (1 + its own "+X% gear Energy Shield" + the slot's increased Defense) x each additional one (in game, Heartless on a
// Rosa build: +30% of the helmet's and gloves' gear Energy Shield, 120 base lines included, 2026-12-05). ASSUMED: a
// slot's increased Defense adds to the item's own %; gear Armor and Evasion have no local % lines.
void LoadContext::gearSlotDefence() {
    const EvalContext ctx{0, 0, &b.config, "", nullptr};
    for (const auto& [slot, own] : gearDefence) {
        const std::string stat = "GearDefenseFor:" + slot;
        const double increased = b.mods.sum(ModType::Increased, {stat}, ctx);
        const double more = b.mods.more({stat}, ctx);
        if (increased == 0.0 && more == 1.0) continue;
        const double scale = (1.0 + increased / 100.0) * more;
        auto add = [&](const char* to, double value) {
            if (value == 0.0) return;
            Mod m{};
            m.stat = to;
            m.type = ModType::Base;
            m.value = value;
            m.source = own.source + " (" + slot + " Defense)";
            b.mods.add(m);
        };
        add("MaxEnergyShield", own.energyShield * ((1.0 + (own.energyShieldPct + increased) / 100.0) * more -
                                                   (1.0 + own.energyShieldPct / 100.0)));
        add("Armor", own.armor * (scale - 1.0));
        add("Evasion", own.evasion * (scale - 1.0));
    }
}

// Realm Beyond Reach (tlidb hovers; owner, 2026-11-05): a stack for each Corrosion affix, the purple lines of the Legendary Gear
// worn, up to 10. Config "corrosion affixes" sets the count. At its threshold a Flash triggers every Lv. 20 skill of its kind in
// the game. ASSUMED: the player's own, not the followers' Tartarus ones; a Dew is up for its duration in each Interval;
// Scutum and Defensive Skills change no damage; each stack's "additional" Elixir Skill Effect adds.
void LoadContext::realmBeyondReach() {
    std::vector<std::pair<std::string, double>> constellations;
    for (const Mod& m : b.mods.mods())
        if (m.stat == "Constellation") constellations.emplace_back(m.group, m.value);
    if (!constellations.empty()) {
        constexpr double kMaxConstellationStacks = 10.0, kFlashLevel = 20.0;
        double purple = 0.0;
        for (const auto& item : wornItems) {
            const nlohmann::json legendary = item.value("craft", nlohmann::json::object()).value("legendary", nlohmann::json::object());
            for (const char* part : {"lines", "choices"})
                for (const auto& line : legendary.value(part, nlohmann::json::array()))
                    if (line.is_object() && line.value("corroded", false)) purple += 1.0;
        }
        b.config.vars.try_emplace("corrosion affixes", purple);
        const double stacks = std::min(kMaxConstellationStacks, b.config.varOr("corrosion affixes", 0.0));
        auto flash = [&](const char* tag, double interval) {
            for (const auto& [key, card] : data.skills.items()) {
                const std::string name = card.value("name", key);
                const nlohmann::json cardTagNames = arr(card, "tags");
                if (std::ranges::find(cardTagNames, nlohmann::json(tag)) == cardTagNames.end() || (cardTags(card) & bit(SkillTag::Support)) ||
                    name.find("Tartarus") != std::string::npos)
                    continue;
                Mod trigger;
                trigger.stat = "TriggeredSkill";
                trigger.value = kFlashLevel;
                trigger.group = name;
                trigger.source = "Flash";
                b.mods.add(trigger);
                trigger.stat = "TriggeredSkillInterval";
                trigger.value = interval;
                b.mods.add(trigger);
            }
        };
        for (const auto& [name, threshold] : constellations) {
            if (name == "aquarius") {
                addLine(b, "+10% Elixir Skill Duration", "Aquarius", {.multiplier = stacks});
                addLine(b, "-7% additional Elixir Skill Effect", "Aquarius", {.multiplier = stacks});
                if (stacks < threshold) continue;
                constexpr double kDewInterval = 6.0;
                static const std::regex kLasts(R"(^Lasts for ([\d.]+) ?s\.?$)");
                const EvalContext elixir{bit(SkillTag::Elixir), 0, &b.config};
                const double longer = (1.0 + b.mods.sum(ModType::Increased, {"SkillEffectDuration"}, elixir) / 100.0) *
                                      b.mods.more({"SkillEffectDuration"}, elixir);
                const double effect = (1.0 + b.mods.sum(ModType::Increased, {"ElixirEffect"}, elixir) / 100.0) * b.mods.more({"ElixirEffect"}, elixir);
                for (const auto& [key, card] : data.skills.items()) {
                    const std::string skill = card.value("name", key);
                    if (!skill.ends_with(" Dew") || !(cardTags(card) & bit(SkillTag::Elixir))) continue;
                    const nlohmann::json text = levelText(card, static_cast<int>(kFlashLevel));
                    double lasts = 0.0;
                    std::smatch dm;
                    for (const auto& l : text)
                        if (const std::string line = l.is_string() ? l.get<std::string>() : ""; std::regex_match(line, dm, kLasts)) lasts = std::stod(dm[1].str());
                    const double up = std::min(1.0, lasts * longer / kDewInterval);
                    for (const auto& l : text) {
                        // The Elixir Effect's lines: those of its "+N" or "-N" form.
                        const std::string line = l.is_string() ? l.get<std::string>() : "";
                        if (line.starts_with("+") || line.starts_with("-")) addLine(b, line, "Aquarius Flash: " + skill, {.multiplier = up * effect});
                    }
                }
            } else if (name == "hercules") {
                addLine(b, "+10% Empower Skill Duration", "Hercules", {.multiplier = stacks});
                addLine(b, "-2 to Empower Skill Level", "Hercules", {.multiplier = stacks});
                if (stacks >= threshold) flash("Empower", 12.0);
            } else if (stacks >= threshold) {
                flash("Defensive", 10.0);
            }
        }
    }
}

} // namespace tob::load
