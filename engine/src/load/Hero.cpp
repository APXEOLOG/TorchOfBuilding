// The hero: traits, Hero Memories, and the traits worked out from the build (Alternate Spacetime, Special Ammo,
// Cold Pulse, Rehan's Anger).
// Steps of LoadContext::run (Build.cpp), in its order; LoadContext.h holds what they share.

#include "LoadContext.h"

namespace tob::load {

namespace {

void loadTraits(BuildState& b, const GameData& data, const nlohmann::json& traits) {
    const std::string slug = traits.value("tree", "");
    const nlohmann::json* tree = data.traitTree(slug);
    if (!tree) {
        b.lines.push_back({"Hero trait", slug, false, false, "unknown trait tree"});
        return;
    }
    for (const auto& want : traits.value("nodes", nlohmann::json::array())) {
        const std::string name = want.value("name", "");
        const int level = want.value("level", 1);
        auto node = std::find_if((*tree)["nodes"].begin(), (*tree)["nodes"].end(),
                                 [&](const nlohmann::json& n) { return n.value("name", "") == name; });
        if (node == (*tree)["nodes"].end()) {
            b.lines.push_back({"Hero trait", name, false, false, "unknown trait"});
            continue;
        }
        for (const auto& lv : (*node)["levels"]) {
            if (lv.value("level", 0) != level) continue;
            // A base trait's "Artificial Moon:" affixes are listed only at level 5, which needs a Base Trait
            // memory slot (Memory Revival) with an Ultimate memory and "+2 Hero Trait Level" (owner).
            addLines(b, lv["affix"], "Trait: " + name);
            addLines(b, lv["server_affix"], "Trait: " + name);
        }
        if (name == "I Am the Ultimate One") b.tanglesAlwaysAttach = true;
    }
    // Vendetta's Sting replaces the third active skill with Vendetta (tlidb; owner, 2026-11-08), fixed at level 20. Its
    // card: a cooldown, and "+30% additional Attack Damage for the triggered skill".
    // Swift Stalk: "Replace Vendetta with Endless Vendetta" (tlidb). Its card: a cooldown, "Starts with -30% additional
    // Attack Speed, +5% additional Attack Speed per repeat cast. Repeat limit: 30 times" (the casts in all; owner).
    bool swiftStalk = false;
    for (const auto& want : traits.value("nodes", nlohmann::json::array())) swiftStalk = swiftStalk || want.value("name", "") == "Swift Stalk";
    if (slug == "Vendettas_Sting" && swiftStalk)
        if (const nlohmann::json* card = data.skill("Endless Vendetta")) {
            static const std::regex kSeconds(R"(([\d.]+) ?s)");
            static const std::regex kRamp(
                R"(starts with ([+-]?[\d.]+)% additional attack speed, \+?([\d.]+)% additional attack speed per repeat cast\. repeat limit: (\d+))");
            std::smatch m;
            const std::string cooldown = card->value("stats", nlohmann::json::object()).value("Cooldown", "");
            b.vendetta.endlessCooldown = std::regex_search(cooldown, m, kSeconds) ? std::stod(m[1].str()) : 10.0;
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& line : block)
                    if (line.is_string()) {
                        const std::string text = normalizeText(line.get<std::string>());
                        if (std::regex_search(text, m, kRamp)) {
                            b.vendetta.endlessStart = std::stod(m[1].str());
                            b.vendetta.endlessStep = std::stod(m[2].str());
                            b.vendetta.endlessRepeats = std::stoi(m[3].str());
                        }
                    }
        }
    if (slug == "Vendettas_Sting")
        if (const nlohmann::json* card = data.skill("Vendetta")) {
            static const std::regex kSeconds(R"(([\d.]+) ?s)");
            std::smatch m;
            const std::string cooldown = card->value("stats", nlohmann::json::object()).value("Cooldown", "");
            b.vendetta.cooldown = std::regex_search(cooldown, m, kSeconds) ? std::stod(m[1].str()) : 3.0;
            static const std::regex kBonus(R"(\+(\d+)% additional attack damage for the triggered skill)");
            static const std::regex kRadius(R"(within ([\d.]+) ?m\b)");
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& line : block)
                    if (line.is_string()) {
                        const std::string text = normalizeText(line.get<std::string>());
                        if (b.vendetta.radius <= 0.0 && std::regex_search(text, m, kRadius)) b.vendetta.radius = std::stod(m[1].str());
                        if (std::regex_search(text, m, kBonus))
                            addLine(b, "+" + m[1].str() + "% additional Attack Damage for skills triggered by Vendetta", "Skill: Vendetta");
                    }
        }
}

} // namespace

