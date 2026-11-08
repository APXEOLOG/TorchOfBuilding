#include "FollowerEditor.h"
#include "HoverStyle.h"
#include "CraftBoard.h"
#include "GameImages.h"
#include "GearView.h"
#include "SkillBoard.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <functional>
#include <memory>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

// A skill whose lines grant a stacking buff; the number of stacks to calculate with is set on that skill (owner).
bool grantsAmplification(const QStringList& lines) {
    return std::any_of(lines.begin(), lines.end(), [](const QString& l) { return l.contains("stack of Projectile Amplification"); });
}

const nlohmann::json* letterOf(const nlohmann::json& follower, const nlohmann::json& followers) {
    const auto l = follower.value("letter", nlohmann::json::object());
    if (!l.is_object() || l.empty()) return nullptr;
    for (const auto& f : followers["letters"])
        if (f.value("title", "") == l.value("title", "") && f.value("rarity", "") == l.value("rarity", "") &&
            f.value("slots", 0) == l.value("slots", 0))
            return &f;
    return nullptr;
}

const nlohmann::json* card(const nlohmann::json& skills, const std::string& name) {
    return !name.empty() && skills.contains(name) ? &skills[name] : nullptr;
}

bool isPlaceholder(const std::string& line) { return line.find("Support Skill") != std::string::npos && line[0] == '<'; }

// A Tartarus card's own lines (its first description block) and its number of support slots.
QStringList skillLines(const nlohmann::json& c) {
    QStringList out;
    const auto desc = c.value("description", nlohmann::json::array());
    if (!desc.empty())
        for (const auto& l : desc[0])
            if (!isPlaceholder(l.get<std::string>())) out << qs(l.get<std::string>());
    return out;
}

int supportSlots(const nlohmann::json& c) {
    int n = 0;
    for (const auto& block : c.value("description", nlohmann::json::array()))
        if (!block.empty() && isPlaceholder(block[0].get<std::string>())) ++n;
    return std::min(n, 2);   // a drop has at most 2 random supports; an equipped skill's 3rd mod is tempered (owner)
}

// A skill's mod pools (follower_mods.json, owner): "drop" holds the random supports a drop comes with, "temper"
// the mods an equipped skill can be tempered with (these never drop).
const nlohmann::json& pool(const nlohmann::json& followers, const std::string& skill, const char* which) {
    static const nlohmann::json empty = nlohmann::json::array();
    if (!followers["mods"].contains(skill) || !followers["mods"][skill].contains(which)) return empty;
    return followers["mods"][skill][which];
}

const nlohmann::json* poolMod(const nlohmann::json& followers, const std::string& skill, const std::string& mod, const char* which) {
    for (const auto& m : pool(followers, skill, which))
        if (m.value("name", "") == mod) return &m;
    return nullptr;
}

// Owner: lines that mention allies reach the player, and so do debuffs the follower puts on enemies.
bool reachesPlayer(const QString& line) {
    const QString l = line.toLower();
    static const QRegularExpression you("\\byou\\b");
    if (l.contains("allies") || l.contains("ally") || you.match(l).hasMatch()) return true;
    // A debuff on enemies, an Infiltration the follower inflicts (Blazing Meteor), or a buff it gives ("Spell Aggression
    // applied by the Follower").
    if (l.contains("infiltration") && l.contains("inflict")) return true;
    if (l.contains("applied by the follower")) return true;
    return l.contains("enem") && (l.contains("taken") || l.contains("inflict") || l.contains("take "));
}

// A follower skill's seconds between uses: the card's Cooldown with its mods' "+X% (additional) Cooldown Recovery
// Speed for this skill" and "+Xs Cooldown for this skill" (0 = no cooldown).
double cooldownSeconds(const nlohmann::json& card, const QStringList& modLines) {
    static const QRegularExpression number("(\\d+(?:\\.\\d+)?)");
    double cooldown = number.match(qs(card.value("stats", nlohmann::json::object()).value("Cooldown", ""))).captured(1).toDouble();
    if (cooldown <= 0.0) return 0.0;
    static const QRegularExpression recoveryMod("([+-]\\d+(?:\\.\\d+)?)% (additional )?Cooldown Recovery Speed for this skill",
                                                QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression extraCooldown("([+-]\\d+(?:\\.\\d+)?) ?s Cooldown for this skill", QRegularExpression::CaseInsensitiveOption);
    double recInc = 0.0, recMore = 1.0;
    for (const QString& l : modLines) {
        if (const auto m = recoveryMod.match(l); m.hasMatch())
            m.captured(2).isEmpty() ? void(recInc += m.captured(1).toDouble()) : void(recMore *= 1.0 + m.captured(1).toDouble() / 100.0);
        if (const auto m = extraCooldown.match(l); m.hasMatch()) cooldown += m.captured(1).toDouble();
    }
    const double recovery = (1.0 + recInc / 100.0) * recMore;
    return cooldown > 0.0 && recovery > 0.0 ? cooldown / recovery : 0.0;
}

} // namespace

