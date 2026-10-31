#include "HeroEditor.h"
#include "Searchable.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

const char* kMemoryNames[] = {"Memory of Origin", "Memory of Discipline", "Memory of Progress"};
const char* kMemorySlots[] = {"Origin", "Discipline", "Progress"};
const char* kPickLevels[] = {"45", "60", "75"};
const char* kRarities[] = {"Normal", "Magic", "Rare", "Epic", "Ultimate"};

// Per rarity (owner): Intelligence at level 1 and at the level cap, the cap, fixed affixes, random
// affixes (gained at memory levels 20 and 40), and the best affix tier that can roll.
constexpr double kStart[] = {10, 17, 23, 30, 37};
constexpr double kMax[] = {30, 50, 70, 90, 110};
constexpr int kCap[] = {10, 20, 30, 40, 50};
constexpr int kFixed[] = {0, 1, 1, 2, 2};
constexpr int kRandomMax[] = {0, 1, 1, 2, 2};
constexpr int kBestTier[] = {9, 3, 2, 1, 0};

int randomCount(int rarity, int level) {
    return std::min(kRandomMax[rarity], (level >= 20 ? 1 : 0) + (level >= 40 ? 1 : 0));
}

}  // namespace

QString familyKey(const QString& text) {
    static const QRegularExpression number(QStringLiteral("\\(\\s*-?\\d+(?:\\.\\d+)?\\s*[–-]\\s*-?\\d+(?:\\.\\d+)?\\s*\\)|\\d+(?:\\.\\d+)?"));
    QString k = text;
    k.replace(number, "#");
    return k;
}

namespace {

// The key build files saved before the sign and full-stop fix, so their memory affixes still load.
QString legacyFamilyKey(const QString& text) {
    static const QRegularExpression number(QStringLiteral("\\(\\s*-?[\\d.]+\\s*[–-]\\s*-?[\\d.]+\\s*\\)|-?[\\d.]+"));
    QString k = text;
    k.replace(number, "#");
    return k;
}

const nlohmann::json& pool(const nlohmann::json& crafting, int memory, const char* kind) {
    static const nlohmann::json empty = nlohmann::json::array();
    const auto& memories = crafting["hero_memories"];
    if (!memories.contains(kMemoryNames[memory]) || !memories[kMemoryNames[memory]].contains(kind)) return empty;
    return memories[kMemoryNames[memory]][kind];
}

const char* kBaseSlot = "Base";

QString formatNumber(double v) {
    QString s = QString::number(v, 'f', 2);
    while (s.endsWith('0')) s.chop(1);
    if (s.endsWith('.')) s.chop(1);
    return s == "-0" ? "0" : s;
}

// A whole value reduced by a base trait slot, rounded to the nearest whole number like the game's other rounding
// (owner: below .5 down, above .5 up; +104% at -60% shows +42%). An exact .5 goes up (owner).
// Unreduced values are kept as they are.
double reducedValue(double v, double scale) {
    if (scale == 1.0) return v;
    return v == std::floor(v) ? std::floor(v * scale + 0.5) : v * scale;
}

// A text with each rolled range ("(39–45)") replaced by its chosen value (the top of the range when none is
// set) times scale. A line without ranges has its first number scaled instead (owner: the base trait memory's
// fixed-value random affixes, e.g. "+104% Spell Critical Strike Rating" -> +42% at -60%).
QString resolveScaled(const QString& text, const std::vector<double>& values, double scale) {
    static const QRegularExpression range(QStringLiteral("\\(\\s*(-?\\d+(?:\\.\\d+)?)\\s*[–-]\\s*(-?\\d+(?:\\.\\d+)?)\\s*\\)"));
    QString out;
    qsizetype last = 0;
    std::size_t i = 0;
    auto it = range.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        const double top = std::max(m.captured(1).toDouble(), m.captured(2).toDouble());
        out += text.mid(last, m.capturedStart() - last);
        out += formatNumber(reducedValue(i < values.size() ? values[i] : top, scale));
        last = m.capturedEnd();
        ++i;
    }
    out += text.mid(last);
    if (i == 0 && scale != 1.0) {
        static const QRegularExpression first(QStringLiteral("\\d+(?:\\.\\d+)?"));
        const auto m = first.match(out);
        if (m.hasMatch()) out.replace(m.capturedStart(), m.capturedLength(), formatNumber(reducedValue(m.captured(0).toDouble(), scale)));
    }
    return out;
}

std::vector<double> valuesOf(const nlohmann::json& j) {
    std::vector<double> v;
    for (const auto& x : j.value("values", nlohmann::json::array())) v.push_back(x.get<double>());
    return v;
}

// A memory's revival line with its rolled values, or empty.
QString revivalText(const nlohmann::json& memory) {
    if (!memory.contains("revival")) return {};
    return resolveScaled(qs(memory["revival"].value("text", "")), valuesOf(memory["revival"]), 1.0);
}

// "... | Hero Trait Exclusive: Spacetime Witness Youga | Spacetime Illusion": the trait tree a special
// revival line needs, by name; empty for lines any hero can roll.
QString exclusiveTree(const QString& text) {
    const QString key = QStringLiteral("Hero Trait Exclusive:");
    const qsizetype at = text.indexOf(key);
    if (at < 0) return {};
    const QStringList parts = text.mid(at + key.size()).split('|');
    return parts.size() > 1 ? parts.last().trimmed() : QStringLiteral("?");
}

} // namespace

HeroEditor::BaseSlot HeroEditor::baseSlotOf(const QString& line) {
    static const QRegularExpression slotPattern(
        QStringLiteral("installed with an? (Normal|Magic|Rare|Epic|Ultimate) or lower (Origin|Discipline|Progress) Memory"));
    static const QRegularExpression cut(QStringLiteral("in this slot(?::| by) (-?\\d+(?:\\.\\d+)?)%"));
    BaseSlot slot;
    const auto m = slotPattern.match(line);
    if (!m.hasMatch()) return slot;
    slot.open = true;
    for (int r = 0; r < 5; ++r)
        if (m.captured(1) == kRarities[r]) slot.maxRarity = r;
    for (int t = 0; t < 3; ++t)
        if (m.captured(2) == kMemorySlots[t]) slot.type = t;
    const auto c = cut.match(line);
    if (c.hasMatch()) slot.factor = std::clamp(1.0 - std::abs(c.captured(1).toDouble()) / 100.0, 0.0, 1.0);
    return slot;
}

