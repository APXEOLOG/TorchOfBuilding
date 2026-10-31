#include "FollowerEditor.h"
#include "Searchable.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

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

} // namespace

double FollowerEditor::skillUptime(const nlohmann::json& card, const QStringList& modLines) {
    static const QRegularExpression number("(\\d+(?:\\.\\d+)?)");
    const QString cooldownText = qs(card.value("stats", nlohmann::json::object()).value("Cooldown", ""));
    double cooldown = number.match(cooldownText).captured(1).toDouble();
    double duration = 0.0;
    static const QRegularExpression lasts("\\b(?:lasts|for) (\\d+(?:\\.\\d+)?) ?s\\b", QRegularExpression::CaseInsensitiveOption);
    for (const QString& l : skillLines(card))
        if (const auto m = lasts.match(l); m.hasMatch()) {
            duration = m.captured(1).toDouble();
            break;
        }
    if (cooldown <= 0.0 || duration <= 0.0) return 1.0;
    static const QRegularExpression durationMod("([+-]\\d+(?:\\.\\d+)?)% (additional )?Duration for this skill",
                                                QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression recoveryMod("([+-]\\d+(?:\\.\\d+)?)% (additional )?Cooldown Recovery Speed for this skill",
                                                QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression extraCooldown("([+-]\\d+(?:\\.\\d+)?) ?s Cooldown for this skill", QRegularExpression::CaseInsensitiveOption);
    double durInc = 0.0, durMore = 1.0, recInc = 0.0, recMore = 1.0;
    for (const QString& l : modLines) {
        if (const auto m = durationMod.match(l); m.hasMatch())
            m.captured(2).isEmpty() ? void(durInc += m.captured(1).toDouble()) : void(durMore *= 1.0 + m.captured(1).toDouble() / 100.0);
        if (const auto m = recoveryMod.match(l); m.hasMatch())
            m.captured(2).isEmpty() ? void(recInc += m.captured(1).toDouble()) : void(recMore *= 1.0 + m.captured(1).toDouble() / 100.0);
        if (const auto m = extraCooldown.match(l); m.hasMatch()) cooldown += m.captured(1).toDouble();
    }
    duration *= (1.0 + durInc / 100.0) * durMore;
    const double recovery = (1.0 + recInc / 100.0) * recMore;
    if (cooldown <= 0.0 || recovery <= 0.0) return 1.0;
    return std::clamp(duration / (cooldown / recovery), 0.0, 1.0);
}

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
    auto* columns = new QHBoxLayout(content);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    // Left: letter and skills. Right: the lines that reach the player.
    auto* left = new QVBoxLayout;
    auto* head = new QFormLayout;
    head->setRowWrapPolicy(QFormLayout::WrapLongRows);
    letter_ = new QComboBox;
    makeSearchable(letter_);
    letter_->addItem("(none: custom affixes)", -1);
    for (const char* type : {"Lone Wolf", "Mammoth", "Witch Rat", "Lion Queen"})
        for (std::size_t i = 0; i < followers_["letters"].size(); ++i) {
            const auto& f = followers_["letters"][i];
            if (f.value("type", "") != type) continue;
            QString label = QString("%1: %2").arg(qs(f.value("type", "")), qs(f.value("rarity", "")));
            if (f.value("rarity", "") == "ULT") label += " " + qs(f.value("title", ""));
            label += QString(" (%1 skill slot%2)").arg(f.value("slots", 0)).arg(f.value("slots", 0) == 1 ? "" : "s");
            letter_->addItem(label, static_cast<int>(i));
        }
    letterLines_ = new QLabel;
    letterLines_->setWordWrap(true);
    head->addRow("Recommendation Letter", letter_);
    connect(letter_, &QComboBox::currentIndexChanged, this, [this] {
        if (!updating_) edited();
    });
    head->addRow("Letter affixes", letterLines_);
    left->addLayout(head);

    for (int k = 0; k < kSkills; ++k) {
        auto* box = new QGroupBox(k == 0 ? "Innate skill" : QString("Equipped skill %1").arg(k));
        skillBox_[k] = box;
        auto* form = new QFormLayout(box);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        skill_[k] = new QComboBox;
        makeSearchable(skill_[k]);
        skillText_[k] = new QLabel;
        skillText_[k]->setWordWrap(true);
        form->addRow("Skill", skill_[k]);
        form->addRow(skillText_[k]);
        for (int s = 0; s < kSupports; ++s) {
            support_[k][s] = new QComboBox;
            makeSearchable(support_[k][s]);
            form->addRow(QString("Support %1 (came with the drop)").arg(s + 1), support_[k][s]);
            connect(support_[k][s], &QComboBox::currentIndexChanged, this, [this] {
                if (!updating_) edited();
            });
        }
        stacks_[k] = new QSpinBox;
        stacks_[k]->setRange(0, 200);
        form->addRow("Projectile Amplification stacks", stacks_[k]);
        connect(stacks_[k], &QSpinBox::valueChanged, this, [this] {
            if (!updating_) edited();
        });
        tempered_[k] = nullptr;
        if (k > 0) {
            tempered_[k] = new QComboBox;
            makeSearchable(tempered_[k]);
            form->addRow("Tempered mod", tempered_[k]);
            connect(tempered_[k], &QComboBox::currentIndexChanged, this, [this] {
                if (!updating_) edited();
            });
        }
        connect(skill_[k], &QComboBox::currentIndexChanged, this, [this] {
            if (!updating_) edited();
        });
        left->addWidget(box);
    }
    left->addStretch(1);
    columns->addLayout(left, 1);

    auto* right = new QVBoxLayout;
    right->addWidget(new QLabel("<b>Affixes that reach you</b> (ticked: mentions allies or debuffs enemies)"));
    lines_ = new QListWidget;
    lines_->setWordWrap(true);
    right->addWidget(lines_, 2);
    connect(lines_, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (updating_ || !build_) return;
        follower()["line_choices"][item->data(Qt::UserRole).toString().toStdString()] = item->checkState() == Qt::Checked;
        finish();
        emit changed();
    });
    right->addWidget(new QLabel("Extra affixes on you, one per row, as shown in game"));
    custom_ = new QPlainTextEdit;
    right->addWidget(custom_, 1);
    connect(custom_, &QPlainTextEdit::textChanged, this, [this] {
        if (!updating_) edited();
    });
    right->addWidget(new QLabel("<b>On enemies and allies</b> (from the follower's skills and supports)"));
    effects_ = new QLabel;
    effects_->setWordWrap(true);
    effects_->setTextFormat(Qt::RichText);
    right->addWidget(effects_);
    columns->addLayout(right, 1);
}

