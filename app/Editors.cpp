#include "Editors.h"
#include "CheckColour.h"
#include "Searchable.h"
#include "SkillBoard.h"
#include "SkillCard.h"
#include "SkillPicker.h"
#include "GameImages.h"
#include "HeroEditor.h"
#include "NewItemWizard.h"

#include "tob/Build.h"
#include "tob/Upgrades.h"

#include <QCheckBox>
#include <QSpinBox>
#include <QRadioButton>
#include <QGridLayout>
#include <QButtonGroup>
#include <QComboBox>
#include <QCompleter>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QAbstractItemView>
#include <QHelpEvent>
#include <QCursor>
#include <QMouseEvent>
#include <QToolTip>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QGuiApplication>
#include <regex>
#include <functional>
#include <optional>
#include <future>
#include <limits>
#include <thread>
#include <QPainter>
#include <QStyledItemDelegate>

#include <cmath>

#include <algorithm>
#include <map>
#include <set>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

nlohmann::json& arrayAt(nlohmann::json& parent, const char* key) {
    if (!parent.contains(key) || !parent[key].is_array()) parent[key] = nlohmann::json::array();
    return parent[key];
}

// The skill's supports outside slot `slot`: one that gives or takes a tag changes what the others can support
// (tob::supportFits; owner, 2026-12-04: Whirling Blade lets Whirlwind take Wind Projectiles).
std::vector<std::string> supportsAlongside(const nlohmann::json* skill, int slot) {
    std::vector<std::string> out;
    if (!skill || !skill->contains("supports") || !(*skill)["supports"].is_array()) return out;
    const nlohmann::json& list = (*skill)["supports"];
    for (int k = 0; k < static_cast<int>(list.size()); ++k)
        if (k != slot && list[k].is_object()) out.push_back(list[k].value("name", ""));
    return out;
}

// Picks a name from a list (type to filter); empty if cancelled.
QString pickName(QWidget* parent, const QString& title, const QStringList& names) {
    bool ok = false;
    QString name = QInputDialog::getItem(parent, title, "Name:", names, 0, true, &ok);
    return ok ? name.trimmed() : QString();
}

QPushButton* button(const QString& text, QHBoxLayout* row) {
    auto* b = new QPushButton(text);
    row->addWidget(b);
    return b;
}

} // namespace

namespace {

// 7.941e12 -> "7.941T".
QString dpsText(double v) {
    static const char* kSuffix[] = {"", "K", "M", "B", "T", "Qa", "Qi"};
    int i = 0;
    while (std::abs(v) >= 1000.0 && i < 6) {
        v /= 1000.0;
        ++i;
    }
    return QString::number(v, 'f', i == 0 ? 1 : 3) + kSuffix[i];
}

QString changeText(double base, double now) {
    if (!std::isfinite(now) || !std::isfinite(base)) return "DPS could not be worked out";
    if (base <= 0.0) return dpsText(now) + " DPS";
    const double change = now / base - 1.0;
    QString pct = (change >= 0 ? "+" : "") + QString::number(change * 100.0, 'f', 2) + "%";
    const QString color = change > 1e-9 ? "#3aa655" : change < -1e-9 ? "#e05555" : "";
    if (!color.isEmpty()) pct = "<span style='color:" + color + "'>" + pct + "</span>";
    return dpsText(now) + " DPS (" + pct + ")";
}

// A dropdown that runs a hook just before its list opens (the support slots rank their options by DPS then).
class RankedCombo : public QComboBox {
public:
    std::function<void()> beforePopup;
    void showPopup() override {
        if (beforePopup) beforePopup();
        QComboBox::showPopup();
    }
};

constexpr int kDpsChangeRole = Qt::UserRole + 7;

// Draws an option's DPS change at the right of its row: green for a gain, red for a loss.
class DpsChangeDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyledItemDelegate::paint(painter, option, index);
        const QVariant v = index.data(kDpsChangeRole);
        if (!v.isValid()) return;
        const double change = v.toDouble();
        const bool same = std::abs(change) < 5e-5;
        const QString text = same ? QString("±0%") : (change > 0 ? "+" : "") + QString::number(change * 100.0, 'f', 2) + "%";
        painter->save();
        painter->setPen(same ? option.palette.color(QPalette::PlaceholderText) : change > 0 ? QColor(58, 166, 85) : QColor(224, 85, 85));
        painter->drawText(option.rect.adjusted(0, 0, -8, 0), Qt::AlignRight | Qt::AlignVCenter, text);
        painter->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        if (index.data(kDpsChangeRole).isValid()) size.rwidth() += option.fontMetrics.horizontalAdvance("+0000.00%") + 16;
        return size;
    }
};

} // namespace

// --- Skills ------------------------------------------------------------------------------------

namespace {

constexpr int kActiveSlots = 5;    // slot 1 is the main skill (owner)
constexpr int kPassiveSlots = 4;   // (owner)
constexpr int kSupportSlots = 5;
constexpr int kDefaultGemLevel = 20;   // the engine's level when a build has none
constexpr int kMaxGemLevel = 21;       // skills go up to 21 in game (owner, 2026-11-01)

// "This skill can only be installed in the first/third/fifth Support Skill Slot": 1, 3 or 5; 0 = any.
int requiredSupportSlot(const nlohmann::json& card) {
    static const QRegularExpression re("only be installed in the (first|second|third|fourth|fifth) Support Skill Slot");
    for (const auto& block : card.value("description", nlohmann::json::array()))
        for (const auto& line : block) {
            const auto m = re.match(qs(line.get<std::string>()));
            if (!m.hasMatch()) continue;
            const QStringList order = {"first", "second", "third", "fourth", "fifth"};
            return static_cast<int>(order.indexOf(m.captured(1))) + 1;
        }
    return 0;
}

// Support slots fill in order (owner): an empty slot before a used one is a gap.
bool hasSupportGap(const nlohmann::json& list) {
    bool empty = false;
    for (int k = 0; k < kSupportSlots && k < static_cast<int>(list.size()); ++k) {
        if (!list[k].is_object()) empty = true;
        else if (empty) return true;
    }
    return false;
}

bool isCanvas(const std::string& name) {
    return name.ends_with("(Noble)") || name.ends_with("(Magnificent)");
}

bool isMedium(const nlohmann::json& card) {
    const auto tags = card.value("tags", nlohmann::json::array());
    return std::find(tags.begin(), tags.end(), "Activation Medium") != tags.end();
}

const nlohmann::json* cardFor(const nlohmann::json& skillData, const std::string& name) {
    return skillData.contains(name) ? &skillData[name] : nullptr;
}

// A canvas support's lines for a tier (see canvasLines).
QStringList canvasTemplate(const nlohmann::json& card, const std::string& tier) {
    QStringList out;
    for (const auto& l : canvasLines(card, tier)) out << qs(l);
    return out;
}

// Values of the template's ranges read back from lines already in the build, so existing builds keep
// their rolls when shown.
std::vector<double> inferValues(const QStringList& templ, const nlohmann::json& lines) {
    static const QRegularExpression range(QStringLiteral("\\(\\s*(-?[\\d.]+)\\s*[–-]\\s*(-?[\\d.]+)\\s*\\)"));
    std::vector<double> values;
    for (const QString& t : templ) {
        QString pattern;
        qsizetype last = 0;
        std::vector<double> tops;
        auto it = range.globalMatch(t);
        while (it.hasNext()) {
            const auto m = it.next();
            pattern += QRegularExpression::escape(t.mid(last, m.capturedStart() - last)) + "(-?[\\d.]+)";
            tops.push_back(std::max(m.captured(1).toDouble(), m.captured(2).toDouble()));
            last = m.capturedEnd();
        }
        if (tops.empty()) continue;
        pattern = "^" + pattern + QRegularExpression::escape(t.mid(last)) + "$";
        const QRegularExpression re(pattern);
        std::vector<double> found = tops;
        for (const auto& l : lines)
            if (const auto m = re.match(qs(l.get<std::string>())); m.hasMatch())
                for (std::size_t i = 0; i < tops.size(); ++i) found[i] = m.captured(static_cast<int>(i) + 1).toDouble();
        values.insert(values.end(), found.begin(), found.end());
    }
    return values;
}

} // namespace

// Puts a build's skills into the game's slots: 5 active skills with the main one first, and 5 support
// slots per skill with slot-bound supports (Activation Medium 1, Magnificent 3, Noble 5) in their slot.
// Nothing is dropped: anything that does not fit stays after the slots.
void SkillsEditor::normalize(nlohmann::json& build, const nlohmann::json& skillData) {
    nlohmann::json& skills = build["skills"];
    if (!skills.is_object()) skills = nlohmann::json::object();
    nlohmann::json& active = arrayAt(skills, "active");
    const std::string main = skills.value("main", "");
    for (std::size_t i = 1; i < active.size(); ++i)
        if (active[i].is_object() && active[i].value("name", "") == main) {
            std::swap(active[0], active[i]);
            break;
        }
    while (active.size() < kActiveSlots) active.push_back(nullptr);

    auto placeSupports = [&skillData](nlohmann::json& skill) {
        if (!skill.is_object()) return;
        nlohmann::json& old = arrayAt(skill, "supports");
        // Already slotted: 5 entries with every slot-bound support in its own slot. Emptied slots stay empty (removing
        // a support moves nothing, owner 2026-10-31); only a list without slots is packed in order.
        bool slotted = old.size() == kSupportSlots;
        for (std::size_t i = 0; slotted && i < old.size(); ++i)
            if (old[i].is_object())
                if (const auto* c = cardFor(skillData, old[i].value("name", ""));
                    c && requiredSupportSlot(*c) && requiredSupportSlot(*c) != static_cast<int>(i) + 1)
                    slotted = false;
        if (slotted) return;
        nlohmann::json placed = nlohmann::json::array();
        for (int i = 0; i < kSupportSlots; ++i) placed.push_back(nullptr);
        std::vector<nlohmann::json> rest, overflow;
        for (const auto& s : old) {
            if (!s.is_object() || s.value("name", "").empty()) continue;
            const auto* c = cardFor(skillData, s.value("name", ""));
            const int want = c ? requiredSupportSlot(*c) : 0;
            if (want && placed[want - 1].is_null()) placed[want - 1] = s;
            else rest.push_back(s);
        }
        // Slots fill in order with no gaps (owner), so the rest take the first free slots.
        for (auto& s : rest) {
            auto free = std::find_if(placed.begin(), placed.end(), [&](const nlohmann::json& x) { return x.is_null(); });
            if (free == placed.end()) overflow.push_back(s);
            else *free = s;
        }
        for (auto& s : overflow) placed.push_back(s);
        old = placed;
    };
    nlohmann::json& passive = arrayAt(skills, "passive");
    while (passive.size() < kPassiveSlots) passive.push_back(nullptr);
    for (auto& s : active) placeSupports(s);
    for (auto& s : passive) placeSupports(s);
    applyGrantedMain(build, skillData);
}

bool SkillsEditor::applyGrantedMain(nlohmann::json& build, const nlohmann::json& skillData) {
    static const std::regex kReplaces(R"(^\s*replaces the main skill with lv\. (\d+) (.+?)\.?\s*$)", std::regex::icase);
    std::string skill, item;
    int level = 0;
    for (const auto& it : build.value("items", nlohmann::json::array()))
        for (const auto& l : it.value("lines", nlohmann::json::array())) {
            std::smatch m;
            const std::string line = l.is_string() ? l.get<std::string>() : "";
            if (!skill.empty() || !std::regex_match(line, m, kReplaces)) continue;
            if (const auto* card = cardFor(skillData, m[2].str())) {
                skill = card->value("name", m[2].str());
                level = std::stoi(m[1].str());
                item = it.value("name", "");
            }
        }
    nlohmann::json& skills = build["skills"];
    if (!skills.is_object()) skills = nlohmann::json::object();
    nlohmann::json& active = arrayAt(skills, "active");
    while (active.size() < kActiveSlots) active.push_back(nullptr);
    nlohmann::json& first = active[0];
    const bool granted = first.is_object() && first.contains("granted_by");
    if (skill.empty()) {
        if (!granted) return false;
        first.erase("granted_by");
        first.erase("level");
        first["name"] = "";
        skills["main"] = "";
        return true;
    }
    if (granted && first.value("name", "") == skill && first.value("level", 0) == level &&
        first.value("granted_by", "") == item && skills.value("main", "") == skill)
        return false;
    if (!first.is_object()) {
        first = {{"supports", nlohmann::json::array()}};
        for (int i = 0; i < kSupportSlots; ++i) first["supports"].push_back(nullptr);
    }
    first["name"] = skill;
    first["level"] = level;
    first["granted_by"] = item;
    skills["main"] = skill;
    return true;
}

namespace {
// Vendetta's Sting "Replace[s] the skill in the third slot with Vendetta" (tlidb; owner, 2026-11-08), fixed at level 20:
// placed there, locked ("trait"), while the tree is picked; taken out when it is not. Whatever sat in the slot is replaced,
// as in the game.
bool placeTraitSkill(nlohmann::json& build) {
    constexpr int kVendettaSlot = 2;
    const nlohmann::json traits = build.value("traits", nlohmann::json::object());
    const bool vendetta = traits.value("tree", "") == "Vendettas_Sting";
    // Swift Stalk: "Replace Vendetta with Endless Vendetta".
    bool swiftStalk = false;
    for (const auto& n : traits.value("nodes", nlohmann::json::array())) swiftStalk = swiftStalk || n.value("name", "") == "Swift Stalk";
    const std::string skill = swiftStalk ? "Endless Vendetta" : "Vendetta";
    nlohmann::json& skills = build["skills"];
    if (!skills.is_object()) skills = nlohmann::json::object();
    nlohmann::json& active = arrayAt(skills, "active");
    while (active.size() < kActiveSlots) active.push_back(nullptr);
    nlohmann::json& slot = active[kVendettaSlot];
    const bool ours = slot.is_object() && slot.value("trait", false) &&
                      (slot.value("name", "") == "Vendetta" || slot.value("name", "") == "Endless Vendetta");
    if (vendetta && ours && slot.value("name", "") == skill) return false;
    if (!vendetta && !ours) return false;
    if (!vendetta) {
        slot = nullptr;
        return true;
    }
    if (ours) {   // Vendetta <-> Endless Vendetta: the slot's supports stay
        slot["name"] = skill;
        return true;
    }
    slot = {{"name", skill}, {"level", 20}, {"fixed_level", true}, {"trait", true}, {"supports", nlohmann::json::array()}};
    for (int i = 0; i < kSupportSlots; ++i) slot["supports"].push_back(nullptr);
    return true;
}

// Youga's slot skills (SkillsEditor::traitSkills): placed, locked ("trait"), while the node is picked, keeping the
// supports of a slot that already held the skill; taken out when it is not.
bool placeNodeSkills(nlohmann::json& build) {
    const nlohmann::json traits = build.value("traits", nlohmann::json::object());
    std::set<std::string> picked;
    for (const auto& n : traits.value("nodes", nlohmann::json::array()))
        if (n.is_object()) picked.insert(n.value("name", ""));
    nlohmann::json& skills = build["skills"];
    if (!skills.is_object()) skills = nlohmann::json::object();
    nlohmann::json& active = arrayAt(skills, "active");
    while (active.size() < kActiveSlots) active.push_back(nullptr);
    bool changed = false;
    for (const SkillsEditor::TraitSkill& e : SkillsEditor::traitSkills()) {
        const bool on = traits.value("tree", "") == e.tree && picked.contains(e.node);
        nlohmann::json& slot = active[e.slot];
        const bool same = slot.is_object() && slot.value("name", "") == e.skill;
        const bool ours = same && slot.value("trait", false);
        if (on && ours) continue;
        if (!on) {
            if (ours) {
                slot = nullptr;
                changed = true;
            }
            continue;
        }
        if (same) {
            slot["trait"] = true;
        } else {
            slot = {{"name", e.skill}, {"level", 20}, {"trait", true}, {"supports", nlohmann::json::array()}};
            for (int i = 0; i < kSupportSlots; ++i) slot["supports"].push_back(nullptr);
        }
        changed = true;
    }
    return changed;
}

bool applyClockworkSupport(nlohmann::json& build, const nlohmann::json& skillData, const nlohmann::json& traitData);
} // namespace

namespace {
// Vendetta's Sting places Vendetta (Swift Stalk: Endless Vendetta), and Youga's nodes their slot skills, so neither is
// in the skill lists.
bool placedByTrait(const QString& name) {
    if (name == "Vendetta" || name == "Endless Vendetta") return true;
    return std::ranges::any_of(SkillsEditor::traitSkills(), [&](const SkillsEditor::TraitSkill& e) { return name == e.skill; });
}
} // namespace

const std::vector<SkillsEditor::TraitSkill>& SkillsEditor::traitSkills() {
    static const std::vector<TraitSkill> k = {
        {"The_Ultimate_One", "I Hold All in My Grasp", "Spacetime Dictator", 1, "Stasis Vault",
         "Replaces the skill in the second Active Skill slot with Stasis Vault"},
        {"The_Ultimate_One", "I Arrive Alongside Destiny", "Spacetime Conqueror", 2, "Supreme Descent",
         "-15% Movement Speed. Replaces the skill in the third Active Skill slot with Supreme Descent"},
        {"The_Ultimate_One", "I Meet the Selves", "Spacetime Overlord", 3, "Selves of All Realms",
         "Replaces the skill in the fourth Active Skill slot with Selves of All Realms"},
    };
    return k;
}

bool SkillsEditor::applyTraitSupports(nlohmann::json& build, const nlohmann::json& skillData,
                                      const nlohmann::json& traitData) {
    const bool placed = placeTraitSkill(build);
    const bool nodeSkills = placeNodeSkills(build);
    return applyClockworkSupport(build, skillData, traitData) || placed || nodeSkills;
}

namespace {
bool applyClockworkSupport(nlohmann::json& build, const nlohmann::json& skillData, const nlohmann::json& traitData) {
    // Trait lines of the chosen nodes in the build's trait tree.
    const auto traits = build.value("traits", nlohmann::json::object());
    std::set<std::string> chosen;
    for (const auto& n : traits.value("nodes", nlohmann::json::array())) chosen.insert(n.value("name", ""));
    bool clockwork = false;
    for (const auto& tree : traitData) {
        if (tree.value("slug", "") != traits.value("tree", "")) continue;
        for (const auto& node : tree["nodes"]) {
            if (!chosen.contains(node.value("name", ""))) continue;
            for (const auto& lv : node["levels"])
                for (const char* key : {"affix", "server_affix"})
                    for (const auto& a : lv.value(key, nlohmann::json::array()))
                        if (a.get<std::string>().find("supported by Clockwork Core, replacing the support skill in the "
                                                      "second support skill slot") != std::string::npos)
                            clockwork = true;
        }
    }
    nlohmann::json& active = arrayAt(build["skills"], "active");
    if (active.empty() || !active[0].is_object()) return false;
    if (!clockwork) {
        // The trait was dropped: remove the support it had placed.
        for (auto& s : arrayAt(active[0], "supports"))
            if (s.is_object() && s.value("trait", false)) {
                s = nullptr;
                return true;
            }
        return false;
    }
    // Only spells that can be tangled (owner): not channelled, sentry, Terra, defensive, buff (Empower), summon
    // (Synthetic Troops are summons), curse or mobility spells.
    const auto* card = cardFor(skillData, active[0].value("name", ""));
    const auto tags = card ? card->value("tags", nlohmann::json::array()) : nlohmann::json::array();
    auto has = [&](const char* tag) { return std::find(tags.begin(), tags.end(), tag) != tags.end(); };
    bool tanglable = has("Spell");
    for (const char* tag : {"Channeled", "Sentry", "Terra", "Defensive", "Empower", "Summon", "Synthetic Troop", "Curse", "Mobility"})
        tanglable = tanglable && !has(tag);
    if (!tanglable) {
        // A skill that cannot be tangled loses the support the trait placed on it.
        for (auto& s : arrayAt(active[0], "supports"))
            if (s.is_object() && s.value("trait", false)) {
                s = nullptr;
                return true;
            }
        return false;
    }
    nlohmann::json& supports = arrayAt(active[0], "supports");
    while (supports.size() < kSupportSlots) supports.push_back(nullptr);
    if (supports[1].is_object() && supports[1].value("name", "") == "Clockwork Core") {
        // Builds saved before the marker: the trait's Clockwork Core is fixed in its slot.
        if (supports[1].value("trait", false)) return false;
        supports[1]["trait"] = true;
        return true;
    }
    // A Clockwork Core already in another slot swaps into slot 2, so nothing is lost and no gap opens;
    // otherwise whatever sat in slot 2 is replaced, as in the game.
    for (int k = 0; k < kSupportSlots; ++k)
        if (k != 1 && supports[k].is_object() && supports[k].value("name", "") == "Clockwork Core") {
            std::swap(supports[k], supports[1]);
            break;
        }
    supports[1] = {{"name", "Clockwork Core"}, {"trait", true}};
    return true;
}
} // namespace

// A gem level box for the entry `entry` returns (null when the slot is empty). The build keeps "level" only when
// it is not 20, the engine's default.
QSpinBox* SkillsEditor::levelBox(std::function<nlohmann::json*()> entry) {
    auto* box = new QSpinBox;
    box->setRange(1, kMaxGemLevel);
    box->setPrefix("Lv ");
    box->setValue(kDefaultGemLevel);
    box->setToolTip("Gem level, before \"+X Skill Level\" modifiers");
    connect(box, &QSpinBox::valueChanged, this, [this, entry](int level) {
        nlohmann::json* e = entry();
        if (updating_ || !e) return;
        e->erase("level_guessed");   // the player set it: no longer the game-log import's guess
        if (level == kDefaultGemLevel) e->erase("level");
        else (*e)["level"] = level;
        emit changed();
    });
    return box;
}