double FollowerEditor::skillUptime(const nlohmann::json& card, const QStringList& modLines) {
    double duration = 0.0;
    static const QRegularExpression lasts("\\b(?:lasts|for) (\\d+(?:\\.\\d+)?) ?s\\b", QRegularExpression::CaseInsensitiveOption);
    for (const QString& l : skillLines(card))
        if (const auto m = lasts.match(l); m.hasMatch()) {
            duration = m.captured(1).toDouble();
            break;
        }
    // A skill that lasts ("Lasts 4s") and buffs "for 4 s when this skill deals damage" keeps renewing the buff while it
    // deals damage, so the buff is up for the skill's duration plus its own (owner, 2026-11-01: Black Hole III, 4 s
    // every 6 s, is up all the time). ASSUMED: "Duration for this skill" lengthens the skill, not the buff.
    static const QRegularExpression skillLasts("\\blasts (\\d+(?:\\.\\d+)?) ?s\\b", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression onDamage("\\bfor (\\d+(?:\\.\\d+)?) ?s when this skill deals damage\\b",
                                             QRegularExpression::CaseInsensitiveOption);
    double lasting = 0.0, renewed = 0.0;
    for (const QString& l : skillLines(card)) {
        if (const auto m = skillLasts.match(l); m.hasMatch() && lasting == 0.0) lasting = m.captured(1).toDouble();
        if (const auto m = onDamage.match(l); m.hasMatch() && renewed == 0.0) renewed = m.captured(1).toDouble();
    }
    if (lasting > 0.0 && renewed > 0.0) duration = lasting;
    const double cycle = cooldownSeconds(card, modLines);
    if (cycle <= 0.0 || duration <= 0.0) return 1.0;
    static const QRegularExpression durationMod("([+-]\\d+(?:\\.\\d+)?)% (additional )?Duration for this skill",
                                                QRegularExpression::CaseInsensitiveOption);
    double durInc = 0.0, durMore = 1.0;
    for (const QString& l : modLines)
        if (const auto m = durationMod.match(l); m.hasMatch())
            m.captured(2).isEmpty() ? void(durInc += m.captured(1).toDouble()) : void(durMore *= 1.0 + m.captured(1).toDouble() / 100.0);
    duration *= (1.0 + durInc / 100.0) * durMore;
    if (lasting > 0.0 && renewed > 0.0) duration += renewed;
    return std::clamp(duration / cycle, 0.0, 1.0);
}

namespace {

bool hasTag(const nlohmann::json& card, const char* tag) {
    const auto tags = card.value("tags", nlohmann::json::array());
    return std::find(tags.begin(), tags.end(), tag) != tags.end();
}

// A Slash-Strike follower skill's Steep Strike chance: its lines' "+50% Steep Strike Chance for this skill".
double steepChance(const nlohmann::json& card, const QStringList& lines) {
    if (!hasTag(card, "Slash-Strike")) return 0.0;
    static const QRegularExpression chance(R"(^\+?(\d+(?:\.\d+)?)% Steep Strike Chance(?: for this skill)?$)",
                                           QRegularExpression::CaseInsensitiveOption);
    double pct = 0.0;
    for (const QString& l : lines)
        if (const auto m = chance.match(l.trimmed()); m.hasMatch()) pct += m.captured(1).toDouble();
    return std::clamp(pct / 100.0, 0.0, 1.0);
}

// Each follower skill's lines (its card's and its mods', "<skill> / <mod>" sources), in skill order.
std::vector<std::pair<QString, QStringList>> linesBySkill(const std::vector<FollowerEditor::Candidate>& candidates) {
    std::vector<std::pair<QString, QStringList>> out;
    for (const FollowerEditor::Candidate& c : candidates) {
        const QString skill = c.source.section(" / ", 0, 0);
        if (out.empty() || out.back().first != skill) out.push_back({skill, {}});
        out.back().second << c.text;
    }
    return out;
}

// A follower skill's speed from its own lines (owner, 2026-11-01: the 5 attacks / 3 casts a second are without
// supports): "+100% additional Attack and Cast Speed for this skill" (Instant Judgment) multiplies it. ASSUMED: a plain
// "+50% Attack and Cast Speed for this skill" multiplies it too (the base speed's own bonuses are not known).
double speedFactor(bool attack, const QStringList& lines) {
    static const QRegularExpression speed(R"(^\+?(\d+(?:\.\d+)?)% (additional )?(Attack and Cast|Attack|Cast) Speed for this skill$)",
                                          QRegularExpression::CaseInsensitiveOption);
    double factor = 1.0;
    for (const QString& l : lines)
        if (const auto m = speed.match(l.trimmed()); m.hasMatch()) {
            const QString kind = m.captured(3).toLower();
            if (kind == "attack and cast" || (kind == "attack") == attack) factor *= 1.0 + m.captured(1).toDouble() / 100.0;
        }
    return factor;
}

// Each follower skill's uses per second (owner, 2026-11-01): a skill with a cooldown is used as soon as it is off it,
// and the others take turns, one use each, in the time left. One use takes 1/5 s for an Attack, 1/3 s otherwise,
// shortened by the skill's own speed lines.
std::map<QString, double> useRates(const std::vector<std::pair<QString, QStringList>>& bySkill, const nlohmann::json& skills) {
    std::map<QString, double> out;
    double busy = 0.0, turn = 0.0;
    QStringList alternating;
    for (const auto& [skill, lines] : bySkill) {
        const nlohmann::json* c = card(skills, skill.toStdString());
        if (!c) continue;
        const bool attack = hasTag(*c, "Attack");
        const double useTime =
            1.0 / ((attack ? FollowerEditor::kAttacksPerSecond : FollowerEditor::kCastsPerSecond) * speedFactor(attack, lines));
        if (const double cd = cooldownSeconds(*c, lines); cd > 0.0) {
            out[skill] = 1.0 / std::max(cd, useTime);
            busy += out[skill] * useTime;
        } else {
            alternating << skill;
            turn += useTime;
        }
    }
    for (const QString& skill : alternating) out[skill] = std::max(0.0, 1.0 - busy) / turn;
    return out;
}

} // namespace

std::vector<FollowerEditor::Candidate> FollowerEditor::candidates(const nlohmann::json& f, const nlohmann::json& followers,
                                                                  const nlohmann::json& skills) {
    std::vector<Candidate> out;
    const nlohmann::json* letter = letterOf(f, followers);
    if (!letter) return out;
    const QString title = qs(letter->value("title", ""));
    for (const auto& l : (*letter)["lines"]) out.push_back({title, qs(l.get<std::string>()), reachesPlayer(qs(l.get<std::string>()))});
    nlohmann::json list = nlohmann::json::array();
    list.push_back(f.value("innate", nlohmann::json::object()));
    for (const auto& s : f.value("skills", nlohmann::json::array())) list.push_back(s);
    for (const auto& s : list) {
        if (!s.is_object()) continue;
        const nlohmann::json* c = card(skills, s.value("name", ""));
        if (!c) continue;
        const QString skill = qs(s.value("name", ""));
        const std::size_t first = out.size();
        for (const QString& l : skillLines(*c)) out.push_back({skill, l, reachesPlayer(l)});
        nlohmann::json mods = s.value("supports", nlohmann::json::array());
        const bool hasTempered = !s.value("tempered", "").empty();
        if (hasTempered) mods.push_back(s.value("tempered", ""));
        QStringList modLines;
        for (std::size_t i = 0; i < mods.size(); ++i) {
            const std::string mod = mods[i].is_string() ? mods[i].get<std::string>() : "";
            const bool tempered = hasTempered && i + 1 == mods.size();
            if (const nlohmann::json* m = poolMod(followers, s.value("name", ""), mod, tempered ? "temper" : "drop"))
                for (const auto& l : (*m)["lines"]) {
                    modLines << qs(l.get<std::string>());
                    out.push_back({skill + " / " + qs(mod) + (tempered ? " (tempered)" : ""), qs(l.get<std::string>()),
                                   reachesPlayer(qs(l.get<std::string>()))});
                }
        }
        // The skill's lines and its mods' lines are up while its buff or debuff is.
        const double uptime = skillUptime(*c, modLines);
        for (std::size_t i = first; i < out.size(); ++i) out[i].uptime = uptime;
    }
    // A buff "for N s when this skill launches a Steep Strike" is up while one came in the last N s:
    // 1 - (1 - chance)^(uses in N s), each use its own chance.
    const auto bySkill = linesBySkill(out);
    const auto rates = useRates(bySkill, skills);
    static const QRegularExpression onSteep(R"(for (\d+(?:\.\d+)?) ?s when this skill launches a Steep Strike$)",
                                            QRegularExpression::CaseInsensitiveOption);
    for (Candidate& cand : out) {
        const auto m = onSteep.match(cand.text);
        const QString skill = cand.source.section(" / ", 0, 0);
        const nlohmann::json* c = m.hasMatch() && rates.contains(skill) ? card(skills, skill.toStdString()) : nullptr;
        if (!c) continue;
        const auto lines = std::find_if(bySkill.begin(), bySkill.end(), [&](const auto& s) { return s.first == skill; })->second;
        cand.uptime = 1.0 - std::pow(1.0 - steepChance(*c, lines), rates.at(skill) * m.captured(1).toDouble());
    }
    return out;
}

FollowerEditor::SlashCounts FollowerEditor::slashCounts(const nlohmann::json& f, const nlohmann::json& followers,
                                                        const nlohmann::json& skills) {
    SlashCounts out;
    const auto bySkill = linesBySkill(candidates(f, followers, skills));
    const auto rates = useRates(bySkill, skills);
    for (const auto& [skill, lines] : bySkill) {
        const nlohmann::json* c = card(skills, skill.toStdString());
        if (!c || !rates.contains(skill) || !hasTag(*c, "Slash-Strike")) continue;
        const double chance = steepChance(*c, lines);
        out.steepsRecently += rates.at(skill) * chance * 4.0;
        if (std::any_of(lines.begin(), lines.end(), [](const QString& l) { return l.contains("Sweep Slash launched by this skill recently"); }))
            out.sweepsRecently += rates.at(skill) * (1.0 - chance) * 4.0;
    }
    return out;
}

// What the follower's letter, skills, supports and tempering make it do to enemies and allies (owner): an
// ailment it applies ("+100% Ignite Chance for this skill", "Inflicts Numbed when ...") and Projectile
// Amplification stacks. Each with the sources that give it.
FollowerEditor::Effects FollowerEditor::effects(const nlohmann::json& f, const nlohmann::json& followers,
                                                const nlohmann::json& skills) {
    Effects out;
    static const QRegularExpression chance("\\+100% (Ignite|Trauma|Wilt) Chance", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression inflicts("\\binflict(?:s|ing)? (?:\\d+ stack\\(s\\) of )?(Ignite|Trauma|Wilt|Numbed|Frostbite|Freeze)\\b",
                                             QRegularExpression::CaseInsensitiveOption);
    for (const Candidate& c : candidates(f, followers, skills)) {
        for (const QRegularExpression* re : {&chance, &inflicts}) {
            auto it = re->globalMatch(c.text);
            while (it.hasNext()) {
                QString name = it.next().captured(1).toLower();
                name[0] = name[0].toUpper();
                if (!out.ailments[name].contains(c.source)) out.ailments[name] << c.source;
            }
        }
    }
    // Projectile Amplification: the stacks set on the skill that grants it.
    nlohmann::json list = f.value("skills", nlohmann::json::array());
    list.insert(list.begin(), f.value("innate", nlohmann::json::object()));
    for (const auto& s : list) {
        const nlohmann::json* c = s.is_object() ? card(skills, s.value("name", "")) : nullptr;
        if (!c || !grantsAmplification(skillLines(*c))) continue;
        out.amplificationStacks = std::max(out.amplificationStacks, s.value("stacks", 0));
        out.amplificationSources << qs(s.value("name", ""));
    }
    return out;
}

void FollowerEditor::writeLines(nlohmann::json& build, const nlohmann::json& followers, const nlohmann::json& skills) {
    if (!build.contains("follower") || !build["follower"].is_object()) return;
    nlohmann::json& f = build["follower"];
    // With a letter, ailments and amplification come from the follower's mods; older files keep theirs.
    if (letterOf(f, followers)) {
        const Effects e = effects(f, followers, skills);
        nlohmann::json ailments = nlohmann::json::array();
        for (auto it = e.ailments.begin(); it != e.ailments.end(); ++it) ailments.push_back(it.key().toStdString());
        f["ailments"] = ailments;
        if (e.amplificationStacks > 0) f["projectile_amplification_stacks"] = e.amplificationStacks;
        else f.erase("projectile_amplification_stacks");
        // The follower's own Max Spell Burst (its letter, skills, supports and tempering: "+2 Max Spell Burst"), for the
        // Mystic Spread stacks its Arcane Circle grants. ASSUMED: every source counts for the follower as a whole.
        static const QRegularExpression maxBurst(R"(^\+(\d+) Max Spell Burst$)", QRegularExpression::CaseInsensitiveOption);
        int burst = 0;
        for (const Candidate& c : candidates(f, followers, skills))
            if (const auto m = maxBurst.match(c.text); m.hasMatch()) burst += m.captured(1).toInt();
        if (burst > 0) f["max_spell_burst"] = burst;
        else f.erase("max_spell_burst");
        const SlashCounts slash = slashCounts(f, followers, skills);
        if (slash.steepsRecently > 0.0) f["steep_strikes_recently"] = slash.steepsRecently;
        else f.erase("steep_strikes_recently");
        if (slash.sweepsRecently > 0.0) f["sweep_slashes_recently"] = slash.sweepsRecently;
        else f.erase("sweep_slashes_recently");
    }
    nlohmann::json lines = nlohmann::json::array();
    const auto choices = f.value("line_choices", nlohmann::json::object());
    for (const Candidate& c : candidates(f, followers, skills)) {
        const std::string key = (c.source + "|" + c.text).toStdString();
        if (!(choices.contains(key) ? choices[key].get<bool>() : c.preset)) continue;
        if (c.uptime < 1.0) lines.push_back({{"text", c.text.toStdString()}, {"uptime", c.uptime}});
        else lines.push_back(c.text.toStdString());
    }
    for (const auto& l : f.value("custom_lines", nlohmann::json::array())) lines.push_back(l);
    f["player_lines"] = lines;
}

QStringList FollowerEditor::problems(const nlohmann::json& build, const nlohmann::json& followers, const nlohmann::json& skills) {
    QStringList out;
    const auto f = build.value("follower", nlohmann::json::object());
    const nlohmann::json* letter = letterOf(f, followers);
    if (!letter) return out;
    const std::string type = letter->value("type", "");
    const auto equipped = f.value("skills", nlohmann::json::array());
    int count = 0;
    for (const auto& s : equipped) {
        if (!s.is_object() || s.value("name", "").empty()) continue;
        ++count;
        const nlohmann::json* c = card(skills, s.value("name", ""));
        const auto tags = c ? c->value("tags", nlohmann::json::array()) : nlohmann::json::array();
        if (std::find(tags.begin(), tags.end(), type) == tags.end())
            out << QString("%1 is not a %2 skill").arg(qs(s.value("name", "")), qs(type));
    }
    if (count > letter->value("slots", 0))
        out << QString("%1 skills equipped, the letter has %2 Active Skill Slot(s)").arg(count).arg(letter->value("slots", 0));
    return out;
}

namespace {

bool isTartarus(const std::string& n) { return n.rfind("Tartarus:", 0) == 0 || n.rfind("Origin Tartarus:", 0) == 0; }
bool isOrigin(const std::string& n) { return n.rfind("Origin Tartarus:", 0) == 0; }

// A skill hex's frame: red for an Origin Tartarus skill, gold for the others (owner's screenshots, 2026-10-31).
QColor hexColour(const std::string& n) { return isOrigin(n) ? QColor(176, 52, 46) : QColor(196, 132, 44); }

// Follower tile colours by rarity. ASSUMED (not seen in game yet): as the Gear tab's, Normal grey, Magic teal, Rare
// purple, Legendary orange, ULT red.
QString tileRarity(const std::string& r) {
    return r == "Magic" ? "magic" : r == "Rare" ? "rare" : r == "Legendary" ? "legendary" : r == "ULT" ? "vorax" : "base";
}

QString rarityName(const std::string& r) { return r == "ULT" ? QString("Ultimate") : qs(r); }

// A named (ULT) letter's follower by its title, the others by type: "Witch Rat Follower".
QString letterName(const nlohmann::json& l) {
    return l.value("rarity", "") == "ULT" ? qs(l.value("title", "")) : qs(l.value("type", "")) + " Follower";
}

QString slotsText(int count) {
    return count == 0 ? QString("no Skill Slot") : QString("%1 Skill Slot%2").arg(count).arg(count == 1 ? "" : "s");
}

// The Tartarus panel's categories: the game's first, then any other tag the skills have (not the follower types).
QStringList tartarusCategories(const nlohmann::json& skills) {
    QStringList out = {"All", "Origin", "Attack", "Spell", "Mobility", "Physical", "Cold", "Fire", "Lightning", "Erosion"};
    QStringList more;
    for (const auto& c : skills) {
        if (!isTartarus(c.value("name", ""))) continue;
        for (const auto& t : c.value("tags", nlohmann::json::array())) {
            const QString tag = qs(t.get<std::string>());
            if (!out.contains(tag) && !more.contains(tag) && tag != "Lone Wolf" && tag != "Mammoth" && tag != "Witch Rat" &&
                tag != "Lion Queen")
                more << tag;
        }
    }
    more.sort();
    return out + more;
}

void clearLayout(QLayout* layout, int keep = 0) {
    while (layout->count() > keep) {
        QLayoutItem* item = layout->takeAt(0);
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();   // one may be the button whose click led here
        }
        delete item;
    }
}

QLabel* styled(const QString& text, const QString& style, double scale = 1.0) {
    auto* l = new QLabel(text);
    l->setStyleSheet(style);
    if (scale != 1.0) {
        QFont f = l->font();
        f.setPointSizeF(f.pointSizeF() * scale);
        l->setFont(f);
    }
    return l;
}

} // namespace

// The Follower tab as the game's follower page (owner's screenshots, 2026-10-31): the follower's picture on the left;
// on the right "Follower" and its name, "Lv.89 | Legendary | Witch Rat", the letter's own affixes, the Initial Skill
// and the Skill Slots as hexes (hover: the skill's card). Change Follower picks the follower and its Initial Skill,
// which then stays (owner). A Skill Slot opens the Tartarus panel in the picture's place: categories, the skills as
// hexes (greyed with the reason), and the slot's supports and tempered mod. The affixes that reach you have their own
// window.
FollowerEditor::FollowerEditor(const nlohmann::json& followers, const nlohmann::json& skills, QWidget* parent)
    : QWidget(parent), followers_(followers), skills_(skills) {
    auto* outer = new QVBoxLayout(this);
    warnings_ = new QLabel;
    warnings_->setWordWrap(true);
    warnings_->setStyleSheet("color: #e05555");
    outer->addWidget(warnings_);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    page_ = content;
    content->setObjectName("followerPage");   // its colours follow the follower's rarity (see refresh)
    auto* columns = new QHBoxLayout(content);
    columns->setSpacing(18);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    // The Tartarus panel, in the picture's place while a slot is open.
    auto* panel = new QFrame;
    panel_ = panel;
    panel->setObjectName("tartarus");
    panel->setStyleSheet("#tartarus { background: rgba(18, 18, 20, 235); border: 1px solid #4a4030; }");
    panel->setFixedWidth(540);
    auto* panelLayout = new QVBoxLayout(panel);
    auto* titleRow = new QHBoxLayout;
    panelTitle_ = styled({}, "color: #ece5dc;", 1.3);
    titleRow->addWidget(panelTitle_, 1);
    auto* close = new QPushButton(QString::fromUtf8("✕"));
    close->setFixedSize(30, 30);
    close->setToolTip("Close");
    connect(close, &QPushButton::clicked, this, [this] { openSlot(-1); });
    titleRow->addWidget(close);
    panelLayout->addLayout(titleRow);
    gridArea_ = new QWidget;
    auto* gridColumn = new QVBoxLayout(gridArea_);
    gridColumn->setContentsMargins(0, 0, 0, 0);
    tartarusSearch_ = new QLineEdit;
    tartarusSearch_->setPlaceholderText("Search Tartarus skills by name, tag or affix");
    tartarusSearch_->setClearButtonEnabled(true);
    connect(tartarusSearch_, &QLineEdit::textChanged, this, [this] {
        if (!updating_) refreshPanel();
    });
    gridColumn->addWidget(tartarusSearch_);
    auto* gridRow = new QHBoxLayout;
    gridColumn->addLayout(gridRow, 1);
    categories_ = new QListWidget;
    categories_->setFixedWidth(116);
    categories_->setStyleSheet("QListWidget { background: transparent; border: none; }"
                               "QListWidget::item { padding: 7px; margin: 2px; border: 1px solid #3a3a3a; background: #26262a;"
                               " color: #ddd; }"
                               "QListWidget::item:selected { background: #5a4a2a; color: white; border: 1px solid #c99a4a; }");
    categories_->addItems(tartarusCategories(skills_));
    categories_->setCurrentRow(0);
    connect(categories_, &QListWidget::currentTextChanged, this, [this](const QString& text) {
        if (updating_ || text.isEmpty()) return;
        category_ = text;
        refreshPanel();
    });
    gridRow->addWidget(categories_);
    auto* gridScroll = new QScrollArea;
    gridScroll->setWidgetResizable(true);
    gridScroll->setFrameShape(QFrame::NoFrame);
    gridScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    gridHolder_ = new QWidget;
    grid_ = new QGridLayout(gridHolder_);
    grid_->setSpacing(6);
    gridScroll->setWidget(gridHolder_);
    gridScroll->viewport()->setStyleSheet("background: transparent;");   // not the scrollbar
    gridScroll->setMinimumHeight(290);
    gridRow->addWidget(gridScroll, 1);
    panelLayout->addWidget(gridArea_, 1);
    panelNote_ = styled(QString::fromUtf8("⚠ Max 1 Origin Tartarus Skill"), "color: #ddd;");
    panelLayout->addWidget(panelNote_);
    remove_ = new QPushButton("Remove");
    remove_->setStyleSheet("QPushButton { background: #d9a733; color: #1b1916; padding: 5px 22px; }");
    connect(remove_, &QPushButton::clicked, this, [this] { QTimer::singleShot(0, this, [this] { equip({}); }); });
    panelLayout->addWidget(remove_, 0, Qt::AlignRight);
    modTabs_ = new QTabBar;
    modTabs_->setExpanding(true);
    connect(modTabs_, &QTabBar::currentChanged, this, [this](int i) {
        if (updating_ || i < 0) return;
        modTab_ = modTabs_->tabData(i).toInt();
        refreshPanel();
    });
    panelLayout->addWidget(modTabs_);
    auto* modScroll = new QScrollArea;
    modScroll->setWidgetResizable(true);
    modScroll->setFrameShape(QFrame::NoFrame);
    modScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* modHolder = new QWidget;
    modRows_ = new QVBoxLayout(modHolder);
    modRows_->setSpacing(6);
    modRows_->setContentsMargins(0, 0, 6, 0);
    modRows_->addStretch();
    modScroll->setWidget(modHolder);
    modScroll->viewport()->setStyleSheet("background: transparent;");   // not the scrollbar
    modScroll->setMinimumHeight(220);
    panelLayout->addWidget(modScroll, 1);
    auto* stackRow = new QHBoxLayout;
    stacksLabel_ = styled("Projectile Amplification stacks", "color: #ddd;");
    stacks_ = new QSpinBox;
    stacks_->setRange(0, 200);
    stackRow->addWidget(stacksLabel_);
    stackRow->addWidget(stacks_);
    stackRow->addStretch();
    panelLayout->addLayout(stackRow);
    connect(stacks_, &QSpinBox::valueChanged, this, [this](int v) {
        if (updating_ || !build_ || slot_ < 0) return;
        nlohmann::json e = skillAt(slot_);
        if (v > 0) e["stacks"] = v;
        else e.erase("stacks");
        setSkillAt(slot_, e);
        apply();
    });
    panel->hide();
    columns->addWidget(panel);

    portrait_ = new QLabel;
    portrait_->setFixedSize(300, 340);
    portrait_->setAlignment(Qt::AlignCenter);
    columns->addWidget(portrait_, 0, Qt::AlignTop);

    // The follower's page.
    auto* info = new QVBoxLayout;
    // Change Follower above the name, big enough to find (owner, 2026-10-31).
    auto* change = new QPushButton("Change Follower");
    stylePrimaryButton(change);
    connect(change, &QPushButton::clicked, this, &FollowerEditor::changeFollower);
    info->addWidget(change, 0, Qt::AlignLeft);
    info->addSpacing(8);
    auto* plate = new QFrame;
    plate_ = plate;
    plate->setObjectName("plate");
    auto* plateLayout = new QVBoxLayout(plate);
    plateLayout->setSpacing(0);
    plateLayout->addWidget(styled("Follower", "color: #cfc6b8; background: transparent;", 1.4));
    name_ = styled({}, {}, 1.6);
    plateLayout->addWidget(name_);
    info->addWidget(plate);
    // Rarity and type; no level, which changes nothing here (owner, 2026-10-31).
    info_ = styled({}, "color: #ece5dc;", 1.15);
    info->addWidget(info_);
    letterLines_ = styled({}, "color: #a39a8c;", 1.1);
    letterLines_->setWordWrap(true);
    info->addWidget(letterLines_);
    info->addSpacing(24);
    auto* skillRow = new QHBoxLayout;
    skillRow->setSpacing(26);
    const QString headStyle = "color: #f2efe9; padding: 2px 8px; background: qlineargradient(x1:0, y1:0, x2:1, y2:0, "
                              "stop:0 rgba(170, 130, 60, 200), stop:1 rgba(170, 130, 60, 0));";
    for (int k = 0; k < kSkills; ++k) {
        hex_[k] = new HexButton(78, true);
        hex_[k]->setOnDark(true);
        hex_[k]->setCheckable(true);
        hex_[k]->setProperty("slot", k);
        hex_[k]->installEventFilter(this);
        connect(hex_[k], &HexButton::clicked, this, [this, k] { openSlot(slot_ == k ? -1 : k); });
    }
    auto* initialColumn = new QVBoxLayout;
    initialHead_ = styled("Initial Skill", headStyle, 1.1);
    initialColumn->addWidget(initialHead_, 0, Qt::AlignLeft);
    initialColumn->addWidget(hex_[0], 0, Qt::AlignLeft);
    skillRow->addLayout(initialColumn);
    auto* slotColumn = new QVBoxLayout;
    slotHead_ = styled("Skill Slot", headStyle, 1.1);
    slotColumn->addWidget(slotHead_, 0, Qt::AlignLeft);
    auto* slotHexes = new QHBoxLayout;
    slotHexes->setSpacing(16);
    slotHexes->addWidget(hex_[1]);
    slotHexes->addWidget(hex_[2]);
    slotHexes->addStretch();
    slotColumn->addLayout(slotHexes);
    skillRow->addLayout(slotColumn);
    skillRow->addStretch();
    info->addLayout(skillRow);
    info->addSpacing(16);
    reachButton_ = new QPushButton;
    connect(reachButton_, &QPushButton::clicked, this, [this] {
        reachDialog_->show();
        reachDialog_->raise();
    });
    info->addWidget(reachButton_, 0, Qt::AlignLeft);
    effects_ = new QLabel;
    effects_->setWordWrap(true);
    effects_->setTextFormat(Qt::RichText);
    effects_->setStyleSheet("color: #cfc6b8;");
    info->addWidget(effects_);
    info->addStretch(1);
    columns->addLayout(info, 1);

    // The hover card.
    auto* cardFrame = new QFrame(this, Qt::ToolTip | Qt::FramelessWindowHint);
    card_ = cardFrame;
    cardFrame->setObjectName("followerCard");
    roundHoverCard(cardFrame);
    cardFrame->setFixedWidth(360);
    new QVBoxLayout(cardFrame);
    cardFrame->hide();

    // Affixes that reach you, in their own window.
    reachDialog_ = new QDialog(this);
    reachDialog_->setWindowTitle("Affixes that reach you");
    reachDialog_->resize(760, 640);
    auto* reach = new QVBoxLayout(reachDialog_);
    reach->addWidget(new QLabel("<b>Affixes that reach you</b> (ticked: mentions allies or debuffs enemies)"));
    lines_ = new QListWidget;
    lines_->setWordWrap(true);
    reach->addWidget(lines_, 2);
    connect(lines_, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (updating_ || !build_) return;
        follower()["line_choices"][item->data(Qt::UserRole).toString().toStdString()] = item->checkState() == Qt::Checked;
        apply();
    });
    reach->addWidget(new QLabel("Extra affixes on you, one per row, as shown in game"));
    custom_ = new QPlainTextEdit;
    reach->addWidget(custom_, 1);
    connect(custom_, &QPlainTextEdit::textChanged, this, [this] {
        if (updating_ || !build_) return;
        nlohmann::json custom = nlohmann::json::array();
        for (const QString& l : custom_->toPlainText().split('\n'))
            if (!l.trimmed().isEmpty()) custom.push_back(l.trimmed().toStdString());
        follower()["custom_lines"] = custom;
        apply();
    });
}

