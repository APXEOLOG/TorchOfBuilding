// wholeLineRules(), second part (ModParserLine.cpp tries the parts in order; the first rule that matches wins).
// Hero traits: Escapist (Whimsy, bombs), Divineshot (ammo, magazine, Heat Up), Vendetta, Rehan (Berserk), then Spell
// Burst, Warcry counts, Double Damage, gear that supports skills, Magmaskull, Sentries, Ill Omen and Affliction.

#include "ModParserInternal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <functional>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace tob::parser {

namespace {

// Adds a rule that always reads its line, `build` making the mods from the match (escapist(...) in the parts below).
auto escapistRules(std::vector<Rule>& r) {
    return [&r](const char* pattern, std::function<void(const std::smatch&, std::vector<Mod>&)> build) {
        r.push_back(Rule{re(pattern), [build](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                             build(m, out);
                             return true;
                         }});
    };
}

// Escapist (Whimsy, bombs) and Divineshot (magazine, ammo, Heat Up).
TOB_NOINLINE void addEscapistAndDivineshotRules(std::vector<Rule>& r) {
    // Escapist: Creative Genius (owner, 2026-11-07; docs/review/escapist-questions.md). Whimsy Explosions come from
    // Whimsy Essence (20 a second, "Whimsy Essence Recovery Speed", Inspiration Overflow's restores on Spell Burst) and
    // Flash of Brilliance; each inflicts Whimsy Signal and restores 25 Ingenuity Essence; 100 Ingenuity casts Ingenuity
    // Overload (by hand or Auto-Ingenuity Program: the same). SkillDps works out the rates.
    const auto escapist = escapistRules(r);
    escapist(R"(^when whimsy essence reaches 100, dealing spell damage to an enemy causes inspiration machines to use a whimsy explosion, inflicting whimsy signal on affected enemies$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("WhimsySignalSource", ModType::Flag, 1.0)); });
    escapist(R"(^when ingenuity essence reaches 100, clicking the trait skill causes inspiration machines to use ingenuity overload$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("IngenuityOverload", ModType::Flag, 1.0)); });
    escapist(R"(^gains \d+ inspiration machines .*\brestores ([\d.]+) whimsy essence per second$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("WhimsyEssenceRegen", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^([+-]?[\d.]+)% whimsy essence recovery speed$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("WhimsyEssenceRecovery", ModType::Increased, std::stod(m[1].str()))); });
    // Trouble Maker: the Signal's base value, in place of 20%.
    escapist(R"(^effect of whimsy signal enhanced to: \+?([\d.]+)% additional spell damage taken$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("WhimsySignalBase", ModType::Override, std::stod(m[1].str()))); });
    // Mind Domain: Whimsy (tlidb hover: "+5% additional Spell Damage (multiplies)") at max stacks unless the Config's
    // "whimsy stacks" says otherwise; the player stands in the field on the dummy (owner).
    r.push_back(Rule{re(R"(^whimsy explosion spawns an energy field\. gains 1 stack of whimsy for every [\d.]+ ?s staying in the energy field\. stacks up to (\d+) times?(?:\(s\))?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("Damage", ModType::Additional, 5.0);   // tlidb Whimsy hover
                         if (!applyQualifiers("spell", mod, err)) return false;
                         const double most = std::stod(m[1].str());
                         mod.per = PerStat{.var = "whimsy stacks", .per = 1.0, .multiplies = true, .maxStacks = most, .maxSteps = most};
                         mod.effectStat = "WhimsyEffect";
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Inspiration Overflow: Whimsy Essence on activating Spell Burst, at most once per interval. group: "<charges>|<interval>".
    r.push_back(Rule{re(R"(^whimsy essence on spell burst ([\d.]+) plus ([\d.]+) per (\d+) charges interval ([\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod first = make("WhimsyOnBurst", ModType::Base, std::stod(m[1].str()));
                         first.group = m[4].str();
                         Mod per = make("WhimsyPerBurstCharges", ModType::Base, std::stod(m[2].str()));
                         per.group = m[3].str() + "|" + m[4].str();
                         out.push_back(std::move(first));
                         out.push_back(std::move(per));
                         return true;
                     }});
    // Flash of Brilliance: free Whimsy Explosions on Main Skill casts. group: the interval.
    r.push_back(Rule{re(R"(^whimsy explosion on main skill cast ([\d.]+)% interval ([\d.]+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("FlashWhimsyChance", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    escapist(R"(^ingenuity overload has a ([\d.]+)% chance to not consume ingenuity essence$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("IngenuityKeepChance", ModType::Base, std::stod(m[1].str()))); });
    // Ingenious Chaos Principle.
    escapist(R"(^\+?([\d.]+)% ingenuity essence restoration per max spell burst$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("IngenuityRestoration", ModType::Increased, std::stod(m[1].str()));
        mod.per = PerStat{.var = "max spell burst", .per = 1.0};
        out.push_back(std::move(mod));
    });
    // Multi-Coupling Equation: Empower and Defensive skills affecting you, from the skill slots and items (owner); Config
    // "empower or defensive skills affecting you" sets the count.
    escapist(R"(^max spell burst (\d+) for every (\d+) empower or defensive skills affecting you cap (\d+)$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("MaxSpellBurst", ModType::Base, std::stod(m[1].str()));
                 mod.per = PerStat{.var = "empower or defensive skills affecting you", .per = std::stod(m[2].str()),
                                   .maxSteps = std::stod(m[3].str())};
                 out.push_back(std::move(mod));
             });
    // Hyper-Resonance Hypothesis: up for its duration after each Overload. group: the duration.
    escapist(R"(^when casting ingenuity overload, gains buff effect: \+?([\d.]+)% additional spell burst charge speed for ([\d.]+) ?s$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("HyperResonance", ModType::Base, std::stod(m[1].str()));
                 mod.group = m[2].str();
                 out.push_back(std::move(mod));
             });
    // Contingency Inspiration Delivery: machines that cast the Main Skill after each Overload. group: their interval.
    escapist(R"(^contingency inspiration machines (\d+) interval ([\d.]+)$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("ContingencyMachines", ModType::Base, std::stod(m[1].str()));
                 mod.group = m[2].str();
                 out.push_back(std::move(mod));
             });
    // Escapist: Blast Nova's bombs (owner, 2026-11-07; docs/review/escapist-questions.md). SkillDps times the throws
    // and sets "throws bombs" for a Main Attack Projectile skill; the bomb lines need it.
    auto bombLine = [](Mod mod) {
        mod.conditions.push_back({"throws bombs"});
        return mod;
    };
    escapist(R"(^when using a non-channeling or non-sentry main attack projectile skill, throw (\d+) bombs instead$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BombsPerThrow", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^there can be up to (\d+) undetonated bombs at the same time\. exceeding the limit will detonate the bomb that landed first$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MaxBombs", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^base bomb throwing speed is ([\d.]+) times? per second\.?$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BombThrowRate", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^([\d.]+)% of the bonus and additional bonus to attack speed is also applied to bomb throwing speed$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("AttackSpeedToBombSpeed", ModType::Base, std::stod(m[1].str()))); });
    // Radiation Effect's, and Firepower Coverage's while moving (Config "standing still while attacking").
    escapist(R"(^([+-]?[\d.]+)% additional bomb throwing speed( while moving)?$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("BombThrowSpeed", ModType::Additional, std::stod(m[1].str()));
        if (m[2].matched) mod.conditions.push_back({"moving while attacking"});
        out.push_back(std::move(mod));
    });
    // Blast Barrage: group = the extra bombs.
    escapist(R"(^([\d.]+)% chance to \+(\d+) bomb quantity when throwing bombs$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("BombQuantityChance", ModType::Base, std::stod(m[1].str()));
        mod.group = m[2].str();
        out.push_back(std::move(mod));
    });
    escapist(R"(^the projectiles of bombs upon detonation will not be fired in all directions\.?$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BombsAimed", ModType::Flag, 1.0)); });
    // Bomb Damage (Blast Nova), and Frenzy Hound's (the dummy is always within 10 m of a bomb): each its own multiplier.
    escapist(R"(^([+-]?[\d.]+)% additional (?:bomb damage|damage to enemies within [\d.]+ ?m around a bomb when it detonates)$)",
             [bombLine](const std::smatch& m, std::vector<Mod>& out) { out.push_back(bombLine(make("Damage", ModType::Additional, std::stod(m[1].str())))); });
    // Dangerous Runaway: bombs thrown in the last 4 s.
    escapist(R"(^\+?([\d.]+)% additional bomb damage for each bomb recently thrown, up to ([\d.]+)%$)", [bombLine](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = bombLine(make("Damage", ModType::Additional, std::stod(m[1].str())));
        mod.per = PerStat{.var = "bombs thrown recently", .per = 1.0, .limit = std::stod(m[2].str())};
        out.push_back(std::move(mod));
    });
    // Phantom Delivery: the bombs on the ground when they detonate (Config "bombs before detonating", the limit).
    escapist(R"(^\+?([\d.]+)% additional damage for every bomb on the battlefield when the bombs detonate, up to \+?([\d.]+)% additional damage\.?$)",
             [bombLine](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = bombLine(make("Damage", ModType::Additional, std::stod(m[1].str())));
                 mod.per = PerStat{.var = "bombs before detonating", .per = 1.0, .limit = std::stod(m[2].str())};
                 out.push_back(std::move(mod));
             });
    // Bing's Big Bang Pack (Memory Revival): Spare Bombs, rolled once per bomb at the share of the bomb's Critical
    // Strike Chance. group = "<chance %>|<additional damage %>".
    escapist(R"(^spare bombs (\d+) at ([\d.]+)% of crit chance with ([+-]?[\d.]+)% damage$)", [bombLine](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = bombLine(make("SpareBombs", ModType::Base, std::stod(m[1].str())));
        mod.group = m[2].str() + "|" + m[3].str();
        out.push_back(std::move(mod));
    });
    // Artificial Moon: the dummy is always within 10 m of a bomb (owner).
    escapist(R"(^continuously inflicts enemies within [\d.]+ ?m of the bomb with paralysis and slow$)",
             [bombLine](const std::smatch&, std::vector<Mod>& out) {
                 out.push_back(bombLine(make("InflictParalysis", ModType::Flag, 1.0)));
                 out.push_back(bombLine(make("InflictSlow", ModType::Flag, 1.0)));
             });
    // Divineshot's magazine (owner, 2026-11-08; docs/review/divineshot-questions.md 1-5). Every Projectile Skill use
    // takes one ammo; the magazine is emptied, then reloaded whole (Lethal Flash: so many ammo a step). SkillDps works
    // out the share of the time spent firing.
    escapist(R"(^projectile skills consume ammo$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("ConsumesAmmo", ModType::Flag, 1.0)); });
    escapist(R"(^\+?(\d+) initial magazine capacity$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MagazineCapacity", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^base reloading time is ([\d.]+) ?s$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ReloadTime", ModType::Base, std::stod(m[1].str()))); });
    // Auto-reloading (Ranger of Glory, Lethal Flash): the reload runs between shots, and a shot interrupts it.
    escapist(R"(^always auto-reloading ammo; reloading can be interrupted\.?$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("AutoReload", ModType::Flag, 1.0)); });
    escapist(R"(^reload quantity (\d+) with reload time ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("AutoReload", ModType::Flag, 1.0));
        out.push_back(make("ReloadQuantity", ModType::Base, std::stod(m[1].str())));
        out.push_back(make("ReloadTime", ModType::Base, std::stod(m[2].str())));
    });
    // Ranger of Glory: the larger of the increased Attack Speed and Cast Speed (owner's clips: additional does not count).
    escapist(R"(^([\d.]+)% of the max bonus to attack speed or cast speed is also applied to reload speed$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ReloadSpeedFromSpeed", ModType::Base, std::stod(m[1].str()))); });
    // Shadow Magazine (Lethal Flash's tree).
    escapist(R"(^\+?([\d.]+)% reload speed for every 1% projectile speed$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ReloadSpeedPerProjectileSpeed", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^\+?(\d+) to reload quantity for every ([\d.]+)% projectile speed$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("ReloadQuantityPerProjectileSpeed", ModType::Base, std::stod(m[1].str()));
        mod.group = m[2].str();
        out.push_back(std::move(mod));
    });
    // Zealot of War: +3 for each +1 Projectile Quantity from outside the skill and its linked supports.
    escapist(R"(^magazine capacity (\d+) per outside projectile quantity$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MagazinePerQuantity", ModType::Base, std::stod(m[1].str()))); });
    // Special Ammo (owner, 2026-11-08; divineshot-questions.md 6-10): each ammo rolls on reload to be special, at the
    // chance lines plus Crushing Gale's share of the larger increased Attack or Cast Speed (as the base trait's).
    escapist(R"(^\+?([\d.]+)% chance to reload special ammo$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("SpecialAmmoChance", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^([\d.]+)% of the increase/decrease on attack and cast speed is also applied to reload chance of special ammo$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("SpecialAmmoChanceFromSpeed", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^reload special ammo slots in order$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("SpecialAmmoInOrder", ModType::Flag, 1.0)); });
    // "+47% additional damage dealt by this Projectile Skill if a Special Ammo is consumed": its own multiplier.
    escapist(R"(^\+?([\d.]+)% additional damage dealt by this projectile skill if a special ammo is consumed$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                 mod.conditions.push_back({"special ammo consumed"});
                 out.push_back(std::move(mod));
             });
    // Magic Shot: group = "<duration s>|<interval s>".
    escapist(R"(^magic shot chance (\d+) for ([\d.]+) interval ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("MagicShotChance", ModType::Base, std::stod(m[1].str()));
        mod.group = m[2].str() + "|" + m[3].str();
        out.push_back(std::move(mod));
    });
    escapist(R"(^special ammo chance ([\d.]+) with magic shot duration ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("SpecialAmmoChance", ModType::Base, std::stod(m[1].str())));
        out.push_back(make("MagicShotDuration", ModType::Increased, std::stod(m[2].str())));
    });
    escapist(R"(^\+?([\d.]+)% magic shot duration$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MagicShotDuration", ModType::Increased, std::stod(m[1].str()))); });
    escapist(R"(^magic shot consumes the whole magazine$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("MagicShotWholeMagazine", ModType::Flag, 1.0)); });
    escapist(R"(^magic shot extended ([\d.]+) per special ammo$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MagicShotExtension", ModType::Base, std::stod(m[1].str()))); });
    // Heat Up (owner, 2026-11-08; divineshot-questions.md 11-15). A stack for each ammo consumed, up to the magazine;
    // Blank Firing when it is empty (no ammo bonuses, no stacks gained), forced to reload after 10 s of Overheated,
    // which drops the stacks. SkillDps works out the cycle.
    escapist(R"(^gains heat up for every ammo consumed$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("HeatUpGain", ModType::Flag, 1.0)); });
    escapist(R"(^allows blank firing$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BlankFiring", ModType::Flag, 1.0)); });
    escapist(R"(^forced to reload once overheated has been active for ([\d.]+) ?s$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("OverheatedReload", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^\+?([\d.]+)% heat up effect$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("HeatUpEffect", ModType::Increased, std::stod(m[1].str()))); });
    escapist(R"(^\+?([\d.]+)% additional heat up effect$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("HeatUpEffect", ModType::Additional, std::stod(m[1].str()))); });
    // Self-Imposed Shackles: "+30% additional Heat Up Effect after stopping movement. Lasts 8s", a Config switch (owner,
    // 2026-11-08), off unless ticked.
    escapist(R"(^\+?([\d.]+)% additional heat up effect after stopping movement\.? lasts [\d.]+ ?s$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("HeatUpEffect", ModType::Additional, std::stod(m[1].str()));
                 mod.conditions.push_back({"stopped movement recently"});
                 out.push_back(std::move(mod));
             });
}