void SkillsEditor::showLevel(QSpinBox* box, const nlohmann::json* entry, bool leveled, const std::string& key) {
    box->setEnabled(entry && leveled);
    box->setValue(entry ? std::clamp(entry->value("level", kDefaultGemLevel), 1, kMaxGemLevel) : kDefaultGemLevel);
    levelKeys_[box] = entry && leveled ? key : std::string();
    showModifiedLevel(box);
}

// The box with the level the calculation uses after it, in teal: "Lv 20 (24)".
QWidget* SkillsEditor::withModifiedLevel(QSpinBox* box) {
    auto* holder = new QWidget;
    auto* row = new QHBoxLayout(holder);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4);
    auto* label = new QLabel;
    label->setStyleSheet("color: #3cc8b4; font-weight: bold;");
    label->setToolTip("The level with every \"+X Skill Level\" modifier (what the DPS uses)");
    label->hide();
    row->addWidget(box);
    row->addWidget(label);
    levelLabels_[box] = label;
    return holder;
}

// The level the calculation uses (from the last recalculation), when modifiers change it.
void SkillsEditor::showModifiedLevel(QSpinBox* box) {
    const auto at = levelLabels_.find(box);
    if (at == levelLabels_.end()) return;
    const std::string& key = levelKeys_[box];
    const auto it = key.empty() ? skillLevels_.end() : skillLevels_.find(key);
    const bool shown = it != skillLevels_.end() && it->second != box->value();
    at->second->setText(shown ? QString("(%1)").arg(it->second) : QString());
    at->second->setVisible(shown);
}

void SkillsEditor::setSkillLevels(const std::map<std::string, int>& levels) {
    skillLevels_ = levels;
    refreshAmmo();   // after any edit (the Hero tab's traits open or close the Special Ammo slots)
    for (const auto& [box, key] : levelKeys_) showModifiedLevel(box);
}

nlohmann::json* SkillsEditor::ammoEntry(int slot) {
    if (!build_ || slot < 0 || slot > 2 || !HeroEditor::specialAmmoEntry(*build_, slot).is_object()) return nullptr;
    nlohmann::json& a = (*build_)["traits"]["special_ammo"];
    if (a[slot].is_string()) a[slot] = nlohmann::json{{"name", a[slot].get<std::string>()}};
    return &a[slot];
}

// The Special Ammo section: the open slots, each with its support, gem level and modified level.
// Slot i's Full DPS box: a skill that deals the damage without being the main skill (the main skill kept to trigger
// something, e.g. Kitty Express) adds its DPS, worked out as if it were the main skill.
void SkillsEditor::addSlotChecks(int i, QGridLayout* activeGrid) {
    auto* full = new QCheckBox("Full DPS");
    full->setObjectName(QString("fullDps_%1").arg(i));
    full->setToolTip(i == 0 ? QString("The main skill is always in the full DPS.")
                            : QString("Include this skill's damage in the full DPS (worked out as if it were the main skill)."));
    activeGrid->addWidget(full, i, 3);
    activeFullDps_[i] = full;
    connect(full, &QCheckBox::toggled, this, [this, i](bool on) {
        if (updating_ || !build_ || i == 0) return;
        nlohmann::json& active = arrayAt((*build_)["skills"], "active");
        if (i >= static_cast<int>(active.size()) || !active[i].is_object()) return;
        if (on) active[i]["full_dps"] = true;
        else active[i].erase("full_dps");
        showRotationBoxes();
        emit changed();
    });
    // Slot i's Hand Cast box (owner, 2026-12-04): off, you never cast the skill yourself; a Medium, Preparation or a trigger
    // still can. Turns a hand-cast Empower buff off without taking the skill out, or leaves the main skill to its triggers
    // (Banishment: Shadow Strike casting Frost Spike on each Groundshaker jump).
    auto* hand = new QCheckBox("Hand Cast");
    hand->setObjectName(QString("handCast_%1").arg(i));
    hand->setToolTip("You cast this skill yourself. Off: only an Activation Medium, Preparation or a trigger casts it, so a\n"
                     "hand-cast buff stays off; for the main skill, with a Mobility skill cast by hand, you cast that one all\n"
                     "the time and its triggers cast the main skill.");
    activeGrid->addWidget(hand, i, 4);
    activeHandCast_[i] = hand;
    connect(hand, &QCheckBox::toggled, this, [this, i](bool on) {
        if (updating_ || !build_) return;
        nlohmann::json& active = arrayAt((*build_)["skills"], "active");
        if (i >= static_cast<int>(active.size()) || !active[i].is_object()) return;
        if (on) active[i].erase("hand_cast");
        else active[i]["hand_cast"] = false;
        showRotationBoxes();
        emit changed();
    });
    // Slot i's casts per rotation (owner, 2026-12-04): the Full DPS skills you cast by hand with a number here share your
    // time, each for its casts in one round ("3 Frost Spikes, then 1 Thunder Spike"); blank keeps the skill at its full rate.
    auto* rotation = new QSpinBox;
    rotation->setObjectName(QString("rotationCasts_%1").arg(i));
    rotation->setRange(0, 99);
    rotation->setSpecialValueText("-");
    rotation->setPrefix("Rotation: ");
    rotation->setToolTip("Casts of this skill in one round of your rotation, e.g. 3 Frost Spikes then 1 Thunder Spike.\n"
                         "The Full DPS skills you cast by hand with a number here share your time by it; each one's DPS is\n"
                         "scaled by its share. \"-\": not in a rotation, counted at its full rate.");
    activeGrid->addWidget(rotation, i, 5);
    activeRotation_[i] = rotation;
    connect(rotation, &QSpinBox::valueChanged, this, [this, i](int casts) {
        if (updating_ || !build_) return;
        nlohmann::json& active = arrayAt((*build_)["skills"], "active");
        if (i >= static_cast<int>(active.size()) || !active[i].is_object()) return;
        if (casts > 0) active[i]["rotation_casts"] = casts;
        else active[i].erase("rotation_casts");
        emit changed();
    });
}

// A rotation only counts between two or more Full DPS skills you cast by hand (SkillDps.cpp rotationShares), so the
// box shows only on those slots, and only when there are two (owner, 2026-12-04: only when necessary).
void SkillsEditor::showRotationBoxes() {
    const nlohmann::json* active = build_ && build_->contains("skills") ? &(*build_)["skills"]["active"] : nullptr;
    auto inRotation = [&](int i) {
        if (!active || !active->is_array() || i >= static_cast<int>(active->size()) || !(*active)[i].is_object()) return false;
        const nlohmann::json& slot = (*active)[i];
        return !slot.value("trait", false) && (i == 0 || slot.value("full_dps", false)) && slot.value("hand_cast", true);
    };
    int count = 0;
    for (int i = 0; i < kActiveSlots; ++i) count += inRotation(i);
    for (int i = 0; i < kActiveSlots; ++i) activeRotation_[i]->setVisible(count >= 2 && inRotation(i));
}

void SkillsEditor::refreshAmmo() {
    if (!ammoBox_) return;
    const std::vector<int> open = build_ ? HeroEditor::ammoSlotsOf(*build_) : std::vector<int>{};
    ammoBox_->setVisible(!open.empty());
    const bool was = updating_;
    updating_ = true;
    for (int k = 0; k < 3; ++k) {
        const bool shown = std::find(open.begin(), open.end(), k) != open.end();
        ammoRow_[k]->setVisible(shown);
        if (!shown) continue;
        const nlohmann::json entry = HeroEditor::specialAmmoEntry(*build_, k);
        const std::string name = entry.is_object() ? entry.value("name", "") : "";
        const nlohmann::json* card = name.empty() ? nullptr : cardFor(skillData_, name);
        ammoHex_[k]->setSkill(qs(name), skillColor(card), name.empty() ? QPixmap() : skillIcon(card, qs(name)));
        ammoPick_[k]->setText(name.empty() ? QString("Slot %1: (empty), double-click to pick a support").arg(k + 1)
                                           : QString("Slot %1: %2").arg(k + 1).arg(qs(name)));
        // Noble and Magnificent supports have stars and rolls, not levels (as on the board).
        const bool leveled = !name.empty() && !isCanvas(name) && !entry.contains("stars");
        nlohmann::json* stored = ammoEntry(k);
        showLevel(ammoLevel_[k], stored, leveled, "Special Ammo|" + name);
    }
    updating_ = was;
}

void SkillsEditor::selectAmmo(int slot) {
    selAmmo_ = slot;
    for (int k = 0; k < 3; ++k)
        if (ammoHex_[k]) ammoHex_[k]->setChecked(k == slot);
    if (slot >= 0)
        for (QAbstractButton* b : supportGroup_->buttons()) {   // the board's support slot is no longer the selection
            supportGroup_->setExclusive(false);
            b->setChecked(false);
            supportGroup_->setExclusive(true);
        }
    if (canvasBox_) showSupportDetails();
}

void SkillsEditor::clickAmmoForTest(int slot) { ammoHex_[slot]->click(); }

QString SkillsEditor::canvasPaneForTest() const { return canvasBox_->isHidden() ? QString() : canvasBox_->title(); }

void SkillsEditor::setCanvasStarsForTest(int stars) { canvasStars_->setValue(stars); }

void SkillsEditor::openAmmoPicker(int slot) {
    if (!build_) return;
    SkillCard::hideNow();
    std::vector<SkillPicker::Option> options;
    for (const QString& name : HeroEditor::ammoOptionsOf(*build_, skillData_, slot)) options.push_back({name});
    SkillPicker picker(skillData_, QString("Special Ammo slot %1").arg(slot + 1), std::move(options), this);
    picker.setRemovable(HeroEditor::specialAmmoEntry(*build_, slot).is_object());
    picker.levelOf = [this](const QString& name) {
        const auto it = skillLevels_.find("Special Ammo|" + name.toStdString());
        return it != skillLevels_.end() ? it->second : 20;
    };
    if (picker.exec() != QDialog::Accepted) return;
    if (picker.removeChosen()) setSpecialAmmo(slot, QString());
    else if (!picker.picked().isEmpty()) setSpecialAmmo(slot, picker.picked().front());
}

bool SkillsEditor::setSpecialAmmo(int slot, const QString& support) {
    if (!build_ || !HeroEditor::putSpecialAmmo(*build_, skillData_, slot, support)) return false;
    refreshAmmo();
    selectAmmo(slot);
    emit changed();
    return true;
}

QStringList SkillsEditor::ammoRowsForTest() const {
    QStringList out;
    if (!ammoBox_ || ammoBox_->isHidden()) return out;
    for (int k = 0; k < 3; ++k) {
        if (ammoRow_[k]->isHidden()) continue;
        const QLabel* modified = levelLabels_.count(ammoLevel_[k]) ? levelLabels_.at(ammoLevel_[k]) : nullptr;
        out << QString("%1: %2 Lv %3%4").arg(k + 1).arg(ammoPick_[k]->text().section(": ", 1)).arg(ammoLevel_[k]->value())
                   .arg(modified && !modified->isHidden() ? " " + modified->text() : QString());
    }
    return out;
}

// Whatever a trait, an item or anything else places ("trait" or "granted_by" on the entry) stays in its slot (owner,
// 2026-11-02): it is not replaced, removed or moved here; only dropping its source takes it away.
namespace {
bool givenByOther(const nlohmann::json& entry) {
    return entry.is_object() && (entry.value("trait", false) || entry.contains("granted_by"));
}
} // namespace

bool SkillsEditor::skillLocked(const std::string& kind, int index) const {
    if (!build_ || !build_->contains("skills") || index < 0) return false;
    const nlohmann::json& list = (*build_)["skills"].value(kind, nlohmann::json::array());
    return index < static_cast<int>(list.size()) && givenByOther(list[index]);
}

bool SkillsEditor::traitLocked(int supportSlot) const {
    if (!build_ || !build_->contains("skills") || selIndex_ < 0 || supportSlot < 0) return false;
    const nlohmann::json& list = (*build_)["skills"].value(selKind_, nlohmann::json::array());
    if (selIndex_ >= static_cast<int>(list.size()) || !list[selIndex_].is_object()) return false;
    const auto& supports = list[selIndex_].value("supports", nlohmann::json::array());
    return supportSlot < static_cast<int>(supports.size()) && givenByOther(supports[supportSlot]);
}

// The skill and support names the slots and pickers offer.
void SkillsEditor::collectSkillNames() {
    for (auto it = skillData_.begin(); it != skillData_.end(); ++it) {
        const QString name = qs(it->value("name", it.key()));
        // Tartarus and Origin Tartarus skills belong to followers (the Tartarus mechanic), not heroes (owner).
        if (name.startsWith("Tartarus:") || name.startsWith("Origin Tartarus:")) continue;
        // A skill only an item grants (True Flame Immolation from Immolating World) is never picked (owner).
        if (it->contains("granted_by")) continue;
        // Skills only Synthetic Troops and Spirit Magi use (owner, 2026-12-04; GameData marks them from minions.json).
        if (it->value("minion_skill", false) || it->value("not_slotted", false)) continue;
        // Skills traits place themselves: Vendetta, Youga's slot skills.
        if (placedByTrait(name)) continue;
        const auto tags = it->value("tags", nlohmann::json::array());
        const bool support = std::find(tags.begin(), tags.end(), "Support") != tags.end();
        // Active and passive slots each list their own kind (tlidb's index pages, scraper "skilltypes").
        const std::string category = it->value("category", "");
        if (support) supportNames_ << name;
        else if (category == "active") activeNames_ << name;
        else if (category == "passive") passiveNames_ << name;
        if (!support && std::find(tags.begin(), tags.end(), "Spirit Magus") != tags.end()) magusNames_ << name;
    }
    activeNames_.sort();
    passiveNames_.sort();
    supportNames_.sort();
}