void LoadContext::heroTraits() {
    if (build.contains("traits")) loadTraits(b, data, build["traits"]);
}

void LoadContext::heroMemories() {
    for (const auto& mem : arr(build, "hero_memories"))
        addLines(b, arr(mem, "lines"), "Hero Memory: " + mem.value("name", ""));
}

// Alternate Spacetime Youga: per-skill bonuses while Selves of All Realms is active, scaled by
// Selves effect (evaluated with Selves' own supports).
void LoadContext::alternateSpacetime() {
    if (build.contains("traits") && build["traits"].value("tree", "") == "The_Ultimate_One" &&
        data.alternateYouga.contains(b.main.name)) {
        // tlidb runs some entries together ("...(unaffected by effects)While Selves of All Realms is active, ...",
        // "...up to 200%While Selves ..."): one line per "While Selves".
        // Lines marked "(unaffected by effects)" are not scaled by Selves effect.
        nlohmann::json lines = nlohmann::json::array(), fixed = nlohmann::json::array();
        auto add = [&](std::string text) {
            static const std::string kFixed = " (unaffected by effects)";
            if (const std::size_t at = text.find(kFixed); at != std::string::npos) {
                fixed.push_back(text.erase(at, kFixed.size()));
                return;
            }
            lines.push_back(text);
        };
        for (const auto& l : data.alternateYouga[b.main.name]) {
            std::string text = l.get<std::string>();
            static const std::string kWhile = "While Selves of All Realms is active";
            for (std::size_t at; (at = text.find(kWhile, 1)) != std::string::npos; text = text.substr(at))
                add(text.substr(0, at));
            add(text);
        }
        addLines(b, lines, "Alternate Spacetime Youga",
                 {.scope = b.main.name, .effectStat = "SelvesEffect", .effectScope = "Selves of All Realms"});
        addLines(b, fixed, "Alternate Spacetime Youga", {.scope = b.main.name});
    }
}

// Ranger of Glory's Special Ammo (owner, 2026-11-08; docs/review/divineshot-questions.md 6-10). Each filled slot holds
// a support; a shot that consumes special ammo gets the supports they carry, once each, and one already linked to the
// skill adds nothing. One build per set of supports, with "special ammo consumed" on (Landslide's count at 1).
void LoadContext::specialAmmoSlots() {
    const nlohmann::json ammoSlots = build.contains("traits") && build["traits"].is_object()
                                         ? build["traits"].value("special_ammo", nlohmann::json::array())
                                         : nlohmann::json::array();
    if (!skills.value("ammo_pass", false) && !skills.contains("real_main") && ammoSlots.is_array() && !ammoSlots.empty()) {
        nlohmann::json linked = nlohmann::json::array();
        const nlohmann::json active = skills.value("active", nlohmann::json::array());
        int mainSlot = -1;
        for (std::size_t i = 0; i < active.size(); ++i)
            if (active[i].is_object() && active[i].value("name", "") == b.main.name) {
                mainSlot = static_cast<int>(i);
                linked = active[i].value("supports", nlohmann::json::array());
            }
        BuildState::SpecialAmmo ammo;
        std::vector<nlohmann::json> entries;   // per entry in `supports`
        // Only the slots the picked traits open count (owner, 2026-11-08): Ammo Expert's 1-2 and Well Prepared's 3, in the
        // Ranger of Glory tree. A slot whose trait is unpicked keeps its support in the file but gives nothing.
        std::set<std::string> pickedTraits;
        if (build["traits"].value("tree", "") == "Ranger_of_Glory")
            for (const auto& n : build["traits"].value("nodes", nlohmann::json::array()))
                if (n.is_object()) pickedTraits.insert(n.value("name", ""));
        int slotIndex = -1;
        for (const auto& slot : ammoSlots) {
            ++slotIndex;
            const bool open = slotIndex < 2 ? pickedTraits.contains("Ammo Expert") : slotIndex == 2 && pickedTraits.contains("Well Prepared");
            if (!open) continue;
            nlohmann::json entry = slot.is_string() ? nlohmann::json{{"name", slot.get<std::string>()}} : slot;
            if (!entry.is_object() || entry.value("name", "").empty()) continue;
            const std::string name = entry.value("name", "");
            const bool onSkill = std::ranges::any_of(linked, [&](const nlohmann::json& s) { return s.is_object() && s.value("name", "") == name; });
            int index = -1;
            if (!onSkill) {
                const auto at = std::ranges::find(ammo.supports, name);
                index = static_cast<int>(at - ammo.supports.begin());
                if (at == ammo.supports.end()) {
                    ammo.supports.push_back(name);
                    entries.push_back(entry);
                }
            }
            ammo.slotSupport.push_back(index);
        }
        if (mainSlot >= 0 && !ammo.slotSupport.empty() && ammo.supports.size() <= 3) {
            for (unsigned mask = 0; mask < (1u << ammo.supports.size()); ++mask) {
                nlohmann::json v = build;
                v["skills"] = skills;
                v["skills"]["ammo_pass"] = true;
                nlohmann::json& list = v["skills"]["active"][mainSlot]["supports"];
                if (!list.is_array()) list = nlohmann::json::array();
                for (std::size_t k = 0; k < entries.size(); ++k)
                    if (mask & (1u << k)) list.push_back(entries[k]);
                nlohmann::json& config = v["config"];
                if (!config.is_object()) config = nlohmann::json::object();
                if (!config["flags"].is_array()) config["flags"] = nlohmann::json::array();
                config["flags"].push_back("special ammo consumed");
                if (!config["vars"].is_object()) config["vars"] = nlohmann::json::object();
                config["vars"]["special ammo consumed"] = 1;
                ammo.states.push_back(std::make_shared<BuildState>(loadBuild(data, v)));
            }
            // Each support's level with its "+X Skill Level" modifiers, for the Skills tab ("Special Ammo|<support>"): from the
            // pass carrying them all.
            for (const std::string& name : ammo.supports)
                if (const auto it = ammo.states.back()->skillLevels.find(b.main.name + "|" + name); it != ammo.states.back()->skillLevels.end())
                    b.skillLevels["Special Ammo|" + name] = it->second;
            b.specialAmmo = std::make_shared<const BuildState::SpecialAmmo>(std::move(ammo));
        }
    }
}