QString HeroEditor::scaledAffix(const QString& text, const std::vector<double>& values, double scale) {
    return resolveScaled(text, values, scale);
}

QStringList HeroEditor::revivalModLines(const QString& line) {
    QString text = line;
    text.remove(QRegularExpression(QStringLiteral("^\\[[^\\]]*\\]\\s*")));
    QStringList out;
    for (QString part : text.split(" | ")) {
        part = part.trimmed();
        if (part.startsWith("Hero Trait Exclusive")) break;
        if (!part.isEmpty()) out << part;
    }
    return out;
}

// The attribute curve is a straight line from level 1 to the rarity's cap, rounded to the nearest
// whole number (checked in game at several levels). Other base stats scale from their Ultimate level 50
// value; that is tlidb's top value x 110/90, except Movement Speed (+30%, tlidb already lists the
// Ultimate value) and Damage (+132%; tlidb's +90% is wrong). Minion Damage matches Damage (owner: +132% at 50/50).
double HeroEditor::baseStatValue(const std::string& statText, int rarity, int level) {
    rarity = std::clamp(rarity, 0, 4);
    level = std::clamp(level, 1, kCap[rarity]);
    const double curve = kStart[rarity] + (kMax[rarity] - kStart[rarity]) * (level - 1) / (kCap[rarity] - 1);
    static const QRegularExpression number(QStringLiteral("\\d+(?:\\.\\d+)?"));
    const QString text = qs(statText);
    const double top = number.match(text).captured(0).toDouble();
    double ultimate50 = top * 110.0 / 90.0;
    if (text.contains("Movement Speed")) ultimate50 = top;
    else if (text.contains("damage", Qt::CaseInsensitive)) ultimate50 = 132.0;
    return std::round(ultimate50 * curve / 110.0);
}