SkillsEditor::SkillsEditor(const nlohmann::json& skillData, const nlohmann::json& traitData, QWidget* parent)
    : QWidget(parent), skillData_(skillData), traitData_(traitData) {
    collectSkillNames();

    // As in game: the skill slots in a column on the left, and the selected skill on a board with its five
    // support slots around it.
    auto* outer = new QHBoxLayout(this);
    auto* layout = new QVBoxLayout;
    outer->addLayout(layout, 0);
    auto* activeBox = new QGroupBox("Active skills (the first is the main skill)");
    auto* activeGrid = new QGridLayout(activeBox);
    skillGroup_ = new QButtonGroup(this);
    for (int i = 0; i < kActiveSlots; ++i) {
        auto* pick = new HexButton(40, false);
        pick->setCheckable(true);
        pick->setDragId(QString("active:%1").arg(i));
        pick->canDrop = [i](const QString& source) { return source.startsWith("active:") && source != QString("active:%1").arg(i); };
        pick->onDrop = [this, i](const QString& source) { moveSkill("active", source.section(':', 1).toInt(), i); };
        activeHex_[i] = pick;
        auto* combo = new QComboBox;
        combo->addItem("(empty)");
        combo->addItems(activeNames_);
        makeSearchable(combo);
        watchCardHover(pick, QString("active:%1").arg(i));
        watchCardHover(combo);
        combo->setMinimumContentsLength(20);
        combo->hide();
        auto* name = new QPushButton;
        name->setObjectName(QString("pickActive_%1").arg(i));
        name->setStyleSheet("text-align: left; padding: 5px 10px;");
        name->setMinimumWidth(200);
        // Myth, 2026-11-03: the left side only picks the slot; its skill is changed on the board.
        connect(name, &QPushButton::clicked, this, [this, i] { activeHex_[i]->click(); });
        activePick_[i] = name;
        activeGrid->addWidget(pick, i, 0);
        activeGrid->addWidget(combo, i, 1);
        activeGrid->addWidget(name, i, 1);
        activeLevel_[i] = levelBox([this, i]() -> nlohmann::json* {
            if (!build_) return nullptr;
            nlohmann::json& active = arrayAt((*build_)["skills"], "active");
            return i < static_cast<int>(active.size()) && active[i].is_object() ? &active[i] : nullptr;
        });
        activeGrid->addWidget(withModifiedLevel(activeLevel_[i]), i, 2);
        addSlotChecks(i, activeGrid);
        activeGrid->setColumnStretch(1, 1);
        skillGroup_->addButton(pick, i);
        activeSlots_[i] = combo;
        connect(combo, &QComboBox::currentIndexChanged, this, [this, i, combo] {
            if (updating_ || !build_) return;
            const QString name = combo->currentText();
            if (name != "(empty)" && !activeNames_.contains(name) && !(magiInActiveSlots() && magusNames_.contains(name))) return;
            nlohmann::json& skills = (*build_)["skills"];
            nlohmann::json& active = arrayAt(skills, "active");
            while (active.size() < kActiveSlots) active.push_back(nullptr);
            nlohmann::json supports = nlohmann::json::array();
            for (int s = 0; s < kSupportSlots; ++s) supports.push_back(nullptr);
            active[i] = name == "(empty)" ? nlohmann::json(nullptr)
                                          : nlohmann::json{{"name", name.toStdString()}, {"supports", supports}};
            if (i == 0) {
                skills["main"] = name == "(empty)" ? "" : name.toStdString();
                applyTraitSupports(*build_, skillData_, traitData_);
            }
            selectSkill("active", i);
            emit changed();
        });
    }
    connect(skillGroup_, &QButtonGroup::idClicked, this, [this](int id) {
        const std::string kind = id < kActiveSlots ? "active" : "passive";
        const int index = id < kActiveSlots ? id : id - kActiveSlots;
        selectSkill(kind, index);
    });
    layout->addWidget(activeBox);

    // Iris's Vigilant Breeze: the Spirit Magus you are Merged with (the Trait Skill takes the first in Skill Slot order).
    mergedRow_ = new QWidget;
    auto* mergedLayout = new QHBoxLayout(mergedRow_);
    mergedLayout->setContentsMargins(0, 0, 0, 0);
    mergedLayout->addWidget(new QLabel("Merged with:"));
    mergedMagus_ = new QComboBox;
    mergedMagus_->setObjectName("mergedMagus");
    mergedMagus_->setToolTip("Vigilant: the Spirit Magus you control. It gets Breeze and the Merged effects; the others are plain Magi "
                             "unless Happiest Reunion merges them all.");
    mergedLayout->addWidget(mergedMagus_, 1);
    connect(mergedMagus_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (updating_ || !build_ || index < 0) return;
        nlohmann::json& skills = (*build_)["skills"];
        if (index == 0) skills.erase("merged");
        else skills["merged"] = mergedMagus_->itemText(index).toStdString();
        emit changed();
    });
    // Spirit Magi in the map (owner, 2026-11-07): 2 across every summon skill (+1 per "Max Spirit Magi In Map" line); you choose
    // how many of each are out, "auto" fills them in Skill Slot order.
    magiBox_ = new QGroupBox("Spirit Magi in map");
    magiBox_->setObjectName("magiInMap");
    auto* magiLayout = new QVBoxLayout(magiBox_);
    auto* magiNote = new QLabel("At most 2 across all summon skills, +1 for each \"Max Spirit Magi In Map\" line. \"auto\": as many as the skill "
                                "can summon, in Skill Slot order, until the map is full.");
    magiNote->setWordWrap(true);
    magiLayout->addWidget(magiNote);
    auto* magiRows = new QWidget;
    magiForm_ = new QFormLayout(magiRows);
    magiForm_->setContentsMargins(0, 0, 0, 0);
    magiLayout->addWidget(magiRows);
    mergedRow_->hide();
    magiLayout->addWidget(mergedRow_);
    magiBox_->hide();
    layout->addWidget(magiBox_);

    // A Synthetic Troop Module's random affixes: 2 on a normal Module, 3 on an Ultimate one (its Ultimate affixes
    // too), 1 on a Single-affix one (ASSUMED: from the normal affixes). A game import gives the variant by its id.
    moduleBox_ = new QGroupBox("Module affixes");
    moduleBox_->setObjectName("moduleAffixes");
    moduleForm_ = new QFormLayout(moduleBox_);
    moduleVariant_ = new QComboBox;
    moduleVariant_->setObjectName("moduleVariant");
    moduleVariant_->addItem("Normal (2 affixes)", "normal");
    moduleVariant_->addItem("Ultimate (3 affixes, Aura Overwrite and Source Code too)", "ultimate");
    moduleVariant_->addItem("Single-affix (1 affix)", "single");
    moduleForm_->addRow("Variant", moduleVariant_);
    connect(moduleVariant_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_ || !build_) return;
        if (nlohmann::json* skill = selectedSkill()) {
            const QString variant = moduleVariant_->currentData().toString();
            skill->erase("module_ultimate");
            skill->erase("module_single");
            if (variant != "normal") (*skill)[variant == "ultimate" ? "module_ultimate" : "module_single"] = true;
            const std::size_t count = variant == "ultimate" ? 3 : variant == "single" ? 1 : 2;
            if (skill->contains("module_affixes") && (*skill)["module_affixes"].size() > count) {
                nlohmann::json& list = (*skill)["module_affixes"];
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(count), list.end());
            }
            if (variant != "ultimate" && skill->contains("module_affixes"))
                for (auto& a : (*skill)["module_affixes"])
                    if (a.is_string() && moduleAffixes_.value(a.get<std::string>(), nlohmann::json::object()).value("ultimate_only", false))
                        a = "";
            showModuleAffixes();
            emit changed();
        }
    });
    moduleBox_->hide();
    layout->addWidget(moduleBox_);

    auto* passiveBox = new QGroupBox("Passive skills");
    auto* passiveGrid = new QGridLayout(passiveBox);
    for (int i = 0; i < kPassiveSlots; ++i) {
        auto* pick = new HexButton(40, false);
        pick->setCheckable(true);
        pick->setDragId(QString("passive:%1").arg(i));
        pick->canDrop = [i](const QString& source) { return source.startsWith("passive:") && source != QString("passive:%1").arg(i); };
        pick->onDrop = [this, i](const QString& source) { moveSkill("passive", source.section(':', 1).toInt(), i); };
        passiveHex_[i] = pick;
        auto* combo = new QComboBox;
        combo->addItem("(empty)");
        combo->addItems(passiveNames_);
        makeSearchable(combo);
        watchCardHover(pick, QString("passive:%1").arg(i));
        watchCardHover(combo);
        combo->setMinimumContentsLength(20);
        combo->hide();
        auto* name = new QPushButton;
        name->setObjectName(QString("pickPassive_%1").arg(i));
        name->setStyleSheet("text-align: left; padding: 5px 10px;");
        name->setMinimumWidth(200);
        connect(name, &QPushButton::clicked, this, [this, i] { passiveHex_[i]->click(); });
        passivePick_[i] = name;
        auto* enabled = new QCheckBox("Enabled");
        passiveGrid->addWidget(pick, i, 0);
        passiveGrid->addWidget(combo, i, 1);
        passiveGrid->addWidget(name, i, 1);
        passiveLevel_[i] = levelBox([this, i]() -> nlohmann::json* {
            if (!build_) return nullptr;
            nlohmann::json& passive = arrayAt((*build_)["skills"], "passive");
            return i < static_cast<int>(passive.size()) && passive[i].is_object() ? &passive[i] : nullptr;
        });
        passiveGrid->addWidget(withModifiedLevel(passiveLevel_[i]), i, 2);
        passiveGrid->addWidget(enabled, i, 3);
        auto* magusFull = new QCheckBox("Full DPS");
        magusFull->setObjectName(QString("passiveFullDps_%1").arg(i));
        magusFull->setToolTip("Include this Spirit Magus' damage in the full DPS.");
        passiveGrid->addWidget(magusFull, i, 4);
        passiveFullDps_[i] = magusFull;
        connect(magusFull, &QCheckBox::toggled, this, [this, i](bool on) {
            if (updating_ || !build_) return;
            nlohmann::json& passive = arrayAt((*build_)["skills"], "passive");
            if (i >= static_cast<int>(passive.size()) || !passive[i].is_object()) return;
            if (on) passive[i]["full_dps"] = true;
            else passive[i].erase("full_dps");
            emit changed();
        });
        passiveGrid->setColumnStretch(1, 1);
        skillGroup_->addButton(pick, kActiveSlots + i);
        passiveSlots_[i] = combo;
        passiveEnabled_[i] = enabled;
        connect(combo, &QComboBox::currentIndexChanged, this, [this, i, combo] {
            if (updating_ || !build_) return;
            const QString name = combo->currentText();
            if (name != "(empty)" && !passiveNames_.contains(name)) return;
            nlohmann::json& passive = arrayAt((*build_)["skills"], "passive");
            while (passive.size() < kPassiveSlots) passive.push_back(nullptr);
            nlohmann::json supports = nlohmann::json::array();
            for (int s = 0; s < kSupportSlots; ++s) supports.push_back(nullptr);
            passive[i] = name == "(empty)" ? nlohmann::json(nullptr)
                                           : nlohmann::json{{"name", name.toStdString()}, {"enabled", true}, {"supports", supports}};
            selectSkill("passive", i);
            emit changed();
        });
        connect(enabled, &QCheckBox::toggled, this, [this, i](bool on) {
            if (updating_ || !build_) return;
            nlohmann::json& passive = arrayAt((*build_)["skills"], "passive");
            if (i >= static_cast<int>(passive.size()) || !passive[i].is_object()) return;
            passive[i]["enabled"] = on;
            emit changed();
        });
    }
    layout->addWidget(passiveBox);

    // Ranger of Glory's Special Ammo, the Hero tab's slots: shown while Ammo Expert or Well Prepared is picked.
    ammoBox_ = new QGroupBox("Special Ammo");
    ammoBox_->setObjectName("specialAmmoBox");
    ammoBox_->setToolTip("The Special Ammo slots of the Ranger of Glory traits (also on the Hero tab). A special ammo\n"
                         "gives the shot that consumes it its support.");
    auto* ammoGrid = new QGridLayout(ammoBox_);
    for (int k = 0; k < 3; ++k) {
        auto* hex = new HexButton(40, false);
        hex->setCheckable(true);
        ammoHex_[k] = hex;
        watchCardHover(hex, QString("ammo:%1").arg(k));
        // A click selects the slot (a Magnificent or Noble support's stars and roll in the pane below the board), a
        // double click opens the picker (owner, 2026-11-08).
        hex->setProperty("tobAmmoSlot", k);
        connect(hex, &QAbstractButton::clicked, this, [this, k] { selectAmmo(k); });
        auto* name = new QPushButton;
        name->setObjectName(QString("pickAmmo_%1").arg(k));
        name->setStyleSheet("text-align: left; padding: 5px 10px;");
        name->setMinimumWidth(200);
        name->setProperty("tobAmmoSlot", k);
        name->installEventFilter(this);
        connect(name, &QPushButton::clicked, this, [this, k] { selectAmmo(k); });
        ammoPick_[k] = name;
        ammoLevel_[k] = levelBox([this, k] { return ammoEntry(k); });
        auto* note = new QLabel(k == 2 ? "Magnificent / Noble" : "");
        note->setStyleSheet("color: #8a88a0;");
        ammoNote_[k] = note;
        auto* row = new QWidget;
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->addWidget(hex);
        rowLayout->addWidget(name, 1);
        rowLayout->addWidget(withModifiedLevel(ammoLevel_[k]));
        rowLayout->addWidget(note);
        ammoRow_[k] = row;
        ammoGrid->addWidget(row, k, 0);
    }
    ammoBox_->hide();
    layout->addWidget(ammoBox_);

    layout->addStretch(1);
    auto* right = new QVBoxLayout;
    outer->addLayout(right, 1);
    board_ = new SkillBoard;
    centreHex_ = new HexButton(92, true, board_);
    centreHex_->setFocusPolicy(Qt::NoFocus);
    centreHex_->setObjectName("skillCentre");
    centreHex_->setOnDark(true);
    watchCardHover(centreHex_, "centre");
    // The board's skill hexagon picks the selected slot's skill (Myth, 2026-11-03: all on the right side).
    connect(centreHex_, &QAbstractButton::clicked, this, [this] {
        if (selIndex_ >= 0) openSkillPicker(selKind_, selIndex_);
    });
    centreHex_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(centreHex_, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        if (selIndex_ < 0 || !build_) return;
        QMenu menu;
        QAction* change = menu.addAction(selectedSkill() ? "Change skill..." : "Select skill...");
        change->setEnabled(!skillLocked(selKind_, selIndex_));
        QAction* remove = menu.addAction("Remove skill");
        remove->setEnabled(selectedSkill() && !skillLocked(selKind_, selIndex_));
        QAction* chosen = menu.exec(centreHex_->mapToGlobal(at));
        if (chosen == change) openSkillPicker(selKind_, selIndex_);
        else if (chosen == remove) setSkillAt(selKind_, selIndex_, QString());
    });
    supportGroup_ = new QButtonGroup(this);
    for (int k = 0; k < kSupportSlots; ++k) {
        auto* cell = new QWidget(board_);
        auto* cellLayout = new QVBoxLayout(cell);
        cellLayout->setContentsMargins(0, 0, 0, 0);
        cellLayout->setSpacing(2);
        auto* pick = new HexButton(74, true);   // owner, 2026-11-02: bigger than they were (58)
        pick->setCheckable(true);
        pick->setOnDark(true);
        pick->canDrop = [this, k](const QString& source) {
            return source.startsWith("support:") && canMoveSupport(source.section(':', 1).toInt(), k);
        };
        pick->onDrop = [this, k](const QString& source) { moveSupport(source.section(':', 1).toInt(), k); };
        auto* combo = new RankedCombo;
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(14);
        makeSearchable(combo);
        // Opening the list ranks the options by the build's DPS with each in this slot.
        combo->beforePopup = [this, k] { rankSupports(k); };
        combo->view()->setItemDelegate(new DpsChangeDelegate(combo));
        combo->completer()->popup()->setItemDelegate(new DpsChangeDelegate(combo));
        cellLayout->addWidget(pick, 0, Qt::AlignHCenter);
        cellLayout->addWidget(combo);
        combo->hide();
        cell->setFixedWidth(176);
        supportCell_[k] = cell;
        supportHex_[k] = pick;
        supportLevel_[k] = levelBox([this, k]() -> nlohmann::json* {
            nlohmann::json* skill = selectedSkill();
            if (!skill) return nullptr;
            nlohmann::json& list = arrayAt(*skill, "supports");
            return k < static_cast<int>(list.size()) && list[k].is_object() ? &list[k] : nullptr;
        });
        cellLayout->addWidget(withModifiedLevel(supportLevel_[k]), 0, Qt::AlignHCenter);
        supportGroup_->addButton(pick, k);
        pick->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(pick, &QWidget::customContextMenuRequested, this, [this, k, pick](const QPoint& at) {
            QMenu menu;
            QAction* change = menu.addAction("Change support...");
            change->setEnabled(selectedSkill() && !traitLocked(k));
            QAction* remove = menu.addAction("Remove support");
            remove->setEnabled(canRemoveSupport(k));
            QAction* chosen = menu.exec(pick->mapToGlobal(at));
            if (chosen == remove) removeSupport(k);
            else if (chosen == change) openSupportPicker(k);
        });
        supportSlots_[k] = combo;
        // Hovering a support in the dropdown shows its card with the DPS change of putting it in this slot.
        combo->view()->viewport()->setProperty("tobSupportSlot", k);
        combo->completer()->popup()->viewport()->setProperty("tobSupportSlot", k);
        watchCardHover(combo);
        watchCardHover(pick, QString("support:%1").arg(k));
        connect(combo, &QComboBox::currentIndexChanged, this, [this, k, combo] {
            nlohmann::json* skill = selectedSkill();
            if (updating_ || !skill) return;
            const QString name = combo->currentText();
            if (name != "(empty)" && combo->findText(name) < 0) return;
            if (name == "(empty)") {
                if (!removeSupport(k)) showSupports();
                return;
            }
            nlohmann::json& supports = arrayAt(*skill, "supports");
            while (supports.size() < kSupportSlots) supports.push_back(nullptr);
            nlohmann::json after = supports;
            after[k] = name == "(empty)" ? nlohmann::json(nullptr) : nlohmann::json{{"name", name.toStdString()}};
            if (hasSupportGap(after) && !hasSupportGap(supports)) {   // slots fill in order
                showSupports();
                return;
            }
            supports[k] = after[k];
            selSupport_ = k;
            if (supports[k].is_object()) initSupport(supports[k]);
            showSupports();
            emit changed();
        });
    }
    connect(supportGroup_, &QButtonGroup::idClicked, this, [this](int k) {
        selectAmmo(-1);
        selSupport_ = k;
        showSupportDetails();
        // An empty slot opens the support picker; a filled one shows its details (double-click to change it).
        if (selectedSkill() && !selectedSupport() && !traitLocked(k)) openSupportPicker(k);
    });
    connect(board_, &SkillBoard::resized, this, [this] { placeBoard(); });
    right->addWidget(board_, 1);

    // Activation Mediums have tiers instead of levels, one per line (owner); most also offer a Cooldown or a
    // Duration bonus. The tier boxes are made per medium in showMedium.
    mediumBox_ = new QGroupBox("Activation Medium");
    auto* mediumForm = new QFormLayout(mediumBox_);
    auto* tiers = new QWidget;
    mediumTierForm_ = new QFormLayout(tiers);
    mediumTierForm_->setContentsMargins(0, 0, 0, 0);
    mediumBonus_ = new QComboBox;
    mediumBonus_->addItem("Cooldown Recovery Speed", "cooldown");
    mediumBonus_->addItem("Duration", "duration");
    mediumRoll_ = new RollEditor;
    mediumForm->addRow(tiers);
    mediumForm->addRow("Bonus", mediumBonus_);
    mediumForm->addRow(mediumRoll_);
    right->addWidget(mediumBox_);
    connect(mediumBonus_, &QComboBox::currentIndexChanged, this, [this] {
        if (!updating_) mediumEdited();
    });
    connect(mediumRoll_, &RollEditor::changed, this, [this] {
        nlohmann::json* sup = selectedSupport();
        if (updating_ || !sup) return;
        (*sup)["values"] = mediumRoll_->values();
        emit changed();
    });

    // Divinity Canvas supports (Noble, Magnificent): stars and their rolled lines.
    canvasBox_ = new QGroupBox("Canvas support");
    auto* canvasForm = new QFormLayout(canvasBox_);
    canvasStars_ = new QSpinBox;
    canvasStars_->setRange(1, 5);
    canvasRoll_ = new RollEditor;
    canvasTier_ = new QComboBox;
    canvasTierLabel_ = new QLabel("Tier");
    canvasForm->addRow("Stars", canvasStars_);
    canvasForm->addRow(canvasTierLabel_, canvasTier_);
    canvasForm->addRow(canvasRoll_);
    right->addWidget(canvasBox_);
    connect(canvasStars_, &QSpinBox::valueChanged, this, [this](int stars) {
        nlohmann::json* sup = selectedSupport();
        if (updating_ || !sup) return;
        (*sup)["stars"] = stars;
        emit changed();
    });
    // A new tier: its rolls start at the top of their ranges.
    connect(canvasTier_, &QComboBox::currentIndexChanged, this, [this] {
        nlohmann::json* sup = selectedSupport();
        if (updating_ || !sup) return;
        (*sup)["tier"] = canvasTier_->currentData().toString().toStdString();
        sup->erase("values");
        sup->erase("lines");
        showSupportDetails();
        storeCanvasLines(*sup);
        emit changed();
    });
    connect(canvasRoll_, &RollEditor::changed, this, [this] {
        nlohmann::json* sup = selectedSupport();
        if (updating_ || !sup) return;
        storeCanvasLines(*sup);
        emit changed();
    });
}

// Support slots around the centre skill, as in game (owner): slot 1 on top, then anticlockwise to slot 5 (the
// 100-Energy one) at the top right.
void SkillsEditor::placeBoard() {
    const QPoint c = board_->centre();
    centreHex_->resize(centreHex_->sizeHint());
    centreHex_->move(c.x() - centreHex_->width() / 2, c.y() - 49);
    for (int k = 0; k < kSupportSlots; ++k) {
        const QPoint p = board_->slotCentre(k);
        QWidget* cell = supportCell_[k];
        cell->adjustSize();
        cell->move(p.x() - cell->width() / 2, p.y() - 40);
    }
}

bool SkillsEditor::moveSkill(const std::string& kind, int from, int to) {
    const int slotCount = kind == "active" ? kActiveSlots : kPassiveSlots;
    if (!build_ || from == to || from < 0 || to < 0 || from >= slotCount || to >= slotCount) return false;
    nlohmann::json& skills = (*build_)["skills"];
    nlohmann::json& list = arrayAt(skills, kind.c_str());
    while (static_cast<int>(list.size()) < slotCount) list.push_back(nullptr);
    if (!list[from].is_object()) return false;
    if (skillLocked(kind, from) || skillLocked(kind, to)) return false;   // an item's skill stays in its slot
    std::swap(list[from], list[to]);
    if (kind == "active") {
        // Supports a hero trait placed belong to the main skill: a skill leaving slot 1 leaves them behind, and
        // the trait places them again on the new main skill.
        for (int i = 1; i < slotCount; ++i)
            if (list[i].is_object())
                for (auto& s : arrayAt(list[i], "supports"))
                    if (s.is_object() && s.value("trait", false)) s = nullptr;
        skills["main"] = list[0].is_object() ? list[0].value("name", "") : "";
        applyTraitSupports(*build_, skillData_, traitData_);
    }
    selectSkill(kind, to);
    emit changed();
    return true;
}

bool SkillsEditor::canMoveSupport(int from, int to) {
    nlohmann::json* skill = selectedSkill();
    if (!skill || from == to || from < 0 || to < 0 || from >= kSupportSlots || to >= kSupportSlots) return false;
    if (traitLocked(from) || traitLocked(to)) return false;
    const nlohmann::json& list = arrayAt(*skill, "supports");
    auto at = [&](int k) { return k < static_cast<int>(list.size()) ? list[k] : nlohmann::json(); };
    // A support with a required slot (Activation Medium, Magnificent, Noble) only fits that slot.
    auto fits = [&](const nlohmann::json& sup, int k) {
        if (!sup.is_object()) return true;
        const nlohmann::json* card = cardFor(skillData_, sup.value("name", ""));
        const int want = card ? requiredSupportSlot(*card) : 0;
        return want == 0 || want == k + 1;
    };
    if (!at(from).is_object() || !fits(at(from), to) || !fits(at(to), from)) return false;
    nlohmann::json after = list;
    while (static_cast<int>(after.size()) < kSupportSlots) after.push_back(nullptr);
    std::swap(after[from], after[to]);
    return !hasSupportGap(after) || hasSupportGap(list);
}

bool SkillsEditor::moveSupport(int from, int to) {
    if (!canMoveSupport(from, to)) return false;
    nlohmann::json& list = arrayAt(*selectedSkill(), "supports");
    while (static_cast<int>(list.size()) < kSupportSlots) list.push_back(nullptr);
    std::swap(list[from], list[to]);
    selSupport_ = to;
    showSupports();
    emit changed();
    return true;
}

// The supports left after emptying a slot: only that slot is emptied, the others stay where they are (owner,
// 2026-10-31).
static nlohmann::json withoutSupport(const nlohmann::json& list, int slot) {
    nlohmann::json after = list;
    while (static_cast<int>(after.size()) < kSupportSlots) after.push_back(nullptr);
    after[slot] = nullptr;
    return after;
}

bool SkillsEditor::canRemoveSupport(int slot) {
    nlohmann::json* skill = selectedSkill();
    if (!skill || slot < 0 || slot >= kSupportSlots || traitLocked(slot)) return false;
    const nlohmann::json& list = arrayAt(*skill, "supports");
    if (slot >= static_cast<int>(list.size()) || !list[slot].is_object()) return false;
    return true;
}

bool SkillsEditor::removeSupport(int slot) {
    if (!canRemoveSupport(slot)) return false;
    nlohmann::json& list = arrayAt(*selectedSkill(), "supports");
    list = withoutSupport(list, slot);
    selSupport_ = slot;
    showSupports();
    emit changed();
    return true;
}

void SkillsEditor::setEnergy(double total, double spent) {
    energyTotal_ = total;
    energySpent_ = spent;
    board_->setEnergy(total, spent);
    showSupports();
}

namespace {

// A game import keeps a Module's affixes as the log's ids ("module_affix_ids"): name them from module_affixes.json.
bool nameModuleAffixes(nlohmann::json& build, const nlohmann::json& moduleAffixes) {
    bool changed = false;
    if (!build.contains("skills") || !moduleAffixes.is_object()) return false;
    for (auto& a : arrayAt(build["skills"], "active")) {
        if (!a.is_object() || !a.contains("module_affix_ids")) continue;
        nlohmann::json names = nlohmann::json::array();
        for (const auto& id : a["module_affix_ids"])
            for (auto it = moduleAffixes.begin(); it != moduleAffixes.end(); ++it)
                if (it->is_object() && id.is_number() && it->value("id", 0LL) == id.get<long long>()) names.push_back(it.key());
        if (!names.empty()) a["module_affixes"] = names;
        if (names.size() > 2) a["module_ultimate"] = true;
        a.erase("module_affix_ids");
        changed = true;
    }
    return changed;
}

} // namespace

void SkillsEditor::setModuleAffixes(const nlohmann::json& affixes) {
    moduleAffixes_ = affixes;
    moduleLayout_.clear();
    if (build_ && nameModuleAffixes(*build_, moduleAffixes_)) emit changed();
    refresh();
}

void SkillsEditor::setBuild(nlohmann::json* build, bool keepView) {
    build_ = build;
    if (build_) {
        nameModuleAffixes(*build_, moduleAffixes_);
        normalize(*build_, skillData_);
        applyTraitSupports(*build_, skillData_, traitData_);
    }
    // The selected slot stays (alpha feedback, 2026-11-01: Undo went back to the first skill), even when Undo emptied it.
    if (keepView && build_ && selIndex_ >= 0) refresh();
    else selectSkill("active", 0);
    refreshAmmo();
}

void SkillsEditor::selectSkill(const std::string& kind, int index) {
    selKind_ = kind;
    selIndex_ = index;
    selSupport_ = 0;
    selectAmmo(-1);
    refresh();
}

nlohmann::json* SkillsEditor::selectedSkill() {
    if (!build_) return nullptr;
    nlohmann::json& list = arrayAt((*build_)["skills"], selKind_.c_str());
    if (selIndex_ < 0 || selIndex_ >= static_cast<int>(list.size()) || !list[selIndex_].is_object()) return nullptr;
    return &list[selIndex_];
}