// Vendetta, Rehan (Anger, Burst), Spell Burst, Warcry counts, Thrice Lucky, Immolating World and follower Origin mods.
TOB_NOINLINE void addVendettaAndRehanRules(std::vector<Rule>& r) {
    const auto escapist = escapistRules(r);
    // Vendetta's Sting (owner, 2026-11-08; vendetta-questions.md 1-6). Vendetta triggers the main skill; SkillDps blends
    // those casts ("triggered by vendetta", which are triggered skills) with your own.
    auto vendettaDamage = [](double v) {
        Mod mod = make("Damage", ModType::Additional, v);
        mod.requiredTags = bit(SkillTag::Attack);
        mod.conditions.push_back({"triggered by vendetta"});
        return mod;
    };
    escapist(R"(^\+?([\d.]+)% additional attack damage for skills triggered by vendetta$)",
             [vendettaDamage](const std::smatch& m, std::vector<Mod>& out) { out.push_back(vendettaDamage(std::stod(m[1].str()))); });
    escapist(R"(^vendetta skill area ([\d.]+) with triggered attack damage ([\d.]+)$)", [vendettaDamage](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("VendettaArea", ModType::Increased, std::stod(m[1].str())));
        out.push_back(vendettaDamage(std::stod(m[2].str())));
    });
    // Vendetta's Skill Area: its share of your Skill Area bonuses, up to the cap. group = cap.
    escapist(R"(^([\d.]+)% of the bonuses to skill area is also applied to vendetta, up to ([\d.]+)%$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("VendettaAreaShare", ModType::Base, std::stod(m[1].str()));
        mod.group = m[2].str();
        out.push_back(std::move(mod));
    });
    // Twinblade Onslaught: dual wielding's +10% additional Attack Speed and +30% Attack Block are replaced, by additional
    // Attack Damage and by a share of Life and Shield Regain turned into Restoration Over Time (Defence.cpp).
    escapist(R"(^dual wielding attack speed becomes ([\d.]+)% additional attack damage$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("NoDualWieldSpeed", ModType::Flag, 1.0));
        Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
        mod.requiredTags = bit(SkillTag::Attack);
        mod.conditions.push_back({"dual wielding"});
        out.push_back(std::move(mod));
    });
    escapist(R"(^dual wielding block becomes ([\d.]+)% of regain as restoration over time$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("NoDualWieldBlock", ModType::Flag, 1.0));
        Mod mod = make("RegainToRestoration", ModType::Base, std::stod(m[1].str()));
        mod.conditions.push_back({"dual wielding"});
        out.push_back(std::move(mod));
    });
    // Its extra trigger and excess-crit damage, from Vendetta's own crit chance (owner). value = the step; group: the damage.
    escapist(R"(^vendetta extra trigger per ([\d.]+) effective crit$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("VendettaExtraTrigger", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^vendetta excess crit damage ([\d.]+) per ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("VendettaExcessDamage", ModType::Base, std::stod(m[2].str()));
        mod.group = m[1].str();
        out.push_back(std::move(mod));
    });
    // Regain (tlidb Regain manual): on hit, a share of missing Life or Energy Shield at once, up to 30%, every 0.5 s.
    // No DPS effect; Defence.cpp shows it (Twinblade Onslaught turns a share into Restoration Over Time).
    escapist(R"(^\+?([\d.]+)% (life|energy shield) regain$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make(m[2].str() == "life" ? "LifeRegain" : "ShieldRegain", ModType::Base, std::stod(m[1].str())));
    });
    // Backup Power: "When inflicting Numbed, restores 3% Missing Life and Energy Shield. Interval: 0.2 s" (owner,
    // 2026-12-04): the Life swing (SkillDps) restores the share of the missing Life (group: the interval).
    escapist(R"(^numbed life restore ([\d.]+) interval ([\d.]+)$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("NumbedLifeRestore", ModType::Base, std::stod(m[1].str()));
                 mod.group = m[2].str();
                 out.push_back(std::move(mod));
             });
    // Rebirth (core talent): "Converts 50% of Life Regain and Energy Shield Regain to Restoration Over Time". Its share
    // and Twinblade Onslaught's add (owner, 2026-11-08: both together convert 100%, leaving no Regain on hit).
    escapist(R"(^converts ([\d.]+)% of life regain and (?:energy )?shield regain to restoration over time$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("RegainToRestoration", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^\+?([\d.]+)% life regain and energy shield regain$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("LifeRegain", ModType::Base, std::stod(m[1].str())));
        out.push_back(make("ShieldRegain", ModType::Base, std::stod(m[1].str())));
    });
    escapist(R"(^([+-]?[\d.]+)% additional (life |energy shield |shield )?regain interval$)", [](const std::smatch& m, std::vector<Mod>& out) {
        const std::string kind = m[2].str();
        out.push_back(make(kind.empty() ? "RegainInterval" : kind == "life " ? "LifeRegainInterval" : "ShieldRegainInterval",
                           ModType::Additional, std::stod(m[1].str())));
    });
    // Leisurely Stroll: with Hasten (only from a line that grants it; owner), Vendetta has no cooldown and its own
    // additional Attack Speed; your own casts deal -80% while Incisive is up (for its uptime).
    escapist(R"(^vendetta has no cooldown with hasten and ([\d.]+)% attack speed$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod none = make("VendettaNoCooldown", ModType::Flag, 1.0);
        none.conditions.push_back({"hasten"});
        out.push_back(std::move(none));
        if (const double v = std::stod(m[1].str()); v > 0.0) {
            Mod speed = make("AttackSpeed", ModType::Additional, v);
            speed.skillScope = "Vendetta";
            speed.conditions.push_back({"hasten"});
            out.push_back(std::move(speed));
        }
    });
    escapist(R"(^manual main skill damage ([+-]?[\d.]+)% with incisive$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
        mod.requiredTags = bit(SkillTag::Main);
        mod.conditions.push_back({"skill triggered", true});
        mod.per = PerStat{.var = "incisive uptime", .per = 1.0, .exact = true};
        out.push_back(std::move(mod));
    });
    // Swift Stalk: every Vendetta is Endless Vendetta's, so its triggered casts all get this (the dummy is an Elite).
    escapist(R"(^endless vendetta triggered damage ([\d.]+)%$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
        mod.conditions.push_back({"triggered by vendetta"});
        out.push_back(std::move(mod));
    });
    // Vengeful Night Wraith: Phantom Vendettas a Vendetta cast (1 for every 3), each triggering your main skill.
    escapist(R"(^vendetta phantom (\d+) casting (\d+) every (\d+) casts$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("VendettaPhantom", ModType::Base, std::stod(m[1].str()) * std::stod(m[2].str()) / std::stod(m[3].str())));
    });
    escapist(R"(^\+?([\d.]+)% additional phantom damage$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("PhantomDamage", ModType::Additional, std::stod(m[1].str()))); });
    // Incisive (tlidb hover: up to +20% additional Attack Damage at 2 m, 3 s): SkillDps adds it, for its uptime.
    escapist(R"(^gains incisive after casting vendetta$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("IncisiveSource", ModType::Flag, 1.0)); });
    escapist(R"(^incisive duration ([\d.]+) with incisive effect ([\d.]+)$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("IncisiveDuration", ModType::Additional, std::stod(m[1].str())));
        out.push_back(make("IncisiveEffect", ModType::Increased, std::stod(m[2].str())));
    });
    // Mortal Gambit: Incisive also makes the enemy take more at 2 m (the player stands that close; owner, ruling 4),
    // for Incisive's uptime and scaled by its effect.
    escapist(R"(^incisive gains an additional base effect: within [\d.]+ ?m, damage taken increases the closer you are to the enemy, up to \+?([\d.]+)% additional damage taken at [\d.]+ ?m$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                 mod.effectStat = "IncisiveEffect";
                 mod.per = PerStat{.var = "incisive uptime", .per = 1.0, .exact = true};
                 out.push_back(std::move(mod));
             });
    // Ceasefire: you sit at max stacks and Blank Fire all the time (owner).
    escapist(R"(^starts with max stacks of heat up but does not reload ammo at the beginning$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("HeatUpStartsMax", ModType::Flag, 1.0)); });
    escapist(R"(^overheated never forces a reload$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("OverheatedNoReload", ModType::Flag, 1.0)); });
    // Extreme Heat: Burning Red (tlidb hover: 10 s, +100% Heat Up Effect, no reload while it lasts) at max stacks.
    escapist(R"(^at max heat up stacks, enter burning red instead of overheated$)", [](const std::smatch&, std::vector<Mod>& out) {
        out.push_back(make("BurningRed", ModType::Flag, 1.0));
        Mod effect = make("HeatUpEffect", ModType::Increased, 100.0);
        effect.conditions.push_back({"burning red"});
        out.push_back(std::move(effect));
    });
    // Anger (Berserker Rehan; owner, 2026-11-09, anger-questions.md). SkillDps works out the Berserk cycle from these:
    // Rage from Melee Attack uses while not Berserk, Berserk at Max Rage (per-Rage lines at twice Max Rage), its drain,
    // and Burst, triggered on hit while Berserk, every 0.3 s at most.
    escapist(R"(^when not in the berserk state, each melee attack skill generates ([\d.]+) rage$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("RagePerMeleeUse", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^when not in the berserk state, each stack of melee attack skill channeled generates ([\d.]+) rage$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("RagePerChannelStack", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^enter berserk automatically at max rage$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BerserkSource", ModType::Flag, 1.0)); });
    escapist(R"(^while berserk is active, ([\d.]+) rage is consumed per second$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BerserkDrain", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^attacks trigger burst once on hit while berserk is active\. cooldown: ?([\d.]+) ?s$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BurstCooldown", ModType::Base, std::stod(m[1].str()))); });
    // Righteous Fury: Berserk gains Rage instead of draining it, and each Burst costs some.
    escapist(R"(^generates ([\d.]+) rage per second instead of consuming rage while berserk is active$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BerserkRageGain", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^when triggering burst, consumes ([\d.]+) rage$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BurstRageCost", ModType::Base, std::stod(m[1].str()))); });
    // Frenzy Furious: Rage from Burst crits, at most once per interval (group).
    escapist(R"(^when burst lands a critical strike, generates ([\d.]+) rage(?:\. interval: ?([\d.]+) ?s)?$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("BurstCritRage", ModType::Base, std::stod(m[1].str()));
        mod.group = m[2].matched ? m[2].str() : "0.03";   // the interval, cut off before this rule on the card's line
        out.push_back(std::move(mod));
    });
    // Artificial Moon: Cooldown Recovery Speed for Burst alone, for whole steps of Rage.
    escapist(R"(^([+-]?[\d.]+)% burst cooldown recovery speed(?: for every (\d+) rage)?$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("CooldownRecoverySpeed", ModType::Increased, std::stod(m[1].str()));
        mod.conditions.push_back({"burst skill"});
        if (m[2].matched) mod.per = PerStat{.var = "rage", .per = std::stod(m[2].str())};
        out.push_back(std::move(mod));
    });
    // Tunnel Vision: every skill but Burst.
    escapist(R"(^([+-]?[\d.]+)% additional damage for non-burst skills$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
        mod.conditions.push_back({"burst skill", true});
        out.push_back(std::move(mod));
    });
    // Rampaging: a share of your Attack Speed bonuses (increased and each additional) as Burst's Cooldown Recovery Speed.
    escapist(R"(^([\d.]+)% of the bonus and additional bonus to attack speed is also applied to burst's cooldown recovery speed$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BurstCdrFromAttackSpeed", ModType::Base, std::stod(m[1].str()))); });
    // Uncontrolled Anger: Burst's area (the Sheet's radius, no DPS effect) and damage for whole 2% steps of Skill Area.
    escapist(R"(^([+-]?[\d.]+)% additional burst area$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BurstArea", ModType::Additional, std::stod(m[1].str()))); });
    escapist(R"(^for every \+?([\d.]+)% skill area, \+?([\d.]+)% additional burst damage, up to \+?([\d.]+)%$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("Damage", ModType::Additional, std::stod(m[2].str()));
        mod.conditions.push_back({"burst skill"});
        mod.per = PerStat{.var = "skill area", .per = std::stod(m[1].str()), .limit = std::stod(m[3].str())};
        out.push_back(std::move(mod));
    });
    // Seething Silhouette (owner, 2026-11-09; seething-silhouette-questions.md 1-3). The Berserk rule itself (SkillDps
    // reads per-Rage lines at twice Max Rage while Berserk), the Rage each Melee Attack use costs while Berserk, and
    // Artificial Moon's Double Damage for whole steps of Rage.
    escapist(R"(^gains bonuses twice the max rage while berserk is active$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BerserkTwiceMaxRage", ModType::Flag, 1.0)); });
    escapist(R"(^casting melee attack skills no longer generates rage and consumes ([\d.]+) points? of rage instead while berserk is active(?:\. the mode ends when rage runs out)?$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("BerserkRagePerUse", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^([+-]?[\d.]+)% chance to deal double damage (?:for )?every (\d+) points? of rage you have$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("DoubleDamageChance", ModType::Base, std::stod(m[1].str()));
        mod.per = PerStat{.var = "rage", .per = std::stod(m[2].str())};
        out.push_back(std::move(mod));
    });
    // Seething Spirit (owner, 2026-11-09, rulings 4-8): it casts your skill while Berserk (SkillDps adds its pass).
    // Ritual of Offering: always out, and you are Disarmed. Fury's Onslaught: out for a while after each use of your
    // skill (the whole of Berserk), no natural drain, half the Rage a use costs, and more damage for your own hits.
    // Growing Anger (ruling 10): Rage for each Spirit cast (twice on Double Damage), at most once per interval (group).
    escapist(R"(^gains ([\d.]+) additional rage when seething spirit uses a skill\. the rage gained is doubled when seething spirit deals double damage(?:\. interval: ?([\d.]+) ?s)?$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("SpiritCastRage", ModType::Base, std::stod(m[1].str()));
                 mod.group = m[2].matched ? m[2].str() : "0.03";   // the interval, cut off before this rule on the card's line
                 out.push_back(std::move(mod));
             });
    // Rage Infusion (ruling 13): with Ritual of Offering, you attack again from Berserk's 5th second; and Rage gained.
    escapist(R"(^you will no longer be disarmed after berserk has been active for ([\d.]+) ?s(?:\. \+?([\d.]+)% rage gained)?$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 out.push_back(make("DisarmedFor", ModType::Base, std::stod(m[1].str())));
                 if (m[2].matched) out.push_back(make("RageGained", ModType::Increased, std::stod(m[2].str())));
             });
    // Self-damage (Ritual of Offering: a share of current Life every interval, group) and Hysteria's Rage for damage
    // taken (group: the share of Max Life + Max Energy Shield each point takes). Ruling 9: any self-damage counts.
    escapist(R"(^while berserk is active, takes secondary physical damage equal to ([\d.]+)% of current life every ([\d.]+) ?s\. this damage is not affected by bonuses$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("SelfDamageCurrentLife", ModType::Base, std::stod(m[1].str()));
                 mod.group = m[2].str();
                 mod.conditions.push_back({"berserk"});
                 out.push_back(std::move(mod));
             });
    escapist(R"(^generates ([\d.]+) points? of rage when taking damage equal to ([\d.]+)% of the sum of max life and max energy shield$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 Mod mod = make("RagePerDamageTaken", ModType::Base, std::stod(m[1].str()));
                 mod.group = m[2].str();
                 out.push_back(std::move(mod));
             });
    // Hysteria: Rage for each share of Max Life consumed (group: the share; owner, ruling 15: Life costs, not self-damage).
    escapist(R"(^generates? ([\d.]+) rage for every ([\d.]+)% max life consumed$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("RagePerLifeConsumed", ModType::Base, std::stod(m[1].str()));
        mod.group = m[2].str();
        out.push_back(std::move(mod));
    });
    // Split Form: Life Regain without a hit (the Life swing, SkillDps).
    escapist(R"(^life regain no longer requires a hit to activate$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("PassiveLifeRegain", ModType::Flag, 1.0)); });
    escapist(R"(^own seething spirit$)", [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("SeethingSpirit", ModType::Flag, 1.0)); });
    escapist(R"(^seething spirit will always exist and attack automatically while berserk is active$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("SeethingSpiritAlways", ModType::Flag, 1.0)); });
    escapist(R"(^you are disarmed while berserk is active$)",
             [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("DisarmedInBerserk", ModType::Flag, 1.0)); });
    escapist(R"(^when a melee main skill is used while berserk is active, seething spirit appears and automatically attacks for ([\d.]+) ?s\. using the melee main skill again will refresh the seething spirit's duration$)",
             [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("SeethingSpiritDuration", ModType::Base, std::stod(m[1].str()))); });
    escapist(R"(^rage will no longer be naturally consumed while berserk is active\. the rage consumed by melee attack skills will be halved\. \+?([\d.]+)% additional damage dealt by the player$)",
             [](const std::smatch& m, std::vector<Mod>& out) {
                 out.push_back(make("BerserkNoDrain", ModType::Flag, 1.0));
                 out.push_back(make("BerserkRagePerUse", ModType::Additional, -50.0));
                 // Yours alone, and only while Berserk (owner's sheet recording, 2026-11-09: Additional Damage Bonus
                 // ~660% in the build-up, ~1070% in Berserk; the app's build-up matched only without it).
                 Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                 mod.conditions.push_back({"seething spirit", true});
                 mod.conditions.push_back({"berserk", false});
                 out.push_back(std::move(mod));
             });
    // Spell Burst (owner, 2026-10-30). The game's Chinese text: "when activating Spell Burst, if at least 4 stacks of
    // Spell Burst Charge are consumed, damage is Lucky", so Lucky for casts by Spell Burst at that Max Spell Burst.
    r.push_back(Rule{re(R"(^damage becomes lucky and at least (\d+) stacks? of spell burst charge (?:is|are) consumed when spell burst is activated$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("LuckyDamage", ModType::Flag, 1.0);
                         mod.conditions.push_back({"cast by spell burst"});
                         mod.conditions.push_back({{}, false, "max spell burst", std::stod(m[1].str())});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Charge on each cast, on top of the recharge: chance x stacks (SkillDps).
    r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to immediately gain (\d+) stacks? of spell burst charge when using a skill$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SpellBurstChargeOnCast", ModType::Base,
                                            std::stod(m[1].str()) / 100.0 * std::stod(m[2].str())));
                         return true;
                     }});
    // ASSUMED: an odd Max Spell Burst rounds down (owner unsure, 2026-10-30).
    r.push_back(Rule{re(R"(^halves spell burst upper limit$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("HalveMaxSpellBurst", ModType::Flag, 1.0));
                         return true;
                     }});
    // One stack per charge consumed (owner, 2026-10-30); SkillDps counts the charges consumed in the stacks' duration.
    r.push_back(Rule{re(R"(^when activating spell burst, \+?([\d.]+)% spell critical strike rating for every 1 spell burst charge stacks? consumed\.? lasts ([\d.]+) ?s\.? stacks up to (\d+) times?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("CritRating", ModType::Increased, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Spell);
                         mod.per = PerStat{.var = "spell burst charges consumed in " + m[2].str() + " s", .maxSteps = std::stod(m[3].str())};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Warcry's enemy count: the dummy's 5 plus this (owner, 2026-10-30); read in SkillDps.
    r.push_back(Rule{re(R"(^\+?([\d.]+) to the minimum number of enemies affected by warcry$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("WarcryMinEnemies", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // "You can apply 1 additional Tangle(s) to enemies": one more Tangle attaches to a target (owner, 2026-10-30).
    r.push_back(Rule{re(R"(^you can apply ([\d.]+) additional tangles?(?:\(s\))? to enemies$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TangleAttach", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(?:\+?[\d.]+% chance to gain \d+ fervor rating on hit|gains fervor when there are enemies nearby)$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("FervorSource", ModType::Flag, 1.0));
                         return true;
                     }});
    // Thrice Lucky: "Very Lucky Damage" (tlidb hover: "Roll damage three times and take the most favorable result").
    r.push_back(Rule{re(R"(^(?:deals )?very lucky damage$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("VeryLuckyDamage", ModType::Flag, 1.0));
                         return true;
                     }});
    // Immolating World: "Replaces the Main Skill with Lv. 23 True Flame Immolation". The loader puts that skill, at
    // that level, in the main skill's slot (group = the skill's name).
    r.push_back(Rule{re(R"(^replaces the main skill with lv\. (\d+) (.+?)\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("ReplaceMainSkill", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "Main Skill is supported by Lv. 39 Cataclysm" (gear): the loader adds that support to the main skill.
    // Follower Origin mods with two parts (owner, 2026-11-03: always up while the follower uses the skill).
    // "Inflicts Frail on enemies and +50% Frail Effect taken by enemies when casting this skill".
    r.push_back(Rule{re(R"(^inflicts frail on enemies and \+?([\d.]+)% frail effect taken by enemies when casting this skill$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("InflictFrail", ModType::Flag, 1.0));
                         out.push_back(make("FrailEffect", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    // "This skill will grant +5% Warcry Effect to allies for every time a Warcry Skill was cast recently. Stacks up to
    // 6 times": the follower's own Warcries, at max stacks (ASSUMED: it casts them often enough).
    r.push_back(Rule{re(R"(^this skill will grant \+?([\d.]+)% warcry effect to allies for every time a warcry skill was cast recently\. stacks up to (\d+) times?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("WarcryEffect", ModType::Increased, std::stod(m[1].str()) * std::stod(m[2].str())));
                         return true;
                     }});
}

// Eruption supports, gear that supports skills, Magmaskull, Sentries and Ill Omen.
TOB_NOINLINE void addSupportAndSentryRules(std::vector<Rule>& r) {
    // Eruption supports: "When the supported skill drops Comets, if Spell Burst is at max stacks, you can consume
    // Spell Burst. +100% additional Hit Damage for this wave of Comets for each stack consumed" (Fire Bombs, Torrents,
    // Currents, Area Damage). Owner, 2026-11-03: each eruption (wave) that finds Spell Burst full spends it, and the
    // part the card names takes the bonus per stack: all a wave's Comets, the Fire Bombs, the Torrents, the
    // Thunderstrike; "Area Damage" is all of it. Group: that part (SkillDps).
    r.push_back(Rule{re(R"(^when the supported skill (?:drops comets|erupts fire bombs|erupts torrents|generates currents|deals area damage), )"
                        R"(if spell burst is at max stacks, you can consume spell burst\. \+?([\d.]+)% additional hit damage for )"
                        R"((?:this wave of (comet)s|these (fire bomb)s|these (torrent)s|this (thunderstrike)|this area damage) for each stack consumed$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("WaveSpellBurst", ModType::Base, std::stod(m[1].str()));
                         for (int i = 2; i <= 5; ++i)
                             if (m[i].matched) mod.group = m[i].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Double, Triple and Quadruple Damage (owner, 2026-11-03): "+5% chance to deal Triple Damage for Attack Skills"
    // (rolled first), "For every 1% overflown Double Damage Chance, there is a 1% chance to deal Quadruple Damage
    // instead", "+100% chance to deal Double Damage after inflicting 10 stack(s) of Deterioration. Lasts for 10s" (up
    // while the build inflicts that many in 10 s), "+4% Attack and Cast Speed when dealing Double Damage recently, up
    // to +4 stack(s)" (a stack per Double Damage hit of the last 4 s). SkillDps.
    r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to deal (double|triple) damage for (\w+) skills( when holding a two-handed weapon)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& error) {
                         const auto tag = skillTagFromString(m[3].str());
                         if (!tag) {
                             error = "unknown skill tag '" + m[3].str() + "'";
                             return false;
                         }
                         Mod mod = make(m[2].str() == "triple" ? "TripleDamageChance" : "DoubleDamageChance", ModType::Base,
                                        std::stod(m[1].str()));
                         mod.requiredTags = bit(*tag);
                         if (m[4].matched) mod.conditions.push_back({"holding a two-handed weapon"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to deal triple damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("TripleDamageChance", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^for every 1% overflown double damage chance, there is a 1% chance to deal quadruple damage instead$)"),
                     [](const std::smatch&, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("QuadrupleFromOverflow", ModType::Flag, 1.0));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?([\d.]+)% chance to deal double damage after inflicting (\d+) stacks? of deterioration\. lasts for ([\d.]+) ?s$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DoubleDamageChance", ModType::Base, std::stod(m[1].str()));
                         mod.conditions.push_back({"", false, "deterioration stacks in " + m[3].str() + " s", std::stod(m[2].str())});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?([\d.]+)% attack and cast speed when dealing double damage recently, up to \+?(\d+) stacks?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
                             Mod mod = make(stat, ModType::Increased, std::stod(m[1].str()));
                             mod.per = PerStat{.var = "double damage hits recently", .per = 1.0, .maxSteps = std::stod(m[2].str())};
                             out.push_back(std::move(mod));
                         }
                         return true;
                     }});
    // Gear that supports other skills (owner, 2026-11-03: these gain level bonuses like a socketed support; "first"
    // and "last" are the Skills tab's slot order). Lonesome: "If only 1 Ring is equipped, the Main Skill is supported
    // by a Lv. 10 Added Cold Damage". Headless Crown: "The first 2 Passive Skill slots are supported by Lv. 40 Precise:
    // Restrain" ("last 2", "All Passive Skill slots"). "Demolisher Skills are supported by Lv. 35 Quick Return".
    r.push_back(Rule{re(R"(^if only 1 ring is equipped, the main skill is supported by (?:a )?lv\. (\d+) (.+?)\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SupportMainSkill", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         mod.conditions.push_back({"only 1 ring equipped"});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(?:the )?(first (\d+)|last (\d+)|all) passive skill slots are supported by (?:a )?lv\. (\d+) (.+?)\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SupportPassiveSlots", ModType::Base, std::stod(m[4].str()));
                         const std::string which = m[2].matched ? "first " + m[2].str() : m[3].matched ? "last " + m[3].str() : "all";
                         mod.group = which + "|" + m[5].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(\w+) skills are supported by (?:a )?lv\. (\d+) (.+?)\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& error) {
                         const auto tag = skillTagFromString(m[1].str());
                         if (!tag) {
                             error = "unknown skill tag '" + m[1].str() + "'";
                             return false;
                         }
                         Mod mod = make("SupportTaggedSkills", ModType::Base, std::stod(m[2].str()));
                         mod.group = m[3].str();
                         mod.requiredTags = bit(*tag);
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^(?:the |your )?main skill is supported by (?:a )?lv\. (\d+) (.+?)\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("SupportMainSkill", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Magmaskull (owner, 2026-10-28): "Affliction gains an additional effect: +29% additional Hit Fire Damage taken, up
    // to +160%": scaled by Affliction Effect up to the cap. group = "hit|<cap>" or "|<cap>".
    r.push_back(Rule{re(std::string(R"(^affliction gains an additional effect: ?\+? ?([\d.]+)% additional )") + kQual +
                        R"(damage taken, up to \+?([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string& err) {
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                         if (!applyQualifiers(m[2].str(), mod, err)) return false;
                         const bool hit = mod.stat == "HitDamageTaken";
                         mod.stat = "AfflictionExtraTaken";
                         mod.type = ModType::Base;
                         mod.group = std::string(hit ? "hit" : "") + "|" + m[3].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Sentries (tlidb Sentry manual, owner 2026-10-30). Max Sentry Quantity is how many are up at once (Multifaceted
    // Guard's "+1 Max Sentries that can be deployed at the same time": the Chinese reads 数量上限); "Sentries that can
    // be deployed at a time" is how many one cast places (一次能够放置), which only fills them faster.
    r.push_back(Rule{re(R"(^(?:max sentry quantity \+?(\d+)|\+?(\d+) (?:to )?max sentries that can be deployed at the same time)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxSentryQuantity", ModType::Base, std::stod(m[m[1].matched ? 1 : 2].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?(\d+) max stalker stacks$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MaxStalkerStacks", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^multistrike max count chance ([\d.]+)% per speed$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("MultistrikeMaxCountChance", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^speed to attack damage share ([\d.]+)% cap ([\d.]+)%$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("MovementSpeedAttackDamageShare", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Lone Vanguard: "The supported skill can only deploy 1 Sentry(ies)".
    r.push_back(Rule{re(R"(^can only deploy (\d+) sentr(?:y|ies|y\(ies\))$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SentryLimit", ModType::Override, std::stod(m[1].str())));
                         return true;
                     }});
    // Arrow Einherjar's Advancement: "+5 buff stack upper limit for Sentries deployed by the supported skill" (the
    // card's buff, at max).
    r.push_back(Rule{re(R"(^\+?(\d+) buff stack upper limit$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SkillBuffMaxStacksBonus", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^([+-]?\d+) base projectile quantity$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("BaseProjectileQuantity", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Ghost Blade Einherjar: "Sentries placed by this skill can only attack again 1 s after launching a Multistrike".
    r.push_back(Rule{re(R"(^sentries placed by this skill can only attack again ([\d.]+) ?s after launching a multistrike$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SentryMultistrikeLockout", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Iron Sentry: "Enemies within 8m Nearby Sentries receive Lv. 20 Timid Curse": a curse like a triggered one
    // (ASSUMED: the dummy stands by the Sentries).
    r.push_back(Rule{re(R"(^enemies within [\d.]+ ?m nearby sentries receive lv\. (\d+) (.+?)(?: curse)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("TriggeredSkill", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         return true;
                     }});
    r.push_back(Rule{re(R"(^\+?(\d+) sentries that can be deployed at a time$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SentriesPerCast", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Co-resonance: "Cast Speed bonus and 50% of additional bonus are also applied to Spell Sentries' Cast Frequency"
    // (the attack version for Attack Sentries): like Play Safe, all the increased bonuses and that share of the
    // additional ones.
    r.push_back(Rule{re(R"(^(attack|cast) speed bonus and ([\d.]+)% of additional bonus are also applied to (?:attack|spell) sentries' cast frequency$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make(m[1].str() == "attack" ? "AttackSpeedToSentryFrequency" : "CastSpeedToSentryFrequency",
                                        ModType::Base, std::stod(m[2].str()));
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Ill Omen (the game's Help, owner 2026-10-30): an enemy cursed by Ominous gains a stack each time the Damage
    // Over Time it takes adds up to 5% of its Max Life (Elites); at 10 stacks all are consumed for True Damage equal
    // to 20% of its Max Life (SkillDps).
    // Evil Heart Armor's "Elite enemies within 15m have at least 4 stack(s) of Ill Omen".
    r.push_back(Rule{re(R"(^elite enemies within [\d.]+ ?m have at least (\d+) stacks? of ill omen$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("IllOmenMinStacks", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Black Hole's Endless Malice: "Within Black Hole, inflicts 1 stack of Ill Omen when an enemy has 8 stacks of Ill
    // Omen" (ASSUMED: the dummy stays in the Black Hole): a round skips that stack.
    r.push_back(Rule{re(R"(^within black hole, inflicts 1 stack of ill omen when an enemy has (\d+) stacks of ill omen$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("IllOmenExtraStackAt", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Reap Purification: "Ill Omen Effect is converted to: Enemies take True Damage equal to 2.5% of Max Life when
    // gaining 1 stack of Ill Omen".
    r.push_back(Rule{re(R"(^ill omen effect is converted to: enemies take true damage equal to ([\d.]+)% of max life when gaining 1 stacks? of ill omen(?:\(max active divinity: \d+\))?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("IllOmenPerStack", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Ultimate Nether King: "Ill Omen gains an additional effect: +2% additional damage taken": for each stack the
    // enemy has (the game's Help: "each stack of Ill Omen can gain additional Base Effects"). SkillDps sets the
    // average stacks, not a whole number, so the steps are thousandths of a stack.
    r.push_back(Rule{re(R"(^ill omen gains an additional effect: ?\+?([\d.]+)% additional damage taken$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()) / 1000.0);
                         mod.per = PerStat{.var = "ill omen stacks", .per = 0.001};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // "Changes the initially inflicted Affliction to 100" (Magmaskull).
    r.push_back(Rule{re(R"(^changes the initially inflicted affliction to (\d+)$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AfflictionInitial", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Cataclysm: "When the supported skill deals Damage Over Time, it inflicts 8 Affliction on the enemy. Effect
    // Cooldown: 1 s" (8 per cooldown, as Affliction per second) and "Affliction grants an additional 45.5% effect to the
    // supported skill" (additional Affliction Effect).
    r.push_back(Rule{re(R"(^when the supported skill deals damage over time, it inflicts (\d+(?:\.\d+)?) affliction on the enemy\. effect cooldown: ?([\d.]+) ?s\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AfflictionPerSecond", ModType::Base, std::stod(m[1].str()) / std::stod(m[2].str())));
                         return true;
                     }});
    // Cataclysm's card writes its even levels "+36%" and its odd ones "35.5%".
    r.push_back(Rule{re(R"(^affliction grants an additional \+?(\d+(?:\.\d+)?)% effect(?: to the supported skill)?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AfflictionEffect", ModType::Additional, std::stod(m[1].str())));
                         return true;
                     }});
    // Ishtar Chant of Conquest's letter: "+50% effect for Spell Aggression applied by the Follower". The follower gives
    // you Spell Aggression ("The Follower and allies have Spell Aggression"). ASSUMED: you have no other source.
    r.push_back(Rule{re(R"(^\+?([\d.]+)% effect for spell aggression applied by the follower$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("SpellAggressionEffect", ModType::Increased, std::stod(m[1].str())));
                         return true;
                     }});
    // The follower's Lightning Beam: "5% additional Spell Damage taken by enemies (multiplies) for each time this
    // skill hits recently. Stacks up to 2 time(s)". A follower debuff with no cooldown is always up (owner): full
    // stacks unless the Config sets "follower hits recently".
    r.push_back(Rule{re(R"(^\+?([\d.]+)% additional spell damage taken by enemies (?:\(multiplies\) )?for each time this skill hits recently\. stacks up to (\d+) times?(?:\(s\))?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
                         mod.requiredTags = bit(SkillTag::Spell);
                         mod.per = PerStat{"follower hits recently", 1.0, std::nullopt, true, std::stod(m[2].str())};
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // True Flame (core talent): "When an enemy is Ignited, 65% of the additional bonus to Damage Over Time taken from
    // Affliction is also applied to your Fire Hit Damage" (SkillDps).
    r.push_back(Rule{re(R"(^when an enemy is ignited, ([\d.]+)% of the additional bonus to damage over time taken from affliction is also applied to your fire hit damage$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         out.push_back(make("AfflictionToFireHit", ModType::Base, std::stod(m[1].str())));
                         return true;
                     }});
    // Depicted Ward Ring: "Triggers Lv. 20 Timid Curse upon dealing damage to enemies. Cooldown: 0.2 s". The loader
    // loads a triggered curse like a slotted one (group = the skill), renewed on its cooldown as hits come.
    // Evil Heart Armor: "Nearby enemies within 15 m are cursed by Lv. 20 Ominous": the same, the dummy always nearby.
    // Onslaughter's Dirge: "Enemies within 15m are cursed by Lv. 25 Timid Curse while you are wielding a Two-Handed
    // weapon" (owner, 2026-11-01: the dummy is always cursed, taking a curse slot).
    r.push_back(Rule{re(R"(^(?:nearby )?enemies within [\d.]+ ?m are cursed by lv\. (\d+) (.+?)(?: curse)?(?: while (.+))?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("TriggeredSkill", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         if (m[3].matched) mod.conditions.push_back({canonicalFlag(m[3].str())});
                         out.push_back(std::move(mod));
                         return true;
                     }});
    // Nether King's Divinity: "... when you or your Minions deal damage to enemies. Cooldown: 0.2 s" (the same).
    // Its cooldown renews the curse (its uptime, SkillDps.cpp curseUptime).
    r.push_back(Rule{re(R"(^triggers lv\. (\d+) (.+?)(?: curse)? (?:upon dealing|when you or your minions deal) damage to enemies(?:\. cooldown: ?([\d.]+) ?s)?\.?$)"),
                     [](const std::smatch& m, std::vector<Mod>& out, std::string&) {
                         Mod mod = make("TriggeredSkill", ModType::Base, std::stod(m[1].str()));
                         mod.group = m[2].str();
                         out.push_back(std::move(mod));
                         if (m[3].matched) {
                             Mod every = make("TriggeredSkillInterval", ModType::Base, std::stod(m[3].str()));
                             every.group = m[2].str();
                             out.push_back(std::move(every));
                         }
                         return true;
                     }});
}

} // namespace

namespace {

// Youga's The Ultimate One, the Stasis Vault branch (owner, 2026-11-10; docs/review/youga-ultimate-one-questions.md).
// Spacetime Dictator puts Stasis Vault in the second Active slot; while it is up (Config "stasis vault active", as Selves
// of All Realms), the Projectiles of a Clockwork Core skill Recall once at its edge (+1 a Jump with I Will Hunt You
// Down) and hit again on the way back, as returning ones do. Projectiles.cpp counts the Recalls.
TOB_NOINLINE void addYougaRules(std::vector<Rule>& r) {
    const auto youga = escapistRules(r);
    youga(R"(^spacetime dictator$)", [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("SpacetimeDictator", ModType::Flag, 1.0)); });
    youga(R"(^([+-]?[\d.]+)% additional damage for recalled projectiles$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("RecalledProjectileDamage", ModType::Additional, std::stod(m[1].str()))); });
    // Only the skill's own "+N Penetration" lines count, not Stasis Vault's "always Penetrate" (owner).
    youga(R"(^([+-]?[\d.]+)% additional damage for recalled projectiles for the skill supported by clockworkcore for every \+?([\d.]+) penetration it has, up to \+?([\d.]+)%$)",
          [](const std::smatch& m, std::vector<Mod>& out) {
              Mod mod = make("RecalledProjectileDamage", ModType::Additional, std::stod(m[1].str()));
              mod.requiredTags = bit(SkillTag::ClockworkCore);
              mod.per = PerStat{.var = "projectile penetrations", .per = std::stod(m[2].str()), .limit = std::stod(m[3].str())};
              out.push_back(std::move(mod));
          });
    youga(R"(^\+?(\d+) to max recall count for every \+?(\d+) jump the skills supported by clockworkcore have, up to \+?(\d+)$)",
          [](const std::smatch& m, std::vector<Mod>& out) {
              Mod mod = make("MaxRecallCount", ModType::Base, std::stod(m[1].str()));
              mod.requiredTags = bit(SkillTag::ClockworkCore);
              mod.per = PerStat{.var = "jumps", .per = std::stod(m[2].str()), .limit = std::stod(m[3].str())};
              out.push_back(std::move(mod));
          });
    // I Come to Claim My Due: stacks for each Recall, each set lasting 4 s on its own (the oldest refreshed at the cap);
    // tlidb's Centralization: +1% additional Clockwork Core Damage and +0.5% Projectile Speed a stack.
    youga(R"(^upon recall, projectiles grant (\d+) stack of centralization, up to (\d+) stack$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("CentralizationPerRecall", ModType::Base, std::stod(m[1].str())));
        out.push_back(make("MaxCentralization", ModType::Base, std::stod(m[2].str())));
        Mod damage = make("Damage", ModType::Additional, 1.0);
        damage.requiredTags = bit(SkillTag::ClockworkCore);
        damage.per = PerStat{.var = "centralization stacks", .per = 1.0};
        out.push_back(std::move(damage));
        Mod speed = make("ProjectileSpeed", ModType::Increased, 0.5);
        speed.per = PerStat{.var = "centralization stacks", .per = 1.0};
        out.push_back(std::move(speed));
    });

    // The Chains of Enslavement branch (owner, 2026-11-10). Spacetime Conqueror puts Supreme Descent, which links enemies
    // with Chains of Enslavement, in the third Active slot (tlidb hover: and -15% Movement Speed). On one dummy the
    // transferred damage is dealt to it again; SpacetimeIllusion.cpp works it out.
    youga(R"(^spacetime conqueror$)", [](const std::smatch&, std::vector<Mod>& out) {
        out.push_back(make("SpacetimeConqueror", ModType::Flag, 1.0));
        out.push_back(make("MovementSpeed", ModType::Increased, -15.0));
    });
    youga(R"(^\+?(\d+) to max link quantity for chains of enslavement$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ChainsMaxLinks", ModType::Base, std::stod(m[1].str()))); });
    youga(R"(^increases the transferred damage ratio of chains of enslavement to ([\d.]+)%$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ChainsTransferRatio", ModType::Base, std::stod(m[1].str()))); });
    // "The further the links are below the maximum, the more transferred damage, up to +500%": +100% a link below
    // the max of 6, so one linked dummy gets the whole +500% (owner).
    youga(R"(^the further the current chains of enslavement links are below the maximum limit, the more transferred damage is additionally increased, up to \+?([\d.]+)% additional ?ly$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ChainsTransferBonusCap", ModType::Base, std::stod(m[1].str()))); });
    // I Command All: the dummy is an Elite (owner), so every hit while it is linked gives Governance; tlidb's
    // Governance: +1% additional Clockwork Core Damage (and +2% Mobility Skill Cooldown Recovery Speed) a stack, 4 s.
    youga(R"(^gains (\d+) stack of governance upon defeating enemies linked by chains of enslavement or hitting elites linked by chains of enslavement, up to (\d+) stack$)",
          [](const std::smatch& m, std::vector<Mod>& out) {
              out.push_back(make("GovernancePerHit", ModType::Base, std::stod(m[1].str())));
              out.push_back(make("MaxGovernance", ModType::Base, std::stod(m[2].str())));
              Mod damage = make("Damage", ModType::Additional, 1.0);
              damage.requiredTags = bit(SkillTag::ClockworkCore);
              damage.per = PerStat{.var = "governance stacks", .per = 1.0};
              out.push_back(std::move(damage));
          });
}

// Erika's Lightning Shadow (owner, 2026-11-10; docs/review/erika-lightning-shadow-questions.md): Electrify is held at
// its max (3, + "Max Electrify Stacks"; Config "electrify stacks"). Feline Figure deals no damage; it fires once a
// fight unless Charging Equation keeps it firing, and Numbs the dummy whatever your skills deal (Ailments.cpp).
TOB_NOINLINE void addErikaRules(std::vector<Rule>& r) {
    const auto erika = escapistRules(r);
    erika(R"(^start moving or click a trait skill to gain 1 electrify stack for every [\d.]+ ?m of movement made within the next [\d.]+ ?s, up to (\d+) stack.*$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("ElectrifySource", ModType::Base, std::stod(m[1].str()))); });
    erika(R"(^\+?(\d+) to max electrify stacks$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MaxElectrify", ModType::Base, std::stod(m[1].str()))); });
    erika(R"(^\+?([\d.]+)% movement speed for every stack of electrify$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("MovementSpeed", ModType::Increased, std::stod(m[1].str()));
        mod.per = PerStat{.var = "electrify stacks", .per = 1.0};
        out.push_back(std::move(mod));
    });
    erika(R"(^when electrify is owned, triggers feline figure on up to \d+ enem.*$)",
          [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("FelineFigure", ModType::Flag, 1.0)); });
    erika(R"(^for every 1 stack of electrify, feline figure inflicts 1 stack of numbed on enemies within the area$)",
          [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("FelineFigureNumbs", ModType::Flag, 1.0)); });
    // Charging Equation (owner, 2026-11-10): fires every 1 s while any Full DPS skill Numbs; +5% additional Numbed Effect
    // a Numbed stack on the dummy, up to 10, for all your Numbed (one multiplier of 1.5 at 10 stacks).
    erika(R"(^feline figure is triggered when inflicting numbed on enemies\. cooldown for each enemy: [\d.]+ ?s$)",
          [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("FelineCharging", ModType::Flag, 1.0)); });
    erika(R"(^when feline figure inflicts numbed, for every stack of numbed enemies have, \+?([\d.]+)% additional numbed effect for erika\. stacks up to (\d+) times?.*$)",
          [](const std::smatch& m, std::vector<Mod>& out) {
              Mod mod = make("NumbedEffect", ModType::Additional, std::stod(m[1].str()));
              mod.per = PerStat{.var = "numbed stacks", .per = 1.0, .maxStacks = std::stod(m[2].str())};
              out.push_back(std::move(mod));
          });
    // Charging Tail (Memory Revival): Feline Figure crits at its own Spell crit chance (owner: 5% base, Spell and Lightning
    // tags); a crit makes the Numbed it inflicts in the next N s +X% more effective (its own stacks only, one more
    // multiplier on them; Ailments.cpp felineCritNumbed).
    erika(R"(^feline figure can now land critical strikes$)",
          [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("FelineCanCrit", ModType::Flag, 1.0)); });
    erika(R"(^when feline figure lands a critical strike, the effect of numbed inflicted within ([\d.]+) ?s by it is additionally increased by ([\d.]+)%$)",
          [](const std::smatch& m, std::vector<Mod>& out) {
              Mod mod = make("FelineCritNumbed", ModType::Base, std::stod(m[2].str()));
              mod.group = m[1].str();
              out.push_back(std::move(mod));
          });
    // Electroplated Motif: Feline Figure's stacks last 4 s, which counts when it alone Numbs (Ailments.cpp).
    erika(R"(^the duration of the numbed inflicted by feline figure is doubled$)",
          [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("FelineNumbedDuration", ModType::Flag, 1.0)); });
}

// Selena's Sing with the Tide (owner, 2026-11-10; docs/review/selena-sing-with-the-tide-questions.md): Bard unless
// Config "loud song". In Bard a non-Channeled Spell is cast by Bard Song's bubbles (Speed.cpp castRate); Channeled
// skills are cast as normal and lose 20%. Loud Song casts as normal, 20% slower.
TOB_NOINLINE void addSelenaRules(std::vector<Rule>& r) {
    const auto selena = escapistRules(r);
    selena(R"(^in the bard state, all non-instant and non-mobility skills will channel bard song instead\. bard song loses all channeled stacks after reaching max stacks and casts a bubble\..*$)",
           [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BardSong", ModType::Flag, 1.0)); });
    selena(R"(^in the bard state, it is possible to move while casting spell channeled skills, and ([+-]?[\d.]+)% additional channeled skill damage$)",
           [](const std::smatch& m, std::vector<Mod>& out) {
               Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
               mod.requiredTags = bit(SkillTag::Channeled);
               mod.conditions.push_back({"loud song", true});
               out.push_back(std::move(mod));
           });
    selena(R"(^in loud song form, ([+-]?[\d.]+)% additional attack and cast speed, [+-]?[\d.]+% additional movement speed, and ([+-]?[\d.]+)% additional tide effect$)",
           [](const std::smatch& m, std::vector<Mod>& out) {
               for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
                   Mod mod = make(stat, ModType::Additional, std::stod(m[1].str()));
                   mod.conditions.push_back({"loud song"});
                   out.push_back(std::move(mod));
               }
               Mod tide = make("TideEffect", ModType::Additional, std::stod(m[2].str()));
               tide.conditions.push_back({"loud song"});
               out.push_back(std::move(tide));
           });
    // The Tide (owner, answers 6-9): yours while on it ("on the tide", on unless set), the dummy's while it is ("enemy on
    // the tide"). Tide Effect scales what the Tide gives (its +15%, Wave Aria, Idyll of the Tide): "additional" lines
    // each multiply, the others add (ModDB::effectScale).
    const auto tide = [](Mod mod, bool enemy) {
        mod.conditions.push_back({"on the tide"});
        if (enemy) mod.conditions.push_back({"enemy on the tide"});
        mod.effectStat = "TideEffect";
        return mod;
    };
    selena(R"(^when contacting a tide, gains the following tide effect: ignore physical collisions with enemies and \+?([\d.]+)% additional damage for [\d.]+ ?s$)",
           [=](const std::smatch& m, std::vector<Mod>& out) {
               out.push_back(make("TideSource", ModType::Flag, 1.0));
               out.push_back(tide(make("Damage", ModType::Additional, std::stod(m[1].str())), false));
           });
    selena(R"(^tide grants an additional effect: \+?([\d.]+)% additional damage against enemies on the tide$)",
           [=](const std::smatch& m, std::vector<Mod>& out) { out.push_back(tide(make("Damage", ModType::Additional, std::stod(m[1].str())), true)); });
    // Idyll of the Tide: Config "idyll of the tide stacks" (ASSUMED: all 15 on a dummy; question 12).
    selena(R"(^tide grants the following additional effects: for every 1 m moved in the tide, ([\d.]+)% additional damage while in the tide\. stacks up to (\d+) times?.*$)",
           [=](const std::smatch& m, std::vector<Mod>& out) {
               Mod mod = tide(make("Damage", ModType::Additional, std::stod(m[1].str())), false);
               mod.per = PerStat{.var = "idyll of the tide stacks", .per = 1.0, .maxStacks = std::stod(m[2].str())};
               out.push_back(std::move(mod));
           });
    // The base trait's "+20% additional damage taken by enemies on the Tide": not a Tide effect, so not scaled (ASSUMED).
    selena(R"(^\+?([\d.]+)% additional damage taken by enemies on the tide$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
        mod.conditions.push_back({"enemy on the tide"});
        out.push_back(std::move(mod));
    });
    // Sea Foam Nocturne: +24% additional a "+1 max or min Channeled Stacks" line, 5 at most (ASSUMED: one additional
    // multiplier of 24% a step, not 1.24 a step); its bubble speed does nothing.
    selena(R"(^for every \+1 max or min channeled stacks, \+?[\d.]+% bubble flying speed and \+?([\d.]+)% additional tide effect\. stacks up to (\d+) times?$)",
           [](const std::smatch& m, std::vector<Mod>& out) {
               Mod mod = make("TideEffect", ModType::Additional, std::stod(m[1].str()));
               mod.per = PerStat{.var = "channeled stack bonuses", .per = 1.0, .maxSteps = std::stod(m[2].str())};
               out.push_back(std::move(mod));
           });
    selena(R"(^min channeled stacks takes effect twice on bard song$)",
           [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("BardMinTwice", ModType::Flag, 1.0)); });
    // Chantey of Sinking: +75% a second in Loud Song, 2 stacks held (owner: the rest of the fight, for now).
    selena(R"(^for every 1 s in the loud song state, \+?[\d.]+% tide area and \+?([\d.]+)% tide effect\. stacks up to (\d+) times?.*$)",
           [](const std::smatch& m, std::vector<Mod>& out) {
               Mod mod = make("TideEffect", ModType::Increased, std::stod(m[1].str()));
               mod.conditions.push_back({"loud song"});
               mod.per = PerStat{.var = "chantey of sinking stacks", .per = 1.0, .maxStacks = std::stod(m[2].str())};
               out.push_back(std::move(mod));
           });
    // Undersea Ballad: your Skill Area's increase as Tide Effect, up to +130% (Tides.cpp).
    selena(R"(^100% of the increase/decrease on skill area is also applied to tide effect, up to \+?([\d.]+)%$)",
           [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("UnderseaBallad", ModType::Base, std::stod(m[1].str()))); });
    selena(R"(^in the bard state, -?[\d.]+% tide duration and \+?([\d.]+)% additional tide effect$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("TideEffect", ModType::Additional, std::stod(m[1].str()));
        mod.conditions.push_back({"loud song", true});
        out.push_back(std::move(mod));
    });
}

// Gemma's Ice-Fire Fusion (owner, 2026-11-10; docs/review/gemma-traits-questions.md 8-12): Frostfire Rampage comes after
// N Fire or Cold casts, lasts 5 s (Skill Effect Duration and "Frostfire Rampage Duration"), has a 10 s cooldown from its
// start (Cooldown Recovery Speed and "Frostfire Rampage Cooldown Recovery Speed"). SkillDps blends a pass in it
// ("frostfire rampage") with one outside; Ice-Fire Radiance's falloff is the var "frostfire radiance" (% of it left).
TOB_NOINLINE void addFrostfireRules(std::vector<Rule>& r) {
    const auto gemma = escapistRules(r);
    constexpr DamageTypeMask kFireCold = bit(DamageType::Fire) | bit(DamageType::Cold);
    gemma(R"(^enters frostfire rampage after casting fire or cold skills (\d+) times?$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("FrostfireCasts", ModType::Base, std::stod(m[1].str()))); });
    gemma(R"(^frostfire rampage lasts for ([\d.]+) ?s and has a cooldown of ([\d.]+) ?s$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("FrostfireDuration", ModType::Base, std::stod(m[1].str())));
        out.push_back(make("FrostfireCooldown", ModType::Base, std::stod(m[2].str())));
    });
    gemma(R"(^([+-]?[\d.]+)% additional fire damage and cold damage during frostfire rampage$)", [=](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
        mod.damageTypes = kFireCold;
        mod.conditions.push_back({"frostfire rampage"});
        out.push_back(std::move(mod));
    });
    gemma(R"(^([+-]?[\d.]+)% additional cooldown recovery speed for frostfire rampage$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("FrostfireCooldownRecovery", ModType::Additional, std::stod(m[1].str())));
    });
    gemma(R"(^([+-]?[\d.]+)% frostfire rampage cooldown recovery speed$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("FrostfireCooldownRecovery", ModType::Increased, std::stod(m[1].str())));
    });
    gemma(R"(^([+-]?[\d.]+)% frostfire rampage duration$)", [](const std::smatch& m, std::vector<Mod>& out) {
        out.push_back(make("FrostfireDurationPct", ModType::Increased, std::stod(m[1].str())));
    });
    // Restless Ice-Fire: the Movement Speed does nothing for DPS.
    gemma(R"(^\+?([\d.]+)% elemental penetration and \+?[\d.]+% movement speed during frostfire rampage$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("Penetration", ModType::Base, std::stod(m[1].str()));
        mod.damageTypes = kElementalMask;
        mod.conditions.push_back({"frostfire rampage"});
        out.push_back(std::move(mod));
    });
    // Ice-Fire Radiance: full at Rampage's end, down to 0 over N s (owner: model the falloff).
    gemma(R"(^([+-]?[\d.]+)% additional fire damage and cold damage when frostfire rampage ends\. the effect gradually falls off to 0 within ([\d.]+) ?s\.?$)",
          [=](const std::smatch& m, std::vector<Mod>& out) {
              Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
              mod.damageTypes = kFireCold;
              mod.per = PerStat{.var = "frostfire radiance", .per = 100.0, .exact = true};
              out.push_back(std::move(mod));
              out.push_back(make("FrostfireRadianceSeconds", ModType::Base, std::stod(m[2].str())));
          });
    // Frostbitten Heart (owner, 2026-11-10; docs/review/gemma-frostbitten-heart-questions.md): the Artificial Moon's +10
    // is rating on the dummy like Blooming Frost Flower's (its Cold Pulse area does nothing on one dummy); Glacial Night's
    // Condensed Frost (EnemyDebuffs.cpp condensedFrost).
    gemma(R"(^\+?(\d+) max frostbite rating and \+?[\d.]+% additional cold pulse skill area$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("FrostbiteRating", ModType::Base, std::stod(m[1].str()))); });
    gemma(R"(^enemies are inflicted with condensed frost$)",
          [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("CondensedFrost", ModType::Flag, 1.0)); });
    gemma(R"(^([+-]?[\d.]+)% condensed frost effect$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("CondensedFrostEffect", ModType::Increased, std::stod(m[1].str()))); });
    // Ice to Blaze (owner: your Penetration lowers it further, "-X% Resistance" on the enemy does not).
    gemma(R"(^the fire resistance of frostbitten enemies is fixed at ([+-]?[\d.]+)%$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("EnemyResistanceFixed", ModType::Base, std::stod(m[1].str()));
        mod.damageTypes = bit(DamageType::Fire);
        mod.conditions.push_back({"frostbitten"});
        out.push_back(std::move(mod));
    });
}

// Gemma's Flame of Pleasure (owner, 2026-11-10; docs/review/gemma-traits-questions.md). Purgatory follows you, so the
// dummy is in it while it is up: lasts 5 s (+ "Purgatory Duration", times Skill Effect Duration), cooldown 8 s (Cooldown
// Recovery Speed), 1 charge (+ "Max Purgatory Charges" and "Max Charges"). SkillDps blends a pass inside it ("in
// purgatory") with one outside by its uptime.
TOB_NOINLINE void addGemmaRules(std::vector<Rule>& r) {
    const auto gemma = escapistRules(r);
    gemma(R"(^click the trait skill to unleash purgatory\.?$)",
          [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("PurgatorySource", ModType::Flag, 1.0)); });
    gemma(R"(^purgatory has an initial radius of [\d.]+ ?m, lasts for ([\d.]+) ?s, and has a cooldown of ([\d.]+) ?s$)",
          [](const std::smatch& m, std::vector<Mod>& out) {
              out.push_back(make("PurgatoryDuration", ModType::Base, std::stod(m[1].str())));
              out.push_back(make("PurgatoryCooldown", ModType::Base, std::stod(m[2].str())));
          });
    gemma(R"(^\+?(\d+) max purgatory charges$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("PurgatoryCharges", ModType::Base, std::stod(m[1].str()))); });
    gemma(R"(^\+?([\d.]+) ?s purgatory duration$)",
          [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("PurgatoryDuration", ModType::Base, std::stod(m[1].str()))); });
    // Purgatory "additionally increases the damage taken by enemies within" it (tlidb hover).
    gemma(R"(^([+-]?[\d.]+)% additional damage taken by enemies within the range of purgatory$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
        mod.conditions.push_back({"in purgatory"});
        out.push_back(std::move(mod));
    });
    gemma(R"(^converts 100% of physical damage taken by enemies within the range of purgatory to fire damage$)", [](const std::smatch&, std::vector<Mod>& out) {
        Mod mod = make("PhysicalTakenAsFire", ModType::Flag, 1.0);
        mod.conditions.push_back({"in purgatory"});
        out.push_back(std::move(mod));
    });
    // Infernal Damnation: whole seconds since the Purgatory was cast; the next one starts from 0 (owner).
    gemma(R"(^for every second purgatory is active, ([+-]?[\d.]+)% additional damage(?: and minion damage)? until purgatory is lost or a new purgatory is cast$)",
          [](const std::smatch& m, std::vector<Mod>& out) {
              for (const bool minion : {false, true}) {
                  Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
                  if (minion) mod.requiredTags = bit(SkillTag::Minion);
                  mod.conditions.push_back({"in purgatory"});
                  mod.per = PerStat{.var = "purgatory seconds", .per = 1.0, .exact = true};   // the time-weighted whole seconds
                  out.push_back(std::move(mod));
              }
          });
    // Banquet of Bliss: the dummy is Scorched while it is in Purgatory, the curse taking a slot as any other (owner).
    gemma(R"(^enemies within range of purgatory are cursed by lv\. (\d+) (.+?)(?: curse)?$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("TriggeredSkill", ModType::Base, std::stod(m[1].str()));
        mod.group = m[2].str();
        mod.conditions.push_back({"in purgatory"});
        out.push_back(std::move(mod));
    });
    // "-30% additional damage taken by enemies within 1 m": by Config "metres from the dummy" (owner; 4 m unless set).
    gemma(R"(^([+-]?[\d.]+)% additional damage taken by enemies within ([\d.]+) ?m$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("DamageTaken", ModType::Additional, std::stod(m[1].str()));
        mod.conditions.push_back({"", true, "metres from the dummy", std::stod(m[2].str()) + 1e-6});
        out.push_back(std::move(mod));
    });
    addFrostfireRules(r);
}

// Rosa, High Court Chariot (owner, 2026-11-10; docs/review/rosa-high-court-chariot-questions.md): the Holy Domain is up
// all fight with you and the dummy inside (Config "inside the holy domain"; on the Cold Start once 15 Murderous Intent
// are in, var "holy domain up"), and Murderous Intent sits at its max 100 (var "murderous intent"; HolyDomain.cpp).
void holyDomainCondition(Mod& mod) {
    mod.conditions.push_back({"inside the holy domain"});
    mod.conditions.push_back({"", false, "holy domain up", 1.0});
}

TOB_NOINLINE void addRosaRules(std::vector<Rule>& r) {
    const auto rosa = escapistRules(r);
    rosa(R"(^when having at least (\d+) murderous intent, you can cast the trait skill and consume \d+ murderous intent to create a holy domain.*$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("HolyDomainSource", ModType::Base, std::stod(m[1].str()))); });
    rosa(R"(^restores ([\d.]+) murderous intent per second$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MurderousIntentRegen", ModType::Base, std::stod(m[1].str()))); });
    rosa(R"(^while inside the holy domain, \+?([\d.]+)% additional damage$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
        holyDomainCondition(mod);
        out.push_back(std::move(mod));
    });
    // Unbreakable Stand: the dummy counts as 5 enemies (owner).
    rosa(R"(^\+?([\d.]+)% additional damage for each enemy in the holy domain, up to \+?([\d.]+)% additional damage$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             const double each = std::stod(m[1].str());
             Mod mod = make("Damage", ModType::Additional, each);
             mod.per = PerStat{.var = "enemy count", .per = 1.0, .maxSteps = std::stod(m[2].str()) / each};
             holyDomainCondition(mod);
             out.push_back(std::move(mod));
         });
    // Divine Intervention: one multiplier of its own, +58% at 100 Murderous Intent (owner).
    rosa(R"(^for every 1 murderous intent you currently have, ([\d.]+)% additional damage dealt to enemies in the holy domain and \+?([\d.]+)% murderous intent restoration$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
             mod.per = PerStat{.var = "murderous intent", .per = 1.0};
             holyDomainCondition(mod);
             out.push_back(std::move(mod));
             Mod rest = make("MurderousIntentRestoration", ModType::Increased, std::stod(m[2].str()));
             rest.per = PerStat{.var = "murderous intent", .per = 1.0};
             out.push_back(std::move(rest));
         });
    rosa(R"(^\+?([\d.]+)% murderous intent restoration for every 1% block ratio$)", [](const std::smatch& m, std::vector<Mod>& out) {
        Mod mod = make("MurderousIntentRestoration", ModType::Increased, std::stod(m[1].str()));
        mod.per = PerStat{.var = "block ratio", .per = 1.0, .exact = true};
        out.push_back(std::move(mod));
    });
    // Invulnerability: Block Ratio and its limit inside the Domain (Defences, Murderous Intent restoration).
    rosa(R"(^while inside the holy domain, \+?([\d.]+)% block ratio and block ratio upper limit$)", [](const std::smatch& m, std::vector<Mod>& out) {
        for (const char* stat : {"BlockRatio", "MaxBlockRatio"}) {
            Mod mod = make(stat, ModType::Base, std::stod(m[1].str()));
            holyDomainCondition(mod);
            out.push_back(std::move(mod));
        }
    });
    // Desperation (owner, 2026-11-10): channelling the Trait Skill to its max stacks (2, plus Max Channeled Stacks lines)
    // recasts the Domain and puts No Guard on all in it, once every 8 s to keep it up. No Guard: +10% additional damage
    // taken, +100% effect for each stack lost (the first 2 together +100%): 10% a stack lost. It is a debuff on the
    // dummy; on you it counts for Defences only. "+X% additional No Guard Effect" multiplies the whole (ModDB).
    rosa(R"(^trait skills can be continuously channeled\. during this time, the holy domain moves with the player, and no murderous intent is consumed while channeling\. max channeled stacks: (\d+)$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("DesperationStacks", ModType::Base, std::stod(m[1].str()))); });
    // (Preprocessing has taken "At max channeled stacks, " and the duration off by now.)
    rosa(R"(^(?:at max channeled stacks, )?loses all channeled stacks and casts holy domain again\. inflicts no guard on all units in the holy domain\. no guard lasts(?: for [\d.]+ ?s)?$)",
         [](const std::smatch&, std::vector<Mod>& out) {
             out.push_back(make("NoGuardSource", ModType::Flag, 1.0));
             Mod enemy = make("DamageTaken", ModType::Additional, 10.0);
             enemy.per = PerStat{.var = "no guard stacks lost", .per = 1.0};
             enemy.effectStat = "NoGuardEffect";
             holyDomainCondition(enemy);
             out.push_back(std::move(enemy));
             Mod you = make("IncomingDamage", ModType::Additional, 10.0);
             you.per = PerStat{.var = "no guard stacks lost", .per = 1.0};
             you.effectStat = "NoGuardEffectSelf";
             holyDomainCondition(you);
             out.push_back(std::move(you));
         });
    rosa(R"(^for every 1% block ratio, \+?([\d.]+)% additional no guard effect for enemies and ([+-]?[\d.]+)% additional no guard effect on you$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod enemy = make("NoGuardEffect", ModType::Additional, std::stod(m[1].str()));
             enemy.per = PerStat{.var = "block ratio", .per = 1.0, .exact = true};
             out.push_back(std::move(enemy));
             Mod you = make("NoGuardEffectSelf", ModType::Additional, std::stod(m[2].str()));
             you.per = PerStat{.var = "block ratio", .per = 1.0, .exact = true};
             out.push_back(std::move(you));
         });
    // Whirlwind Advance: tracked as Movement Speed while the Config says you entered or left the Domain in the last 8 s
    // (owner, 2026-11-10: track it; off by default, as you stay inside).
    rosa(R"(^\+?([\d.]+)% movement speed(?: for [\d.]+ ?s)? after entering or leaving the holy domain(?: for [\d.]+ ?s)?$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("MovementSpeed", ModType::Increased, std::stod(m[1].str()));
             mod.conditions.push_back({"entered or left the holy domain recently"});
             out.push_back(std::move(mod));
         });
    // Improvision: some self damage can be blocked (owner, 2026-11-10), so Config "improvision stacks" sets the stacks
    // (0 unless set; the dummy never hits you).
    rosa(R"(^when blocking in the holy domain, \+?([\d.]+)% additional damage(?: for [\d.]+ ?s)?, up to \+?([\d.]+)%$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             const double each = std::stod(m[1].str());
             Mod mod = make("Damage", ModType::Additional, each);
             mod.per = PerStat{.var = "improvision stacks", .per = 1.0, .maxSteps = std::stod(m[2].str()) / each};
             holyDomainCondition(mod);
             out.push_back(std::move(mod));
         });
    // Artificial Moon.
    rosa(R"(^for every (\d+) murderous intent you currently have, \+?([\d.]+)% holy domain radius and \+?([\d.]+)% attack and spell block chance$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             const double per = std::stod(m[1].str());
             Mod radius = make("HolyDomainRadius", ModType::Increased, std::stod(m[2].str()));
             radius.per = PerStat{.var = "murderous intent", .per = per};
             out.push_back(std::move(radius));
             for (const char* stat : {"AttackBlock", "SpellBlock"}) {
                 Mod mod = make(stat, ModType::Base, std::stod(m[3].str()));
                 mod.per = PerStat{.var = "murderous intent", .per = per};
                 out.push_back(std::move(mod));
             }
         });
}

// Moto, Charge Calling (owner, 2026-11-10; docs/review/moto-charge-calling-questions.md): held up all fight, the troops
// explode instead of fighting (load/Minions.cpp, Troops.cpp selfDestructRate).
TOB_NOINLINE void addChargeCallingRules(std::vector<Rule>& r) {
    const auto moto = escapistRules(r);
    moto(R"(^allows you to click the trait skill to gain charge calling\b.*$)",
         [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("ChargeCalling", ModType::Flag, 1.0)); });
    moto(R"(^during charge calling, synthetic troop minions summoned at a time \+(\d+) ?\..*$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("TroopsSummonedAtATime", ModType::Base, std::stod(m[1].str()))); });
    moto(R"(^\+?([\d.]+)% additional self-destruct damage triggered by self-destruct protocol$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("SelfDestructDamage", ModType::Additional, std::stod(m[1].str()))); });
    // Fuel War with War: the Main Summon Skill every 0.1 s, past Modularization Skills' cooldown.
    moto(R"(^triggers the main summon skill on the closest enemy within [\d.]+ ?m every ([\d.]+) ?s$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("FuelWarEvery", ModType::Base, std::stod(m[1].str()))); });
    moto(R"(^skills triggered this way ignore the cooldown of modularization skills$)",
         [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("IgnoreModuleCooldown", ModType::Flag, 1.0)); });
    // Mechanical Parts (owner, 2026-11-10): a chance on each Self-Destruct, picked up at once; each pick-up counts on its
    // own for 4 s ("recently"), so the stacks are the parts of the last 4 s (Troops.cpp selfDestructRate).
    moto(R"(^\+?([\d.]+)% chance for a synthetic troop minion to drop 1 mechanical part when it initiates self-destruct protocol\b.*$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("MechanicalPartChance", ModType::Base, std::stod(m[1].str()))); });
    // Unstoppable Wave: for every troop attack, Self-Destruct included.
    moto(R"(^\+?([\d.]+)% additional minion damage for each mechanical part picked up recently\. stacks up to (\d+) time.*$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
             mod.requiredTags = bit(SkillTag::Minion);
             mod.per = PerStat{.var = "mechanical parts picked up recently", .per = 1.0, .maxSteps = std::stod(m[2].str())};
             out.push_back(std::move(mod));
         });
    // Guerilla Tactics: on Self-Destruct alone. Its Charge Speed is read but not counted yet (seconds to explode open).
    moto(R"(^\+?([\d.]+)% additional self-destruct protocol charge speed and \+?([\d.]+)% additional self-destruct protocol damage for each mechanical part collected recently\. stacks up to (\d+) time.*$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             const PerStat per{.var = "mechanical parts picked up recently", .per = 1.0, .maxSteps = std::stod(m[3].str())};
             Mod speed = make("SelfDestructChargeSpeed", ModType::Additional, std::stod(m[1].str()));
             speed.per = per;
             out.push_back(std::move(speed));
             Mod damage = make("SelfDestructDamage", ModType::Additional, std::stod(m[2].str()));
             damage.per = per;
             out.push_back(std::move(damage));
         });
    // Heroic Sacrifice (owner, 2026-11-10): whole steps of the troop's Max Life and Energy Shield, no cap.
    moto(R"(^for every (\d+) max life and max energy shield a synthetic troop minion has, \+?([\d.]+)% additional damage for the self-destruct triggered by self-destruct protocol$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("SelfDestructDamage", ModType::Additional, std::stod(m[2].str()));
             mod.per = PerStat{.var = "synthetic troop max life and energy shield", .per = std::stod(m[1].str())};
             out.push_back(std::move(mod));
         });
    // Essential Speed: a share of the troop's Attack Speed bonuses as Self-Destruct Damage (Troops.cpp troopSkillMods).
    moto(R"(^([\d.]+)% of the bonus and additional bonus to minion attack speed is also applied to the bonus and additional bonus of self-destruct protocol damage$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("EssentialSpeed", ModType::Base, std::stod(m[1].str()))); });
    // Artificial Moon: up the share of the time a part came in the last 4 s.
    moto(R"(^\+?([\d.]+)% additional minion damage if any mechanical part is picked up recently\..*$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
             mod.requiredTags = bit(SkillTag::Minion);
             mod.per = PerStat{.var = "mechanical part recently uptime", .per = 1.0, .exact = true};
             out.push_back(std::move(mod));
         });
}

// Thea, Blasphemer (owner, 2026-11-10; docs/review/thea-traits-questions.md 1-6).
TOB_NOINLINE void addBlasphemerRules(std::vector<Rule>& r) {
    const auto thea = escapistRules(r);
    // The Trait Skill again on each Blessing gained: only how fast Desecration builds (the Dummy's Cold Start).
    thea(R"(^triggers the trait skill and ignores its cooldown when gaining any blessing(?:\. interval: ?([\d.]+) ?s)?$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             out.push_back(make("DesecrationOnBlessing", ModType::Base, m[1].matched ? std::stod(m[1].str()) : 0.3));
         });
    // Disgraced Minister: a lone Desecrated dummy has Sacrificial Pawn (+10% additional Erosion Damage taken, a Crowd
    // Control Effect).
    thea(R"(^when there are no other enemies within [\d.]+ ?m of the desecrated target, the target gains sacrificial pawn$)",
         [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("SacrificialPawn", ModType::Flag, 1.0)); });
    // Tarnished Sage: up all fight on the Desecrated dummy.
    thea(R"(^\+ ?([\d.]+)% attack and cast speed when dealing damage to a desecrated target(?:\. lasts [\d.]+ ?s)?(?:\. this effect cannot stack)?\.?$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
                 Mod mod = make(stat, ModType::Increased, std::stod(m[1].str()));
                 mod.conditions.push_back({"desecrated"});
                 out.push_back(std::move(mod));
             }
         });
    // Onset of Depravity: Mountain of Sins (-20% Erosion Resistance) while the Desecrated dummy is under crowd control;
    // its True Damage never shows on the dummy, so it is a prediction as Ill Omen's (IllOmen.cpp addDepravity).
    thea(R"(^when a desecrated target is under a crowd control effect, the target gains mountain of sins$)",
         [](const std::smatch&, std::vector<Mod>& out) { out.push_back(make("MountainOfSins", ModType::Flag, 1.0)); });
    thea(R"(^when inflicting desecration on an elite for the first time, deals true damage equal to ([\d.]+)% of max life$)",
         [](const std::smatch& m, std::vector<Mod>& out) { out.push_back(make("DepravityTrueDamage", ModType::Base, std::stod(m[1].str()))); });
}

} // namespace

// Thea, Incarnation of the Gods (owner, 2026-11-10; docs/review/thea-traits-questions.md 7-11).
// Rosa's Utmost Devotion (owner, 2026-11-11; docs/review/rosa-unsullied-blade-questions.md 1-5), read whole: Rosa.cpp's
// Mercury cycle reads them.
void addRosaRawRules(std::vector<Rule>& r) {
    const auto rosa = escapistRules(r);
    // "For every 1000 Max Mana you have, +10% Max Mercury Pts, up to +200%": whole 1000s of Unsealed Max Mana.
    rosa(R"(^for every (\d+) max mana you have, \+?([\d.]+)% max mercury pts, up to \+?([\d.]+)%$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("MaxMercuryPtsPerMana", ModType::Base, std::stod(m[2].str()));
             mod.group = m[1].str() + "|" + m[3].str();
             out.push_back(std::move(mod));
         });
    // "Mana can be consumed via methods other than Mystic Mercury. Gains 10% Mercury Pts for every 3000 Mana consumed":
    // 10% of Max Mercury Pts for each whole 3000 Mana spent, Mystic Mercury's and the skills' costs alike.
    rosa(R"(^mana can be consumed via methods other than mystic mercury\. gains ([\d.]+)% mercury pts for every (\d+) mana consumed$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("MercuryPtsFromMana", ModType::Base, std::stod(m[1].str()));
             mod.group = m[2].str();
             out.push_back(std::move(mod));
         });
    // Unsullied Blade at level 5: "While Realm of Mercury exists, +2% additional Attack Speed for every Mercury Baptism cast,
    // lasts for 8 s, up to 4 stack(s) (multiplies)" (Rosa.cpp baptismSpeed). Group "<seconds>|<stacks>".
    rosa(R"(^while realm of mercury exists, \+?([\d.]+)% additional attack speed for every mercury baptism cast, lasts for ([\d.]+) ?s, up to (\d+) stacks?(?:\(s\))? \(multiplies\)$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("BaptismAttackSpeed", ModType::Base, std::stod(m[1].str()));
             mod.group = m[2].str() + "|" + m[3].str();
             out.push_back(std::move(mod));
         });
    // "0.08% additional Elemental Damage for every Mercury Pt you have": one multiplier, by the Pts held (Config
    // "mercury pts"; the cycle's average, stepped on the Dummy).
    rosa(R"(^([\d.]+)% additional elemental damage for every mercury pts? you have$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
             mod.damageTypes = bit(DamageType::Fire) | bit(DamageType::Cold) | bit(DamageType::Lightning);
             mod.per = PerStat{.var = "mercury pts", .per = 1.0, .exact = true};
             out.push_back(std::move(mod));
         });
}

// Read whole before preprocessing (ModParserRaw.cpp), which would split the thresholds and drop Incarnation's numbers.
void addTheaRawRules(std::vector<Rule>& r) {
    const auto thea = escapistRules(r);
    // Prophecy of Revelation's talents read whole (owner, 2026-11-10): "for each stack of Max Focus Blessing" is the max
    // stacks; "while having at least 10 stack(s) of Tenacity Blessing" a threshold.
    const auto perMaxFocus = [](Mod mod, const std::smatch& m, int cap) {
        mod.per = PerStat{.var = "max focus blessing", .per = 1.0, .maxSteps = std::stod(m[cap].str())};
        return mod;
    };
    // Prophet: "+4 Max Frostbite Rating per stack of Max Focus Blessing", the rating applied (as "+N to Max Frostbite Rating").
    thea(R"(^\+?(\d+) max frostbite rating per stack of max focus blessing\. stacks up to (\d+) times?(?:\(s\))?$)",
         [perMaxFocus](const std::smatch& m, std::vector<Mod>& out) {
             out.push_back(perMaxFocus(make("FrostbiteRating", ModType::Base, std::stod(m[1].str())), m, 2));
         });
    thea(R"(^\+?(\d+) critical strike rating against frostbitten enemies for each stack of max focus blessing\. stacks up to (\d+) times?(?:\(s\))?$)",
         [perMaxFocus](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = perMaxFocus(make("CritRating", ModType::Base, std::stod(m[1].str())), m, 2);
             mod.conditions.push_back({"frostbitten"});
             out.push_back(std::move(mod));
         });
    // The Brave: "100% of Attack Block Chance bonuses also applies to Spell Block Chance while having at least 10 stack(s)
    // of Tenacity Blessing" (Defence.cpp).
    thea(R"(^([\d.]+)% of attack block chance bonuses also applies to spell block chance while having at least (\d+) stacks?(?:\(s\))? of tenacity blessing$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("AttackBlockToSpell", ModType::Base, std::stod(m[1].str()));
             mod.conditions.push_back({"", false, "tenacity blessing", std::stod(m[2].str())});
             out.push_back(std::move(mod));
         });
    // Marksman: "+12% Armor DMG Mitigation Penetration for Projectile Skills if Agility Blessing was consumed recently".
    thea(R"(^\+?([\d.]+)% armor dmg mitigation penetration for projectile skills if (focus|agility|tenacity) blessing was consumed recently$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("ArmorPenetration", ModType::Base, std::stod(m[1].str()));
             mod.requiredTags = bit(SkillTag::Projectile);
             mod.conditions.push_back({m[2].str() + " blessing consumed recently"});
             out.push_back(std::move(mod));
         });
    // "+5% Max Block Ratio while having at least 10 stack(s) of Tenacity Blessing" (block ratio is tracked for defences).
    thea(R"(^\+?([\d.]+)% max block ratio while having at least (\d+) stacks?(?:\(s\))? of tenacity blessing$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("MaxBlockRatio", ModType::Base, std::stod(m[1].str()));
             mod.conditions.push_back({"", false, "tenacity blessing", std::stod(m[2].str())});
             out.push_back(std::move(mod));
         });
    // Tenacious Divinity: +38% at 6-9 Tenacity; from 10, +11% a Tenacity stack (one multiplier, up to 17) against an
    // enemy at Low Life only (the dummy is not, unless something deems it so).
    thea(R"(^when tenacity blessing is at least at (\d+) stacks?(?:\(s\))?, \+?([\d.]+)% additional damage\. when tenacity blessing is at least at (\d+) stacks?(?:\(s\))?, this effect becomes: deals \+?([\d.]+)% additional damage to enemies at low life for every stack of tenacity blessing\. stacks up to (\d+) times?(?:\(s\))?$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             const double low = std::stod(m[1].str()), high = std::stod(m[3].str());
             Mod flat = make("Damage", ModType::Additional, std::stod(m[2].str()));
             flat.conditions.push_back({"", false, "tenacity blessing", low});
             flat.conditions.push_back({"", true, "tenacity blessing", high});
             out.push_back(std::move(flat));
             Mod each = make("Damage", ModType::Additional, std::stod(m[4].str()));
             each.per = PerStat{.var = "tenacity blessing", .per = 1.0, .maxSteps = std::stod(m[5].str())};
             each.conditions.push_back({"", false, "tenacity blessing", high});
             each.conditions.push_back({"enemy at low life"});
             out.push_back(std::move(each));
         });
    // Agile Godhood: +34% additional Attack and Cast Speed at 6-9 Agility; from 10, +4% additional damage an Agility stack
    // (up to 17) while you are at Low Life.
    thea(R"(^when agility blessing is at least at (\d+) stacks?(?:\(s\))?, \+?([\d.]+)% additional attack and cast speed\. when agility blessing is at least at (\d+) stacks?(?:\(s\))?, this effect becomes: when at low life, \+?([\d.]+)% additional damage for every stack of agility blessing\. stacks up to (\d+) times?(?:\(s\))?$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             const double low = std::stod(m[1].str()), high = std::stod(m[3].str());
             for (const char* stat : {"AttackSpeed", "CastSpeed"}) {
                 Mod speed = make(stat, ModType::Additional, std::stod(m[2].str()));
                 speed.conditions.push_back({"", false, "agility blessing", low});
                 speed.conditions.push_back({"", true, "agility blessing", high});
                 out.push_back(std::move(speed));
             }
             Mod each = make("Damage", ModType::Additional, std::stod(m[4].str()));
             each.per = PerStat{.var = "agility blessing", .per = 1.0, .maxSteps = std::stod(m[5].str())};
             each.conditions.push_back({"", false, "agility blessing", high});
             each.conditions.push_back({"low life"});
             out.push_back(std::move(each));
         });
    // Incarnation: the dummy at Low Life 6.5 s of every 10 s (Skill Effect Duration and Cooldown Recovery Speed count;
    // SkillDps.cpp incarnationBlend).
    thea(R"(^upon inflicting damage, deem this enemy to be at low life for ([\d.]+) ?s\. this effect's cooldown for the same enemy: ([\d.]+) ?s$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("IncarnationLowLife", ModType::Base, std::stod(m[1].str()));
             mod.group = m[2].str();
             out.push_back(std::move(mod));
         });
    // Prophecy of Revelation: all three Blessings needed (the condition reader kept only the last one).
    thea(R"(^\+?([\d.]+)% additional damage while having tenacity blessing, agility blessing,? and focus blessing$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("Damage", ModType::Additional, std::stod(m[1].str()));
             for (const char* f : {"tenacity blessing active", "agility blessing active", "focus blessing active"}) mod.conditions.push_back({f});
             out.push_back(std::move(mod));
         });
    // Prophecy of Shelter (owner, 2026-11-10): Defences only, while the two counts are equal; one multiplier.
    thea(R"(^\+?([\d.]+)% additional defense per stack of tenacity blessing when the number of tenacity blessing stacks equals the number of focus blessing stacks$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             for (const char* stat : {"Armor", "Evasion", "MaxEnergyShield"}) {
                 Mod mod = make(stat, ModType::Additional, std::stod(m[1].str()));
                 mod.per = PerStat{.var = "tenacity blessing", .per = 1.0};
                 mod.group = "prophecy of shelter";
                 mod.conditions.push_back({"tenacity equals focus blessing"});
                 out.push_back(std::move(mod));
             }
         });
    // Divine Realm Power: Movement Speed, tracked.
    thea(R"(^when defeating an enemy outside the divine realm while the divine realm is active, \+?([\d.]+)% movement speed for [\d.]+ ?s\. stacks up to (\d+) times?(?:\(s\))?$)",
         [](const std::smatch& m, std::vector<Mod>& out) {
             Mod mod = make("MovementSpeed", ModType::Increased, std::stod(m[1].str()));
             mod.per = PerStat{.var = "divine realm movement stacks", .per = 1.0, .maxSteps = std::stod(m[2].str())};
             out.push_back(std::move(mod));
         });
}

void addHeroLineRules(std::vector<Rule>& r) {
    addYougaRules(r);
    addGemmaRules(r);
    addSelenaRules(r);
    addErikaRules(r);
    addRosaRules(r);
    addChargeCallingRules(r);
    addBlasphemerRules(r);
    addEscapistAndDivineshotRules(r);
    addVendettaAndRehanRules(r);
    addSupportAndSentryRules(r);
}

} // namespace tob::parser