HeroEditor::HeroEditor(const nlohmann::json& traitData, const nlohmann::json& crafting, QWidget* parent)
    : QWidget(parent), traitData_(traitData), crafting_(crafting) {
    auto* layout = new QVBoxLayout(this);

    auto* heroBox = new QGroupBox("Hero and traits");
    auto* heroForm = new QFormLayout(heroBox);
    hero_ = new QComboBox;
    tree_ = new QComboBox;
    baseTrait_ = new QLabel;
    heroForm->addRow("Hero", hero_);
    heroForm->addRow("Trait tree", tree_);
    heroForm->addRow("Base trait", baseTrait_);
    for (int i = 0; i < 3; ++i) {
        auto* row = new QHBoxLayout;
        picks_[i] = new QComboBox;
        picksB_[i] = new QComboBox;   // second choice, for trees whose level groups split in two
        pickLevels_[i] = new QLabel;
        row->addWidget(picks_[i], 1);
        row->addWidget(picksB_[i], 1);
        row->addWidget(pickLevels_[i]);
        heroForm->addRow(QString("Level %1 (%2)").arg(kPickLevels[i], kMemorySlots[i]), row);
    }
    layout->addWidget(heroBox);

    std::set<std::string> heroes;
    for (const auto& t : traitData_) heroes.insert(t.value("hero", ""));
    // Shown as "Escapist | Bing"; tlidb's key ("Escapist|Pin") stays the item data. tlidb names Bing "Pin".
    for (const auto& h : heroes) {
        QString shown = qs(h);
        shown.replace("|Pin", "|Bing");
        shown.replace(QRegularExpression(R"(\s*\|\s*)"), " | ");
        hero_->addItem(shown, qs(h));
    }

    connect(hero_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_ || !build_) return;
        (*build_)["hero"] = hero_->currentData().toString().toStdString();
        refreshTrees();
        (*build_)["traits"]["tree"] = tree_->currentData().toString().toStdString();
        (*build_)["traits"]["picks"] = nlohmann::json::array({"", "", ""});
        (*build_)["traits"]["picks_b"] = nlohmann::json::array({"", "", ""});
        writeTraits();
        refreshPicks();
        refreshRevival(true);
        emit changed();
    });
    connect(tree_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_ || !build_) return;
        (*build_)["traits"]["tree"] = tree_->currentData().toString().toStdString();
        (*build_)["traits"]["picks"] = nlohmann::json::array({"", "", ""});
        (*build_)["traits"]["picks_b"] = nlohmann::json::array({"", "", ""});
        writeTraits();
        refreshPicks();
        refreshRevival(true);
        emit changed();
    });
    for (int i = 0; i < 3; ++i)
        connect(picks_[i], &QComboBox::currentIndexChanged, this, [this, i] {
            if (updating_ || !build_) return;
            nlohmann::json& picks = (*build_)["traits"]["picks"];
            picks[i] = picks_[i]->currentData().toString().toStdString();
            writeTraits();
            refreshPicks();   // later picks may no longer be reachable
            emit changed();
        });
    for (int i = 0; i < 3; ++i)
        connect(picksB_[i], &QComboBox::currentIndexChanged, this, [this, i] {
            if (updating_ || !build_) return;
            (*build_)["traits"]["picks_b"][i] = picksB_[i]->currentData().toString().toStdString();
            writeTraits();
            emit changed();
        });

    memoryTabs_ = new QTabWidget;
    for (int i = 0; i < 4; ++i) {
        MemoryPanel& p = panels_[i];
        auto* page = new QWidget;
        auto* v = new QVBoxLayout(page);
        // Memory Revival line (main slots only; the base trait slot is what a revival opens).
        // Box layouts, not a form: a word-wrapped line preview inside a QFormLayout reserves the height it
        // would need at a narrow width, which left a large gap around short lines.
        auto* revivalBox = new QWidget;
        auto* revivalLayout = new QVBoxLayout(revivalBox);
        revivalLayout->setContentsMargins(0, 0, 0, 0);
        p.revival = new QComboBox;
        p.revival->setObjectName(QString("revival%1").arg(i));
        p.revival->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        p.revival->setMinimumContentsLength(40);
        makeSearchable(p.revival);
        p.revivalTier = new QComboBox;
        p.revivalTier->setObjectName(QString("revivalTier%1").arg(i));
        p.revivalRoll = new RollEditor;
        p.revivalNote = new QLabel;
        p.revivalNote->setWordWrap(true);
        auto* revivalRow = new QHBoxLayout;
        revivalRow->addWidget(new QLabel("Revival"));
        revivalRow->addWidget(p.revival, 1);
        revivalRow->addWidget(p.revivalTier);
        revivalLayout->addLayout(revivalRow);
        revivalLayout->addWidget(p.revivalRoll);
        revivalLayout->addWidget(p.revivalNote);
        revivalBox->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        revivalBox->setVisible(i < 3);
        v->addWidget(revivalBox);
        p.kind = new QComboBox;
        p.kind->addItems({"Built from its pools", "Custom affixes"});
        v->addWidget(p.kind);

        p.poolPage = new QWidget;
        auto* form = new QFormLayout(p.poolPage);
        p.rarity = new QComboBox;
        for (const char* r : kRarities) p.rarity->addItem(r);
        p.rarity->setCurrentIndex(4);
        p.level = new QSpinBox;
        p.level->setRange(1, 50);
        p.baseStat = new QComboBox;
        p.baseValue = new QLabel;
        p.baseBoost = new QCheckBox("Memory Revival: base affix +60%");
        form->addRow("Rarity", p.rarity);
        form->addRow("Level", p.level);
        form->addRow("Base stat", p.baseStat);
        form->addRow("", p.baseValue);
        form->addRow("", p.baseBoost);
        fillBaseStats(i);
        for (int f = 0; f < 2; ++f) {
            AffixRow& r = p.fixed[f];
            r = {new QComboBox, new QComboBox, new RollEditor};
            makeSearchable(r.family);
            auto* line = new QHBoxLayout;
            line->addWidget(r.family, 1);
            line->addWidget(r.tier);
            form->addRow(QString("Fixed affix %1").arg(f + 1), line);
            form->addRow("", r.roll);
        }
        for (int f = 0; f < 2; ++f) {
            AffixRow& r = p.random[f];
            r = {new QComboBox, new QComboBox, new RollEditor};
            // In the base trait slot the line shows the reduced value, as the base stat's does.
            r.roll->setPreviewFormat([this, i](const QString& text, const std::vector<double>& values) {
                return resolveScaled(text, values, i == 3 ? baseSlot().factor : 1.0);
            });
            makeSearchable(r.family);
            auto* line = new QHBoxLayout;
            line->addWidget(r.family, 1);
            line->addWidget(r.tier);
            form->addRow(QString("Random affix %1").arg(f + 1), line);
            form->addRow("", r.roll);
        }
        v->addWidget(p.poolPage);

        p.customPage = new QWidget;
        auto* custom = new QFormLayout(p.customPage);
        p.customLines = new QPlainTextEdit;
        p.customLevel = new QSpinBox;
        p.customLevel->setRange(1, 5);
        custom->addRow("Affixes", p.customLines);
        custom->addRow("Trait level it gives", p.customLevel);
        v->addWidget(p.customPage);
        p.summary = new QLabel;
        p.summary->setWordWrap(true);
        v->addWidget(p.summary);
        v->addStretch(1);
        memoryTabs_->addTab(page, i < 3 ? kMemorySlots[i] : "Base trait");

        auto edited = [this, i] {
            if (!updating_) memoryEdited(i);
        };
        // An affix picks its best tier; the tier box then picks the exact line.
        connect(p.revival, &QComboBox::currentIndexChanged, this, [this, i] {
            if (updating_ || !build_) return;
            fillRevivalTiers(i, QString());
            applyRevival(i, panels_[i].revivalTier->currentData().toString());
        });
        connect(p.revivalTier, &QComboBox::currentIndexChanged, this, [this, i] {
            if (updating_ || !build_) return;
            applyRevival(i, panels_[i].revivalTier->currentData().toString());
        });
        connect(p.revivalRoll, &RollEditor::changed, this, [this, i] {
            if (updating_ || !build_ || !memory(i).contains("revival")) return;
            memory(i)["revival"]["values"] = panels_[i].revivalRoll->values();
            memoryEdited(i);
            syncBaseSlot();   // the base slot's reduction may have changed
            emit changed();
        });
        connect(p.kind, &QComboBox::currentIndexChanged, this, [this, i] {
            if (updating_) return;
            memoryEdited(i);
            showMemory(i);
        });
        connect(p.rarity, &QComboBox::currentIndexChanged, this, [this, i] {
            if (updating_) return;
            panels_[i].level->setMaximum(kCap[panels_[i].rarity->currentIndex()]);
            refreshAffixRows(i);
            memoryEdited(i);
        });
        connect(p.level, &QSpinBox::valueChanged, this, [this, i] {
            if (updating_) return;
            refreshAffixRows(i);
            memoryEdited(i);
        });
        connect(p.baseStat, &QComboBox::currentIndexChanged, this, edited);
        connect(p.baseBoost, &QCheckBox::toggled, this, [this, i] {
            if (updating_) return;
            refreshAffixRows(i);
            memoryEdited(i);
        });
        for (AffixRow* r : {&p.fixed[0], &p.fixed[1], &p.random[0], &p.random[1]}) {
            connect(r->family, &QComboBox::currentIndexChanged, this, [this, i] {
                if (updating_) return;
                refreshAffixRows(i);
                memoryEdited(i);
            });
            connect(r->tier, &QComboBox::currentIndexChanged, this, [this, i] {
                if (updating_) return;
                refreshAffixRows(i);
                memoryEdited(i);
            });
            connect(r->roll, &RollEditor::changed, this, edited);
        }
        connect(p.customLines, &QPlainTextEdit::textChanged, this, edited);
        connect(p.customLevel, &QSpinBox::valueChanged, this, edited);
    }
    memoryTabs_->setTabVisible(3, false);
    layout->addWidget(new QLabel("Hero Memories"));
    layout->addWidget(memoryTabs_, 1);
}

// Base stat options of a panel's memory type, listed by name ("Max Life"); the value comes from rarity and
// level. The tlidb text is the item data.
void HeroEditor::fillBaseStats(int i) {
    QComboBox* box = panels_[i].baseStat;
    const bool wasUpdating = updating_;
    updating_ = true;
    box->clear();
    for (const auto& b : pool(crafting_, memoryType(i), "Base Stats")) {
        const QString text = qs(b.value("text", ""));
        QString name = text;
        name.remove(QRegularExpression(R"(^[+-]?\d+(?:\.\d+)?%?\s*)"));
        if (!name.isEmpty()) name[0] = name[0].toUpper();
        box->addItem(name, text);
    }
    updating_ = wasUpdating;
}