nlohmann::json* SkillsEditor::selectedSupport() {
    if (selAmmo_ >= 0) return ammoEntry(selAmmo_);
    nlohmann::json* skill = selectedSkill();
    if (!skill) return nullptr;
    nlohmann::json& list = arrayAt(*skill, "supports");
    if (selSupport_ < 0 || selSupport_ >= static_cast<int>(list.size()) || !list[selSupport_].is_object()) return nullptr;
    return &list[selSupport_];
}

void SkillsEditor::refresh() {
    const bool wasUpdating = updating_;
    updating_ = true;
    if (build_) {
        nlohmann::json& skills = (*build_)["skills"];
        nlohmann::json& active = arrayAt(skills, "active");
        for (int i = 0; i < kActiveSlots; ++i) {
            const bool filled = i < static_cast<int>(active.size()) && active[i].is_object();
            // A skill an item grants is shown in its slot, locked: only taking the item off removes it.
            // Or one a trait places (Vendetta's Sting's Vendetta, fixed at level 20).
            const bool placed = filled && active[i].value("trait", false);
            const bool granted = filled && (active[i].contains("granted_by") || placed);
            const QString shown = filled ? qs(active[i].value("name", "")) : "(empty)";
            QComboBox* combo = activeSlots_[i];
            for (int k = combo->count() - 1; k > 0; --k)
                if (!activeNames_.contains(combo->itemText(k)) && combo->itemText(k) != shown &&
                    !(magiInActiveSlots() && magusNames_.contains(combo->itemText(k)))) combo->removeItem(k);
            if (magiInActiveSlots())
                for (const QString& magus : magusNames_)
                    if (combo->findText(magus) < 0) combo->addItem(magus);
            if (granted && combo->findText(shown) < 0) combo->addItem(shown);
            combo->setCurrentIndex(std::max(0, combo->findText(shown)));
            combo->setEnabled(!granted);
            combo->setToolTip(placed    ? QString("Placed by the hero trait: it replaces this slot's skill, at a fixed level %1.")
                                                .arg(active[i].value("level", kDefaultGemLevel))
                              : granted ? QString("Granted by %1: it replaces the main skill.").arg(qs(active[i].value("granted_by", "")))
                                        : QString());
            activeLevel_[i]->setMaximum(granted ? std::max(kMaxGemLevel, active[i].value("level", kDefaultGemLevel)) : kMaxGemLevel);
            showLevel(activeLevel_[i], filled ? &active[i] : nullptr, true, filled ? active[i].value("name", "") : "");
            if (granted) {   // the item's level, as it is
                activeLevel_[i]->setValue(active[i].value("level", kDefaultGemLevel));
                activeLevel_[i]->setEnabled(false);
            }
            activeFullDps_[i]->setEnabled(filled && i > 0 && !placed);
            activeFullDps_[i]->setChecked(filled && (i == 0 || active[i].value("full_dps", false)));
            activeHandCast_[i]->setEnabled(filled && !placed);
            activeHandCast_[i]->setChecked(filled && active[i].value("hand_cast", true));
            activeRotation_[i]->setEnabled(filled && !placed);
            activeRotation_[i]->setValue(filled ? active[i].value("rotation_casts", 0) : 0);
            if (i == kActiveSlots - 1) showRotationBoxes();
            const nlohmann::json* card = filled ? cardFor(skillData_, active[i].value("name", "")) : nullptr;
            activeHex_[i]->setSkill(filled ? qs(active[i].value("name", "")) : QString(), skillColor(card), skillIcon(card));
            activePick_[i]->setText(filled ? qs(active[i].value("name", "")) : QString("Select skill"));
            activePick_[i]->setEnabled(!granted);
            activePick_[i]->setToolTip(granted ? combo->toolTip() : QString("Click to choose this slot's skill"));
        }
        nlohmann::json& passive = arrayAt(skills, "passive");
        for (int i = 0; i < kPassiveSlots; ++i) {
            const bool filled = i < static_cast<int>(passive.size()) && passive[i].is_object();
            passiveSlots_[i]->setCurrentIndex(
                std::max(0, passiveSlots_[i]->findText(filled ? qs(passive[i].value("name", "")) : "(empty)")));
            passiveEnabled_[i]->setEnabled(filled);
            passiveEnabled_[i]->setChecked(filled && passive[i].value("enabled", true));
            showLevel(passiveLevel_[i], filled ? &passive[i] : nullptr, true, filled ? passive[i].value("name", "") : "");
            const nlohmann::json* card = filled ? cardFor(skillData_, passive[i].value("name", "")) : nullptr;
            const bool magus = card && card->value("tags", nlohmann::json::array()).dump().find("Spirit Magus") != std::string::npos;
            passiveFullDps_[i]->setVisible(magus);
            passiveFullDps_[i]->setChecked(magus && passive[i].value("full_dps", false));
            passiveHex_[i]->setSkill(filled ? qs(passive[i].value("name", "")) : QString(), skillColor(card), skillIcon(card));
            passivePick_[i]->setText(filled ? qs(passive[i].value("name", "")) : QString("Select skill"));
            passivePick_[i]->setToolTip("Click to choose this slot's skill");
        }
        const int id = selKind_ == "active" ? selIndex_ : kActiveSlots + selIndex_;
        if (QAbstractButton* b = skillGroup_->button(id)) b->setChecked(true);
        // "Merged with": the Spirit Magus summons in Skill Slot order, for Vigilant Breeze.
        QStringList magi;
        for (const nlohmann::json* list : {&active, &passive})
            for (const auto& slot : *list) {
                const QString name = slot.is_object() ? qs(slot.value("name", "")) : QString();
                if (!name.isEmpty() && magusNames_.contains(name) && !magi.contains(name)) magi << name;
            }
        const bool vigilant = build_->value("traits", nlohmann::json::object()).value("tree", "") == "Vigilant_Breeze";
        mergedRow_->setVisible(vigilant && !magi.isEmpty());
        magiBox_->setVisible(!magi.isEmpty());
        auto outOf = [&](const QString& name) {
            for (nlohmann::json* list : {&active, &passive})
                for (auto& s : *list)
                    if (s.is_object() && qs(s.value("name", "")) == name)
                        return s.contains("magi_out") && s["magi_out"].is_number() ? s["magi_out"].get<int>() : -1;
            return -1;
        };
        if (magi == magiShown_) {
            for (int row = 0; row < magiForm_->rowCount(); ++row)
                if (auto* spin = qobject_cast<QSpinBox*>(magiForm_->itemAt(row, QFormLayout::FieldRole)->widget()))
                    spin->setValue(outOf(magi[row]));
        } else {
        magiShown_ = magi;
        while (magiForm_->rowCount() > 0) magiForm_->removeRow(0);
        for (const QString& name : magi) {
            auto* spin = new QSpinBox;
            spin->setRange(-1, 3);
            spin->setSpecialValueText("auto");
            spin->setValue(outOf(name));
            spin->setToolTip("How many of this skill's Spirit Magi are out (kept to what it can summon and to the map's cap)");
            connect(spin, &QSpinBox::valueChanged, this, [this, name](int value) {
                if (updating_ || !build_) return;
                nlohmann::json& sk = (*build_)["skills"];
                for (const char* kind : {"active", "passive"})
                    for (auto& s : arrayAt(sk, kind))
                        if (s.is_object() && qs(s.value("name", "")) == name) {
                            if (value < 0) s.erase("magi_out");
                            else s["magi_out"] = value;
                            emit changed();
                            return;
                        }
            });
            magiForm_->addRow(name + ":", spin);
        }
        }
        mergedMagus_->clear();
        mergedMagus_->addItem(magi.isEmpty() ? QString("(none)") : QString("First in slot order (%1)").arg(magi.front()));
        mergedMagus_->addItems(magi);
        mergedMagus_->setCurrentIndex(std::max(0, static_cast<int>(magi.indexOf(qs(skills.value("merged", "")))) + 1));
    }
    showModuleAffixes();
    updating_ = wasUpdating;
    showSupports();
}

void SkillsEditor::showModuleAffixes() {
    nlohmann::json* skill = selKind_ == "active" ? selectedSkill() : nullptr;
    const nlohmann::json* card = skill ? cardFor(skillData_, skill->value("name", "")) : nullptr;
    const auto tags = card ? card->value("tags", nlohmann::json::array()) : nlohmann::json::array();
    const bool module = card && std::find(tags.begin(), tags.end(), "Synthetic Troop") != tags.end() &&
                        skill->value("name", "").starts_with("Module:") && moduleAffixes_.is_object() && !moduleAffixes_.empty();
    moduleBox_->setVisible(module);
    if (!module) return;
    const bool ultimate = skill->value("module_ultimate", false);
    const bool single = !ultimate && skill->value("module_single", false);
    const std::string layoutKey = skill->value("name", "") + (ultimate ? "|u" : single ? "|s" : "|n") + std::to_string(selIndex_);
    const bool wasUpdating = updating_;
    updating_ = true;
    moduleVariant_->setCurrentIndex(ultimate ? 1 : single ? 2 : 0);
    if (layoutKey != moduleLayout_) {
        moduleLayout_ = layoutKey;
        while (moduleForm_->rowCount() > 1) moduleForm_->removeRow(1);
        moduleBoxes_.clear();
        QStringList names;
        for (auto it = moduleAffixes_.begin(); it != moduleAffixes_.end(); ++it)
            if (!it.key().starts_with("_") && (ultimate || !it->value("ultimate_only", false))) names << qs(it.key());
        for (int k = 0; k < (ultimate ? 3 : single ? 1 : 2); ++k) {
            auto* combo = new QComboBox;
            combo->addItem("(none)");
            combo->addItems(names);
            for (int i = 1; i < combo->count(); ++i) {
                QStringList lines;
                for (const auto& l : moduleAffixes_[combo->itemText(i).toStdString()].value("lines", nlohmann::json::array()))
                    lines << qs(l.get<std::string>());
                combo->setItemData(i, lines.join('\n'), Qt::ToolTipRole);
            }
            makeSearchable(combo);
            connect(combo, &QComboBox::currentIndexChanged, this, [this] {
                if (updating_ || !build_) return;
                nlohmann::json* target = selectedSkill();
                if (!target) return;
                nlohmann::json list = nlohmann::json::array();
                for (QComboBox* b : moduleBoxes_) list.push_back(b->currentIndex() > 0 ? b->currentText().toStdString() : std::string());
                (*target)["module_affixes"] = list;
                emit changed();
            });
            moduleForm_->addRow(QString("Affix %1").arg(k + 1), combo);
            moduleBoxes_.push_back(combo);
        }
    }
    moduleBox_->setTitle(QString("Module affixes (%1)").arg(qs(skill->value("name", ""))));
    const nlohmann::json current = skill->value("module_affixes", nlohmann::json::array());
    for (std::size_t k = 0; k < moduleBoxes_.size(); ++k) {
        const QString have = k < current.size() && current[k].is_string() ? qs(current[k].get<std::string>()) : QString();
        moduleBoxes_[k]->setCurrentIndex(std::max(0, have.isEmpty() ? 0 : moduleBoxes_[k]->findText(have)));
    }
    updating_ = wasUpdating;
}

// The supports that can go in slot k (0-based) of the selected skill: Activation Mediums only in slot 1,
// that skill's Magnificent supports only in slot 3 and its Noble supports only in slot 5, everything else
// in any slot.
QStringList SkillsEditor::supportsForSlot(int k, const QString& skill, const std::vector<std::string>& alongside) const {
    QStringList out;
    for (const QString& name : supportNames_) {
        const nlohmann::json* card = cardFor(skillData_, name.toStdString());
        const int want = card ? requiredSupportSlot(*card) : 0;
        if (want && want != k + 1) continue;
        if (isCanvas(name.toStdString()) && !name.startsWith(skill + ":")) continue;
        // Supports whose card rules this skill out are not offered (one the build already has stays, see showSupports).
        if (!skill.isEmpty() &&
            tob::supportFits(skillData_, skill.toStdString(), name.toStdString(), nullptr, alongside) == tob::SupportFit::DoesNotFit)
            continue;
        out << name;
    }
    return out;
}

void SkillsEditor::showSupports() {
    const bool wasUpdating = updating_;
    updating_ = true;
    nlohmann::json* skill = selectedSkill();
    const QString skillName = skill ? qs(skill->value("name", "")) : QString();
    const bool passive = selKind_ == "passive";
    board_->setPassive(passive);
    const nlohmann::json* skillCard = skill ? cardFor(skillData_, skillName.toStdString()) : nullptr;
    centreHex_->setSkill(skillName, skillColor(skillCard), skillIcon(skillCard));
    centreHex_->setPill(skill ? (passive ? "Passive Skill" : "Active Skill") : QString(),
                        passive ? QColor(230, 90, 90) : QColor(110, 170, 240));
    // Energy: slots up to the last one in use are unlocked; a further slot needs the Energy of every slot up to it.
    const double* cost = passive ? tob::kPassiveSupportSlotEnergy : tob::kActiveSupportSlotEnergy;
    int lastUsed = -1;
    if (skill) {
        const nlohmann::json& list = arrayAt(*skill, "supports");
        for (int k = 0; k < kSupportSlots && k < static_cast<int>(list.size()); ++k)
            if (list[k].is_object()) lastUsed = k;
    }
    const double left = energyTotal_ - energySpent_;
    double unlock = 0;
    for (int k = 0; k < kSupportSlots; ++k) {
        QComboBox* combo = supportSlots_[k];
        combo->clear();
        QString current = "(empty)";
        bool prevUsed = k == 0;
        if (skill) {
            const nlohmann::json& list = arrayAt(*skill, "supports");
            if (k < static_cast<int>(list.size()) && list[k].is_object()) current = qs(list[k].value("name", ""));
            prevUsed = prevUsed || (k - 1 < static_cast<int>(list.size()) && list[k - 1].is_object());
        }
        // Slots fill in order: an empty slot opens once the one before it is used, and emptying one moves the later
        // supports up (removeSupport).
        if (current == "(empty)" || k >= lastUsed || canRemoveSupport(k)) combo->addItem("(empty)");
        // A support the skill already has in another slot is not offered again, nor its Precise or plain version (owner,
        // 2026-11-22: they cannot be on together); emptying that slot brings them back.
        QStringList offered = supportsForSlot(k, skillName, supportsAlongside(skill, k));
        if (skill) {
            const nlohmann::json& list = arrayAt(*skill, "supports");
            for (int j = 0; j < kSupportSlots && j < static_cast<int>(list.size()); ++j)
                if (j != k && list[j].is_object()) {
                    const std::string family = tob::skillFamily(skillData_, list[j].value("name", ""));
                    offered.erase(std::remove_if(offered.begin(), offered.end(),
                                                 [&](const QString& n) { return tob::skillFamily(skillData_, n.toStdString()) == family; }),
                                  offered.end());
                }
        }
        combo->addItems(offered);
        if (combo->findText(current) < 0) combo->addItem(current);   // kept from the build file even if unknown
        combo->setCurrentIndex(combo->findText(current));
        // A support placed by a hero trait cannot be changed here.
        const bool locked = traitLocked(k);
        combo->setEnabled(!locked && (prevUsed || k <= lastUsed));
        if (locked) combo->setItemText(combo->currentIndex(), current + "  (hero trait)");
        // Activation Mediums have tiers and canvas supports have stars instead of levels.
        const nlohmann::json* entry = nullptr;
        if (skill) {
            const nlohmann::json& list = arrayAt(*skill, "supports");
            if (k < static_cast<int>(list.size()) && list[k].is_object()) entry = &list[k];
        }
        const nlohmann::json* card = entry ? cardFor(skillData_, entry->value("name", "")) : nullptr;
        const bool leveled = card && !locked && !isMedium(*card) && !isCanvas(entry->value("name", ""));
        showLevel(supportLevel_[k], entry, leveled, skillName.toStdString() + "|" + current.toStdString());
        supportCell_[k]->setEnabled(skill != nullptr);
        supportHex_[k]->setSkill(entry ? current : QString(), skillColor(card), entry ? skillIcon(card, current) : QPixmap());
        if (k > lastUsed) unlock += cost[k];
        const bool short_ = energyTotal_ >= 0 && k > lastUsed && unlock > left;
        supportHex_[k]->setLocked(!entry && short_);
        supportHex_[k]->setDragId(entry && !locked ? QString("support:%1").arg(k) : QString());
        // No slot kind or Energy under the hexes (owner, 2026-11-02): the support picker shows both.
        supportHex_[k]->setBadge(QString(), short_);
    }
    if (QAbstractButton* b = supportGroup_->button(selSupport_)) b->setChecked(true);
    updating_ = wasUpdating;
    showSupportDetails();
}

// Default settings for a newly slotted support: canvas supports get 5 stars and their lines at the top
// of each roll; Activation Mediums use the engine's defaults until changed.
QString SkillsEditor::supportTooltip(int slot, const QString& name) {
    nlohmann::json* skill = selectedSkill();
    if (!dpsOf_ || !build_ || !skill || slot < 0 || slot >= kSupportSlots) return {};
    const std::string skillName = skill->value("name", "");
    const nlohmann::json& list = arrayAt(*skill, "supports");
    const QString current = slot < static_cast<int>(list.size()) && list[slot].is_object() ? qs(list[slot].value("name", ""))
                                                                                          : QString("(empty)");
    // The dropdown ranked every option when it opened: its DPS changes are reused while the build is the same, so a
    // hover needs no new calculation.
    const auto ranked = supportRanks_.find(slot);
    const bool fresh = ranked != supportRanks_.end() && ranked->second.first == rankKey() && supportRankBase_.contains(slot);
    const double base = fresh ? supportRankBase_[slot] : dpsOf_(*build_);
    if (name == current) return "In this slot now: " + dpsText(base) + " DPS";
    if (name != "(empty)") {
        std::string why;
        if (tob::supportFits(skillData_, skillName, name.toStdString(), &why, supportsAlongside(skill, slot)) ==
            tob::SupportFit::DoesNotFit)
            return "<b>" + name.toHtmlEscaped() + "</b> cannot support " + qs(skillName).toHtmlEscaped() + ": " +
                   qs(why).toHtmlEscaped() + ".";
    }
    nlohmann::json after = *build_;
    nlohmann::json& afterList = arrayAt(arrayAt(after["skills"], selKind_.c_str())[selIndex_], "supports");
    while (static_cast<int>(afterList.size()) <= slot) afterList.push_back(nullptr);
    if (name == "(empty)") {
        afterList[slot] = nullptr;
    } else {
        afterList[slot] = {{"name", name.toStdString()}};
        initSupport(afterList[slot]);
    }
    const QString head = name == "(empty)" ? QString("Emptying this slot") : "<b>" + name.toHtmlEscaped() + "</b>";
    std::optional<double> afterDps;
    if (fresh)
        for (const auto& [option, change] : ranked->second.second)
            if (option == name && !std::isnan(change)) afterDps = base * (1.0 + change);
    QString tip = head + (current == "(empty)" ? QString() : " (replacing " + current.toHtmlEscaped() + ")") + ": " +
                  changeText(base, afterDps ? *afterDps : dpsOf_(after));
    if (name != "(empty)" &&
        tob::supportFits(skillData_, skillName, name.toStdString(), nullptr, supportsAlongside(skill, slot)) == tob::SupportFit::Unknown)
        tip += "<br><i>Its card's rule (" +
               qs(skillData_[name.toStdString()]["description"][0][0].get<std::string>()).toHtmlEscaped() +
               ") was not checked.</i>";
    return tip;
}

// Ranks a support slot's options by the build's DPS with each in the slot, best first, each with its DPS change (shown
// green or red). The builds are made here (canvas supports need widgets) and worked out on every core; the results are
// kept until the build changes.
void SkillsEditor::rankSupports(int slot) {
    nlohmann::json* skill = selectedSkill();
    QComboBox* combo = supportSlots_[slot];
    if (!dpsOf_ || !build_ || !skill || !combo->isEnabled() || traitLocked(slot)) return;
    const std::size_t key = rankKey();
    auto& cached = supportRanks_[slot];
    if (cached.first != key || cached.second.empty()) {
        const QString current = combo->itemText(combo->currentIndex());
        std::vector<QString> names;
        std::vector<nlohmann::json> builds;
        for (int i = 0; i < combo->count(); ++i) {
            const QString name = combo->itemText(i);
            names.push_back(name);
            nlohmann::json after = *build_;
            if (name != current) {
                nlohmann::json& afterList = arrayAt(arrayAt(after["skills"], selKind_.c_str())[selIndex_], "supports");
                while (static_cast<int>(afterList.size()) <= slot) afterList.push_back(nullptr);
                if (name == "(empty)") {
                    afterList = withoutSupport(afterList, slot);
                } else {
                    afterList[slot] = {{"name", name.toStdString()}};
                    initSupport(afterList[slot]);
                }
            }
            builds.push_back(std::move(after));
        }
        const double base = dpsOf_(*build_);
        std::vector<double> dps(builds.size(), base);
        const unsigned workers = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), 16u));
        std::vector<std::future<void>> jobs;
        for (unsigned w = 0; w < workers; ++w)
            jobs.push_back(std::async(std::launch::async, [&, w] {
                for (std::size_t i = w; i < builds.size(); i += workers) {
                    if (names[i] == current) continue;
                    try {   // an error here would reach the GUI thread through get()
                        dps[i] = dpsOf_(builds[i]);
                    } catch (...) {
                        dps[i] = std::numeric_limits<double>::quiet_NaN();
                    }
                }
            }));
        for (auto& j : jobs) j.get();
        cached.first = key;
        supportRankBase_[slot] = base;
        cached.second.clear();
        for (std::size_t i = 0; i < names.size(); ++i)
            cached.second.emplace_back(names[i], base > 0.0 ? dps[i] / base - 1.0 : 0.0);
        // An option whose DPS could not be worked out (NaN) goes last, with no change shown.
        std::stable_sort(cached.second.begin(), cached.second.end(), [](const auto& a, const auto& b) {
            if (std::isnan(a.second) || std::isnan(b.second)) return !std::isnan(a.second) && std::isnan(b.second);
            return a.second > b.second;
        });
    }
    const QString current = combo->itemText(combo->currentIndex());
    const bool wasUpdating = updating_;
    updating_ = true;
    combo->clear();
    // "(empty)" stays at the top, where it can be found.
    for (const auto& [name, change] : cached.second)
        if (name == "(empty)") {
            combo->addItem(name);
            if (!std::isnan(change)) combo->setItemData(0, change, kDpsChangeRole);
        }
    for (const auto& [name, change] : cached.second) {
        if (name == "(empty)") continue;
        combo->addItem(name);
        if (!std::isnan(change)) combo->setItemData(combo->count() - 1, change, kDpsChangeRole);
    }
    combo->setCurrentIndex(std::max(0, combo->findText(current)));
    updating_ = wasUpdating;
}