nlohmann::json& FollowerEditor::follower() { return (*build_)["follower"]; }

nlohmann::json FollowerEditor::skillAt(int slot) const {
    if (!build_ || !build_->contains("follower")) return nlohmann::json::object();
    const nlohmann::json& f = (*build_)["follower"];
    if (slot == 0) return f.value("innate", nlohmann::json::object());
    const auto list = f.value("skills", nlohmann::json::array());
    return slot - 1 < static_cast<int>(list.size()) && list[slot - 1].is_object() ? list[slot - 1] : nlohmann::json::object();
}

void FollowerEditor::setSkillAt(int slot, const nlohmann::json& entry) {
    nlohmann::json& f = follower();
    if (slot == 0) {
        f["innate"] = entry;
        return;
    }
    if (!f.contains("skills") || !f["skills"].is_array()) f["skills"] = nlohmann::json::array();
    while (static_cast<int>(f["skills"].size()) < slot) f["skills"].push_back({{"name", ""}});
    f["skills"][slot - 1] = entry;
}

void FollowerEditor::setBuild(nlohmann::json* build, bool keepView) {
    build_ = build;
    if (!build_) return;
    nlohmann::json& f = follower();
    if (!f.is_object()) f = nlohmann::json::object();
    // Older build files: the follower's player_lines are kept as written.
    if (!f.contains("letter") && !f.contains("custom_lines")) f["custom_lines"] = f.value("player_lines", nlohmann::json::array());
    if (!keepView) slot_ = -1;
    finish();
    refresh();
}