int HeroEditor::memoryType(int i) const { return i < 3 ? i : baseSlot().type; }

// The base trait slot opened by the build's revived memory, if any.
HeroEditor::BaseSlot HeroEditor::baseSlot() const {
    if (!build_ || !build_->contains("hero_memories")) return {};
    const auto& memories = (*build_)["hero_memories"];
    for (std::size_t i = 0; i < 3 && i < memories.size(); ++i)
        if (memories[i].contains("revival")) return baseSlotOf(revivalText(memories[i]));
    return {};
}

// Sets (or with an empty text clears) a memory's revival line, then the lines and base slot it affects.
void HeroEditor::applyRevival(int i, const QString& text) {
    const bool wasUpdating = updating_;
    updating_ = true;
    panels_[i].revivalRoll->setText(text);
    updating_ = wasUpdating;
    if (text.isEmpty()) memory(i).erase("revival");
    else memory(i)["revival"] = {{"text", text.toStdString()}, {"values", panels_[i].revivalRoll->values()}};
    memoryEdited(i);
    syncBaseSlot();
    refreshRevival(false);
    emit changed();
}

// The revival lines this memory can take, one entry per affix (its tiers share the family key): every
// Revived Affix, plus the Special ones any hero can roll or that are exclusive to this trait tree.
std::vector<HeroEditor::RevivalFamily> HeroEditor::revivalFamilies() const {
    const QString tree = qs((*build_)["traits"].value("tree", "")).replace('_', ' ');
    std::vector<RevivalFamily> out;
    for (const auto& a : crafting_.value("memory_revival", nlohmann::json::array())) {
        const QString text = qs(a.value("text", ""));
        const QString only = exclusiveTree(text);
        if (!only.isEmpty() && only.compare(tree, Qt::CaseInsensitive) != 0) continue;
        const QString key = familyKey(text);
        auto f = std::find_if(out.begin(), out.end(), [&](const RevivalFamily& r) { return r.key == key; });
        if (f == out.end()) {
            RevivalFamily r{key, {}, {}, 2};
            const BaseSlot slot = baseSlotOf(text);
            static const QRegularExpression name(QStringLiteral("^\\[([^\\]]*)\\]"));
            const QString tag = name.match(text).captured(1);
            if (slot.open) {
                r.group = 0;
                static const QRegularExpression cut(QStringLiteral("in this slot(?::| by) \\(?(-?\\d+(?:\\.\\d+)?)(?:\\s*[–-]\\s*(-?\\d+(?:\\.\\d+)?)\\))?%"));
                const auto c = cut.match(text);
                QString reduced = c.captured(1).remove('-');
                if (!c.captured(2).isEmpty()) reduced = QString(c.captured(2)).remove('-') + "-" + reduced;
                r.label = QString("Base trait slot: %1 or lower %2 Memory, base stat and random affixes reduced %3%")
                              .arg(kRarities[slot.maxRarity], kMemorySlots[slot.type], reduced);
                if (!tag.isEmpty()) r.label = tag + " - " + r.label;
            } else {
                r.group = only.isEmpty() ? 2 : 1;
                r.label = revivalModLines(key).join("  |  ").replace("#", "X");
                if (!tag.isEmpty()) r.label = "[" + tag + "] " + r.label;
            }
            out.push_back(r);
            f = out.end() - 1;
        }
        f->tiers << text;
    }
    std::stable_sort(out.begin(), out.end(), [](const RevivalFamily& a, const RevivalFamily& b) { return a.group < b.group; });
    return out;
}

// The tier box for the chosen affix: its lines in tlidb's order (best first, as tlidb lists them),
// labelled by their values; hidden when the affix has one tier. Keeps `current` when it is one of them.
void HeroEditor::fillRevivalTiers(int i, const QString& current) {
    MemoryPanel& p = panels_[i];
    const bool wasUpdating = updating_;
    updating_ = true;
    p.revivalTier->clear();
    const QString key = p.revival->currentData().toString();
    static const QRegularExpression number(QStringLiteral("\\(\\s*-?\\d+(?:\\.\\d+)?\\s*[–-]\\s*-?\\d+(?:\\.\\d+)?\\s*\\)|-?\\d+(?:\\.\\d+)?"));
    for (const RevivalFamily& f : revivalFamilies())
        if (!key.isEmpty() && f.key == key)
            for (const QString& text : f.tiers) {
                QStringList values;
                for (auto it = number.globalMatch(revivalModLines(text).join(" ")); it.hasNext();) {
                    QString v = it.next().captured(0);
                    v.remove('(').remove(')');
                    values << v;
                }
                p.revivalTier->addItem(values.join(" / "), text);
            }
    if (p.revivalTier->count() == 0 && !current.isEmpty()) p.revivalTier->addItem("saved", current);
    p.revivalTier->setCurrentIndex(std::max(0, p.revivalTier->findData(current)));
    p.revivalTier->setVisible(p.revivalTier->count() > 1);
    updating_ = wasUpdating;
}