void SkillsEditor::watchCardHover(QWidget* hex, const QString& where) {
    hex->setProperty("tobCard", where);
    hex->installEventFilter(this);
}

void SkillsEditor::watchCardHover(QComboBox* combo) {
    for (QWidget* list : {static_cast<QWidget*>(combo->view()->viewport()),
                          static_cast<QWidget*>(combo->completer()->popup()->viewport())}) {
        list->setProperty("tobCard", "list");
        list->setMouseTracking(true);
        list->installEventFilter(this);
    }
}

// The skill or support on a hovered hexagon ("active:0", "passive:1", "centre", "support:2"), with its level (its
// "+X Skill Level" modifiers counted when the last calculation gave them).
const nlohmann::json* SkillsEditor::hexEntry(const QString& where) {
    if (!build_) return nullptr;
    const nlohmann::json* entry = nullptr;
    if (where == "centre") {
        entry = selectedSkill();
    } else if (where.startsWith("active:") || where.startsWith("passive:")) {
        const nlohmann::json& list = arrayAt((*build_)["skills"], where.section(':', 0, 0).toStdString().c_str());
        const int i = where.section(':', 1).toInt();
        if (i < static_cast<int>(list.size()) && list[i].is_object()) entry = &list[i];
    } else if (where.startsWith("ammo:")) {
        entry = ammoEntry(where.section(':', 1).toInt());
    } else if (where.startsWith("support:")) {
        const int k = where.section(':', 1).toInt();
        if (nlohmann::json* skill = selectedSkill()) {
            const nlohmann::json& list = arrayAt(*skill, "supports");
            if (k < static_cast<int>(list.size()) && list[k].is_object()) entry = &list[k];
        }
    }
    return entry && !entry->value("name", "").empty() ? entry : nullptr;
}

std::pair<QString, int> SkillsEditor::cardOnHex(const QString& where) {
    const nlohmann::json* entry = hexEntry(where);
    if (!entry) return {};
    std::string key;
    if (where.startsWith("support:"))
        if (nlohmann::json* skill = selectedSkill()) key = skill->value("name", "") + "|";
    if (where.startsWith("ammo:")) key = "Special Ammo|";
    key += entry->value("name", "");
    const auto it = skillLevels_.find(key);
    return {qs(entry->value("name", "")), it != skillLevels_.end() ? it->second : entry->value("level", 20)};
}

// Hovering a skill or support, on a hexagon or in a dropdown, shows its card; a support slot's dropdown adds the DPS
// change of putting that support there.
bool SkillsEditor::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseButtonDblClick)
        if (const QVariant slot = watched->property("tobAmmoSlot"); slot.isValid()) {
            openAmmoPicker(slot.toInt());
            return true;
        }
    const QVariant where = watched->property("tobCard");
    if (!where.isValid()) return QWidget::eventFilter(watched, event);
    auto* widget = static_cast<QWidget*>(watched);
    switch (event->type()) {
    case QEvent::Leave:
    case QEvent::Hide:
        widget->setProperty("tobCardRow", QVariant());
        SkillCard::hideCard();
        return QWidget::eventFilter(watched, event);
    // The card comes up as soon as the pointer is on a hexagon or a new row (not after the tooltip delay).
    case QEvent::Enter:
        if (where.toString() != "list") showCardAt(widget, widget->mapFromGlobal(QCursor::pos()));
        return QWidget::eventFilter(watched, event);
    case QEvent::MouseMove:
        if (where.toString() == "list") showCardAt(widget, static_cast<QMouseEvent*>(event)->position().toPoint());
        return QWidget::eventFilter(watched, event);
    case QEvent::ToolTip:
        showCardAt(widget, static_cast<QHelpEvent*>(event)->pos());
        return true;
    // Double-click a support hexagon: change what is in it.
    case QEvent::MouseButtonDblClick: {
        const QString at = where.toString();
        SkillCard::hideNow();
        if (at.startsWith("support:")) openSupportPicker(at.section(':', 1).toInt());
        return at.startsWith("support:") || at == "centre";   // the centre's click opens the picker already
    }
    default:
        return QWidget::eventFilter(watched, event);
    }
}

void SkillsEditor::showCardAt(QWidget* widget, const QPoint& pos) {
    const QVariant where = widget->property("tobCard");
    QString name, note;
    int level = 20;
    QRect anchor;
    std::optional<SkillCard::Roll> roll;
    if (where.toString() == "list") {
        auto* view = qobject_cast<QAbstractItemView*>(widget->parentWidget());
        const QModelIndex index = view ? view->indexAt(pos) : QModelIndex();
        // Moving within a row changes nothing.
        if (index.isValid() && widget->property("tobCardRow") == index.row() && SkillCard::instance()->isVisible()) return;
        widget->setProperty("tobCardRow", index.isValid() ? QVariant(index.row()) : QVariant());
        if (index.isValid()) {
            name = index.data().toString().remove("  (hero trait)");
            const QRect row = view->visualRect(index);
            anchor = QRect(widget->mapToGlobal(QPoint(0, row.top())), QSize(widget->width(), row.height()));
            if (const QVariant slot = widget->property("tobSupportSlot"); slot.isValid()) {
                if (dpsOf_) note = supportTooltip(slot.toInt(), name);
                if (const nlohmann::json* skill = selectedSkill())
                    if (const auto it = skillLevels_.find(skill->value("name", "") + "|" + name.toStdString());
                        it != skillLevels_.end())
                        level = it->second;
            }
        }
    } else {
        std::tie(name, level) = cardOnHex(where.toString());
        anchor = QRect(widget->mapToGlobal(QPoint(0, 0)), widget->size());
        if (where.toString().startsWith("support:") || where.toString().startsWith("ammo:"))
            if (const nlohmann::json* sup = hexEntry(where.toString())) roll = supportRoll(*sup);
    }
    if (name.isEmpty() || name == "(empty)") {
        // "(empty)": its DPS change is in the row; a tooltip under the pointer would take the hover from the list.
        SkillCard::hideCard();
        QToolTip::hideText();
        return;
    }
    QToolTip::hideText();
    // Rolled supports have tiers, not levels (their level box is greyed): no level on the card.
    const bool rolled = roll && (roll->stars > 0 || !roll->rolled.empty());
    if (rolled) level = 0;
    SkillCard::showFor(cardFor(skillData_, name.toStdString()), name, level, note, anchor, rolled ? &*roll : nullptr,
                       widget->screen());
}

std::size_t SkillsEditor::rankKey() const {
    return build_ ? std::hash<std::string>{}(build_->dump() + "|" + selKind_ + std::to_string(selIndex_)) : 0;
}

std::pair<QString, int> SkillsEditor::cardForTest(const QString& where) { return cardOnHex(where); }

void SkillsEditor::initSupport(nlohmann::json& sup) {
    const nlohmann::json* card = cardFor(skillData_, sup.value("name", ""));
    if (!card || !isCanvas(sup.value("name", ""))) return;
    sup["stars"] = 5;
    RollEditor roll;
    // A new canvas support starts at its best tier (the last).
    if (!card->value("tiers", nlohmann::json::array()).empty()) sup["tier"] = (*card)["tiers"].back().value("tier", "");
    roll.setText(canvasTemplate(*card, sup.value("tier", "")).join(" | "));
    sup["values"] = roll.values();
    nlohmann::json lines = nlohmann::json::array();
    for (const QString& l : roll.resolved().split(" | ")) lines.push_back(l.toStdString());
    sup["lines"] = lines;
}

void SkillsEditor::storeCanvasLines(nlohmann::json& sup) {
    sup["values"] = canvasRoll_->values();
    nlohmann::json lines = nlohmann::json::array();
    for (const QString& l : canvasRoll_->resolved().split(" | ")) lines.push_back(l.toStdString());
    sup["lines"] = lines;
}

void SkillsEditor::showSupportDetails() {
    nlohmann::json* sup = selectedSupport();
    const std::string name = sup ? sup->value("name", "") : "";
    const nlohmann::json* card = cardFor(skillData_, name);
    const bool medium = card && isMedium(*card) && !card->value("tiers", nlohmann::json::array()).empty();
    const bool canvas = card && isCanvas(name);
    mediumBox_->setVisible(medium);
    canvasBox_->setVisible(canvas);
    if (medium) showMedium();
    if (canvas) {
        const bool wasUpdating = updating_;
        updating_ = true;
        canvasBox_->setTitle(qs(name));
        canvasStars_->setValue(std::clamp(sup->value("stars", 5), 1, 5));
        const std::string tier = canvasTier(*card, *sup);
        canvasTier_->clear();
        for (const auto& t : card->value("tiers", nlohmann::json::array()))
            canvasTier_->addItem("T" + qs(t.value("tier", "")), qs(t.value("tier", "")));
        canvasTier_->setCurrentIndex(std::max(0, canvasTier_->findData(qs(tier))));
        canvasTier_->setVisible(canvasTier_->count() > 0);
        canvasTierLabel_->setVisible(canvasTier_->count() > 0);
        const QStringList templ = canvasTemplate(*card, tier);
        std::vector<double> values;
        if (sup->contains("values"))
            for (const auto& v : (*sup)["values"]) values.push_back(v.get<double>());
        else
            values = inferValues(templ, sup->value("lines", nlohmann::json::array()));
        canvasRoll_->setText(templ.join(" | "), values);
        updating_ = wasUpdating;
    }
}

namespace {

// The tier each line group of a medium entry uses: "line_tiers", or the one "tier" of entries saved before ("" for
// a group that tier lacks: that line is not on the item), or the group's best.
std::vector<std::string> mediumLineTiers(const nlohmann::json& card, const nlohmann::json& sup) {
    const std::vector<tob::MediumGroup> groups = tob::mediumGroups(card);
    const auto saved = sup.value("line_tiers", nlohmann::json::array());
    std::vector<std::string> out;
    for (std::size_t g = 0; g < groups.size(); ++g) {
        const auto& tiers = groups[g].tiers;
        std::string tier;
        if (saved.is_array() && !saved.empty()) {
            tier = g < saved.size() && saved[g].is_string() ? saved[g].get<std::string>() : "";
            if (std::find(tiers.begin(), tiers.end(), tier) == tiers.end()) tier = tiers.back();
        } else if (sup.contains("tier")) {
            tier = sup.value("tier", "");
            if (std::find(tiers.begin(), tiers.end(), tier) == tiers.end()) tier.clear();
        } else {
            tier = card["tiers"].back().value("tier", "");
            if (std::find(tiers.begin(), tiers.end(), tier) == tiers.end()) tier.clear();
        }
        out.push_back(tier);
    }
    return out;
}

// The number of rolled ranges in a line.
std::size_t rangeCount(const std::string& line) {
    static const QRegularExpression range(QStringLiteral("\\(\\s*-?[\\d.]+\\s*[–-]\\s*-?[\\d.]+\\s*\\)"));
    std::size_t n = 0;
    for (auto it = range.globalMatch(qs(line)); it.hasNext(); it.next()) ++n;
    return n;
}

// An entry's rolls by line group (the values in template order, split by each line's ranges).
std::map<int, std::vector<double>> mediumValuesByGroup(const nlohmann::json& card, const nlohmann::json& sup) {
    std::map<int, std::vector<double>> out;
    const auto values = sup.value("values", nlohmann::json::array());
    std::size_t next = 0;
    for (const tob::MediumLine& l : tob::mediumTemplate(card, sup))
        for (std::size_t i = rangeCount(l.text); i > 0 && next < values.size(); --i) out[l.group].push_back(values[next++].get<double>());
    return out;
}

} // namespace

void SkillsEditor::showMedium() {
    nlohmann::json* sup = selectedSupport();
    const nlohmann::json* card = sup ? cardFor(skillData_, sup->value("name", "")) : nullptr;
    if (!card) return;
    const bool wasUpdating = updating_;
    updating_ = true;
    mediumBox_->setTitle(qs(sup->value("name", "")));
    // One tier box per line, named by the line ("Bonus" for the Cooldown/Duration choice).
    // The old boxes go later: this may run inside one of their own signals.
    while (mediumTierForm_->rowCount() > 0) {
        const QFormLayout::TakeRowResult row = mediumTierForm_->takeRow(0);
        for (QLayoutItem* item : {row.labelItem, row.fieldItem}) {
            if (item && item->widget()) {
                item->widget()->hide();
                item->widget()->deleteLater();
            }
            delete item;
        }
    }
    mediumTierBoxes_.clear();
    const std::vector<tob::MediumGroup> groups = tob::mediumGroups(*card);
    const std::vector<std::string> current = mediumLineTiers(*card, *sup);
    for (std::size_t g = 0; g < groups.size(); ++g) {
        auto* box = new QComboBox;
        if (current[g].empty()) box->addItem("(not on this tier)", QString());
        for (const std::string& t : groups[g].tiers) box->addItem("T" + qs(t), qs(t));
        box->setCurrentIndex(std::max(0, box->findData(qs(current[g]))));
        QString label = groups[g].key == "bonus" ? QString("Bonus tier") : qs(groups[g].example);
        static const QRegularExpression number(QStringLiteral("[+-]?\\([^)]*\\)|[+-]?[\\d.]+"));
        label = label.replace(number, "#").trimmed();
        if (label.size() > 34) label = label.left(32) + "…";
        box->setToolTip(qs(groups[g].example));
        mediumTierForm_->addRow(label, box);
        mediumTierBoxes_.push_back(box);
        connect(box, &QComboBox::currentIndexChanged, this, [this] {
            if (!updating_) mediumEdited();
        });
    }
    mediumBonus_->setEnabled(card->value("bonus_choice", false));
    mediumBonus_->setCurrentIndex(std::max(0, mediumBonus_->findData(qs(sup->value("bonus", "cooldown")))));
    std::vector<double> values;
    for (const auto& v : sup->value("values", nlohmann::json::array())) values.push_back(v.get<double>());
    QStringList lines;
    for (const tob::MediumLine& l : tob::mediumTemplate(*card, *sup)) lines << qs(l.text);
    mediumRoll_->setText(lines.join(" | "), values);
    updating_ = wasUpdating;
}

// A tier or bonus changed: the entry keeps one tier per line, and the lines whose tier stayed keep their rolls (a
// line at a new tier starts at the top of its ranges).
void SkillsEditor::mediumEdited() {
    nlohmann::json* sup = selectedSupport();
    const nlohmann::json* card = sup ? cardFor(skillData_, sup->value("name", "")) : nullptr;
    if (!card) return;
    const std::vector<tob::MediumGroup> groups = tob::mediumGroups(*card);
    const std::vector<std::string> before = mediumLineTiers(*card, *sup);
    const auto oldValues = mediumValuesByGroup(*card, *sup);
    const std::string oldBonus = sup->value("bonus", "cooldown");
    nlohmann::json lineTiers = nlohmann::json::array();
    for (std::size_t g = 0; g < mediumTierBoxes_.size() && g < groups.size(); ++g) {
        const std::string t = mediumTierBoxes_[g]->currentData().toString().toStdString();
        lineTiers.push_back(t.empty() ? groups[g].tiers.back() : t);
    }
    sup->erase("tier");
    (*sup)["line_tiers"] = lineTiers;
    (*sup)["bonus"] = mediumBonus_->currentData().toString().toStdString();
    nlohmann::json values = nlohmann::json::array();
    for (const tob::MediumLine& l : tob::mediumTemplate(*card, *sup)) {
        const bool same = l.group >= 0 && static_cast<std::size_t>(l.group) < before.size() &&
                          before[l.group] == lineTiers[l.group].get<std::string>() && oldValues.contains(l.group) &&
                          (groups[l.group].key != "bonus" || oldBonus == sup->value("bonus", "cooldown"));
        const std::size_t n = rangeCount(l.text);
        for (std::size_t i = 0; i < n; ++i) {
            if (same && i < oldValues.at(l.group).size()) values.push_back(oldValues.at(l.group)[i]);
            else values.push_back(nullptr);   // filled below with the top of the range
        }
    }
    sup->erase("values");
    showMedium();
    const std::vector<double> tops = mediumRoll_->values();
    for (std::size_t i = 0; i < values.size() && i < tops.size(); ++i)
        if (values[i].is_null()) values[i] = tops[i];
    (*sup)["values"] = values;
    showMedium();
    emit changed();
}

// --- Gear --------------------------------------------------------------------------------------

namespace {

const char* kEquipSlots[] = {"Helmet", "Chest", "Gloves", "Boots", "Belt", "Amulet",
                             "Ring 1", "Ring 2", "Main Hand", "Off Hand"};

// "Ring 1" -> "ring", "Main Hand" -> "mainhand", "Necklace" -> "amulet".
std::string slotCategory(const QString& slot) {
    const QString k = slot.toLower().remove(QRegularExpression("[^a-z]"));
    if (k.startsWith("helm")) return "helmet";
    if (k.startsWith("chest")) return "chest";
    if (k.startsWith("glove")) return "gloves";
    if (k.startsWith("boot")) return "boots";
    if (k.startsWith("belt")) return "belt";
    if (k.startsWith("amulet") || k.startsWith("neck")) return "amulet";
    if (k.startsWith("ring")) return "ring";
    if (k.startsWith("main") || k == "weapon") return "mainhand";
    if (k.startsWith("off")) return "offhand";
    return "custom";
}

bool isWeaponCategory(const std::string& c) { return c == "mainhand" || c == "offhand"; }

// The worn slots as the game lays them out, two to a row, with the letter the game puts on the rings and weapons.
struct SlotPlace {
    const char* slot;
    const char* label;
    const char* corner;
};
const SlotPlace kSlotGrid[] = {{"Helmet", "Helmet", ""}, {"Chest", "Chest", ""},     {"Amulet", "Necklace", ""},
                               {"Gloves", "Gloves", ""}, {"Belt", "Belt", ""},       {"Boots", "Boots", ""},
                               {"Ring 1", "Ring", "L"},  {"Ring 2", "Ring", "R"},    {"Main Hand", "Main hand", "M"},
                               {"Off Hand", "Off hand", "S"}};

// "+1.23% DPS" for a menu entry (menus show plain text).
QString plainChange(double base, double now) {
    if (!std::isfinite(now) || !std::isfinite(base) || base <= 0.0) return {};
    const double change = now / base - 1.0;
    return (change >= 0 ? "+" : "") + QString::number(change * 100.0, 'f', 2) + "% DPS";
}

} // namespace