nlohmann::json& FollowerEditor::follower() { return (*build_)["follower"]; }

void FollowerEditor::setBuild(nlohmann::json* build) {
    build_ = build;
    if (!build_) return;
    nlohmann::json& f = follower();
    if (!f.is_object()) f = nlohmann::json::object();
    // Older build files: the follower's player_lines are kept as written.
    if (!f.contains("letter") && !f.contains("custom_lines")) f["custom_lines"] = f.value("player_lines", nlohmann::json::array());
    finish();
    refresh();
}

void FollowerEditor::refresh() {
    const bool wasUpdating = updating_;
    updating_ = true;
    const nlohmann::json& f = follower();
    const nlohmann::json* letter = letterOf(f, followers_);
    int index = 0;
    if (letter)
        for (int i = 1; i < letter_->count(); ++i)
            if (&followers_["letters"][letter_->itemData(i).toInt()] == letter) index = i;
    letter_->setCurrentIndex(index);
    QStringList letterText;
    if (letter)
        for (const auto& l : (*letter)["lines"]) letterText << qs(l.get<std::string>());
    letterLines_->setText(letter ? (letterText.isEmpty() ? "(none)" : letterText.join("\n")) : QString());

    const std::string type = letter ? letter->value("type", "") : "";
    const int slotCount = letter ? letter->value("slots", 0) : 0;
    for (int k = 0; k < kSkills; ++k) {
        const bool open = letter && (k == 0 || k <= slotCount);
        skillBox_[k]->setVisible(open);
        if (!open) continue;
        const nlohmann::json chosen = k == 0 ? f.value("innate", nlohmann::json::object())
                                             : (k - 1 < static_cast<int>(f.value("skills", nlohmann::json::array()).size())
                                                    ? f["skills"][k - 1]
                                                    : nlohmann::json::object());
        const std::string name = chosen.is_object() ? chosen.value("name", "") : "";
        QComboBox* combo = skill_[k];
        combo->clear();
        combo->addItem("(none)", QString());
        if (k == 0) {
            for (const auto& s : (*letter)["skills"]) combo->addItem(qs(s.get<std::string>()), qs(s.get<std::string>()));
        } else {
            // Tartarus and Origin Tartarus skills are drops any follower of that type can equip (owner).
            for (const auto& c : skills_) {
                const std::string n = c.value("name", "");
                const auto tags = c.value("tags", nlohmann::json::array());
                if ((n.rfind("Tartarus:", 0) == 0 || n.rfind("Origin Tartarus:", 0) == 0) &&
                    std::find(tags.begin(), tags.end(), type) != tags.end())
                    combo->addItem(qs(n), qs(n));
            }
        }
        if (!name.empty() && combo->findData(qs(name)) < 0) combo->addItem(qs(name) + " (not this type)", qs(name));
        combo->setCurrentIndex(std::max(0, combo->findData(qs(name))));
        const nlohmann::json* c = card(skills_, name);
        skillText_[k]->setText(c ? skillLines(*c).join("\n") : QString());
        const int supportCount = c ? supportSlots(*c) : 0;
        const auto sups = chosen.is_object() ? chosen.value("supports", nlohmann::json::array()) : nlohmann::json::array();
        auto fillPool = [&](QComboBox* box, const QString& chosenMod, const char* which) {
            box->clear();
            box->addItem("(none)", QString());
            for (const auto& m : pool(followers_, name, which)) {
                QStringList text;
                for (const auto& l : m["lines"]) text << qs(l.get<std::string>());
                box->addItem(qs(m.value("name", "")) + ": " + text.join("; "), qs(m.value("name", "")));
            }
            box->setCurrentIndex(std::max(0, box->findData(chosenMod)));
        };
        for (int s = 0; s < kSupports; ++s) {
            support_[k][s]->setVisible(s < supportCount);
            if (auto* label = qobject_cast<QFormLayout*>(skillBox_[k]->layout())->labelForField(support_[k][s]))
                label->setVisible(s < supportCount);
            const QString sup = s < static_cast<int>(sups.size()) && sups[s].is_string() ? qs(sups[s].get<std::string>()) : QString();
            fillPool(support_[k][s], sup, "drop");
        }
        // A skill with a stacking buff carries the number of stacks to calculate with (owner).
        const bool stacking = c && grantsAmplification(skillLines(*c));
        stacks_[k]->setVisible(stacking);
        if (auto* label = qobject_cast<QFormLayout*>(skillBox_[k]->layout())->labelForField(stacks_[k])) label->setVisible(stacking);
        stacks_[k]->setValue(chosen.is_object() ? chosen.value("stacks", 0) : 0);
        if (tempered_[k]) {
            // The tempered mod comes from the chosen skill's tempering pool, so it shows once a skill is picked.
            fillPool(tempered_[k], chosen.is_object() ? qs(chosen.value("tempered", "")) : QString(), "temper");
            tempered_[k]->setVisible(c != nullptr);
            if (auto* label = qobject_cast<QFormLayout*>(skillBox_[k]->layout())->labelForField(tempered_[k]))
                label->setVisible(c != nullptr);
        }
    }

    lines_->clear();
    const auto choices = f.value("line_choices", nlohmann::json::object());
    for (const Candidate& c : candidates(f, followers_, skills_)) {
        const QString key = c.source + "|" + c.text;
        const QString up = c.uptime < 1.0 ? QString("   (up %1% of the time)").arg(std::round(c.uptime * 1000.0) / 10.0) : QString();
        auto* item = new QListWidgetItem(QString("%1   [%2]%3").arg(c.text, c.source, up));
        item->setData(Qt::UserRole, key);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        const bool on = choices.contains(key.toStdString()) ? choices[key.toStdString()].get<bool>() : c.preset;
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        lines_->addItem(item);
    }
    QStringList custom;
    for (const auto& l : f.value("custom_lines", nlohmann::json::array())) custom << qs(l.get<std::string>());
    if (custom_->toPlainText() != custom.join('\n')) custom_->setPlainText(custom.join('\n'));
    QStringList shown;
    if (letterOf(f, followers_)) {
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
    effects_->setText(shown.isEmpty() ? "No ailments or Projectile Amplification." : shown.join("<br>"));
    updating_ = wasUpdating;
}

void FollowerEditor::edited() {
    if (!build_) return;
    nlohmann::json& f = follower();
    const int index = letter_->currentData().toInt();
    const nlohmann::json* before = letterOf(f, followers_);
    if (index < 0) {
        f.erase("letter");
    } else if (before != &followers_["letters"][index]) {
        // A new letter keeps the equipped skills that still fit; the innate skill is picked again.
        const auto& l = followers_["letters"][index];
        f["letter"] = {{"title", l.value("title", "")}, {"rarity", l.value("rarity", "")}, {"slots", l.value("slots", 0)}};
        f["name"] = l.value("title", "");
        f["innate"] = nlohmann::json::object();
        if (!before || before->value("type", "") != l.value("type", "")) f["skills"] = nlohmann::json::array();
    } else {
        auto skillEntry = [&](int k) {
            nlohmann::json s = {{"name", skill_[k]->currentData().toString().toStdString()}};
            nlohmann::json sups = nlohmann::json::array();
            for (int i = 0; i < kSupports; ++i)
                if (support_[k][i]->isVisibleTo(this)) sups.push_back(support_[k][i]->currentData().toString().toStdString());
            s["supports"] = sups;
            if (stacks_[k]->isVisibleTo(this) && stacks_[k]->value() > 0) s["stacks"] = stacks_[k]->value();
            if (tempered_[k] && !tempered_[k]->currentData().toString().isEmpty())
                s["tempered"] = tempered_[k]->currentData().toString().toStdString();
            return s;
        };
        const auto oldInnate = f.value("innate", nlohmann::json::object()).value("name", "");
        f["innate"] = skillEntry(0);
        if (f["innate"]["name"].get<std::string>() != oldInnate) f["innate"]["supports"] = nlohmann::json::array();
        nlohmann::json equipped = nlohmann::json::array();
        const auto old = f.value("skills", nlohmann::json::array());
        for (int k = 1; k < kSkills; ++k) {
            if (!skillBox_[k]->isVisibleTo(this)) continue;
            nlohmann::json s = skillEntry(k);
            // A different skill drops with its own supports.
            if (k - 1 >= static_cast<int>(old.size()) || old[k - 1].value("name", "") != s["name"].get<std::string>()) {
                s["supports"] = nlohmann::json::array();
                s.erase("tempered");
            }
            equipped.push_back(s);
        }
        f["skills"] = equipped;
    }
    nlohmann::json custom = nlohmann::json::array();
    for (const QString& l : custom_->toPlainText().split('\n'))
        if (!l.trimmed().isEmpty()) custom.push_back(l.trimmed().toStdString());
    f["custom_lines"] = custom;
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