// Revival boxes: grouped affixes with their tiers. Only one memory may be revived (owner); the others'
// boxes are locked while one is.
void HeroEditor::refreshRevival(bool lists) {
    const bool wasUpdating = updating_;
    updating_ = true;
    int revived = -1;
    for (int i = 0; i < 3 && revived < 0; ++i)
        if (memory(i).contains("revival")) revived = i;
    const std::vector<RevivalFamily> families = lists ? revivalFamilies() : std::vector<RevivalFamily>{};
    const char* groups[] = {"Opens a base trait slot", "For this trait tree only", "Other revival affixes"};
    for (int i = 0; i < 3; ++i) {
        MemoryPanel& p = panels_[i];
        const nlohmann::json& m = memory(i);
        const QString current = m.contains("revival") ? qs(m["revival"].value("text", "")) : QString();
        if (lists) {
            p.revival->clear();
            p.revival->addItem("(none)", QString());
            auto* model = qobject_cast<QStandardItemModel*>(p.revival->model());
            int group = -1;
            for (const RevivalFamily& f : families) {
                if (f.group != group) {   // section heading, not selectable
                    group = f.group;
                    p.revival->addItem(QString("--- %1 ---").arg(groups[group]));
                    if (model) model->item(p.revival->count() - 1)->setFlags(Qt::NoItemFlags);
                }
                p.revival->addItem(f.label, f.key);
                p.revival->setItemData(p.revival->count() - 1, f.tiers.front(), Qt::ToolTipRole);
            }
            int index = current.isEmpty() ? 0 : p.revival->findData(familyKey(current));
            if (index < 0) {   // saved line for another trait tree: kept, but flagged
                p.revival->addItem("(other trait tree) " + revivalModLines(current).join("  |  "), familyKey(current));
                index = p.revival->count() - 1;
            }
            p.revival->setCurrentIndex(index);
            fillRevivalTiers(i, current);
            if (index == p.revival->count() - 1 && !current.isEmpty() && p.revivalTier->findData(current) < 0) {
                p.revivalTier->clear();
                p.revivalTier->addItem("saved", current);
            }
            p.revivalRoll->setText(current, m.contains("revival") ? valuesOf(m["revival"]) : std::vector<double>{});
        }
        p.revivalRoll->setVisible(!current.isEmpty());
        const bool allowed = revived < 0 || revived == i;
        p.revival->setEnabled(allowed);
        p.revivalTier->setEnabled(allowed);
        p.revivalNote->setText(allowed ? QString()
                                       : QString("Only one memory can be revived; the %1 memory is.").arg(kMemorySlots[revived]));
        p.revivalNote->setVisible(!allowed);
    }
    updating_ = wasUpdating;
}

// Adds, retypes or removes the 4th (base trait) memory to match the revival line, then recomputes its lines.
void HeroEditor::syncBaseSlot() {
    nlohmann::json& memories = (*build_)["hero_memories"];
    const BaseSlot slot = baseSlot();
    if (!slot.open) {
        while (memories.size() > 3) memories.erase(memories.size() - 1);
        showBaseTab();
        refreshPicks();
        return;
    }
    if (memories.size() < 4 || memories[3].value("name", "") != kMemoryNames[slot.type]) {
        nlohmann::json entry = {{"slot", kBaseSlot}, {"name", kMemoryNames[slot.type]}, {"lines", nlohmann::json::array()},
                                {"trait_level_bonus", 1},
                                {"memory", {{"rarity", slot.maxRarity}, {"level", 1}, {"base", 0},
                                            {"fixed", nlohmann::json::array()}, {"random", nlohmann::json::array()}}}};
        if (memories.size() < 4) memories.push_back(entry);
        else memories[3] = entry;
    }
    nlohmann::json& m = memories[3];
    if (m.contains("memory") && m["memory"].value("rarity", 4) > slot.maxRarity) m["memory"]["rarity"] = slot.maxRarity;
    showBaseTab();
    memoryEdited(3);
}

void HeroEditor::showBaseTab() {
    const BaseSlot slot = baseSlot();
    const bool open = slot.open && (*build_)["hero_memories"].size() > 3;
    memoryTabs_->setTabVisible(3, open);
    if (!open) return;
    memoryTabs_->setTabText(3, QString("Base trait (%1)").arg(kMemorySlots[slot.type]));
    showMemory(3);
}

void HeroEditor::setBuild(nlohmann::json* build) {
    build_ = build;
    if (!build_) return;
    migrate();
    updating_ = true;
    // The hero of the build's trait tree.
    const std::string slug = (*build_)["traits"].value("tree", "");
    for (const auto& t : traitData_)
        if (t.value("slug", "") == slug) hero_->setCurrentIndex(std::max(0, hero_->findData(qs(t.value("hero", "")))));
    updating_ = false;
    refreshTrees();
    refreshPicks();
    refreshRevival(true);
    for (int i = 0; i < 3; ++i) showMemory(i);
    showBaseTab();
}

const nlohmann::json* HeroEditor::tree() const {
    if (!build_) return nullptr;
    const std::string slug = (*build_)["traits"].value("tree", "");
    for (const auto& t : traitData_)
        if (t.value("slug", "") == slug) return &t;
    return nullptr;
}

nlohmann::json& HeroEditor::memory(int i) { return (*build_)["hero_memories"][i]; }

void HeroEditor::refreshMemoryLines() {
    if (!build_) return;
    for (int i = 0; i < 3; ++i) {
        if (!memory(i).contains("memory")) continue;
        nlohmann::json& mem = memory(i)["memory"];
        if (mem.contains("logged_base")) {
            // Rounded like any reduced value (ASSUMED for the boost).
            const MemoryPanel& p = panels_[i];
            const double plain = baseStatValue(p.baseStat->currentData().toString().toStdString(), p.rarity->currentIndex(),
                                               p.level->value());
            const double logged = mem["logged_base"].get<double>();
            mem.erase("logged_base");
            if (std::abs(logged - reducedValue(plain, 1.6)) < 0.5 && std::abs(logged - plain) >= 0.5) {
                const bool wasUpdating = updating_;
                updating_ = true;
                p.baseBoost->setChecked(true);
                updating_ = wasUpdating;
                refreshAffixRows(i);
            }
        }
        memoryEdited(i);
    }
}

double HeroEditor::baseFactor(int i) const {
    return (i == 3 ? baseSlot().factor : 1.0) * (panels_[i].baseBoost->isChecked() ? 1.6 : 1.0);
}

// Older build files: picks from the chosen nodes (in order, after the base trait), and one memory entry
// per slot in Origin, Discipline, Progress order, kept as custom lines with their trait level. The base
// trait memory follows them, and only while a revival line opens its slot.
void HeroEditor::migrate() {
    nlohmann::json& traits = (*build_)["traits"];
    if (!traits.is_object()) traits = nlohmann::json::object();
    if (!traits.contains("picks")) {
        nlohmann::json picks = nlohmann::json::array();
        const auto& nodes = traits.value("nodes", nlohmann::json::array());
        for (std::size_t n = 1; n < nodes.size() && picks.size() < 3; ++n) picks.push_back(nodes[n].value("name", ""));
        while (picks.size() < 3) picks.push_back("");
        traits["picks"] = picks;
    }
    nlohmann::json old = build_->value("hero_memories", nlohmann::json::array());
    nlohmann::json ordered = nlohmann::json::array();
    for (int i = 0; i < 3; ++i) {
        nlohmann::json entry = {{"slot", kMemorySlots[i]}, {"name", kMemoryNames[i]}, {"lines", nlohmann::json::array()},
                                {"trait_level_bonus", 1}};
        for (const auto& m : old)
            if (m.value("slot", "") == kMemorySlots[i]) entry = m;
        ordered.push_back(entry);
    }
    (*build_)["hero_memories"] = ordered;
    if (baseSlot().open)
        for (const auto& m : old)
            if (m.value("slot", "") == kBaseSlot) {
                (*build_)["hero_memories"].push_back(m);
                break;
            }
}