// Gemma's Cold Pulse (owner, 2026-11-01). Frostbitten Heart casts it every 4 s when you deal Cold Damage (Dance of
// Frost: -2 s; intervals never scale with Cooldown Recovery Speed), Blooming Frost Flower once more per Frostbite on
// the same target every 2 s; its hits Frostbite the dummy. ASSUMED: the two triggers run apart, and the main skill
// keeps the dummy Frostbitten so Blooming Frost Flower fires every 2 s. Dance of Frost's stacks count the pulse hits
// of their 8 s. The pulse is a fixed-level Spell (+1 Cold Skill Level changed nothing, owner) worked out like a Full
// DPS skill: the rest of the build as it is, no supports, no Spell Burst (a triggered skill).
void LoadContext::coldPulseTrait() {
    {
        const EvalContext character{0, 0, &b.config, "", nullptr};
        const double interval = b.mods.sum(ModType::Base, {"ColdPulseInterval"}, character);
        if (interval > 0.0) {
            const double frostbiteInterval = b.mods.sum(ModType::Base, {"ColdPulseFrostbiteInterval"}, character);
            const double rate = 1.0 / interval + (frostbiteInterval > 0.0 ? 1.0 / frostbiteInterval : 0.0);
            if (b.mods.flag("ColdPulseFrostbite", character)) b.externalAilments.push_back("Frostbite");
            b.config.vars.try_emplace("cold pulse hits recently", 8.0 * rate);
            if (!skills.contains("real_main")) {
                nlohmann::json pulse = build;
                pulse["skills"] = skills;
                pulse["skills"]["main"] = "Cold Pulse";
                pulse["skills"]["real_main"] = realMain;
                if (!pulse["skills"]["active"].is_array()) pulse["skills"]["active"] = nlohmann::json::array();
                pulse["skills"]["active"].push_back(
                    {{"name", "Cold Pulse"}, {"level", kBaseSkillLevel}, {"fixed_level", true}, {"supports", nlohmann::json::array()}});
                pulse["config"]["vars"]["triggered casts per second"] = rate;
                auto state = std::make_shared<BuildState>(loadBuild(data, pulse));
                state->main.autoCast = true;
                state->config.flags["skill triggered"] = true;
                b.coldPulse = std::move(state);
            }
        }
    }
}