void FollowerEditor::refresh() {
    if (!build_) return;
    const bool wasUpdating = updating_;
    updating_ = true;
    const nlohmann::json& f = follower();
    const nlohmann::json* letter = letterOf(f, followers_);
    const std::string type = letter ? letter->value("type", "") : "";
    const int slotCount = letter ? letter->value("slots", 0) : 0;

    const QPixmap face = letter ? followerImage(type) : QPixmap();
    if (face.isNull()) portrait_->setText(letter ? qs(type) : QString("No follower"));
    else portrait_->setPixmap(face.scaled(portrait_->size() - QSize(20, 20), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    name_->setText(letter ? letterName(*letter) : QString("No follower"));
    // The page in the follower's rarity colour (owner, 2026-10-31), as its tile: Normal grey, Magic teal, Rare purple,
    // Legendary gold, Ultimate red. Gold without a follower.
    struct Theme {
        const char *accent, *glow, *top, *bottom, *name;
    };
    const std::string rarity = letter ? letter->value("rarity", "") : "Legendary";
    const Theme theme = rarity == "Normal"  ? Theme{"#9a9a9a", "140, 140, 140", "#1a1a1a", "#2c2c2c", "#e2e2e2"}
                        : rarity == "Magic" ? Theme{"#3fb0c0", "47, 143, 156", "#111b1d", "#163a40", "#9fe4ee"}
                        : rarity == "Rare"  ? Theme{"#a07ad8", "122, 85, 180", "#17131e", "#2e2244", "#cdb6f4"}
                        : rarity == "ULT"   ? Theme{"#d0504a", "168, 48, 42", "#1c1313", "#3c1714", "#ff9a86"}
                                            : Theme{"#c99a4a", "150, 110, 50", "#1b1916", "#2e2414", "#f0d9a8"};
    page_->setStyleSheet(QString("#followerPage { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 %1, stop:1 %2); }")
                             .arg(theme.top, theme.bottom));
    plate_->setStyleSheet(QString("#plate { border-left: 3px solid %1; background: qlineargradient(x1:0, y1:0, x2:1, y2:0, "
                                  "stop:0 rgba(%2, 150), stop:1 rgba(%2, 0)); }")
                              .arg(theme.accent, theme.glow));
    portrait_->setStyleSheet(QString("QLabel { color: #a39a8c; border: 1px solid %1; background: qradialgradient(cx:0.5, cy:0.45, "
                                     "radius:0.75, fx:0.5, fy:0.45, stop:0 rgba(%2, 200), stop:1 %3); }")
                                 .arg(theme.accent, theme.glow, theme.top));
    name_->setStyleSheet(QString("color: %1; background: transparent;").arg(theme.name));
    info_->setText(letter ? QString("%1  |  %2").arg(rarityName(letter->value("rarity", "")), qs(type))
                          : QString("Custom affixes only: see Affixes that reach you"));
    QStringList letterText;
    if (letter)
        for (const auto& l : (*letter)["lines"]) letterText << qs(l.get<std::string>());
    letterLines_->setText(letterText.join("\n"));
    letterLines_->setVisible(!letterText.isEmpty());
    initialHead_->setVisible(letter != nullptr);
    slotHead_->setVisible(letter && slotCount > 0);
    for (int k = 0; k < kSkills; ++k) {
        const bool open = letter && (k == 0 || k <= slotCount);
        hex_[k]->setVisible(open);
        const std::string name = skillAt(k).value("name", "");
        hex_[k]->setSkill(qs(name), hexColour(name), followerSkillImage(name));
        hex_[k]->setChecked(k == slot_);
    }

    lines_->clear();
    const auto choices = f.value("line_choices", nlohmann::json::object());
    int ticked = 0, total = 0;
    for (const Candidate& c : candidates(f, followers_, skills_)) {
        const QString key = c.source + "|" + c.text;
        const QString up = c.uptime < 1.0 ? QString("   (up %1% of the time)").arg(std::round(c.uptime * 1000.0) / 10.0) : QString();
        auto* item = new QListWidgetItem(QString("%1   [%2]%3").arg(c.text, c.source, up));
        item->setData(Qt::UserRole, key);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        const bool on = choices.contains(key.toStdString()) ? choices[key.toStdString()].get<bool>() : c.preset;
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        lines_->addItem(item);
        ticked += on;
        ++total;
    }
    QStringList custom;
    for (const auto& l : f.value("custom_lines", nlohmann::json::array())) custom << qs(l.get<std::string>());
    if (custom_->toPlainText() != custom.join('\n')) custom_->setPlainText(custom.join('\n'));
    reachButton_->setText(QString("Affixes that reach you (%1 of %2 ticked%3)...")
                              .arg(ticked)
                              .arg(total)
                              .arg(custom.isEmpty() ? QString() : QString(", %1 extra").arg(custom.size())));
    QStringList shown;
    if (letter) {
        const Effects e = effects(f, followers_, skills_);
        for (auto it = e.ailments.begin(); it != e.ailments.end(); ++it)
            shown << QString("<b>%1</b>: %2").arg(it.key(), it.value().join(", ").toHtmlEscaped());
        if (e.amplificationStacks > 0)
            shown << QString("<b>Projectile Amplification</b>: %1 stacks: %2")
                         .arg(e.amplificationStacks)
                         .arg(e.amplificationSources.join(", ").toHtmlEscaped());
    } else {
        // An older build file's follower: what it was saved with.
        for (const auto& a : f.value("ailments", nlohmann::json::array())) shown << "<b>" + qs(a.get<std::string>()) + "</b>: as saved";
        if (f.contains("projectile_amplification_stacks"))
            shown << QString("<b>Projectile Amplification</b>: %1 stacks, as saved").arg(f.value("projectile_amplification_stacks", 0));
    }
    effects_->setText("<b>On enemies and allies</b><br>" + (shown.isEmpty() ? QString("No ailments or Projectile Amplification.")
                                                                            : shown.join("<br>")));
    refreshPanel();
    updating_ = wasUpdating;
}

// Why the open slot cannot take this skill: another type's, already equipped, or a second Origin Tartarus skill.
QString FollowerEditor::whyNot(int slot, const nlohmann::json& c) const {
    const nlohmann::json* letter = build_ ? letterOf((*build_)["follower"], followers_) : nullptr;
    if (!letter) return "No follower";
    const std::string type = letter->value("type", "");
    const auto tags = c.value("tags", nlohmann::json::array());
    if (std::find(tags.begin(), tags.end(), type) == tags.end()) return QString("Not a %1 skill").arg(qs(type));
    const std::string name = c.value("name", "");
    for (int k = 0; k < kSkills; ++k)
        if (k != slot && skillAt(k).value("name", "") == name) return "Already equipped";
    if (isOrigin(name))
        for (int k = 1; k < kSkills; ++k)
            if (k != slot && isOrigin(skillAt(k).value("name", ""))) return "Max 1 Origin Tartarus Skill";
    return {};
}

std::vector<FollowerEditor::Choice> FollowerEditor::tartarusChoices() const {
    std::vector<Choice> out;
    if (slot_ <= 0) return out;
    for (const auto& c : skills_) {
        const std::string name = c.value("name", "");
        if (!isTartarus(name)) continue;
        const auto tags = c.value("tags", nlohmann::json::array());
        if (category_ == "Origin" ? !isOrigin(name)
                                  : category_ != "All" && std::find(tags.begin(), tags.end(), category_.toStdString()) == tags.end())
            continue;
        // The search: the skill's name, tags or affixes.
        if (const QString needle = tartarusSearch_->text().trimmed(); !needle.isEmpty()) {
            QStringList text = skillLines(c);
            text << qs(name);
            for (const auto& t : tags) text << qs(t.get<std::string>());
            if (!text.join(' ').contains(needle, Qt::CaseInsensitive)) continue;
        }
        out.push_back({qs(name), whyNot(slot_, c)});
    }
    // The ones this follower can take first, Origin Tartarus skills leading, as the game's grid.
    std::stable_sort(out.begin(), out.end(), [](const Choice& a, const Choice& b) {
        const bool ua = !a.why.startsWith("Not a"), ub = !b.why.startsWith("Not a");
        if (ua != ub) return ua;
        const bool oa = a.name.startsWith("Origin"), ob = b.name.startsWith("Origin");
        if (oa != ob) return oa;
        return a.name < b.name;
    });
    return out;
}

void FollowerEditor::refreshPanel() {
    const nlohmann::json* letter = build_ ? letterOf(follower(), followers_) : nullptr;
    const bool open = letter && slot_ >= 0 && hex_[slot_]->isVisibleTo(this);
    panel_->setVisible(open);
    portrait_->setVisible(!open);
    if (!open) return;
    const bool wasUpdating = updating_;
    updating_ = true;
    const nlohmann::json entry = skillAt(slot_);
    const std::string name = entry.value("name", "");
    const nlohmann::json* c = card(skills_, name);
    panelTitle_->setText(slot_ == 0 ? QString("Initial Skill: %1").arg(qs(name)) : QString("Tartarus"));
    gridArea_->setVisible(slot_ > 0);
    panelNote_->setVisible(slot_ > 0);
    remove_->setVisible(slot_ > 0 && !name.empty());

    // The skills as hexes. The Initial Skill stays (owner): its panel shows only its supports.
    clearLayout(grid_);
    if (slot_ > 0) {
        if (QList<QListWidgetItem*> found = categories_->findItems(category_, Qt::MatchExactly); !found.isEmpty())
            categories_->setCurrentItem(found.first());
        int i = 0;
        for (const Choice& choice : tartarusChoices()) {
            const std::string skill = choice.name.toStdString();
            auto* hex = new HexButton(60, false);
            hex->setSkill(choice.name, hexColour(skill), followerSkillImage(skill));
            hex->setFixedSize(hex->sizeHint());
            hex->setCheckable(true);
            hex->setChecked(skill == name);
            hex->setProperty("skill", choice.name);
            hex->installEventFilter(this);
            if (!choice.why.isEmpty() && skill != name) {
                auto* fade = new QGraphicsOpacityEffect(hex);
                fade->setOpacity(0.35);
                hex->setGraphicsEffect(fade);
            }
            const QString why = choice.why;
            connect(hex, &HexButton::clicked, this, [this, hex, skill, why] {
                if (why.isEmpty()) QTimer::singleShot(0, this, [this, skill] { equip(qs(skill)); });
                else hex->setChecked(false);
            });
            grid_->addWidget(hex, i / 5, i % 5);
            ++i;
        }
        // Spare room below and to the right, so the hexes keep their size at the top left.
        for (int r = 0; r <= i / 5 + 1; ++r) grid_->setRowStretch(r, r == i / 5 + 1 ? 1 : 0);
        grid_->setColumnStretch(5, 1);
        const QSize cell = HexButton(60, false).sizeHint() + QSize(grid_->spacing(), grid_->spacing());
        gridHolder_->setMinimumSize(cell.width() * 5, cell.height() * ((i + 4) / 5) + 12);
    }

    // The slot's supports (drops, T1) and, for a Skill Slot, its tempered mod (T0; owner's screenshots).
    const int supportCount = c ? supportSlots(*c) : 0;
    std::vector<std::pair<QString, int>> tabs;
    for (int s = 0; s < supportCount; ++s) tabs.emplace_back(QString("Support %1").arg(s + 1), s);
    if (c && slot_ > 0) tabs.emplace_back("Tempered", 2);
    bool same = modTabs_->count() == static_cast<int>(tabs.size());
    for (int i = 0; same && i < modTabs_->count(); ++i) same = modTabs_->tabText(i) == tabs[i].first;
    if (!same) {
        while (modTabs_->count() > 0) modTabs_->removeTab(0);
        for (const auto& [label, which] : tabs) modTabs_->setTabData(modTabs_->addTab(label), which);
    }
    int tab = 0;
    for (int i = 0; i < modTabs_->count(); ++i)
        if (modTabs_->tabData(i).toInt() == modTab_) tab = i;
    if (modTabs_->count() > 0) {
        modTabs_->setCurrentIndex(tab);
        modTab_ = modTabs_->tabData(tab).toInt();
    }
    modTabs_->setVisible(!tabs.empty());
    clearLayout(modRows_, 1);
    if (!tabs.empty()) {
        const int which = modTab_;
        const auto supports = entry.value("supports", nlohmann::json::array());
        auto supportAt = [&](int i) {
            return i < static_cast<int>(supports.size()) && supports[i].is_string() ? supports[i].get<std::string>() : std::string();
        };
        const std::string current = which == 2 ? entry.value("tempered", "") : supportAt(which);
        const std::string other = which < 2 ? supportAt(1 - which) : std::string();
        auto addRow = [this](const QString& text, const QString& tier, const QColor& colour, bool enabled, const QString& why,
                             bool selected, std::function<void()> pick) {
            auto* row = new PickRow;
            row->setContent(text, tier, colour, enabled, why);
            row->setSelected(selected);
            connect(row, &PickRow::clicked, this, [this, pick] { QTimer::singleShot(0, this, pick); });
            modRows_->insertWidget(modRows_->count() - 1, row);
        };
        addRow(which == 2 ? "(not tempered)" : "(no support)", {}, {}, true, {}, current.empty(),
               [this, which] { pickMod(which, {}); });
        for (const auto& m : pool(followers_, name, which == 2 ? "temper" : "drop")) {
            const std::string mod = m.value("name", "");
            QStringList text = {qs(mod)};
            for (const auto& l : m["lines"]) text << qs(l.get<std::string>());
            const bool taken = which < 2 && mod == other && mod != current;
            addRow(text.join("\n"), which == 2 ? "T0" : "T1", tierColor(which == 2 ? 0 : 1), !taken,
                   taken ? QString("Already on this skill") : QString(), mod == current, [this, which, mod] { pickMod(which, qs(mod)); });
        }
    }
    // A skill with a stacking buff carries the number of stacks to calculate with (owner).
    const bool stacking = c && grantsAmplification(skillLines(*c));
    stacks_->setVisible(stacking);
    stacksLabel_->setVisible(stacking);
    stacks_->setValue(entry.value("stacks", 0));
    updating_ = wasUpdating;
}

void FollowerEditor::apply() {
    if (!build_) return;
    finish();
    refresh();
    emit changed();
}

void FollowerEditor::finish() {
    writeLines(*build_, followers_, skills_);
    const QStringList issues = problems(*build_, followers_, skills_);
    warnings_->setText(issues.join("\n"));
    warnings_->setVisible(!issues.isEmpty());
}

QStringList FollowerEditor::slotSkills() const {
    QStringList out;
    for (int k = 0; k < kSkills; ++k)
        if (hex_[k]->isVisibleTo(this)) out << qs(skillAt(k).value("name", ""));
    return out;
}

void FollowerEditor::openSlot(int slot) {
    slot_ = slot >= 0 && slot < kSkills && hex_[slot]->isVisibleTo(this) ? slot : -1;
    modTab_ = 0;
    card_->hide();
    refresh();
}

void FollowerEditor::searchTartarus(const QString& text) { tartarusSearch_->setText(text); }

void FollowerEditor::setCategory(const QString& category) {
    category_ = category;
    refreshPanel();
}

// Equips the skill in the open Skill Slot ("" empties it). A different skill comes with its own supports.
void FollowerEditor::equip(const QString& skill) {
    if (!build_ || slot_ <= 0) return;
    if (qs(skillAt(slot_).value("name", "")) == skill) return;
    setSkillAt(slot_, skill.isEmpty() ? nlohmann::json{{"name", ""}}
                                      : nlohmann::json{{"name", skill.toStdString()}, {"supports", nlohmann::json::array()}});
    modTab_ = 0;
    apply();
}

void FollowerEditor::pickMod(int which, const QString& mod) {
    if (!build_ || slot_ < 0) return;
    nlohmann::json e = skillAt(slot_);
    if (e.value("name", "").empty()) return;
    if (which == 2) {
        if (mod.isEmpty()) e.erase("tempered");
        else e["tempered"] = mod.toStdString();
    } else {
        nlohmann::json sups = e.value("supports", nlohmann::json::array());
        while (static_cast<int>(sups.size()) <= which) sups.push_back("");
        sups[which] = mod.toStdString();
        e["supports"] = sups;
    }
    setSkillAt(slot_, e);
    modTab_ = which;
    apply();
}

// A new follower keeps the equipped skills that still fit (same type, within its slots); its Initial Skill is the one
// picked with it.
void FollowerEditor::chooseFollower(int letterIndex, const QString& initialSkill) {
    if (!build_) return;
    nlohmann::json& f = follower();
    if (letterIndex < 0 || letterIndex >= static_cast<int>(followers_["letters"].size())) {
        f.erase("letter");
    } else {
        const nlohmann::json* before = letterOf(f, followers_);
        const auto& l = followers_["letters"][letterIndex];
        f["letter"] = {{"title", l.value("title", "")}, {"rarity", l.value("rarity", "")}, {"slots", l.value("slots", 0)}};
        f["name"] = l.value("title", "");
        f["innate"] = initialSkill.isEmpty() ? nlohmann::json::object()
                                             : nlohmann::json{{"name", initialSkill.toStdString()}, {"supports", nlohmann::json::array()}};
        if (!before || before->value("type", "") != l.value("type", "")) f["skills"] = nlohmann::json::array();
        if (f.contains("skills") && f["skills"].is_array())
            while (static_cast<int>(f["skills"].size()) > l.value("slots", 0)) f["skills"].erase(f["skills"].size() - 1);
    }
    slot_ = -1;
    apply();
}

// Change Follower: the followers as tiles (type filter and search), then the chosen one's Initial Skill from its pool.
QDialog* FollowerEditor::changeFollowerDialog() {
    auto* dialog = new QDialog(this);
    dialog->setWindowTitle("Change Follower");
    dialog->resize(980, 760);
    const nlohmann::json* current = build_ ? letterOf(follower(), followers_) : nullptr;
    int chosen = -1;
    for (std::size_t i = 0; current && i < followers_["letters"].size(); ++i)
        if (&followers_["letters"][i] == current) chosen = static_cast<int>(i);
    dialog->setProperty("letter", chosen);
    dialog->setProperty("innate", chosen >= 0 ? qs(skillAt(0).value("name", "")) : QString());
    auto* layout = new QVBoxLayout(dialog);
    auto* filters = new QHBoxLayout;
    auto* type = new QComboBox;
    type->addItems({"All types", "Lone Wolf", "Mammoth", "Witch Rat", "Lion Queen"});
    auto* search = new QLineEdit;
    search->setPlaceholderText("Search followers");
    search->setClearButtonEnabled(true);
    filters->addWidget(type);
    filters->addWidget(search, 1);
    layout->addLayout(filters);
    auto* grid = new TileGrid;
    auto* gridScroll = new QScrollArea;
    gridScroll->setWidgetResizable(true);
    gridScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    gridScroll->setWidget(grid);
    layout->addWidget(gridScroll, 3);
    auto* initialHead = new QLabel;
    layout->addWidget(initialHead);
    auto* rowScroll = new QScrollArea;
    rowScroll->setWidgetResizable(true);
    rowScroll->setFrameShape(QFrame::NoFrame);
    rowScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* rowHolder = new QWidget;
    auto* rows = new QVBoxLayout(rowHolder);
    rows->setSpacing(6);
    rows->addStretch();
    rowScroll->setWidget(rowHolder);
    layout->addWidget(rowScroll, 2);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* none = buttons->addButton("No follower (custom affixes)", QDialogButtonBox::ResetRole);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(none, &QPushButton::clicked, dialog, [dialog] {
        dialog->setProperty("letter", -1);
        dialog->setProperty("innate", QString());
        dialog->accept();
    });

    auto rebuild = std::make_shared<std::function<void()>>();
    *rebuild = [this, dialog, type, search, grid, rows, initialHead, buttons, rebuild, current] {
        const int letter = dialog->property("letter").toInt();
        const QString innate = dialog->property("innate").toString();
        std::vector<ItemTile*> tiles;
        for (std::size_t i = 0; i < followers_["letters"].size(); ++i) {
            const auto& l = followers_["letters"][i];
            const QString name = letterName(l), rarity = rarityName(l.value("rarity", ""));
            if (type->currentIndex() > 0 && qs(l.value("type", "")) != type->currentText()) continue;
            const QString needle = search->text().trimmed();
            if (!needle.isEmpty() && !(name + " " + rarity + " " + qs(l.value("type", ""))).contains(needle, Qt::CaseInsensitive)) continue;
            auto* tile = new ItemTile;
            tile->setItem(static_cast<long long>(i) + 1, tileRarity(l.value("rarity", "")), followerImage(l.value("type", "")), name);
            tile->setDraggable(false);
            tile->setSelected(static_cast<int>(i) == letter);
            if (&l == current) tile->setCorner("E");
            QStringList tip = {name, QString("%1, %2").arg(rarity, slotsText(l.value("slots", 0)))};
            for (const auto& a : l["lines"]) tip << qs(a.get<std::string>());
            tile->setToolTip(tip.join("\n"));
            const int index = static_cast<int>(i);
            connect(tile, &ItemTile::clicked, dialog, [dialog, index, rebuild] {
                QTimer::singleShot(0, dialog, [dialog, index, rebuild] {
                    if (dialog->property("letter").toInt() != index) {
                        dialog->setProperty("letter", index);
                        dialog->setProperty("innate", QString());
                    }
                    (*rebuild)();
                });
            });
            tiles.push_back(tile);
        }
        grid->setTiles(tiles);
        clearLayout(rows, 1);
        const nlohmann::json* l = letter >= 0 ? &followers_["letters"][letter] : nullptr;
        initialHead->setText(l ? QString("<b>Initial Skill</b> of %1 (%2, %3): it stays once chosen")
                                     .arg(letterName(*l), rarityName(l->value("rarity", "")), slotsText(l->value("slots", 0)))
                               : QString("<b>Initial Skill</b>: choose a follower first"));
        if (l)
            for (const auto& s : (*l)["skills"]) {
                const QString skill = qs(s.get<std::string>());
                QStringList text = {skill};
                if (const nlohmann::json* c = card(skills_, s.get<std::string>())) text << skillLines(*c);
                auto* row = new PickRow;
                row->setContent(text.join("\n"), {}, {}, true, {});
                row->setSelected(skill == innate);
                connect(row, &PickRow::clicked, dialog, [dialog, skill, rebuild] {
                    QTimer::singleShot(0, dialog, [dialog, skill, rebuild] {
                        dialog->setProperty("innate", skill);
                        (*rebuild)();
                    });
                });
                rows->insertWidget(rows->count() - 1, row);
            }
        buttons->button(QDialogButtonBox::Ok)->setEnabled(l && (!innate.isEmpty() || (*l)["skills"].empty()));
    };
    connect(type, &QComboBox::currentIndexChanged, dialog, [rebuild] { (*rebuild)(); });
    connect(search, &QLineEdit::textChanged, dialog, [rebuild] { (*rebuild)(); });
    (*rebuild)();
    return dialog;
}

void FollowerEditor::changeFollower() {
    if (!build_) return;
    QDialog* dialog = changeFollowerDialog();
    if (dialog->exec() == QDialog::Accepted) chooseFollower(dialog->property("letter").toInt(), dialog->property("innate").toString());
    dialog->deleteLater();
}

void FollowerEditor::showSkillCard(int slot) {
    if (slot < 0 || slot >= kSkills) return;
    showCard(skillAt(slot).value("name", ""), skillAt(slot), QRect(hex_[slot]->mapToGlobal(QPoint(0, 0)), hex_[slot]->size()));
}

// A Tartarus skill's card as the game's (owner's screenshots, 2026-10-31): its name (red for an Origin Tartarus skill),
// tags, Cast Speed and Cooldown, "Tempered", the supports (T1) and tempered mod (T0) with their affixes, Skill Details.
void FollowerEditor::showCard(const std::string& name, const nlohmann::json& entry, const QRect& anchor) {
    const nlohmann::json* c = card(skills_, name);
    if (!c) {
        card_->hide();
        return;
    }
    QLayout* layout = card_->layout();
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        if (QLayout* l = item->layout()) clearLayout(l);
        delete item;
    }
    const bool origin = isOrigin(name);
    card_->setStyleSheet(QString("#followerCard { border-radius: 6px; border: 1px solid %1; background: qlineargradient(x1:0, y1:0, x2:0, y2:1, "
                                 "stop:0 %2, stop:0.22 #2a2522, stop:1 #201d1b); }")
                             .arg(origin ? "#a8403a" : "#a87038", origin ? "#5e2420" : "#5e3a1e"));
    auto* v = static_cast<QVBoxLayout*>(layout);
    auto* head = new QHBoxLayout;
    auto* title = styled(qs(name), QString("color: %1; background: transparent;").arg(origin ? "#ff6a5a" : "#f0a050"), 1.3);
    title->setWordWrap(true);
    head->addWidget(title, 1);
    auto* icon = new QLabel;
    const QPixmap picture = followerSkillImage(name);
    if (!picture.isNull()) icon->setPixmap(picture.scaled(52, 52, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    icon->setStyleSheet("background: transparent;");
    head->addWidget(icon, 0, Qt::AlignTop);
    v->addLayout(head);
    QStringList chips;
    for (const auto& t : c->value("tags", nlohmann::json::array()))
        chips << QString("<span style='background:#3c3836; color:#d8d2c8;'>&nbsp;%1&nbsp;</span>").arg(qs(t.get<std::string>()).toHtmlEscaped());
    auto* tags = styled(chips.join(" "), "background: transparent;");
    tags->setTextFormat(Qt::RichText);
    tags->setWordWrap(true);
    v->addWidget(tags);
    QStringList stats;
    const nlohmann::json statList = c->value("stats", nlohmann::json::object());
    for (const auto& [key, value] : statList.items())
        stats << QString("%1 %2").arg(qs(key), value.is_string() ? qs(value.get<std::string>()) : qs(value.dump()));
    if (!stats.isEmpty()) v->addWidget(styled(stats.join("\n"), "color: #d8d2c8; background: transparent;"));
    const std::string tempered = entry.value("tempered", "");
    if (!tempered.empty()) v->addWidget(styled("<u>Tempered</u>", "color: #b48cf0; background: transparent;"));
    auto addMod = [&](const std::string& mod, bool isTempered) {
        if (mod.empty()) return;
        auto* row = new QHBoxLayout;
        auto* box = new QLabel;
        box->setPixmap(tierBox(isTempered ? "T0" : "T1", tierColor(isTempered ? 0 : 1)));
        box->setStyleSheet("background: transparent;");
        row->addWidget(box, 0, Qt::AlignTop);
        QStringList text = {QString("<u>%1</u>").arg(qs(mod).toHtmlEscaped())};
        if (const nlohmann::json* m = poolMod(followers_, name, mod, isTempered ? "temper" : "drop"))
            for (const auto& l : (*m)["lines"]) text << QString("<span style='color:#a39a8c;'>%1</span>").arg(qs(l.get<std::string>()).toHtmlEscaped());
        auto* label = styled(text.join("<br>"), "color: #6fd0e8; background: transparent;");
        label->setTextFormat(Qt::RichText);
        label->setWordWrap(true);
        row->addWidget(label, 1);
        v->addLayout(row);
    };
    for (const auto& s : entry.value("supports", nlohmann::json::array()))
        if (s.is_string()) addMod(s.get<std::string>(), false);
    addMod(tempered, true);
    v->addWidget(styled("Skill Details", "color: #d8d2c8; background: #3a3633; padding: 3px;"));
    auto* details = styled(skillLines(*c).join("\n"), "color: #ece5dc; background: transparent;");
    details->setWordWrap(true);
    v->addWidget(details);
    if (const std::string r = c->value("restriction", ""); !r.empty()) {
        auto* restriction = styled(qs(r), "color: #a39a8c; background: transparent;");
        restriction->setWordWrap(true);
        v->addWidget(restriction);
    }
    card_->adjustSize();
    // Beside the hex, kept on its screen.
    QPoint at = anchor.topRight() + QPoint(10, 0);
    if (const QScreen* screen = QGuiApplication::screenAt(anchor.center())) {
        const QRect area = screen->availableGeometry();
        if (at.x() + card_->width() > area.right()) at.setX(anchor.left() - card_->width() - 10);
        at.setY(std::clamp(at.y(), area.top(), std::max(area.top(), area.bottom() - card_->height())));
    }
    card_->move(at);
    card_->show();
    card_->raise();
}

bool FollowerEditor::eventFilter(QObject* watched, QEvent* event) {
    if (auto* hex = qobject_cast<HexButton*>(watched)) {
        if (event->type() == QEvent::Enter) {
            if (const QVariant slot = hex->property("slot"); slot.isValid()) {
                showSkillCard(slot.toInt());
            } else {
                const std::string name = hex->property("skill").toString().toStdString();
                const nlohmann::json entry = slot_ > 0 && skillAt(slot_).value("name", "") == name ? skillAt(slot_) : nlohmann::json::object();
                showCard(name, entry, QRect(hex->mapToGlobal(QPoint(0, 0)), hex->size()));
            }
        } else if (event->type() == QEvent::Leave || event->type() == QEvent::Hide || event->type() == QEvent::MouseButtonPress) {
            card_->hide();
        }
    }
    return QWidget::eventFilter(watched, event);
}