void HeroEditor::refreshTrees() {
    const bool wasUpdating = updating_;
    updating_ = true;
    const std::string current = build_ ? (*build_)["traits"].value("tree", "") : "";
    tree_->clear();
    for (const auto& t : traitData_)
        if (qs(t.value("hero", "")) == hero_->currentData().toString())
            tree_->addItem(qs(t.value("slug", "")).replace('_', ' '), qs(t.value("slug", "")));
    tree_->setCurrentIndex(std::max(0, tree_->findData(qs(current))));
    updating_ = wasUpdating;
}

// Allowed nodes for each pick. Linked trees: a child of the base trait or of an earlier pick (owner).
// Other trees: one node from the pick's level group (45, 60, 75). When a level group holds two node
// groups (tlidb ids sharing id / 10; only Creative Genius), one node is picked from each, both at the
// same memory's trait level (owner).
void HeroEditor::refreshPicks() {
    const bool wasUpdating = updating_;
    updating_ = true;
    const nlohmann::json* t = tree();
    nlohmann::json& picks = (*build_)["traits"]["picks"];
    nlohmann::json& second = (*build_)["traits"]["picks_b"];
    if (!second.is_array()) second = nlohmann::json::array({"", "", ""});
    std::string base;
    std::map<long long, std::string> nameById;
    std::map<std::string, long long> idByName;
    if (t)
        for (const auto& n : (*t)["nodes"]) {
            nameById[n.value("id", 0LL)] = n.value("name", "");
            idByName[n.value("name", "")] = n.value("id", 0LL);
            if (n.value("required_level", 0) <= 1) base = n.value("name", "");
        }
    baseTrait_->setText(t ? qs(base) + QString("  (level %1)").arg(baseTraitLevel()) : QString());
    const bool linked = t && !t->value("tree_links", nlohmann::json::array()).empty();
    std::set<std::string> taken = {base};
    for (int i = 0; i < 3; ++i) {
        QStringList options, optionsB;
        if (t && linked) {
            for (const auto& link : (*t)["tree_links"]) {
                const std::string parent = nameById[link.value("parent", 0LL)];
                const std::string child = nameById[link.value("child", 0LL)];
                if (taken.contains(parent) && !taken.contains(child)) options << qs(child);
            }
        } else if (t) {
            std::map<long long, QStringList> groups;   // id / 10 -> nodes
            for (const auto& name : t->value("tiers", nlohmann::json::object()).value(kPickLevels[i], nlohmann::json::array()))
                groups[idByName[name.get<std::string>()] / 10] << qs(name.get<std::string>());
            auto g = groups.begin();
            if (g != groups.end()) options = (g++)->second;
            if (g != groups.end() && groups.size() == 2) optionsB = g->second;
            else
                for (; g != groups.end(); ++g) options << g->second;
        }
        options.removeDuplicates();
        picksB_[i]->clear();
        picksB_[i]->addItem("(none)", QString());
        for (const QString& o : optionsB) picksB_[i]->addItem(o, o);
        picksB_[i]->setVisible(!optionsB.isEmpty());
        const QString currentB = qs(second[i].is_string() ? second[i].get<std::string>() : "");
        const int indexB = picksB_[i]->findData(currentB);
        if (indexB < 0 && !currentB.isEmpty()) second[i] = "";
        picksB_[i]->setCurrentIndex(std::max(0, indexB));
        picks_[i]->clear();
        picks_[i]->addItem("(none)", QString());
        for (const QString& o : options) picks_[i]->addItem(o, o);
        const QString current = qs(picks[i].is_string() ? picks[i].get<std::string>() : "");
        int index = picks_[i]->findData(current);
        if (index < 0 && !current.isEmpty()) picks[i] = "";   // no longer reachable
        picks_[i]->setCurrentIndex(std::max(0, index));
        if (index > 0) taken.insert(current.toStdString());
        pickLevels_[i]->setText(index > 0 ? QString("level %1").arg(traitLevel(i)) : QString());
    }
    updating_ = wasUpdating;
    writeTraits();
}

// Trait level a memory gives its pick: +1 at memory levels 0, 30 and 50, +2 from "+2 to Hero Trait
// Level", at most 5 (owner). Custom memories keep the level written in the build file.
int HeroEditor::traitLevel(int i) {
    const nlohmann::json& m = memory(i);
    if (!m.contains("memory")) return std::clamp(m.value("trait_level_bonus", 1), 1, 5);
    const int level = m["memory"].value("level", 1);
    int traitLevel = 1 + (level >= 30 ? 1 : 0) + (level >= 50 ? 1 : 0);
    for (const auto& l : m.value("lines", nlohmann::json::array()))
        if (l.get<std::string>().find("to Hero Trait Level") != std::string::npos) traitLevel += 2;
    return std::min(traitLevel, 5);
}

// The base trait is level 1, or levelled by the base trait memory when a revival opens its slot (owner).
int HeroEditor::baseTraitLevel() {
    return baseSlot().open && (*build_)["hero_memories"].size() > 3 ? traitLevel(3) : 1;
}

// "nodes" for the engine: the base trait, then each pick at its memory's trait level.
void HeroEditor::writeTraits() {
    const nlohmann::json* t = tree();
    nlohmann::json& traits = (*build_)["traits"];
    nlohmann::json nodes = nlohmann::json::array();
    if (t) {
        for (const auto& n : (*t)["nodes"])
            if (n.value("required_level", 0) <= 1) nodes.push_back({{"name", n.value("name", "")}, {"level", baseTraitLevel()}});
        const auto& picks = traits["picks"];
        const auto& second = traits.value("picks_b", nlohmann::json::array());
        for (int i = 0; i < 3 && i < static_cast<int>(second.size()); ++i)
            if (second[i].is_string() && !second[i].get<std::string>().empty())
                nodes.push_back({{"name", second[i]}, {"level", traitLevel(i)}});
        for (int i = 0; i < 3 && i < static_cast<int>(picks.size()); ++i)
            if (picks[i].is_string() && !picks[i].get<std::string>().empty())
                nodes.push_back({{"name", picks[i]}, {"level", traitLevel(i)}});
    }
    traits["nodes"] = nodes;
}