GearEditor::GearEditor(const CraftData& data, QWidget* parent) : QWidget(parent), data_(data) {
    auto* layout = new QHBoxLayout(this);
    popup_ = new ItemCardPopup(this);
    popup_->hide();

    // Left: the worn slots.
    auto* left = new QVBoxLayout;
    auto* slotGrid = new QGridLayout;
    slotGrid->setSpacing(6);
    int at = 0;
    for (const SlotPlace& place : kSlotGrid) {
        auto* tile = new ItemTile;
        const QString slot = place.slot;
        tile->setEmpty(place.label);
        tile->setCorner(place.corner);
        tile->setAcceptsDrops(true);
        slotGrid->addWidget(tile, at / 2, at % 2);
        ++at;
        slots_.emplace_back(slot, tile);
        connect(tile, &ItemTile::hovered, this, [this, tile] { hoverTile(tile); });
        connect(tile, &ItemTile::left, popup_, &QWidget::hide);
        connect(tile, &ItemTile::clicked, this, [this, slot, tile] {
            if (tile->id() > 0) select(tile->id());
            else slotMenu(slot, tile->mapToGlobal(QPoint(tile->width(), 0)));
        });
        connect(tile, &ItemTile::doubleClicked, this, [this, slot, tile] {
            if (tile->id() > 0) wear(slot, 0);   // take it off
        });
        connect(tile, &ItemTile::menuRequested, this, [this, slot](const QPoint& p) { slotMenu(slot, p); });
        connect(tile, &ItemTile::dropped, this, [this, slot](long long id) { wear(slot, id); });
    }
    left->addLayout(slotGrid);
    warning_ = new QLabel;
    warning_->setStyleSheet(checkcolour::css());   // a note to check, not an error
    warning_->setWordWrap(true);
    warning_->setMaximumWidth(2 * 92 + 6);
    left->addWidget(warning_);
    // The game's Details toggle: the hover cards show tier boxes, section headings with counts and roll ranges. Under
    // the weapon slots, above the help (owner, 2026-10-31).
    details_ = new QCheckBox("Details");
    details_->setToolTip("Item cards show each affix's tier, the sections with their counts, and each roll's range");
    details_->setChecked(QSettings().value("gearDetails", false).toBool());
    popup_->setDetails(details_->isChecked());
    connect(details_, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("gearDetails", on);
        popup_->setDetails(on);
    });
    left->addWidget(details_);
    auto* help = new QLabel("Hover an item for its card. Double-click an item or drag it onto a slot to wear it; "
                            "double-click a worn item or drag it to the inventory to take it off; right-click for more. "
                            "Ctrl- or Shift-click inventory items (or Select) to delete several at once.");
    help->setWordWrap(true);
    help->setStyleSheet("color: palette(placeholder-text)");
    help->setMaximumWidth(2 * 92 + 6);
    left->addWidget(help);
    left->addStretch();
    layout->addLayout(left);

    // Right: the inventory grid, then the selected item.
    auto* right = new QVBoxLayout;
    auto* bagHead = new QHBoxLayout;
    bagTitle_ = new QLabel("Inventory");
    QFont titleFont = bagTitle_->font();
    titleFont.setBold(true);
    bagTitle_->setFont(titleFont);
    bagHead->addWidget(bagTitle_);
    bagHead->addStretch();
    picker_ = new InventoryPicker;
    bagHead->addWidget(picker_);
    connect(picker_, &InventoryPicker::deleteRequested, this, [this] { deletePicked(); });
    // Delete deletes the ticked items (a text box being typed in keeps the key).
    for (const auto k : {Qt::Key_Delete, Qt::Key_Backspace}) {
        auto* shortcut = new QShortcut(QKeySequence(k), this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, [this] {
            if (!picker_->picked().empty()) deletePicked();
        });
    }
    QPushButton* add = button("New item...", bagHead);
    stylePrimaryButton(add);
    right->addLayout(bagHead);
    bagSearch_ = new QLineEdit;
    bagSearch_->setPlaceholderText("Search the inventory by name or affix");
    bagSearch_->setClearButtonEnabled(true);
    connect(bagSearch_, &QLineEdit::textChanged, this, [this] { refresh(); });
    right->addWidget(bagSearch_);
    bag_ = new TileGrid;
    // A worn item dragged back to the inventory is taken off (owner, 2026-10-31).
    bag_->setDropHandler([this](long long id) { return !wornSlot(id).isEmpty(); },
                         [this](long long id) {
                             if (const QString slot = wornSlot(id); !slot.isEmpty()) wear(slot, 0);
                         });
    auto* scroll = new QScrollArea;
    scroll->setWidget(bag_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    right->addWidget(scroll, 3);

    auto* selectedBox = new QGroupBox;
    auto* selectedLayout = new QVBoxLayout(selectedBox);
    selectedTitle_ = new QLabel;
    selectedTitle_->setFont(titleFont);
    selectedLayout->addWidget(selectedTitle_);
    auto* form = new QFormLayout;
    name_ = new QLineEdit;
    form->addRow("Name", name_);
    // Energy unlocks support skill slots. Gear Empowerment rolls it; level 82+ items hold up to 61, chests and
    // two-handed weapons up to 122 (owner).
    energy_ = new QSpinBox;
    energy_->setRange(0, 61);
    energy_->setToolTip("The item's Energy, as shown on its tooltip");
    form->addRow("Energy", energy_);
    selectedLayout->addLayout(form);
    linesBox_ = new QWidget;
    auto* linesLayout = new QVBoxLayout(linesBox_);
    linesLayout->setContentsMargins(0, 0, 0, 0);
    auto* hint = new QLabel("This item has no crafter record (an older build file): type its affixes, one per "
                            "row, as shown in game. Affixes that are not gear go in the Config tab's Extra modifiers.");
    hint->setWordWrap(true);
    linesLayout->addWidget(hint);
    lines_ = new QPlainTextEdit;
    linesLayout->addWidget(lines_);
    selectedLayout->addWidget(linesBox_, 1);
    auto* buttons = new QHBoxLayout;
    wearButton_ = button("Wear", buttons);
    editButton_ = button("Edit in Crafter...", buttons);
    duplicateButton_ = button("Duplicate", buttons);
    deleteButton_ = button("Delete", buttons);
    buttons->addStretch();
    selectedLayout->addLayout(buttons);
    right->addWidget(selectedBox, 1);
    layout->addLayout(right, 1);

    connect(add, &QPushButton::clicked, this, &GearEditor::newItem);
    connect(editButton_, &QPushButton::clicked, this, &GearEditor::editItem);
    connect(duplicateButton_, &QPushButton::clicked, this, &GearEditor::duplicateItem);
    connect(deleteButton_, &QPushButton::clicked, this, &GearEditor::deleteItem);
    connect(wearButton_, &QPushButton::clicked, this, [this] {
        if (!selectedId_) return;
        if (const QString slot = wornSlot(selectedId_); !slot.isEmpty()) wear(slot, 0);
        else wearBest(selectedId_);
    });
    connect(name_, &QLineEdit::textChanged, this, [this](const QString& name) {
        nlohmann::json* item = selectedItem();
        if (updating_ || !item) return;
        (*item)["name"] = name.toStdString();
        syncEquipped();
        refresh();
        emit changed();
    });
    connect(energy_, &QSpinBox::valueChanged, this, [this](int energy) {
        nlohmann::json* item = selectedItem();
        if (updating_ || !item) return;
        if (energy > 0) (*item)["energy"] = energy;
        else item->erase("energy");
        syncEquipped();
        emit changed();
    });
    connect(lines_, &QPlainTextEdit::textChanged, this, [this] {
        nlohmann::json* item = selectedItem();
        if (updating_ || !item || item->contains("craft")) return;
        nlohmann::json lines = nlohmann::json::array();
        for (const QString& l : lines_->toPlainText().split('\n'))
            if (!l.trimmed().isEmpty()) lines.push_back(l.trimmed().toStdString());
        (*item)["lines"] = lines;
        syncEquipped();
        emit changed();
    });
}

void GearEditor::setBuild(nlohmann::json* build, bool keepView) {
    build_ = build;
    migrate();
    moveCustomItems();
    if (build_) syncEquipped();   // e.g. an item a build file wears in two slots stays in one
    if (!keepView || !build_ || !itemById(selectedId_))
        selectedId_ = build_ && !inventory().empty() ? inventory()[0].value("id", 0LL) : 0;
    picker_->clear();
    refresh();
}

nlohmann::json& GearEditor::inventory() { return arrayAt(*build_, "inventory"); }

nlohmann::json* GearEditor::itemById(long long id) {
    for (auto& item : inventory())
        if (item.value("id", 0LL) == id) return &item;
    return nullptr;
}

long long GearEditor::nextId() {
    long long id = 0;
    for (const auto& item : inventory()) id = std::max(id, item.value("id", 0LL));
    return id + 1;
}

nlohmann::json* GearEditor::selectedItem() { return build_ && selectedId_ ? itemById(selectedId_) : nullptr; }

// Builds made before the inventory existed: every item goes into the inventory, worn in its slot.
void GearEditor::migrate() {
    if (!build_ || build_->contains("inventory")) return;
    nlohmann::json& inv = inventory();
    nlohmann::json equipped = nlohmann::json::object();
    for (const auto& old : arrayAt(*build_, "items")) {
        nlohmann::json item = old;
        item["id"] = static_cast<long long>(inv.size()) + 1;
        std::string slot = item.value("slot", "");
        // Use a dropdown slot when the item's category has a free one; otherwise keep its own slot name.
        for (const char* s : kEquipSlots)
            if (slotCategory(s) == slotCategory(QString::fromStdString(slot)) && !equipped.contains(s)) {
                slot = s;
                break;
            }
        if (equipped.contains(slot)) slot += " (" + std::to_string(item["id"].get<long long>()) + ")";
        equipped[slot] = item["id"];
        inv.push_back(item);
    }
    (*build_)["equipped"] = equipped;
}

// Older builds kept free modifier lines as a "Custom" gear item. They are not gear: their lines move to the
// Config tab's Extra modifiers ("extra_lines") and the item leaves the inventory.
void GearEditor::moveCustomItems() {
    if (!build_) return;
    nlohmann::json& inv = inventory();
    nlohmann::json& extra = arrayAt(*build_, "extra_lines");
    bool moved = false;
    for (auto it = inv.begin(); it != inv.end();) {
        if (it->contains("craft") || slotCategory(qs(it->value("slot", ""))) != "custom") {
            ++it;
            continue;
        }
        for (const auto& l : it->value("lines", nlohmann::json::array())) extra.push_back(l);
        it = inv.erase(it);
        moved = true;
    }
    if (extra.empty()) build_->erase("extra_lines");
    if (moved) syncEquipped();   // drops the equipped entries of the removed items
}

// Writes the worn items to "items", the list the engine reads. A two-handed main hand drops the off hand.
void GearEditor::syncEquipped() {
    if (!build_) return;
    nlohmann::json& equipped = (*build_)["equipped"];
    if (!equipped.is_object()) equipped = nlohmann::json::object();
    if (equipped.contains("Main Hand"))
        if (const nlohmann::json* main = itemById(equipped["Main Hand"].get<long long>()); main && isTwoHanded(*main))
            equipped.erase("Off Hand");
    nlohmann::json items = nlohmann::json::array();
    std::set<long long> worn;   // an item worn in two slots (an older build file) stays in the first only
    for (auto it = equipped.begin(); it != equipped.end();) {
        const nlohmann::json* item = itemById(it.value().get<long long>());
        if (!item || !worn.insert(it.value().get<long long>()).second) {
            it = equipped.erase(it);
            continue;
        }
        nlohmann::json wornItem = *item;
        wornItem["slot"] = it.key();
        items.push_back(wornItem);
        ++it;
    }
    (*build_)["items"] = items;
}

const nlohmann::json* GearEditor::findItem(long long id) const {
    if (crafted_ && id == craftedId_) return crafted_;
    if (!build_ || !build_->contains("inventory")) return nullptr;
    for (const auto& item : (*build_)["inventory"])
        if (item.value("id", 0LL) == id) return &item;
    return nullptr;
}

// One item is worn in one slot: a slot's menu leaves out what another slot already wears.
QStringList GearEditor::slotChoices(const QString& slot) const {
    QStringList out{"(empty)"};
    if (!build_ || !build_->contains("inventory")) return out;
    for (const auto& item : (*build_)["inventory"]) {
        const QString worn = wornSlot(item.value("id", 0LL));
        if (fits(slot, item) && (worn.isEmpty() || worn == slot)) out << itemLabel(item);
    }
    return out;
}

QStringList GearEditor::inventoryLabels() const {
    QStringList out;
    if (!build_ || !build_->contains("inventory")) return out;
    for (const auto& item : (*build_)["inventory"]) {
        QString label = "[" + qs(item.value("slot", "")) + "] " + itemLabel(item);
        if (!item.contains("craft")) label += "  (custom)";
        if (const QString worn = wornSlot(item.value("id", 0LL)); !worn.isEmpty()) label += "  — worn: " + worn;
        out << label;
    }
    return out;
}

QString GearEditor::wornSlot(long long id) const {
    if (!build_ || id <= 0) return {};
    const auto& equipped = build_->value("equipped", nlohmann::json::object());
    for (auto it = equipped.begin(); it != equipped.end(); ++it)
        if (it.value().is_number_integer() && it.value().get<long long>() == id) return qs(it.key());
    return {};
}

bool GearEditor::slotOpen(const QString& slot) const {
    if (slot != "Off Hand" || !build_) return true;
    const auto& equipped = build_->value("equipped", nlohmann::json::object());
    if (!equipped.contains("Main Hand")) return true;
    const nlohmann::json* main = findItem(equipped["Main Hand"].get<long long>());
    return !(main && isTwoHanded(*main));
}

QString GearEditor::rarityOf(const nlohmann::json& item) const {
    if (!item.contains("craft")) return "custom";
    const std::string kind = item["craft"].value("kind", "crafted");
    if (kind == "legendary") {
        // The game's Ultimate legendaries (owner, 2026-10-31; tlidb does not mark them) are red like Vorax gear.
        static const std::set<std::string> ultimate = {"Pantheon's Elegy", "Eternity", "Lone Walker's Boots"};
        return ultimate.contains(item["craft"].value("legendary", nlohmann::json::object()).value("name", "")) ? "ultimate"
                                                                                                             : "legendary";
    }
    if (kind == "vorax") return "vorax";
    // By its prefixes and suffixes (owner, 2026-10-31): 6 pink, 3-5 purple, 1-2 teal, none grey.
    const auto& craft = item["craft"];
    const std::size_t affixes = craft.value("prefixes", nlohmann::json::array()).size() + craft.value("suffixes", nlohmann::json::array()).size();
    return affixes >= 6 ? "crafted" : affixes >= 3 ? "rare" : affixes >= 1 ? "magic" : "base";
}

QPixmap GearEditor::pictureOf(const nlohmann::json& item) const {
    const auto& craft = item.value("craft", nlohmann::json::object());
    if (craft.value("kind", "") == "legendary")
        return gearImage(craft.value("legendary", nlohmann::json::object()).value("name", ""));
    if (craft.value("kind", "") == "crafted") return gearImage(craft.value("base", ""));
    if (craft.value("kind", "") == "vorax") return gearImage(craft.value("type", ""));   // "Vorax Limb: Chest"
    return {};
}

ItemCard GearEditor::cardFor(long long id) const {
    const nlohmann::json* item = findItem(id);
    if (!item) return {};
    ItemCard card = cardForItem(*item);
    const QString worn = wornSlot(id);
    for (const SlotPlace& place : kSlotGrid)
        if (worn == place.slot) card.wornIn = *place.corner ? QString(place.corner) : QString(place.label);
    if (!worn.isEmpty() && card.wornIn.isEmpty()) card.wornIn = worn;
    // A worn Vorax limb's grafts whose legendary is worn too are inactive, greyed with "(Inactive)" as the game's card
    // shows them ("Howling Wind:Gale(Inactive)"). Older saves without a graft's "resolved" lines grey every graft row
    // when all its grafts are inactive.
    if (!worn.isEmpty() && build_) {
        const auto inactive = tob::inactiveGrafts(build_->value("items", nlohmann::json::array()), *item);
        if (std::find(inactive.begin(), inactive.end(), true) != inactive.end()) {
            const auto& organ = (*item)["craft"]["organ"];
            const QString from = qs(organ.value("legendary", "")) + ":";
            const auto grafts = organ.value("lines", nlohmann::json::array());
            const bool all = std::find(inactive.begin(), inactive.end(), false) == inactive.end();
            for (ItemCard::Row& row : card.rows) {
                if (!row.text.startsWith(from)) continue;
                bool dead = false;
                for (std::size_t g = 0; g < grafts.size() && g < inactive.size(); ++g) {
                    if (!grafts[g].contains("resolved")) {
                        dead = dead || all;
                        continue;
                    }
                    QStringList resolved;
                    for (const auto& r : grafts[g]["resolved"]) resolved << qs(r.get<std::string>());
                    if (row.text == from + resolved.join('\n')) dead = inactive[g];
                }
                if (!dead) continue;
                QStringList parts = row.text.split('\n');
                parts[0] += "(Inactive)";
                row.text = parts.join('\n');
                QStringList detail = row.detailText.split('\n');
                detail[0] += "(Inactive)";
                row.detailText = detail.join('\n');
                row.textColor = QColor("#8a8a8a");
            }
        }
    }
    return card;
}

ItemCard GearEditor::cardForItem(const nlohmann::json& itemJson) const {
    const nlohmann::json* item = &itemJson;
    ItemCard card;
    const std::string key = item->value("craft", nlohmann::json::object()).dump();
    if (item->contains("craft")) {
        auto it = cards_.find(key);
        if (it == cards_.end()) {
            // The crafter, unshown, reads the item back as it would to edit it; its rows carry each line's kind and tier.
            QString kind = qs(item->value("slot", ""));
            if (kind.startsWith("Ring")) kind = "Ring";
            CraftDialog dialog(data_, kind, *item);
            ItemCard base;
            const std::string craftKind = (*item)["craft"].value("kind", "crafted");
            const std::string category = slotCategory(kind);
            // The game's body part after the gear type: "INT Gloves(Hands)", "Belt(Waist)", "Wand(One-Handed)".
            static const std::map<std::string, const char*> kPart = {
                {"helmet", "Helmet"}, {"chest", "Chest"}, {"gloves", "Hands"}, {"boots", "Feet"},
                {"belt", "Waist"},    {"amulet", "Neck"}, {"ring", "Finger"}};
            const QString part = kPart.contains(category) ? QString(kPart.at(category))
                                 : isWeaponCategory(category) ? QString(isTwoHanded(*item) ? "Two-Handed" : "One-Handed")
                                                              : kind;
            base.typeLine = (craftKind == "vorax" ? QString("Vorax Gear") : dialog.gearTypeName()) + "(" + part + ")";
            base.requiredLevel = dialog.requiredLevel();
            base.corroded = (*item)["craft"].value("corrosion", "none") != "none";

            // The card as the game lays it out (owner's screenshots, 2026-10-31): the item's defence total, the base's
            // own lines, then one section each for the base affixes (a legendary's Mutation or Aember Bases), the TOWER
            // Sequence, the Blending Ritual, the grafted organs, and last the affixes or legendary lines. Diamonds
            // take the line's tier colour (T0 red, T1 orange, T2-T4 purple, T5-T7 teal; base affix tiers from tlidb; a
            // Sequence T1's, an Advanced one T0's); legendary and
            // grafted lines are orange, red when corroded. Corroded lines (and corrosion-upgraded affixes) have purple
            // text.
            static const QRegularExpression flatDefence(QStringLiteral("^\\+?(\\d+) gear (energy shield|evasion|armor)$"),
                                                        QRegularExpression::CaseInsensitiveOption);
            std::map<QString, int> defence;   // "energy shield" -> total
            std::vector<ItemCard::Row> rows;
            for (const CraftDialog::CardRow& r : dialog.cardRows()) {
                for (const QString& line : r.text.split('\n'))
                    if (const auto m = flatDefence.match(line); m.hasMatch()) defence[m.captured(2).toLower()] += m.captured(1).toInt();
                const bool plain = r.kind == "base" || r.kind == "implicit";
                if (plain && flatDefence.match(r.text).hasMatch()) continue;   // in the total instead
                ItemCard::Row row;
                row.text = r.text;
                row.detailText = r.ranged;
                row.circle = r.kind == "tower";
                if (r.corroded) row.textColor = QColor("#a68cf0");
                const bool baseAffix = r.kind == "base_affix" || r.kind == "mutation" || r.kind == "aember";
                if (plain) row.section = 1;
                else if (baseAffix) row.section = 2;
                else if (r.kind == "tower") row.section = 3;
                else if (r.kind == "blending") row.section = 4;
                else if ((r.kind == "affix" || r.kind == "organ") && !r.suffix) row.section = 5;   // grafts count in their side
                else if (r.kind == "affix" || r.kind == "organ") row.section = 6;
                else row.section = 7;   // legendary lines
                if (r.kind == "affix" || baseAffix || r.kind == "tower") row.marker = tierColor(r.tier);
                else if (!plain) row.marker = tierColor(r.corroded ? 0 : 1);
                // The Details view's tier box; base affixes keep their diamond and a Sequence its ring (as in game).
                if (r.kind == "affix") row.tierLabel = r.tier < 0 ? QString("T0+") : QString("T%1").arg(r.tier);
                else if (r.kind == "organ" || r.kind == "legendary" || r.kind == "choice")
                    row.tierLabel = r.corroded ? "T0" : "T1";
                if (r.kind == "blending") {
                    // Every blend shows the pot (gold; red for an Aromatic Talent). A named ritual shows its name only:
                    // "[Affliction] +30 Affliction ..." -> "Affliction"; a plain one ("Inflicts Frail ...") its line.
                    static const QRegularExpression named(QStringLiteral("^\\[([^\\]]+)\\]"));
                    row.ritual = true;
                    if (const auto m = named.match(r.text); m.hasMatch()) {
                        row.text = row.detailText = m.captured(1);
                        row.ultimate = isUltimateRitual(row.text.toStdString());
                    }
                }
                rows.push_back(row);
            }
            // The Details view's headings, with each section's count and limit (owner, 2026-10-31; game's wording
            // from the owner's screenshots). Limits: 3 prefixes (a Vorax graft counts as one) and 3 suffixes, one
            // Blending, one Sequence; base affixes 2 on crafted gear (Priceless), 1 after a Mutation. A legendary has
            // 1 (its Mutation's Corrosion Base), gloves made from First Aember up to 4 Aember Bases (owner). A Vorax
            // limb's base affix comes with the limb: no count, as the game's card.
            const std::string corrosion = (*item)["craft"].value("corrosion", "none");
            std::map<int, int> count;
            for (const ItemCard::Row& r : rows) ++count[r.section];
            const int baseMax = craftKind == "legendary" ? (corrosion == "aember" ? 4 : 1) : corrosion == "mutation" ? 1 : 2;
            base.headings = {{2, craftKind == "vorax" ? QString("Base Affix")
                                                      : QString("Base Affix (%1/%2)").arg(count[2]).arg(baseMax)},
                             {3, QString("Sequence (%1/1)").arg(count[3])},
                             {4, QString("Blending Affix (%1/1)").arg(count[4])},
                             {5, QString("Pre-fix (%1/3)").arg(count[5])},
                             {6, QString("Suffix (%1/3)").arg(count[6])},
                             {7, QString("Legendary affix")}};
            static const std::map<QString, const char*> kDefenceName = {
                {"energy shield", "Max Energy Shield"}, {"evasion", "Evasion"}, {"armor", "Armor"}};
            for (const auto& [what, total] : defence)
                base.rows.push_back({QString("%1 %2").arg(total).arg(kDefenceName.at(what)), {}, false, 0});
            std::stable_sort(rows.begin(), rows.end(), [](const ItemCard::Row& a, const ItemCard::Row& b) { return a.section < b.section; });
            base.rows.insert(base.rows.end(), rows.begin(), rows.end());
            it = cards_.emplace(key, base).first;
        }
        card = it->second;
    } else {
        card.typeLine = "Custom affixes(" + qs(item->value("slot", "")) + ")";
        for (const auto& l : item->value("lines", nlohmann::json::array()))
            card.rows.push_back({qs(l.get<std::string>()), QColor("#9aa0a6"), false});
    }
    card.name = qs(item->value("name", ""));
    card.rarity = rarityOf(*item);
    card.picture = pictureOf(*item);
    card.energy = item->value("energy", 0);
    card.energyMax = slotCategory(qs(item->value("slot", ""))) == "chest" || isTwoHanded(*item) ? 122 : 61;
    return card;
}