// Rehan's Anger (owner, 2026-11-09; docs/review/anger-questions.md): Burst, worked out like Cold Pulse: its card
// (skills_owner.json, from tlidb's hover), level 20 with your level lines (each +10% additional, multiplying), no
// supports, a triggered skill, and the trait's "Burst" lines ("burst skill"). SkillDps times it and adds it.
void LoadContext::rehansAnger() {
    {
        const EvalContext character{0, 0, &b.config, "", nullptr};
        if (!b.mods.flag("BerserkSource", character) || skills.contains("real_main")) return;
        b.berserkCycle = true;
        if (b.mods.sum(ModType::Base, {"BurstCooldown"}, character) > 0.0 && data.skill("Burst")) {
            nlohmann::json burst = build;
            burst["skills"] = skills;
            burst["skills"]["main"] = "Burst";
            burst["skills"]["real_main"] = realMain;
            burst["skills"]["full_dps"] = nlohmann::json::array();
            if (!burst["skills"]["active"].is_array()) burst["skills"]["active"] = nlohmann::json::array();
            burst["skills"]["active"].push_back({{"name", "Burst"}, {"level", kBaseSkillLevel}, {"supports", nlohmann::json::array()}});
            auto state = std::make_shared<BuildState>(loadBuild(data, burst));
            state->main.autoCast = true;
            state->config.flags["skill triggered"] = true;
            state->config.flags["burst skill"] = true;
            state->config.flags["berserk"] = true;
            b.burst = std::move(state);
        }
        {
            std::vector<std::string> others;
            if (!realMain.empty() && realMain != b.main.name) others.push_back(realMain);
            for (const auto& slot : skills.value("active", nlohmann::json::array())) {
                if (!slot.is_object() || !slot.value("full_dps", false)) continue;
                const std::string name = slot.value("name", "");
                const nlohmann::json* card = data.skill(name);
                if (!name.empty() && name != b.main.name && card && (cardTags(*card) & bit(SkillTag::Attack)) &&
                    std::ranges::find(others, name) == others.end())
                    others.push_back(name);
            }
            // Cast only the Mobility skill (handMobilitySkill): its hits fill Rage and trigger Burst as any Attack you use.
            if (b.handMobility && (b.mobility->tags & bit(SkillTag::Attack)) && std::ranges::find(others, b.mobility->name) == others.end()) others.push_back(b.mobility->name);
            for (const std::string& name : others) {
                nlohmann::json other = build;
                other["skills"] = skills;
                other["skills"]["main"] = name;
                other["skills"]["real_main"] = realMain;
                other["skills"]["uses_only"] = true;
                b.burstTriggers.push_back(std::make_shared<BuildState>(loadBuild(data, other)));
            }
        }
        seethingSpirit();
    }
}

// Seething Silhouette's Seething Spirit (owner, 2026-11-09; seething-silhouette-questions.md 4-8): it casts your main
// skill when that is a Melee Attack, not Mobility or Channeled (tlidb: "Non-Mobility and Non-Channeled Main Melee Attack
// Skills"; owner: only the main skill), else nothing. It casts it as you would (your lines, its supports, your Attack Speed;
// not a minion), with its own "Seething Spirit" lines, while Berserk. With Ritual of Offering you are Disarmed then,
// and so is it: no Dual Wielding or Shield. Nor Gale Slash (owner, 2026-12-04: it needs movement, so only you cast it),
// which moves on all three of its parts but carries no Mobility tag; named alone, as no card line marks it.
void LoadContext::seethingSpirit() {
    const EvalContext character{0, 0, &b.config, "", nullptr};
    if (!b.mods.flag("SeethingSpirit", character)) return;
    auto qualifies = [&](const std::string& name) {
        const nlohmann::json* card = name.empty() ? nullptr : data.skill(name);
        if (!card || name == "Gale Slash") return false;
        const TagMask tags = cardTags(*card);
        return (tags & bit(SkillTag::Melee)) && (tags & bit(SkillTag::Attack)) && !(tags & bit(SkillTag::Mobility)) &&
               !(tags & bit(SkillTag::Channeled));
    };
    const std::string mainName = realMain.empty() ? b.main.name : realMain;
    if (!qualifies(mainName)) return;
    const std::string& cast = mainName;
    nlohmann::json spirit = build;
    spirit["skills"] = skills;
    spirit["skills"]["main"] = cast;
    spirit["skills"]["real_main"] = mainName;
    // The "Hand Cast" box is yours: the Spirit casts the skill whether you do or not (ASSUMED, owner 2026-12-04 to test).
    for (auto& slot : spirit["skills"]["active"])
        if (slot.is_object()) slot.erase("hand_cast");
    auto state = std::make_shared<BuildState>(loadBuild(data, spirit));
    state->config.flags["seething spirit"] = true;
    state->config.flags["berserk"] = true;
    if (b.mods.flag("DisarmedInBerserk", character)) state->config.flags["disarmed"] = true;
    b.seethingSpirit = std::move(state);
}

} // namespace tob::load