void HeroEditor::showMemory(int i) {
    const bool wasUpdating = updating_;
    updating_ = true;
    MemoryPanel& p = panels_[i];
    const nlohmann::json& m = memory(i);
    const bool built = m.contains("memory");
    if (i == 3) {
        // The base trait slot takes the memory type and at most the rarity its revival line names.
        const BaseSlot slot = baseSlot();
        if (baseType_ != slot.type) {
            fillBaseStats(3);
            baseType_ = slot.type;
        }
        if (auto* model = qobject_cast<QStandardItemModel*>(p.rarity->model()))
            for (int r = 0; r < 5; ++r) model->item(r)->setEnabled(r <= slot.maxRarity);
    }
    p.kind->setCurrentIndex(built ? 0 : 1);
    p.poolPage->setVisible(built);
    p.customPage->setVisible(!built);
    QStringList lines;
    for (const auto& l : m.value("lines", nlohmann::json::array())) lines << qs(l.get<std::string>());
    p.customLines->setPlainText(lines.join('\n'));
    p.customLevel->setValue(std::clamp(m.value("trait_level_bonus", 1), 1, 5));
    if (built) {
        const auto& mem = m["memory"];
        p.rarity->setCurrentIndex(std::clamp(mem.value("rarity", 4), 0, 4));
        p.level->setRange(1, kCap[p.rarity->currentIndex()]);
        p.level->setValue(mem.value("level", 1));
        p.baseStat->setCurrentIndex(std::clamp(mem.value("base", 0), 0, std::max(0, p.baseStat->count() - 1)));
        p.baseBoost->setChecked(mem.value("base_boost", false));
        // Affix rows: restore families and tiers, then values.
        for (auto [rows, key] : {std::pair{p.fixed, "fixed"}, std::pair{p.random, "random"}}) {
            const auto& saved = mem.value(key, nlohmann::json::array());
            for (int r = 0; r < 2; ++r) {
                rows[r].family->clear();
                if (r < static_cast<int>(saved.size())) {
                    rows[r].family->addItem("saved", qs(saved[r].value("family", "")));
                    rows[r].tier->clear();
                    rows[r].tier->addItem("saved", qs(saved[r].value("tier", "")));
                }
            }
        }
        refreshAffixRows(i);
        for (auto [rows, key] : {std::pair{p.fixed, "fixed"}, std::pair{p.random, "random"}}) {
            const auto& saved = mem.value(key, nlohmann::json::array());
            for (int r = 0; r < 2 && r < static_cast<int>(saved.size()); ++r) {
                std::vector<double> values;
                for (const auto& v : saved[r].value("values", nlohmann::json::array())) values.push_back(v.get<double>());
                rows[r].roll->setText(rows[r].roll->text(), values);
            }
        }
    }
    updating_ = wasUpdating;
    p.summary->setText(summary(i));
}

QString HeroEditor::summary(int i) {
    if (i < 3) return QString("Gives its trait level %1.").arg(traitLevel(i));
    const BaseSlot slot = baseSlot();
    return QString("Gives the base trait level %1. Base stat and random affixes at %2% (fixed affixes in full). "
                   "The base trait's Artificial Moon affixes need level 5.")
        .arg(traitLevel(i))
        .arg(formatNumber(slot.factor * 100));
}