void GearEditor::hoverTile(ItemTile* tile) {
    if (!build_ || tile->id() <= 0) return;
    ItemCard card = cardFor(tile->id());
    if (const QString dps = dpsTooltip(tile->id()); !dps.isEmpty()) card.notes << dps;
    popup_->showCard(card, QRect(tile->mapToGlobal(QPoint(0, 0)), tile->size()));
}

bool GearEditor::wear(const QString& slot, long long id) {
    if (!build_) return false;
    const nlohmann::json* item = id > 0 ? findItem(id) : nullptr;
    if (id > 0 && (!item || !fits(slot, *item) || !slotOpen(slot))) return false;
    nlohmann::json& equipped = (*build_)["equipped"];
    if (!equipped.is_object()) equipped = nlohmann::json::object();
    for (auto it = equipped.begin(); it != equipped.end();) {   // an item is worn in one slot only
        if (id > 0 && it.value().get<long long>() == id) it = equipped.erase(it);
        else ++it;
    }
    takeOffOtherVorax(equipped, id);
    if (id > 0) equipped[slot.toStdString()] = id;
    else equipped.erase(slot.toStdString());
    popup_->hide();
    syncEquipped();
    if (id > 0) selectedId_ = id;
    refresh();
    emit changed();
    return true;
}

// An empty slot it fits first, else the first slot it fits (replacing what is there).
void GearEditor::wearBest(long long id) {
    const nlohmann::json* item = findItem(id);
    if (!item || !build_) return;
    const auto& equipped = build_->value("equipped", nlohmann::json::object());
    QString pick;
    for (const auto& [slot, tile] : slots_)
        if (fits(slot, *item) && slotOpen(slot)) {
            if (!equipped.contains(slot.toStdString())) {
                pick = slot;
                break;
            }
            if (pick.isEmpty()) pick = slot;
        }
    if (!pick.isEmpty()) wear(pick, id);
}

void GearEditor::select(long long id) {
    selectedId_ = id;
    for (const auto& [slot, tile] : slots_) tile->setSelected(id > 0 && tile->id() == id);
    for (ItemTile* tile : bag_->tiles()) tile->setSelected(id > 0 && tile->id() == id);
    showItem();
}

// A slot's right-click menu: each item that fits it, with the DPS change of wearing it, and taking it off.
void GearEditor::slotMenu(const QString& slot, const QPoint& at) {
    if (!build_) return;
    popup_->hide();
    QMenu menu(this);
    if (!slotOpen(slot)) {
        menu.addAction("The main-hand weapon is two-handed")->setEnabled(false);
        menu.exec(at);
        return;
    }
    const auto& equipped = build_->value("equipped", nlohmann::json::object());
    const long long current = equipped.contains(slot.toStdString()) ? equipped[slot.toStdString()].get<long long>() : 0;
    const double base = dpsOf_ ? dpsOf_(*build_) : 0.0;
    menu.addSection(slot);
    bool any = false;
    for (const auto& item : inventory()) {
        const long long id = item.value("id", 0LL);
        const QString worn = wornSlot(id);
        if (!fits(slot, item) || id == current) continue;
        QString text = itemLabel(item);
        if (!worn.isEmpty()) text += "  (from " + worn + ")";
        if (const QString vorax = otherVoraxSlot(equipped, id); !vorax.isEmpty() && vorax != slot)
            text += "  (takes off the Vorax Gear in " + vorax + ")";
        if (dpsOf_)
            if (const QString change = plainChange(base, dpsOf_(withWorn(slot, id))); !change.isEmpty()) text += "    " + change;
        connect(menu.addAction(text), &QAction::triggered, this, [this, slot, id] { wear(slot, id); });
        any = true;
    }
    if (!any) menu.addAction("Nothing in the inventory fits")->setEnabled(false);
    if (current > 0) {
        menu.addSeparator();
        QString off = "Take off";
        if (dpsOf_)
            if (const QString change = plainChange(base, dpsOf_(withWorn(slot, 0))); !change.isEmpty()) off += "    " + change;
        connect(menu.addAction(off), &QAction::triggered, this, [this, slot] { wear(slot, 0); });
        connect(menu.addAction("Edit in Crafter..."), &QAction::triggered, this, [this, current] {
            select(current);
            editItem();
        });
    }
    menu.exec(at);
}

// An inventory item's right-click menu: each slot it fits, and the item's own actions.
void GearEditor::itemMenu(long long id, const QPoint& at) {
    const nlohmann::json* item = findItem(id);
    if (!item || !build_) return;
    popup_->hide();
    select(id);
    QMenu menu(this);
    const auto& equipped = build_->value("equipped", nlohmann::json::object());
    const double base = dpsOf_ ? dpsOf_(*build_) : 0.0;
    for (const auto& [slot, tile] : slots_) {
        if (!fits(slot, *item) || !slotOpen(slot)) continue;
        const nlohmann::json* current =
            equipped.contains(slot.toStdString()) ? findItem(equipped[slot.toStdString()].get<long long>()) : nullptr;
        QString text = "Wear in " + slot + (current ? " (replacing " + itemLabel(*current) + ")" : QString());
        if (const QString vorax = otherVoraxSlot(equipped, id); !vorax.isEmpty() && vorax != slot)
            text += " (takes off the Vorax Gear in " + vorax + ")";
        if (dpsOf_)
            if (const QString change = plainChange(base, dpsOf_(withWorn(slot, id))); !change.isEmpty()) text += "    " + change;
        connect(menu.addAction(text), &QAction::triggered, this, [this, slot = slot, id] { wear(slot, id); });
    }
    menu.addSeparator();
    connect(menu.addAction("Edit in Crafter..."), &QAction::triggered, this, &GearEditor::editItem);
    connect(menu.addAction("Duplicate"), &QAction::triggered, this, &GearEditor::duplicateItem);
    connect(menu.addAction("Delete..."), &QAction::triggered, this, &GearEditor::deleteItem);
    menu.exec(at);
}

QString GearEditor::itemLabel(const nlohmann::json& item) const {
    const std::string name = item.value("name", "");
    QString label = qs(name);
    if (!build_ || !build_->contains("inventory")) return label;
    std::vector<const nlohmann::json*> same;
    for (const auto& other : (*build_)["inventory"])
        if (other.value("name", "") == name) same.push_back(&other);
    if (same.size() < 2) return label;
    const long long id = item.value("id", 0LL);
    const auto at = std::find_if(same.begin(), same.end(), [id](const nlohmann::json* o) { return o->value("id", 0LL) == id; });
    label += QString(" #%1").arg(at - same.begin() + 1);
    for (const auto& line : item.value("lines", nlohmann::json::array())) {
        const bool shared = std::any_of(same.begin(), same.end(), [&](const nlohmann::json* o) {
            if (o->value("id", 0LL) == id) return false;
            const auto& lines = o->value("lines", nlohmann::json::array());
            return std::find(lines.begin(), lines.end(), line) != lines.end();
        });
        if (!shared) {
            QString text = qs(line.get<std::string>());
            if (text.size() > 40) text = text.left(38) + "…";
            return label + " (" + text + ")";
        }
    }
    // No line of its own: the first line another same-named item lacks, or say it is a copy.
    for (const nlohmann::json* o : same) {
        if (o->value("id", 0LL) == id) continue;
        const auto& lines = o->value("lines", nlohmann::json::array());
        for (const auto& line : item.value("lines", nlohmann::json::array()))
            if (std::find(lines.begin(), lines.end(), line) == lines.end()) {
                QString text = qs(line.get<std::string>());
                if (text.size() > 40) text = text.left(38) + "…";
                return label + " (" + text + ")";
            }
    }
    return label + " (identical copy)";
}

QString GearEditor::otherVoraxSlot(const nlohmann::json& equipped, long long id) const {
    auto isVorax = [this](long long of) {
        const nlohmann::json* item = of > 0 ? findItem(of) : nullptr;
        return item && item->value("craft", nlohmann::json::object()).value("kind", "") == "vorax";
    };
    if (!equipped.is_object() || !isVorax(id)) return {};
    for (auto it = equipped.begin(); it != equipped.end(); ++it)
        if (it.value().get<long long>() != id && isVorax(it.value().get<long long>())) return qs(it.key());
    return {};
}

void GearEditor::takeOffOtherVorax(nlohmann::json& equipped, long long id) const {
    for (QString slot; !(slot = otherVoraxSlot(equipped, id)).isEmpty();) equipped.erase(slot.toStdString());
}

// The same rules as syncEquipped, on a copy.
nlohmann::json GearEditor::withWorn(const QString& slot, long long id) const {
    nlohmann::json copy = *build_;
    nlohmann::json equipped = copy.value("equipped", nlohmann::json::object());
    if (!equipped.is_object()) equipped = nlohmann::json::object();
    for (auto it = equipped.begin(); it != equipped.end();) {   // an item is worn in one slot only
        if (id > 0 && it.value().get<long long>() == id) it = equipped.erase(it);
        else ++it;
    }
    takeOffOtherVorax(equipped, id);
    if (id > 0) equipped[slot.toStdString()] = id;
    else equipped.erase(slot.toStdString());
    if (equipped.contains("Main Hand"))
        if (const nlohmann::json* main = findItem(equipped["Main Hand"].get<long long>()); main && isTwoHanded(*main))
            equipped.erase("Off Hand");
    nlohmann::json items = nlohmann::json::array();
    for (auto it = equipped.begin(); it != equipped.end(); ++it)
        if (const nlohmann::json* item = findItem(it.value().get<long long>())) {
            nlohmann::json worn = *item;
            worn["slot"] = it.key();
            items.push_back(worn);
        }
    copy["equipped"] = equipped;
    copy["items"] = items;
    return copy;
}


void GearEditor::previewDps(CraftDialog& dialog, long long id, const nlohmann::json& item) {
    if (!build_ || !dpsOf_) return;
    const auto& equipped = build_->value("equipped", nlohmann::json::object());
    QString slot = wornSlot(id);
    if (slot.isEmpty())
        for (const bool emptyOnly : {true, false})
            for (const auto& [name, tile] : slots_)
                if (slot.isEmpty() && slotOpen(name) && fits(name, item) && (!emptyOnly || !equipped.contains(name.toStdString())))
                    slot = name;
    if (slot.isEmpty()) return;
    QString worn = slot + " empty";
    if (equipped.contains(slot.toStdString()))
        if (const nlohmann::json* now = findItem(equipped[slot.toStdString()].get<long long>()))
            worn = now->value("id", 0LL) == id ? QString("Before these changes") : "Worn now: " + itemLabel(*now);
    CraftDialog::DpsPreview preview;
    preview.slot = slot;
    preview.wornLabel = worn;
    preview.base = *build_;
    preview.with = [this, slot, id](const nlohmann::json& edited) {
        crafted_ = &edited;
        craftedId_ = id;
        nlohmann::json copy = withWorn(slot, id);
        crafted_ = nullptr;
        return copy;
    };
    preview.dps = dpsOf_;
    dialog.setDpsPreview(std::move(preview));
}

QString GearEditor::slotTooltip(const QString& slot, long long id) const {
    if (!dpsOf_ || !build_) return {};
    const double base = dpsOf_(*build_);
    const std::string key = slot.toStdString();
    const auto& equipped = build_->value("equipped", nlohmann::json::object());
    const long long current = equipped.contains(key) ? equipped[key].get<long long>() : 0;
    if (id == current) return "Worn now: " + dpsText(base) + " DPS";
    const nlohmann::json* item = findItem(id);
    const QString what = id == 0 ? QString("Empty") : item ? itemLabel(*item) : QString("?");
    return "<b>" + what.toHtmlEscaped() + "</b> in " + slot + ": " + changeText(base, dpsOf_(withWorn(slot, id)));
}

QString GearEditor::dpsTooltip(long long id) const {
    const nlohmann::json* item = findItem(id);
    if (!dpsOf_ || !build_ || !item) return {};
    const double base = dpsOf_(*build_);
    QStringList rows;
    const auto& equipped = build_->value("equipped", nlohmann::json::object());
    for (auto it = equipped.begin(); it != equipped.end(); ++it)
        if (it.value().get<long long>() == id)
            rows << "Worn in " + qs(it.key()) + ". Without it: " + changeText(base, dpsOf_(withWorn(qs(it.key()), 0)));
    if (rows.isEmpty())
        for (const auto& [slot, tile] : slots_) {
            if (!fits(slot, *item) || !slotOpen(slot)) continue;
            const std::string key = slot.toStdString();
            const nlohmann::json* current = equipped.contains(key) ? findItem(equipped[key].get<long long>()) : nullptr;
            QString replacing = current ? "replacing " + itemLabel(*current).toHtmlEscaped() : "empty now";
            if (const QString vorax = otherVoraxSlot(equipped, id); !vorax.isEmpty() && vorax != slot)
                replacing += "; takes off the Vorax Gear in " + vorax;
            rows << "In " + slot + " (" + replacing + "): " + changeText(base, dpsOf_(withWorn(slot, id)));
        }
    if (rows.isEmpty()) return {};
    return "<b>" + itemLabel(*item).toHtmlEscaped() + "</b><br>" + rows.join("<br>");
}

// Weapons: one-handed fit either hand, shields only the off hand, two-handed only the main hand.
bool GearEditor::fits(const QString& slot, const nlohmann::json& item) const {
    const std::string want = slotCategory(slot);
    const std::string have = slotCategory(QString::fromStdString(item.value("slot", "")));
    if (!isWeaponCategory(want)) return want == have;
    if (!isWeaponCategory(have)) return false;
    const auto craft = item.value("craft", nlohmann::json::object());
    const std::string type = craft.value("type", "");
    if (QString::fromStdString(type).endsWith("Shield")) return want == "offhand";
    if (isTwoHanded(item)) return want == "mainhand";
    return true;
}

bool GearEditor::isTwoHanded(const nlohmann::json& item) const {
    const auto craft = item.value("craft", nlohmann::json::object());
    std::string type = craft.value("type", "");
    std::string base = craft.value("base", "");
    if (craft.value("kind", "") == "legendary") {
        // A legendary's gear type comes from the type pages that list it.
        const std::string name = craft.value("legendary", nlohmann::json::object()).value("name", "");
        if (!data_.legendaries.contains(name)) return false;
        const std::string slug = data_.legendaries[name].value("slug", "");
        for (auto it = data_.gearTypes.begin(); it != data_.gearTypes.end(); ++it) {
            const auto& slugs = it->value("legendaries", nlohmann::json::array());
            if (std::find(slugs.begin(), slugs.end(), slug) != slugs.end()) type = it.key();
        }
        base.clear();
    }
    if (!data_.gearTypes.contains(type)) return false;
    for (const auto& b : data_.gearTypes[type]["bases"])
        if (base.empty() || b.value("name", "") == base)
            return QString::fromStdString(b.value("category", "")).contains("two", Qt::CaseInsensitive);
    return false;
}

void GearEditor::refresh() {
    if (!build_) return;
    const bool wasUpdating = updating_;
    updating_ = true;
    popup_->hide();
    nlohmann::json& equipped = (*build_)["equipped"];
    if (!equipped.is_object()) equipped = nlohmann::json::object();
    if (selectedId_ && !findItem(selectedId_)) selectedId_ = 0;

    for (auto& [slot, tile] : slots_) {
        const std::string key = slot.toStdString();
        const nlohmann::json* item = equipped.contains(key) ? findItem(equipped[key].get<long long>()) : nullptr;
        if (item) tile->setItem(item->value("id", 0LL), rarityOf(*item), pictureOf(*item), itemLabel(*item));
        else
            for (const SlotPlace& place : kSlotGrid)
                if (slot == place.slot) tile->setEmpty(place.label);
        tile->setDisabledText(slotOpen(slot) ? QString() : "Two-handed weapon");
        tile->setSelected(item && item->value("id", 0LL) == selectedId_);
    }

    // The inventory grid holds what is not worn, as the game's bag does.
    // The search box keeps the items whose name or lines hold every word typed.
    std::vector<ItemTile*> tiles;
    const QStringList words = bagSearch_->text().split(' ', Qt::SkipEmptyParts);
    int notWorn = 0;
    for (const auto& item : inventory()) {
        const long long id = item.value("id", 0LL);
        if (!wornSlot(id).isEmpty()) continue;
        ++notWorn;
        const QString text = qs(item.value("name", "") + " " + item.value("lines", nlohmann::json::array()).dump());
        if (std::any_of(words.begin(), words.end(), [&](const QString& w) { return !text.contains(w, Qt::CaseInsensitive); }))
            continue;
        auto* tile = new ItemTile;
        tile->setItem(id, rarityOf(item), pictureOf(item), itemLabel(item));
        tile->setSelected(id == selectedId_);
        connect(tile, &ItemTile::hovered, this, [this, tile] { hoverTile(tile); });
        connect(tile, &ItemTile::left, popup_, &QWidget::hide);
        connect(tile, &ItemTile::clicked, this, [this, id] { clickTile(id, QGuiApplication::keyboardModifiers()); });
        connect(tile, &ItemTile::doubleClicked, this, [this, id] {
            if (!picker_->selectMode()) wearBest(id);
        });
        connect(tile, &ItemTile::menuRequested, this, [this, id](const QPoint& p) { itemMenu(id, p); });
        tiles.push_back(tile);
    }
    bag_->setTiles(tiles);
    picker_->setShown(bag_);
    bagTitle_->setText(words.isEmpty() ? QString("Inventory (%1 not worn)").arg(notWorn)
                                       : QString("Inventory (%1 of %2 not worn)").arg(tiles.size()).arg(notWorn));

    // Items worn in slots the grid has no place for (from older build files) still count; say so.
    QStringList extra;
    for (auto it = equipped.begin(); it != equipped.end(); ++it)
        if (std::none_of(slots_.begin(), slots_.end(), [&](const auto& e) { return e.first.toStdString() == it.key(); }))
            extra << qs(it.key());
    warning_->setText(extra.isEmpty() ? QString() : "Also worn (from the build file): " + extra.join(", "));
    updating_ = wasUpdating;
    showItem();
}

void GearEditor::showItem() {
    const bool wasUpdating = updating_;
    updating_ = true;
    nlohmann::json* item = selectedItem();
    const QString worn = item ? wornSlot(selectedId_) : QString();
    selectedTitle_->setText(!item ? QString("No item selected")
                                  : itemLabel(*item) + (worn.isEmpty() ? QString("  (in the inventory)") : "  (worn: " + worn + ")"));
    name_->setText(item ? qs(item->value("name", "")) : QString());
    QStringList lines;
    if (item)
        for (const auto& l : item->value("lines", nlohmann::json::array())) lines << qs(l.get<std::string>());
    lines_->setPlainText(lines.join('\n'));
    const bool large = item && (slotCategory(qs(item->value("slot", ""))) == "chest" || isTwoHanded(*item));
    energy_->setRange(0, large ? 122 : 61);
    energy_->setValue(item ? item->value("energy", 0) : 0);
    energy_->setEnabled(item != nullptr);
    name_->setEnabled(item != nullptr);
    lines_->setReadOnly(!item || item->contains("craft"));
    linesBox_->setVisible(item && !item->contains("craft"));
    wearButton_->setText(worn.isEmpty() ? "Wear" : "Take off");
    for (QPushButton* b : {wearButton_, editButton_, duplicateButton_, deleteButton_}) b->setEnabled(item != nullptr);
    editButton_->setEnabled(item && item->contains("craft"));
    updating_ = wasUpdating;
}

void GearEditor::newItem() {
    if (!build_) return;
    // The wizard picks the slot, base type, rarity and item; the Crafter then makes it. (Free modifier lines that are
    // not gear go in the Config tab's Extra modifiers box.)
    popup_->hide();
    NewItemWizard wizard(data_, [this](const nlohmann::json& item) { return cardForItem(item); }, this);
    if (wizard.exec() != QDialog::Accepted || wizard.item().is_null()) return;
    CraftDialog dialog(data_, wizard.craftSlot(), wizard.item(), this);
    dialog.setCardMaker([this](const nlohmann::json& item) { return cardForItem(item); });
    previewDps(dialog, nextId(), dialog.item());
    if (dialog.exec() != QDialog::Accepted) return;
    nlohmann::json item = dialog.item();
    item["id"] = nextId();
    inventory().push_back(item);
    selectedId_ = item["id"].get<long long>();
    // Wear it straight away when a fitting slot is empty (a Vorax item only while no other Vorax item is worn).
    nlohmann::json& equipped = (*build_)["equipped"];
    if (!equipped.is_object()) equipped = nlohmann::json::object();
    const bool voraxWorn = !otherVoraxSlot(equipped, item["id"].get<long long>()).isEmpty();
    for (const auto& [slot, tile] : slots_)
        if (!voraxWorn && !equipped.contains(slot.toStdString()) && slotOpen(slot) && fits(slot, item)) {
            equipped[slot.toStdString()] = item["id"];
            break;
        }
    syncEquipped();
    refresh();
    emit changed();
}