// Fills each affix row with the families its pool allows at this rarity (tier limit) and that are not
// used by the other row, keeping the current choice; shows only as many rows as the rarity and level give.
void HeroEditor::refreshAffixRows(int i) {
    const bool wasUpdating = updating_;
    updating_ = true;
    MemoryPanel& p = panels_[i];
    const int rarity = p.rarity->currentIndex();
    const int level = p.level->value();
    p.baseValue->setText(QString("= %1").arg(
        qs(p.baseStat->currentData().toString().toStdString())
            .replace(QRegularExpression("\\d+(?:\\.\\d+)?"),
                     formatNumber(reducedValue(baseStatValue(p.baseStat->currentData().toString().toStdString(), rarity, level), baseFactor(i)))),
        0));
    for (auto [rows, kind, savedKey, count] : {std::tuple{p.fixed, "Fixed Affix", "fixed", kFixed[rarity]},
                                          std::tuple{p.random, "Random Affix", "random", randomCount(rarity, level)}}) {
        const auto& rowsData = pool(crafting_, memoryType(i), kind);
        nlohmann::json savedRows = nlohmann::json::array();
        if (build_ && (*build_)["hero_memories"].is_array() && i < static_cast<int>((*build_)["hero_memories"].size()))
            savedRows = memory(i).value("memory", nlohmann::json::object()).value(savedKey, nlohmann::json::array());
        for (int r = 0; r < 2; ++r) {
            AffixRow& row = rows[r];
            const bool active = r < count;
            row.family->setVisible(active);
            row.tier->setVisible(active);
            row.roll->setVisible(active);
            const QString currentFamily = row.family->currentData().toString();
            const QString currentTier = row.tier->currentData().toString();
            const QString otherFamily = rows[1 - r].family->currentData().toString();
            row.family->clear();
            row.family->addItem("(empty)", QString());
            std::set<QString> seen;
            for (const auto& a : rowsData) {
                const int tier = std::atoi(a.value("tier", "9").c_str());
                if (tier < kBestTier[rarity]) continue;
                const QString key = familyKey(qs(a.value("text", "")));
                if (seen.contains(key) || (key == otherFamily && key != currentFamily)) continue;
                seen.insert(key);
                QString label = key;
                label.replace("#", "X");
                row.family->addItem(label, key);
            }
            int familyIndex = row.family->findData(currentFamily);
            if (familyIndex < 0 && !currentFamily.isEmpty())
                for (const auto& a : rowsData)
                    if (legacyFamilyKey(qs(a.value("text", ""))) == currentFamily)
                        familyIndex = row.family->findData(familyKey(qs(a.value("text", ""))));
            row.family->setCurrentIndex(std::max(0, familyIndex));
            // Tiers of the chosen family allowed at this rarity, best first.
            row.tier->clear();
            const QString family = row.family->currentData().toString();
            std::vector<std::pair<int, QString>> tiers;
            for (const auto& a : rowsData)
                if (familyKey(qs(a.value("text", ""))) == family) {
                    const int tier = std::atoi(a.value("tier", "9").c_str());
                    if (tier >= kBestTier[rarity]) tiers.emplace_back(tier, qs(a.value("text", "")));
                }
            // Tiers tlidb leaves out: the owner's table (memory_tiers_owner.json, e.g. T0 Critical Strike Damage
            // +(60–68)%), then a tier only the game log named (an imported row's own text, e.g. a Memory Revival
            // upgrade). Each keeps its text in the saved row.
            std::map<int, QString> extra;   // tier -> label suffix
            auto addExtra = [&](int tier, const QString& text, const QString& why) {
                if (tier < kBestTier[rarity] || text.isEmpty() ||
                    std::any_of(tiers.begin(), tiers.end(), [tier](const auto& t) { return t.first == tier; }))
                    return;
                tiers.emplace_back(tier, text);
                extra[tier] = why;
            };
            // An owner row names the tlidb line it upgrades ("upgrades"): a T0 can add a line ("Immune to Slow | +6%
            // additional damage"), so its own text need not share the family's pattern.
            for (const auto& o : crafting_.value("memory_tiers_owner", nlohmann::json::object()).value(kind, nlohmann::json::array()))
                if (familyKey(qs(o.value("upgrades", o.value("text", "")))) == family)
                    addExtra(std::atoi(o.value("tier", "9").c_str()), qs(o.value("text", "")), " (in game, not on tlidb)");
            if (r < static_cast<int>(savedRows.size()) && savedRows[r].value("upgraded", false) &&
                qs(savedRows[r].value("family", "")) == family)
                addExtra(std::atoi(savedRows[r].value("tier", "9").c_str()), qs(savedRows[r].value("text", "")), " (from the game log)");
            std::sort(tiers.begin(), tiers.end());
            for (const auto& [tier, text] : tiers) {
                const auto e = extra.find(tier);
                row.tier->addItem("T" + QString::number(tier) + (e != extra.end() ? e->second : QString()), QString::number(tier));
                if (e != extra.end()) row.tier->setItemData(row.tier->count() - 1, text, Qt::UserRole + 1);
            }
            row.tier->setCurrentIndex(std::max(0, row.tier->findData(currentTier)));
            QString text;
            for (const auto& [tier, t] : tiers)
                if (QString::number(tier) == row.tier->currentData().toString()) text = t;
            if (!active || family.isEmpty()) text.clear();
            if (text != row.roll->text()) row.roll->setText(text);
            else row.roll->refreshPreview();   // the base trait slot's reduction may have changed
        }
    }
    updating_ = wasUpdating;
}

// The memory's modifier lines, then its revival line's. In the base trait slot the base stat and random
// affixes are reduced by the revival line's %, fixed affixes are not (owner).
QStringList HeroEditor::memoryLines(int i) const {
    const MemoryPanel& p = panels_[i];
    QStringList out;
    if (p.kind->currentIndex() == 1) {
        for (const QString& l : p.customLines->toPlainText().split('\n'))
            if (!l.trimmed().isEmpty()) out << l.trimmed();
    } else {
        const double factor = i == 3 ? baseSlot().factor : 1.0;
        const QString base = p.baseStat->currentData().toString();
        if (!base.isEmpty())
            out << QString(base).replace(
                QRegularExpression("\\d+(?:\\.\\d+)?"),
                formatNumber(reducedValue(baseStatValue(base.toStdString(), p.rarity->currentIndex(), p.level->value()), baseFactor(i))));
        const int rarity = p.rarity->currentIndex();
        // An affix of several lines ("Immune to Slow | +6% additional damage") is one engine line each.
        for (int r = 0; r < kFixed[rarity]; ++r)
            if (!p.fixed[r].roll->text().isEmpty()) out << p.fixed[r].roll->resolved().split(" | ");
        for (int r = 0; r < randomCount(rarity, p.level->value()); ++r)
            if (!p.random[r].roll->text().isEmpty())
                out << resolveScaled(p.random[r].roll->text(), p.random[r].roll->values(), factor).split(" | ");
    }
    if (i < 3 && build_) out << revivalModLines(revivalText((*build_)["hero_memories"][i]));
    return out;
}

void HeroEditor::memoryEdited(int i) {
    if (!build_) return;
    MemoryPanel& p = panels_[i];
    nlohmann::json& m = memory(i);
    nlohmann::json lines = nlohmann::json::array();
    for (const QString& l : memoryLines(i)) lines.push_back(l.toStdString());
    m["lines"] = lines;
    if (p.kind->currentIndex() == 1) {
        m.erase("memory");
        m["trait_level_bonus"] = p.customLevel->value();
    } else {
        nlohmann::json mem = {{"rarity", p.rarity->currentIndex()}, {"level", p.level->value()},
                              {"base", p.baseStat->currentIndex()}};
        if (p.baseBoost->isChecked()) mem["base_boost"] = true;
        const int rarity = p.rarity->currentIndex();
        for (auto [rows, key, count] : {std::tuple{p.fixed, "fixed", kFixed[rarity]},
                                        std::tuple{p.random, "random", randomCount(rarity, p.level->value())}}) {
            mem[key] = nlohmann::json::array();
            for (int r = 0; r < count; ++r)
                if (!rows[r].family->currentData().toString().isEmpty()) {
                    mem[key].push_back({{"family", rows[r].family->currentData().toString().toStdString()},
                                        {"tier", rows[r].tier->currentData().toString().toStdString()},
                                        {"values", rows[r].roll->values()}});
                    if (const QString text = rows[r].tier->currentData(Qt::UserRole + 1).toString(); !text.isEmpty()) {
                        mem[key].back()["text"] = text.toStdString();
                        mem[key].back()["upgraded"] = true;
                    }
                }
        }
        m["memory"] = mem;
        m["trait_level_bonus"] = traitLevel(i);
    }
    p.summary->setText(summary(i));
    refreshPicks();
    emit changed();
}