// Each item goes through the crafter (unshown), which writes its lines as a hand-made item would get them.
int GearEditor::importItems(const std::vector<std::pair<std::string, nlohmann::json>>& items, const std::vector<int>& energy) {
    if (!build_) return 0;
    nlohmann::json& equipped = (*build_)["equipped"];
    if (!equipped.is_object()) equipped = nlohmann::json::object();
    int added = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& [slot, craft] = items[i];
        QString kind = qs(slot);
        if (kind.startsWith("Ring")) kind = "Ring";
        CraftDialog dialog(data_, kind, {{"slot", kind.toStdString()}, {"craft", craft}}, this);
        nlohmann::json item = dialog.item();
        if (i < energy.size() && energy[i] > 0) item["energy"] = energy[i];
        item["id"] = nextId();
        inventory().push_back(item);
        equipped[slot] = item["id"];
        ++added;
    }
    syncEquipped();
    refresh();
    emit changed();
    return added;
}

// Crafted items reopen in the crafter; custom items are edited in the lines box.
void GearEditor::editItem() {
    nlohmann::json* item = selectedItem();
    if (!item) return;
    if (!item->contains("craft")) {
        lines_->setFocus();
        return;
    }
    CraftDialog dialog(data_, qs(item->value("slot", "")), *item, this);
    dialog.setCardMaker([this](const nlohmann::json& item) { return cardForItem(item); });
    previewDps(dialog, item->value("id", 0LL), *item);
    if (dialog.exec() != QDialog::Accepted) return;
    const nlohmann::json id = (*item)["id"];
    *item = dialog.item();
    (*item)["id"] = id;
    syncEquipped();
    refresh();
    emit changed();
}

void GearEditor::duplicateItem() {
    nlohmann::json* item = selectedItem();
    if (!item) return;
    nlohmann::json copy = *item;
    copy["id"] = nextId();
    copy["name"] = item->value("name", "") + " (copy)";
    inventory().push_back(copy);
    selectedId_ = copy["id"].get<long long>();
    refresh();
    emit changed();
}

void GearEditor::deleteItem() {
    nlohmann::json* item = selectedItem();
    if (!item) return;
    if (QMessageBox::question(this, "Delete item", "Delete \"" + qs(item->value("name", "")) + "\" from the inventory?") !=
        QMessageBox::Yes)
        return;
    const long long id = item->value("id", 0LL);
    nlohmann::json& inv = inventory();
    inv.erase(std::remove_if(inv.begin(), inv.end(), [id](const nlohmann::json& i) { return i.value("id", 0LL) == id; }),
              inv.end());
    syncEquipped();   // drops slots that wore it
    refresh();
    emit changed();
}

void GearEditor::clickTile(long long id, Qt::KeyboardModifiers mods) {
    if (!picker_->click(id, mods, selectedId_)) select(id);
}

void GearEditor::clickTileForTest(long long id, Qt::KeyboardModifiers mods) { clickTile(id, mods); }

int GearEditor::deletePicked(bool ask) {
    if (!build_) return 0;
    std::set<long long> ids;
    QStringList names;
    for (long long id : picker_->picked())
        if (const nlohmann::json* item = findItem(id); item && wornSlot(id).isEmpty()) {
            ids.insert(id);
            names << itemLabel(*item);
        }
    if (ids.empty()) return 0;
    popup_->hide();
    const int n = static_cast<int>(ids.size());
    if (ask && !confirmBatchDelete(this, "Delete items",
                                   n == 1 ? QString("Delete 1 item from the inventory?")
                                          : QString("Delete %1 items from the inventory?").arg(n),
                                   names, "Worn items are not in the inventory grid and stay worn. Undo (Ctrl+Z) brings "
                                          "them all back."))
        return 0;
    nlohmann::json& inv = inventory();
    inv.erase(std::remove_if(inv.begin(), inv.end(), [&](const nlohmann::json& i) { return ids.count(i.value("id", 0LL)) > 0; }),
              inv.end());
    if (ids.count(selectedId_)) selectedId_ = 0;
    picker_->clear();
    syncEquipped();
    refresh();
    emit changed();
    return n;
}

namespace {

// The card text's lines after the first block, one per line.
std::vector<std::string> cardTextLines(const nlohmann::json& card) {
    std::vector<std::string> out;
    const auto& d = card.value("description", nlohmann::json::array());
    for (std::size_t b = 1; b < d.size(); ++b)
        for (const auto& l : d[b])
            for (const QString& part : qs(l.get<std::string>()).replace("\\n", "\n").split('\n'))
                if (!part.trimmed().isEmpty()) out.push_back(part.trimmed().toStdString());
    return out;
}

// A tier's lines one by one: tlidb's tier cell joins a support's lines with " | " (Forking Thunder: Swift Bolt's damage
// and Projectile Speed lines).
std::vector<std::string> tierLines(const nlohmann::json& tier) {
    std::vector<std::string> out;
    for (const auto& l : tier.value("lines", nlohmann::json::array()))
        for (const QString& part : qs(l.get<std::string>()).split(QStringLiteral(" | ")))
            if (!part.trimmed().isEmpty()) out.push_back(part.trimmed().toStdString());
    return out;
}

// A line with its numbers and ranges blanked, to match a line across tiers.
QString lineShape(const std::string& line) {
    static const QRegularExpression number(QStringLiteral("\\(\\s*-?[\\d.]+\\s*[–-]\\s*-?[\\d.]+\\s*\\)|-?[\\d.]+"));
    return qs(line).replace(number, "#");
}

} // namespace

std::vector<std::string> canvasLines(const nlohmann::json& card, const std::string& tier) {
    const std::vector<std::string> text = cardTextLines(card);
    const auto& tiers = card.value("tiers", nlohmann::json::array());
    const nlohmann::json* picked = nullptr;
    for (const auto& t : tiers)
        if (t.value("tier", "") == tier) picked = &t;
    if (!picked) return text;
    // The tier's lines replace the card text's lines of the same shape (its rolled ones); the rest stay.
    std::vector<std::string> rolled;
    QSet<QString> shapes;
    for (const std::string& l : tierLines(*picked)) {
        rolled.push_back(l);
        shapes.insert(lineShape(l));
    }
    std::vector<std::string> out;
    for (const auto& l : text)
        if (!shapes.contains(lineShape(l))) out.push_back(l);
    out.insert(out.end(), rolled.begin(), rolled.end());
    return out;
}

std::string canvasTier(const nlohmann::json& card, const nlohmann::json& sup) {
    const auto& tiers = card.value("tiers", nlohmann::json::array());
    if (tiers.empty()) return {};
    if (sup.contains("tier")) return sup.value("tier", "");
    const std::vector<std::string> text = cardTextLines(card);
    for (const auto& t : tiers)
        for (const std::string& l : tierLines(t))
            if (std::find(text.begin(), text.end(), l) != text.end()) return t.value("tier", "");
    return tiers.back().value("tier", "");
}

void GearEditor::searchInventory(const QString& text) { bagSearch_->setText(text); }

int GearEditor::inventoryShown() const { return static_cast<int>(bag_->tiles().size()); }

// A slotted support's roll for its hover card. Noble and Magnificent: the stars with their damage, the card's own
// lines (less the star line, shown with the stars), and the saved lines of the tier's shape with that tier.
// Activation Mediums: the card's rules, then each rolled line with the tier its line group rolled.
SkillCard::Roll SkillsEditor::supportRoll(const nlohmann::json& sup) const { return supportRollOf(skillData_, sup); }

SkillCard::Roll supportRollOf(const nlohmann::json& skillData, const nlohmann::json& sup) {
    SkillCard::Roll roll;
    const nlohmann::json* card = cardFor(skillData, sup.value("name", ""));
    if (!card) return roll;
    auto tierNumber = [](const std::string& t) {
        bool ok = false;
        const int n = qs(t).left(1).toInt(&ok);
        return ok ? n : -1;
    };
    const auto description = card->value("description", nlohmann::json::array());
    if (sup.contains("stars") || isCanvas(sup.value("name", ""))) {
        roll.stars = std::clamp(sup.value("stars", 5), 1, 5);
        roll.starBonus = tob::canvasStarDamage(roll.stars);
        const std::string tier = canvasTier(*card, sup);
        QSet<QString> shapes;
        for (const auto& t : card->value("tiers", nlohmann::json::array()))
            if (t.value("tier", "") == tier)
                for (const std::string& l : tierLines(t)) shapes.insert(lineShape(l));
        const QString starLine = lineShape("+20% additional damage for the supported skill");
        QStringList saved;
        for (const auto& l : sup.value("lines", nlohmann::json::array()))
            if (l.is_string()) saved << qs(l.get<std::string>());
        if (!description.empty() && description[0].is_array())
            for (const auto& l : description[0]) {
                const std::string line = l.get<std::string>();
                if (lineShape(line) == starLine || shapes.contains(lineShape(line)) || saved.contains(qs(line))) continue;
                roll.fixed << qs(line);
            }
        for (const QString& l : saved) {
            if (shapes.contains(lineShape(l.toStdString()))) roll.rolled.emplace_back(l, tierNumber(tier));
            else roll.fixed << l;
        }
        return roll;
    }
    if (!isMedium(*card)) return roll;
    if (!description.empty() && description[0].is_array())
        for (const auto& l : description[0]) roll.fixed << qs(l.get<std::string>());
    const std::vector<tob::MediumLine> lines = tob::mediumTemplate(*card, sup);
    const std::vector<std::string> rolled = tob::activationMediumLines(*card, sup);
    const std::vector<std::string> tiers = mediumLineTiers(*card, sup);
    for (std::size_t i = 0; i < rolled.size() && i < lines.size(); ++i) {
        const int g = lines[i].group;
        const std::string tier = g >= 0 && static_cast<std::size_t>(g) < tiers.size() ? tiers[g] : sup.value("tier", "");
        roll.rolled.emplace_back(qs(rolled[i]), tierNumber(tier));
    }
    return roll;
}

// ---- Pickers (owner, 2026-11-02: in place of the dropdowns, as the game's skill shop) ----

std::unique_ptr<SkillPicker> SkillsEditor::skillPicker(const std::string& kind, int index) {
    QStringList names = kind == "active" ? activeNames_ : passiveNames_;
    if (kind == "active" && magiInActiveSlots()) names += magusNames_;
    // A skill in another slot of this kind, or its Precise or plain version, is not offered (owner, 2026-11-22: Precise:
    // Cruelty and Cruelty cannot be on together).
    std::set<std::string> elsewhere;
    if (build_) {
        const nlohmann::json& list = arrayAt((*build_)["skills"], kind.c_str());
        for (int j = 0; j < static_cast<int>(list.size()); ++j)
            if (j != index && list[j].is_object()) elsewhere.insert(tob::skillFamily(skillData_, list[j].value("name", "")));
    }
    std::vector<SkillPicker::Option> options;
    for (const QString& n : names)
        if (!elsewhere.contains(tob::skillFamily(skillData_, n.toStdString()))) options.push_back({n});
    auto picker = std::make_unique<SkillPicker>(skillData_, kind == "active" ? QString("Active skill %1").arg(index + 1)
                                                                            : QString("Passive skill %1").arg(index + 1),
                                                std::move(options), this);
    bool filled = false;
    if (build_) {
        const nlohmann::json& list = arrayAt((*build_)["skills"], kind.c_str());
        filled = index < static_cast<int>(list.size()) && list[index].is_object();
    }
    picker->setRemovable(filled);
    picker->levelOf = [this](const QString& name) {
        const auto it = skillLevels_.find(name.toStdString());
        return it != skillLevels_.end() ? it->second : 20;
    };
    return picker;
}

bool SkillsEditor::magiInActiveSlots() const {
    return build_ && build_->value("hero", "").find("Iris") != std::string::npos;
}

bool SkillsEditor::setSkillAt(const std::string& kind, int index, const QString& name) {
    const int count = kind == "active" ? kActiveSlots : kPassiveSlots;
    if (index < 0 || index >= count || !build_ || skillLocked(kind, index)) return false;
    QComboBox* combo = kind == "active" ? activeSlots_[index] : passiveSlots_[index];
    const int at = name.isEmpty() ? 0 : combo->findText(name);
    if (at < 0) return false;
    if (combo->currentIndex() == at) return true;
    combo->setCurrentIndex(at);   // its handler puts the skill in the build
    return true;
}

void SkillsEditor::openSkillPicker(const std::string& kind, int index) {
    if (!build_ || skillLocked(kind, index)) return;
    SkillCard::hideNow();
    std::unique_ptr<SkillPicker> picker = skillPicker(kind, index);
    if (picker->exec() != QDialog::Accepted) return;
    if (picker->removeChosen()) setSkillAt(kind, index, QString());
    else if (!picker->picked().isEmpty()) setSkillAt(kind, index, picker->picked().front());
}

// The selected skill's supports that fit it and are not on it already (the skill's own Magnificent and Noble ones,
// Activation Mediums), ranked by the DPS change of putting each in slot `slot` when the DPS is known.
std::unique_ptr<SkillPicker> SkillsEditor::supportPicker(int slot) {
    nlohmann::json* skill = selectedSkill();
    if (!skill || slot < 0 || slot >= kSupportSlots) return nullptr;
    const QString skillName = qs(skill->value("name", ""));
    // Supports on the skill, by family: a support's Precise or plain version cannot go on with it (owner, 2026-11-22).
    // The one in the opened slot is being changed, so its other version is offered (Focus Buff -> Precise: Focus Buff);
    // the support itself is not.
    std::set<std::string> onSkill;
    QString opened;
    const nlohmann::json& onList = arrayAt(*skill, "supports");
    for (int k = 0; k < static_cast<int>(onList.size()); ++k) {
        if (!onList[k].is_object()) continue;
        if (k == slot) opened = qs(onList[k].value("name", ""));
        else onSkill.insert(tob::skillFamily(skillData_, onList[k].value("name", "")));
    }
    std::map<QString, double> change;
    if (dpsOf_) {
        rankSupports(slot);
        for (const auto& [name, c] : supportRanks_[slot].second) change[name] = c;
    }
    std::vector<SkillPicker::Option> options;
    for (const QString& name : supportNames_) {
        if (name == opened || onSkill.contains(tob::skillFamily(skillData_, name.toStdString()))) continue;
        if (isCanvas(name.toStdString()) && !name.startsWith(skillName + ":")) continue;
        if (tob::supportFits(skillData_, skillName.toStdString(), name.toStdString(), nullptr, supportsAlongside(skill, slot)) ==
            tob::SupportFit::DoesNotFit)
            continue;
        const auto c = change.find(name);
        options.push_back({name, c != change.end() ? c->second : std::numeric_limits<double>::quiet_NaN()});
    }
    // Best DPS first; those without a number after, by name.
    std::stable_sort(options.begin(), options.end(), [](const SkillPicker::Option& a, const SkillPicker::Option& b) {
        if (std::isnan(a.change) || std::isnan(b.change)) return !std::isnan(a.change) && std::isnan(b.change);
        return a.change > b.change;
    });
    auto picker = std::make_unique<SkillPicker>(skillData_, "Supports for " + skillName, std::move(options), this);
    SkillPicker::SupportSetup setup;
    setup.skill = skillName;
    const nlohmann::json& list = arrayAt(*skill, "supports");
    const double* cost = selKind_ == "passive" ? tob::kPassiveSupportSlotEnergy : tob::kActiveSupportSlotEnergy;
    for (int k = 0; k < kSupportSlots; ++k) {
        SkillPicker::Slot s;
        if (k < static_cast<int>(list.size()) && list[k].is_object()) s.name = qs(list[k].value("name", ""));
        s.locked = traitLocked(k);
        s.removable = canRemoveSupport(k);
        setup.current.push_back(s);
        setup.energy.push_back(cost[k]);
    }
    setup.requiredSlot = [this](const QString& name) {
        const nlohmann::json* card = cardFor(skillData_, name.toStdString());
        return card ? requiredSupportSlot(*card) : 0;
    };
    setup.energyLeft = energyTotal_ >= 0 ? energyTotal_ - energySpent_ : -1.0;
    setup.target = setup.current[slot].name.isEmpty() ? -1 : slot;   // opened on a support: change that one
    picker->setSupportSlots(std::move(setup));
    if (dpsOf_) picker->setRanker([this](int at, const std::vector<SkillPicker::Placement>& pending,
                                         const QStringList& names) { return supportRankJob(at, pending, names); },
                                  slot);
    picker->levelOf = [this, skillName](const QString& name) {
        const auto it = skillLevels_.find(skillName.toStdString() + "|" + name.toStdString());
        return it != skillLevels_.end() ? it->second : 20;
    };
    return picker;
}

// The support picker's live DPS changes (owner, 2026-11-02): the builds are made here, with the picked supports in
// place; the job works out their DPS on other threads. A support going in `slot` changes what is there; a picked one
// shows what it adds to the others. Supports with their own slot are worked out only when `slot` is theirs.
SkillPicker::RankJob SkillsEditor::supportRankJob(int slot, const std::vector<SkillPicker::Placement>& pending,
                                                  const QStringList& names) {
    if (!dpsOf_ || !build_ || !selectedSkill()) return {};
    auto supportsOf = [this](nlohmann::json& b) -> nlohmann::json& {
        nlohmann::json& list = arrayAt(arrayAt(b["skills"], selKind_.c_str())[selIndex_], "supports");
        while (static_cast<int>(list.size()) < kSupportSlots) list.push_back(nullptr);
        return list;
    };
    auto put = [this](nlohmann::json& list, int at, const QString& name) {
        list[at] = {{"name", name.toStdString()}};
        initSupport(list[at]);
    };
    auto withPending = [&](const QString& skip) {
        nlohmann::json b = *build_;
        nlohmann::json& list = supportsOf(b);
        for (const SkillPicker::Placement& p : pending)
            if (p.name != skip && p.slot >= 0 && p.slot < kSupportSlots) put(list, p.slot, p.name);
        return b;
    };
    struct Case {
        QString name;
        nlohmann::json build;
        nlohmann::json base;   // what its change is against
    };
    const nlohmann::json base = withPending(QString());
    std::vector<Case> cases;
    for (const QString& name : names) {
        if (std::any_of(pending.begin(), pending.end(), [&](const auto& p) { return p.name == name; })) {
            cases.push_back({name, base, withPending(name)});
            continue;
        }
        if (slot < 0 || slot >= kSupportSlots) continue;
        const nlohmann::json* card = cardFor(skillData_, name.toStdString());
        if (const int want = card ? requiredSupportSlot(*card) : 0; want > 0 && want != slot + 1) continue;
        nlohmann::json b = base;
        put(supportsOf(b), slot, name);
        cases.push_back({name, std::move(b), nlohmann::json()});
    }
    return [dps = dpsOf_, base, cases = std::move(cases)](const std::atomic<bool>& cancel) {
        std::map<QString, double> out;
        double baseDps = 0.0;
        try {
            baseDps = dps(base);
        } catch (...) {
            return out;
        }
        std::vector<double> change(cases.size(), std::numeric_limits<double>::quiet_NaN());
        const unsigned workers = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), 16u));
        std::vector<std::future<void>> jobs;
        for (unsigned w = 0; w < workers; ++w)
            jobs.push_back(std::async(std::launch::async, [&, w] {
                for (std::size_t i = w; i < cases.size() && !cancel; i += workers) {
                    try {
                        const double with = dps(cases[i].build);
                        const double against = cases[i].base.is_null() ? baseDps : dps(cases[i].base);
                        if (against > 0) change[i] = with / against - 1.0;
                    } catch (...) {
                    }
                }
            }));
        for (auto& j : jobs) j.get();
        for (std::size_t i = 0; i < cases.size(); ++i) out[cases[i].name] = change[i];
        return out;
    };
}

// Puts the picker's supports in their slots (each replacing what is there).
int SkillsEditor::applySupports(const std::vector<SkillPicker::Placement>& places) {
    nlohmann::json* skill = selectedSkill();
    if (!skill) return 0;
    nlohmann::json& list = arrayAt(*skill, "supports");
    while (static_cast<int>(list.size()) < kSupportSlots) list.push_back(nullptr);
    int added = 0, first = -1;
    for (const SkillPicker::Placement& p : places) {
        if (p.slot < 0 || p.slot >= kSupportSlots || traitLocked(p.slot)) continue;
        list[p.slot] = {{"name", p.name.toStdString()}};
        initSupport(list[p.slot]);
        if (first < 0 || p.slot < first) first = p.slot;
        ++added;
    }
    if (!added) return 0;
    selSupport_ = first;
    showSupports();
    emit changed();
    return added;
}

void SkillsEditor::openSupportPicker(int slot) {
    if (!selectedSkill() || traitLocked(slot)) return;
    SkillCard::hideNow();
    std::unique_ptr<SkillPicker> picker = supportPicker(slot);
    if (!picker || picker->exec() != QDialog::Accepted) return;
    if (picker->removeChosen()) removeSupport(picker->removeSlot());
    else applySupports(picker->placements());
}
