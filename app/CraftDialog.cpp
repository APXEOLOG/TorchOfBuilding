#include "CraftDialog.h"
#include "CraftBoard.h"
#include "GameImages.h"
#include "GearView.h"
#include "Searchable.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QCoreApplication>
#include <QLabel>
#include <QPainter>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string ss(const QString& s) { return s.toStdString(); }

// "(154–220)" or "(-30–-6)": one rolled range.
const QRegularExpression& rangePattern() {
    static const QRegularExpression re(QStringLiteral("\\(\\s*(-?[\\d.]+)\\s*[–-]\\s*(-?[\\d.]+)\\s*\\)"));
    return re;
}

int decimalsOf(const QString& number) {
    const int dot = number.indexOf('.');
    return dot < 0 ? 0 : static_cast<int>(number.size()) - dot - 1;
}

QString formatValue(double v, int decimals) {
    QString s = QString::number(v, 'f', decimals);
    return s;
}

QString looseKey(const QString& s) { return s.toLower().remove(QRegularExpression("[^a-z0-9]")); }

// Tier order from best to worst: "0+" (corroded T0), "0", "1", ...
int tierRank(const std::string& tier) { return tier == "0+" ? -1 : std::atoi(tier.c_str()); }

QString tierName(const std::string& tier) { return "T" + qs(tier); }

// Equipment slot -> gear types that can go there, and the Vorax limb for it.
bool typeFitsSlot(const QString& slot, const QString& type, const nlohmann::json& typeData) {
    const QString s = looseKey(slot);
    auto ends = [&](const char* suffix) { return type.endsWith(suffix); };
    const bool shield = ends("Shield");
    const bool armor = ends("Helmet") || ends("Chest Armor") || ends("Gloves") || ends("Boots") || ends("Belt") ||
                       type == "Necklace" || ends("Ring") || shield;
    bool twoHanded = false;
    for (const auto& b : typeData.value("bases", nlohmann::json::array()))
        if (qs(b.value("category", "")).contains("two", Qt::CaseInsensitive)) twoHanded = true;
    if (s.startsWith("helm")) return ends("Helmet");
    if (s.startsWith("chest")) return ends("Chest Armor");
    if (s.startsWith("glove")) return ends("Gloves");
    if (s.startsWith("boot")) return ends("Boots");
    if (s.startsWith("belt")) return ends("Belt");
    if (s.startsWith("amulet") || s.startsWith("neck")) return type == "Necklace";
    if (s.startsWith("ring")) return ends("Ring");
    if (s.startsWith("main")) return !armor;
    if (s.startsWith("off")) return shield || (!armor && !twoHanded);
    return true;
}

QString voraxSuffixForSlot(const QString& slot) {
    const QString s = looseKey(slot);
    if (s.startsWith("helm")) return "Head";
    if (s.startsWith("chest")) return "Chest";
    if (s.startsWith("glove")) return "Hands";
    if (s.startsWith("boot")) return "Legs";
    if (s.startsWith("belt")) return "Waist";
    if (s.startsWith("amulet") || s.startsWith("neck")) return "Neck";
    if (s.startsWith("ring")) return "Digits";
    return {};
}

std::vector<double> toValues(const nlohmann::json& j) {
    std::vector<double> v;
    if (j.is_array())
        for (const auto& x : j) v.push_back(x.get<double>());
    return v;
}

nlohmann::json rollJson(const RollEditor* r) {
    return {{"text", ss(r->text())}, {"values", r->values()}};
}

} // namespace

// --- RollEditor ----------------------------------------------------------------------------------

RollEditor::RollEditor(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    preview_ = new QLabel;
    preview_->setWordWrap(true);
    preview_->setMinimumWidth(360);   // else its height is worked out for a sliver of width: tall gaps round one line
    layout->addWidget(preview_);
    grid_ = new QGridLayout;
    layout->addLayout(grid_);
}

QString RollEditor::resolved() const {
    QString out;
    qsizetype last = 0;
    std::size_t i = 0;
    auto it = rangePattern().globalMatch(text_);
    while (it.hasNext()) {
        const auto m = it.next();
        const int decimals = std::max(decimalsOf(m.captured(1)), decimalsOf(m.captured(2)));
        out += text_.mid(last, m.capturedStart() - last);
        out += formatValue(i < values_.size() ? values_[i] : m.captured(2).toDouble(), decimals);
        last = m.capturedEnd();
        ++i;
    }
    return out + text_.mid(last);
}

QString RollEditor::ranged() const {
    QString out;
    qsizetype last = 0;
    std::size_t i = 0;
    auto it = rangePattern().globalMatch(text_);
    while (it.hasNext()) {
        const auto m = it.next();
        const int decimals = std::max(decimalsOf(m.captured(1)), decimalsOf(m.captured(2)));
        double lo = m.captured(1).toDouble(), hi = m.captured(2).toDouble();
        if (lo > hi) std::swap(lo, hi);
        out += text_.mid(last, m.capturedStart() - last);
        out += QString("%1(%2-%3)").arg(formatValue(i < values_.size() ? values_[i] : hi, decimals), formatValue(lo, decimals),
                                        formatValue(hi, decimals));
        last = m.capturedEnd();
        ++i;
    }
    return out + text_.mid(last);
}

// One slider per range, defaulting to the top of the range.
void RollEditor::setText(const QString& text, const std::vector<double>& values) {
    // The same lines again (an editor refreshing after this one's own change): move the sliders, keep the widgets. A
    // slider deleted inside its own valueChanged leaves its auto-repeat timer firing at freed memory (the Pact page
    // crashed so when a Fate's roll was changed).
    if (text == text_ && !text.isEmpty()) {
        int row = 0;
        auto it = rangePattern().globalMatch(text);
        while (it.hasNext()) {
            const auto m = it.next();
            QLayoutItem* sliderItem = grid_->itemAtPosition(row, 0);
            QLayoutItem* labelItem = grid_->itemAtPosition(row, 1);
            auto* slider = sliderItem ? qobject_cast<QSlider*>(sliderItem->widget()) : nullptr;
            auto* label = labelItem ? qobject_cast<QLabel*>(labelItem->widget()) : nullptr;
            const std::size_t index = static_cast<std::size_t>(row++);
            if (!slider || !label || index >= values_.size() || index >= values.size()) continue;
            double lo = m.captured(1).toDouble(), hi = m.captured(2).toDouble();
            if (lo > hi) std::swap(lo, hi);
            const int decimals = std::max(decimalsOf(m.captured(1)), decimalsOf(m.captured(2)));
            const double step = std::pow(10.0, -decimals);
            values_[index] = std::clamp(values[index], lo, hi);
            const QSignalBlocker quiet(slider);
            slider->setValue(static_cast<int>(std::lround((values_[index] - lo) / step)));
            label->setText(QString("%1  (%2 to %3)").arg(formatValue(values_[index], decimals), formatValue(lo, decimals),
                                                          formatValue(hi, decimals)));
        }
        refreshPreview();
        return;
    }
    text_ = text;
    values_.clear();
    // Old widgets go once control returns to the event loop: one of them may be the slider whose change led here.
    while (QLayoutItem* child = grid_->takeAt(0)) {
        if (QWidget* w = child->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete child;
    }
    int row = 0;
    auto it = rangePattern().globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        double lo = m.captured(1).toDouble(), hi = m.captured(2).toDouble();
        if (lo > hi) std::swap(lo, hi);
        const int decimals = std::max(decimalsOf(m.captured(1)), decimalsOf(m.captured(2)));
        const double step = std::pow(10.0, -decimals);
        const std::size_t index = values_.size();
        const double value = std::clamp(index < values.size() ? values[index] : hi, lo, hi);
        values_.push_back(value);

        auto* slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, static_cast<int>(std::lround((hi - lo) / step)));
        slider->setValue(static_cast<int>(std::lround((value - lo) / step)));
        auto* label = new QLabel(QString("%1  (%2 to %3)").arg(formatValue(value, decimals), formatValue(lo, decimals),
                                                                formatValue(hi, decimals)));
        grid_->addWidget(slider, row, 0);
        grid_->addWidget(label, row, 1);
        connect(slider, &QSlider::valueChanged, this, [this, index, lo, hi, step, decimals, label](int pos) {
            values_[index] = lo + pos * step;
            label->setText(QString("%1  (%2 to %3)").arg(formatValue(values_[index], decimals),
                                                          formatValue(lo, decimals), formatValue(hi, decimals)));
            refreshPreview();
            emit changed();
        });
        ++row;
    }
    refreshPreview();
}

void RollEditor::refreshPreview() {
    preview_->setText(text_.isEmpty() ? QString() : format_ ? format_(text_, values_) : resolved());
}

// --- CraftDialog ---------------------------------------------------------------------------------

CraftDialog::CraftDialog(const CraftData& data, const QString& slot, nlohmann::json item, QWidget* parent)
    : QDialog(parent), data_(data), slot_(slot), item_(std::move(item)) {
    setWindowTitle("Craft item: " + slot);
    resize(1280, 980);
    auto* outer = new QVBoxLayout(this);

    auto* head = headForm_ = new QFormLayout;
    kind_ = new QComboBox;
    kind_->addItems({"Crafted", "Vorax limb", "Legendary"});
    head->addRow("Item", kind_);
    type_ = new QComboBox;
    head->addRow("Gear type", type_);
    base_ = new QComboBox;
    makeSearchable(base_);
    head->addRow("Base", base_);
    ilvl_ = new QComboBox;
    ilvl_->addItem("82 (up to T2)", 82);
    ilvl_->addItem("86+ (up to T1)", 86);
    ilvl_->addItem("100, Priceless (T0, Ultimate affixes)", 100);
    ilvl_->setCurrentIndex(2);
    head->addRow("Item level", ilvl_);
    corrosion_ = new QComboBox;
    head->addRow("Corrosion", corrosion_);
    // The item as the game's crafting screen heads it: its picture, name, and item level and slot.
    auto* header = new QVBoxLayout;
    header->setSpacing(2);
    itemPicture_ = new QLabel;
    itemPicture_->setAlignment(Qt::AlignHCenter);
    itemPicture_->setMinimumHeight(72);
    header->addWidget(itemPicture_);
    itemName_ = new QLabel;
    QFont nameFont = itemName_->font();
    nameFont.setPointSizeF(nameFont.pointSizeF() * 1.35);
    nameFont.setBold(true);
    itemName_->setFont(nameFont);
    itemName_->setAlignment(Qt::AlignHCenter);
    header->addWidget(itemName_);
    itemInfo_ = new QLabel;
    itemInfo_->setAlignment(Qt::AlignHCenter);
    header->addWidget(itemInfo_);
    outer->addLayout(header);
    outer->addLayout(head);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto* content = new QWidget;
    body_ = new QVBoxLayout(content);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    // Crafted / Vorax page.
    affixPage_ = new QWidget;
    auto* affixLayout = new QVBoxLayout(affixPage_);
    auto* baseBox = new QGroupBox("Base affixes");
    baseAffixBox_ = new QVBoxLayout(baseBox);
    auto* addBase = new QPushButton("Add base affix");
    baseAffixBox_->addWidget(addBase);
    affixLayout->addWidget(baseBox);
    // The game's crafting screen (owner's screenshots, 2026-10-31): the item's slots on the left in its card's order
    // (TOWER Sequence, Blending, Pre-fix, Suffix), each a strip of its tier's colour with the tier box and its line, or
    // "Empty affix"; on the right the selected slot's picker. An affix slot shows its side's affixes under Basic /
    // Advanced / Ultimate tabs at the tier picked in "Tier:", greyed with the game's reason when it cannot be added; a
    // Sequence slot the weapon type's Intermediate and Advanced Sequences; a Blending slot the medium, core and aromatic
    // talents. Below the picker the chosen line's corrosion upgrade and roll. Each affix slot is still an AffixRow (its
    // family and tier lists are kept out of sight), so saving and loading are unchanged.
    auto* board = new QHBoxLayout;
    auto* slotColumn = new QVBoxLayout;
    slotColumn->setSpacing(6);
    auto* hiddenFamilies = new QWidget;   // the rows' family and tier lists: data only
    hiddenFamilies->setVisible(false);
    auto* hiddenLayout = new QVBoxLayout(hiddenFamilies);
    slotDetail_ = new QStackedWidget;
    auto boldHead = [](double scale = 1.1) {
        auto* l = new QLabel;
        QFont f = l->font();
        f.setPointSizeF(f.pointSizeF() * scale);
        l->setFont(f);
        return l;
    };
    auto addSlot = [&](int slot) {
        auto* tile = new BoardSlot;
        connect(tile, &BoardSlot::clicked, this, [this, slot] { selectSlot(slot); });
        slotButtons_[slot] = tile;
        slotColumn->addWidget(tile);
    };
    // The TOWER Sequence (weapons) and Blending (belts) slots come first, as on the item's card.
    for (const auto& [slot, head] : {std::pair{6, &sequenceHead_}, std::pair{7, &blendHead_}}) {
        *head = boldHead();
        slotColumn->addWidget(*head);
        addSlot(slot);
    }
    for (auto [side, rows] : {std::pair{0, &prefixes_}, std::pair{1, &suffixes_}}) {
        sideHead_[side] = boldHead();
        slotColumn->addWidget(sideHead_[side]);
        for (int i = 0; i < 3; ++i) {
            AffixRow row{new QComboBox, new QComboBox, new QComboBox, new RollEditor, new QLabel};
            hiddenLayout->addWidget(row.family);
            hiddenLayout->addWidget(row.tier);
            addSlot(side * 3 + i);
            // The slot's corrosion upgrade and roll, shown when it is selected.
            auto* detail = new QWidget;
            auto* detailLayout = new QVBoxLayout(detail);
            detailLayout->setContentsMargins(0, 0, 0, 0);
            auto* line = new QHBoxLayout;
            line->addWidget(row.upgrade);
            line->addWidget(row.label, 1);
            detailLayout->addLayout(line);
            detailLayout->addWidget(row.roll);
            slotDetail_->addWidget(detail);
            rows->push_back(row);
        }
    }
    // Pages 6 and 7: the Sequence's and the blend's rolls (moved here from the legendary box; see placeExtraRolls).
    for (QVBoxLayout** home : {&towerRollBoard_, &blendRollBoard_}) {
        auto* page = new QWidget;
        *home = new QVBoxLayout(page);
        (*home)->setContentsMargins(0, 0, 0, 0);
        slotDetail_->addWidget(page);
    }
    slotColumn->addStretch();
    auto* slotBox = new QWidget;
    slotBox->setLayout(slotColumn);
    slotBox->setFixedWidth(440);
    board->addWidget(slotBox);
    auto* pickColumn = new QVBoxLayout;
    libraryTabs_ = new QTabBar;
    libraryTabs_->setExpanding(true);
    QFont tabFont = libraryTabs_->font();
    tabFont.setPointSizeF(tabFont.pointSizeF() * 1.12);
    libraryTabs_->setFont(tabFont);
    pickColumn->addWidget(libraryTabs_);
    boardHint_ = boldHead(1.05);
    boardHint_->setAlignment(Qt::AlignHCenter);
    pickColumn->addWidget(boardHint_);
    tierBar_ = new TierBar;
    pickColumn->addWidget(tierBar_);
    pickArea_ = new QScrollArea;
    pickArea_->setWidgetResizable(true);
    pickArea_->setFrameShape(QFrame::NoFrame);
    pickArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    pickArea_->setMinimumHeight(380);
    auto* pickHolder = new QWidget;
    pickLayout_ = new QVBoxLayout(pickHolder);
    pickLayout_->setSpacing(8);
    pickLayout_->setContentsMargins(0, 0, 6, 0);
    pickLayout_->addStretch();
    pickArea_->setWidget(pickHolder);
    pickColumn->addWidget(pickArea_, 1);
    boardWarning_ = new QLabel;
    boardWarning_->setStyleSheet("color: #e05555;");
    boardWarning_->setAlignment(Qt::AlignHCenter);
    boardWarning_->setWordWrap(true);
    pickColumn->addWidget(boardWarning_);
    pickColumn->addWidget(slotDetail_);
    emptySlot_ = new QPushButton("Remove this slot's line");
    pickColumn->addWidget(emptySlot_);
    board->addLayout(pickColumn, 1);
    affixLayout->addLayout(board);
    affixLayout->addWidget(hiddenFamilies);
    connect(libraryTabs_, &QTabBar::currentChanged, this, [this] {
        if (!tabsUpdating_) refreshBoard();
    });
    connect(tierBar_, &TierBar::tierChosen, this, [this](const std::string& tier) {
        tierChoice_ = tier;
        // A filled slot takes the tier straight away, when its affix has it.
        if (boardSlot_ < 6) {
            AffixRow& row = rowAt(boardSlot_);
            if (const int i = row.tier->findData(qs(tier)); row.family->currentIndex() > 0 && i >= 0) {
                row.tier->setCurrentIndex(i);
                updateRoll(row);
            }
        }
        refreshBoard();
    });
    connect(emptySlot_, &QPushButton::clicked, this, [this] {
        if (boardSlot_ == 6) tower_->setCurrentIndex(0);
        else if (boardSlot_ == 7) blending_->setCurrentIndex(0);
        else setAffix(boardSlot_, 0);
    });
    // Under both pages: legendary belts take blends too, legendary weapons no TOWER Sequence (owner).
    extraBox_ = new QGroupBox("Blending (belts) and TOWER Sequence (weapons)");
    auto* extra = extraForm_ = new QFormLayout(extraBox_);
    blending_ = new QComboBox;
    makeSearchable(blending_);
    blendingRoll_ = new RollEditor;
    extra->addRow("Blending Ritual", blending_);
    for (auto [home, roll] : {std::pair{&blendRollHome_, blendingRoll_}}) {
        auto* holder = new QWidget;
        *home = new QVBoxLayout(holder);
        (*home)->setContentsMargins(0, 0, 0, 0);
        (*home)->addWidget(roll);
        extra->addRow("", holder);
    }
    tower_ = new QComboBox;
    makeSearchable(tower_);
    towerRoll_ = new RollEditor;
    extra->addRow("TOWER Sequence", tower_);
    for (auto [home, roll] : {std::pair{&towerRollHome_, towerRoll_}}) {
        auto* holder = new QWidget;
        *home = new QVBoxLayout(holder);
        (*home)->setContentsMargins(0, 0, 0, 0);
        (*home)->addWidget(roll);
        extra->addRow("", holder);
    }

    organPage_ = new QGroupBox("Organ grafts (up to 2 lines from one legendary)");
    auto* organForm = new QFormLayout(organPage_);
    organLegendary_ = new QComboBox;
    makeSearchable(organLegendary_);
    organForm->addRow("Legendary", organLegendary_);
    for (int i = 0; i < 2; ++i) {
        organLine_[i] = new QComboBox;
        makeSearchable(organLine_[i]);
        organRoll_[i] = new RollEditor;
        organCorroded_[i] = new QCheckBox("Corroded by the limb's corrosion");
        organSlot_[i] = new QComboBox;
        for (int s = 0; s < 3; ++s) organSlot_[i]->addItem(QString("Prefix %1").arg(s + 1), QString("prefix:%1").arg(s));
        for (int s = 0; s < 3; ++s) organSlot_[i]->addItem(QString("Suffix %1").arg(s + 1), QString("suffix:%1").arg(s));
        organSlot_[i]->setCurrentIndex(i);
        organSlot_[i]->setToolTip("The affix slot this line rolled on: the item card shows it there");
        organForm->addRow(QString("Line %1").arg(i + 1), organLine_[i]);
        organForm->addRow("Rolled on", organSlot_[i]);
        organForm->addRow("", organCorroded_[i]);
        organForm->addRow("", organRoll_[i]);
    }
    affixLayout->addWidget(organPage_);
    body_->addWidget(affixPage_);

    // Legendary page.
    legendaryPage_ = new QWidget;
    auto* legendaryForm = new QFormLayout(legendaryPage_);
    legendary_ = new QComboBox;
    makeSearchable(legendary_);
    legendaryForm->addRow("Legendary", legendary_);
    // The same board as crafted gear (owner, 2026-10-31): the legendary's lines on the left in the game's order, the
    // base's own line plain and the rest with a T1 box (T0 when corroded); the chosen line's rolls, Corroded box and,
    // for a random line, which one it rolled, on the right. Legendaries are not crafted in game, so every line can be
    // set freely.
    auto* legendaryBoard = new QHBoxLayout;
    auto* legendarySlots = new QWidget;
    legendarySlots->setFixedWidth(400);
    legendarySlotsLayout_ = new QVBoxLayout(legendarySlots);
    legendarySlotsLayout_->setContentsMargins(0, 0, 0, 0);
    legendaryBoard->addWidget(legendarySlots, 0, Qt::AlignTop);
    auto* legendaryDetail = new QVBoxLayout;
    legendaryDetailHint_ = new QLabel;
    legendaryDetail->addWidget(legendaryDetailHint_);
    legendaryLines_ = new QVBoxLayout;
    legendaryDetail->addLayout(legendaryLines_);
    legendaryDetail->addStretch();
    legendaryBoard->addLayout(legendaryDetail, 1);
    legendaryForm->addRow(legendaryBoard);
    legendaryMutationBox_ = new QWidget;
    auto* mutationForm = new QFormLayout(legendaryMutationBox_);
    legendaryMutation_ = new QComboBox;
    makeSearchable(legendaryMutation_);
    legendaryMutationRoll_ = new RollEditor;
    mutationForm->addRow("Corrosion Base (Mutation)", legendaryMutation_);
    mutationForm->addRow("", legendaryMutationRoll_);
    legendaryForm->addRow(legendaryMutationBox_);
    legendaryAemberBox_ = new QWidget;
    auto* aemberForm = new QFormLayout(legendaryAemberBox_);
    for (int i = 0; i < 4; ++i) {
        auto* pick = new QComboBox;
        makeSearchable(pick);
        auto* roll = new RollEditor;
        aemberForm->addRow(QString("Aember Base %1").arg(i + 1), pick);
        aemberForm->addRow("", roll);
        aemberPick_.push_back(pick);
        aemberRoll_.push_back(roll);
    }
    legendaryForm->addRow(legendaryAemberBox_);
    body_->addWidget(legendaryPage_);
    body_->addWidget(extraBox_);
    body_->addStretch(1);

    summary_ = new QLabel;
    summary_->setWordWrap(true);
    outer->addWidget(summary_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(kind_, &QComboBox::currentIndexChanged, this, [this] {
        if (!loading_) fillTypes();
    });
    connect(type_, &QComboBox::currentIndexChanged, this, [this] {
        if (!loading_) typeChanged();
    });
    connect(ilvl_, &QComboBox::currentIndexChanged, this, [this] {
        if (loading_) return;
        // Below item level 100 there are no base affixes (a Mutation's Corrosion Base stays).
        const bool mutation = corrosion_->currentData().toString() == "mutation";
        while (ilvl_->currentData().toInt() < 100 && !mutation && !baseAffixes_.empty()) {
            delete baseAffixes_.back()->parentWidget();
            baseAffixes_.pop_back();
        }
        refreshAffixChoices();
    });
    connect(corrosion_, &QComboBox::currentIndexChanged, this, [this] {
        if (loading_) return;
        // Mutation replaces the base affixes with a single Corrosion Base affix.
        for (RollEditor* r : baseAffixes_) delete r->parentWidget();
        baseAffixes_.clear();
        refreshAffixChoices();
        refreshLegendaryCorrosion();
    });
    connect(addBase, &QPushButton::clicked, this, [this] {
        const nlohmann::json* t = typeData();
        if (!t) return;
        // Priceless (item level 100) items have up to 2 base affixes and lower item levels none (owner).
        // Mutation leaves a single Corrosion Base affix.
        const bool mutation = corrosion_->currentData().toString() == "mutation";
        const std::size_t maxBase = mutation ? 1 : ilvl_->currentData().toInt() >= 100 ? 2 : 0;
        if (baseAffixes_.size() >= maxBase) {
            QMessageBox::information(this, "Base affixes",
                                     maxBase == 0 ? QString("Only Priceless (item level 100) items have base affixes.")
                                                  : QString("This item can have at most %1 base affix%2.").arg(maxBase).arg(maxBase == 1 ? "" : "es"));
            return;
        }
        QStringList choices;
        for (const auto& a : (*t)[mutation ? "corrosion_base" : "base_affixes"]) choices << qs(a.get<std::string>());
        bool ok = false;
        const QString pick = QInputDialog::getItem(this, mutation ? "Corrosion Base affix" : "Base affix", "Affix:",
                                                   choices, 0, false, &ok);
        if (ok) addBaseAffix(pick);
    });
    for (std::vector<AffixRow>* rows : {&prefixes_, &suffixes_}) {
        for (std::size_t i = 0; i < rows->size(); ++i) {
            AffixRow* row = &(*rows)[i];
            connect(row->family, &QComboBox::currentIndexChanged, this, [this, row] {
                if (loading_) return;
                refreshTiers(*row);
                refreshAffixChoices();
            });
            connect(row->tier, &QComboBox::currentIndexChanged, this, [this, row] {
                if (!loading_) updateRoll(*row);
            });
            connect(row->upgrade, &QComboBox::currentIndexChanged, this, [this, row] {
                if (loading_) return;
                updateRoll(*row);
                refreshAffixChoices();
            });
            connect(row->roll, &RollEditor::changed, this, &CraftDialog::updateSummary);
        }
    }
    connect(blending_, &QComboBox::currentIndexChanged, this, [this] {
        blendingRoll_->setText(blending_->currentData().toString());
        updateSummary();
    });
    connect(tower_, &QComboBox::currentIndexChanged, this, [this] {
        towerRoll_->setText(tower_->currentData().toString());
        updateSummary();
    });
    connect(organLegendary_, &QComboBox::currentIndexChanged, this, [this] {
        if (loading_) return;
        fillOrganLines();
        refreshAffixChoices();
    });
    for (int i = 0; i < 2; ++i)
        connect(organLine_[i], &QComboBox::currentIndexChanged, this, [this, i] {
            organRoll_[i]->setText(organText(i));
            updateSummary();
        });
    for (int i = 0; i < 2; ++i)
        connect(organCorroded_[i], &QCheckBox::toggled, this, [this, i] {
            organRoll_[i]->setText(organText(i));
            if (!loading_) refreshAffixChoices();
        });
    connect(legendary_, &QComboBox::currentIndexChanged, this, [this] {
        if (!loading_) fillLegendaryLines();
    });
    connect(legendaryMutation_, &QComboBox::currentIndexChanged, this, [this] {
        legendaryMutationRoll_->setText(legendaryMutation_->currentData().toString());
        updateSummary();
    });
    for (std::size_t i = 0; i < aemberPick_.size(); ++i) {
        connect(aemberPick_[i], &QComboBox::currentIndexChanged, this, [this, i] {
            aemberRoll_[i]->setText(aemberPick_[i]->currentData().toString());
            updateSummary();
        });
        connect(aemberRoll_[i], &RollEditor::changed, this, &CraftDialog::updateSummary);
    }

    const nlohmann::json craft = item_.value("craft", nlohmann::json::object());
    if (!craft.empty()) loadCraft(craft);
    else fillTypes();
    // The first empty slot, or the first one.
    int first = 0;
    for (int s = 5; s >= 0; --s)
        if (rowAt(s).family->currentIndex() <= 0) first = s;
    selectSlot(first);
}

const nlohmann::json* CraftDialog::typeData() const {
    const std::string type = ss(type_->currentText());
    const nlohmann::json& pool = kind_->currentIndex() == 1 ? data_.vorax : data_.gearTypes;
    return pool.contains(type) ? &pool[type] : nullptr;
}

// Corrosion outcomes differ between crafted gear and Vorax limbs (owner).
void CraftDialog::fillCorrosion() {
    const QString current = corrosion_->currentData().toString();
    corrosion_->clear();
    corrosion_->addItem("Not corroded", "none");
    if (kind_->currentIndex() == 1) {
        corrosion_->addItem("Festered (corroded only)", "festered");
        corrosion_->addItem("Hyperplastic (1 affix +1-2 tiers)", "hyperplastic");
        corrosion_->addItem("Limb-Stitched (2 affixes +1-2 tiers)", "stitched");
        corrosion_->addItem("Metamorphosized (all prefixes +1-2 tiers)", "metamorphosized");
        corrosion_->addItem("Derived (all suffixes +1-2 tiers)", "derived");
    } else {
        corrosion_->addItem("Void or Chaos (corroded, values only)", "void");
        corrosion_->addItem("Arrogance (1 affix +1 tier)", "arrogance");
        corrosion_->addItem("Desecration (2 affixes +1 tier)", "desecration");
        corrosion_->addItem("Mutation (base affixes become 1 Corrosion Base)", "mutation");
        // First Aember (this season's gloves, tlidb): its Mutations add Aember Bases (up to 4) and its Desecration turns
        // it into a random Matchless Legendary Glove that keeps them; a corroded First Aember also upgrades 3 lines.
        if (kind_->currentIndex() == 2) corrosion_->addItem("Made from First Aember (Aember Bases, up to 3 lines +1 tier)", "aember");
    }
    corrosion_->setCurrentIndex(std::max(0, corrosion_->findData(current)));
}

// Gear types for this slot; legendaries are listed from those types' legendaries.
void CraftDialog::fillTypes() {
    const bool wasLoading = loading_;
    loading_ = true;
    const int kind = kind_->currentIndex();
    fillCorrosion();
    affixPage_->setVisible(kind != 2);
    legendaryPage_->setVisible(kind == 2);
    // Only Item level and Corrosion on top (owner, 2026-10-31): the New item wizard picks the kind, type and base, and
    // the header shows them. A legendary has no item level choice.
    headForm_->setRowVisible(kind_, false);
    headForm_->setRowVisible(type_, false);
    headForm_->setRowVisible(base_, false);
    headForm_->setRowVisible(ilvl_, kind != 2);
    organPage_->setVisible(kind == 1);
    extraForm_->setRowVisible(tower_, kind != 2);
    extraForm_->setRowVisible(towerRoll_, kind != 2);
    type_->clear();
    legendary_->clear();
    if (kind == 1) {
        const QString limb = voraxSuffixForSlot(slot_);
        for (auto it = data_.vorax.begin(); it != data_.vorax.end(); ++it)
            if (!limb.isEmpty() && qs(it.key()).endsWith(": " + limb)) type_->addItem(qs(it.key()));
    } else {
        std::set<std::string> legendarySlugs;
        for (auto it = data_.gearTypes.begin(); it != data_.gearTypes.end(); ++it) {
            if (!typeFitsSlot(slot_, qs(it.key()), *it)) continue;
            type_->addItem(qs(it.key()));
            for (const auto& slug : it->value("legendaries", nlohmann::json::array())) legendarySlugs.insert(slug);
        }
        QStringList names;
        for (const auto& l : data_.legendaries)
            if (legendarySlugs.contains(l.value("slug", "")) && !l.value("variants", nlohmann::json::object()).empty())
                names << qs(l.value("name", ""));
        names.sort();
        legendary_->addItems(names);
    }
    loading_ = wasLoading;
    if (!loading_) {
        typeChanged();
        fillLegendaryLines();
    }
}

void CraftDialog::typeChanged() {
    const bool wasLoading = loading_;
    loading_ = true;
    base_->clear();
    blending_->clear();
    tower_->clear();
    for (RollEditor* r : baseAffixes_) delete r->parentWidget();   // now: see fillLegendaryLines
    baseAffixes_.clear();
    const nlohmann::json* t = typeData();
    const QString type = type_->currentText();
    if (t) {
        for (const auto& b : t->value("bases", nlohmann::json::array()))
            base_->addItem(qs(b.value("name", "")) + QString("  (lv %1)").arg(b.value("level", 1)), qs(b.value("name", "")));
        base_->setCurrentIndex(base_->count() - 1);   // the highest base is usually the one wanted
    }
    blending_->addItem("(none)", QString());
    if (looseKey(slot_).startsWith("belt"))
        for (const auto& b : data_.crafting["blending"]) blending_->addItem(qs(b.get<std::string>()), qs(b.get<std::string>()));
    tower_->addItem("(none)", QString());
    for (const auto& s : data_.crafting["tower_sequence"]) {
        const auto& gear = s["gear"];
        if (std::find(gear.begin(), gear.end(), ss(type)) == gear.end()) continue;
        tower_->addItem(qs(s.value("sequence", "")) + ": " + qs(s.value("text", "")), qs(s.value("text", "")));
    }
    if (kind_->currentIndex() == 2) {
        tower_->clear();
        tower_->addItem("(none)", QString());
    }
    blending_->setEnabled(blending_->count() > 1);
    tower_->setEnabled(tower_->count() > 1);
    // Crafted gear and Vorax limbs show the Sequence and Blending as slots on the board; a legendary in this box.
    extraBox_->setVisible(kind_->currentIndex() == 2 && (blending_->count() > 1 || tower_->count() > 1));
    placeExtraRolls();
    blendingRoll_->setText({});
    towerRoll_->setText({});
    for (std::vector<AffixRow>* rows : {&prefixes_, &suffixes_})
        for (AffixRow& row : *rows) {
            row.family->clear();
            row.upgrade->setCurrentIndex(0);
        }
    loading_ = wasLoading;
    fillOrganLegendaries();
    refreshAffixChoices();
}

// Repopulates every affix row's choices: families of this side within the item level, not already used,
// and within the Advanced/Ultimate limits counting the other rows. Keeps each row's current choice.
void CraftDialog::refreshAffixChoices() {
    const bool wasLoading = loading_;
    loading_ = true;
    const nlohmann::json* t = typeData();
    const int ilvl = ilvl_->currentData().toInt();
    const std::string corrosion = ss(corrosion_->currentData().toString());

    for (auto [rows, key] : {std::pair{&prefixes_, "prefixes"}, std::pair{&suffixes_, "suffixes"}}) {
        // Families and their library, from the type's rows.
        std::map<long long, std::pair<std::string, std::string>> families;   // id -> (label, library)
        if (t) {
            for (const auto& r : (*t)[key]) {
                if (r.value("level", 0) > ilvl || r.value("tier", "") == "0+") continue;
                const long long id = r.value("family", 0LL);
                if (!families.contains(id) || r.value("tier", "") == "1")
                    families[id] = {r.value("text", ""), r.value("library", "")};
            }
        }
        for (std::size_t i = 0; i < rows->size(); ++i) {
            AffixRow& row = (*rows)[i];
            const long long current = row.family->currentData().toLongLong();
            // Counts of the other rows (both sides).
            int advanced = 0, ultimate = 0;
            std::set<long long> used;
            for (std::vector<AffixRow>* all : {&prefixes_, &suffixes_})
                for (AffixRow& other : *all) {
                    if (&other == &row || other.family->currentIndex() <= 0) continue;
                    const long long id = other.family->currentData().toLongLong();
                    used.insert(id);
                    const std::string lib = ss(other.family->currentData(Qt::UserRole + 1).toString());
                    advanced += lib == "Advanced";
                    ultimate += lib == "Ultimate";
                }
            row.family->clear();
            row.family->addItem("(empty)", 0LL);
            for (const auto& [id, info] : families) {
                const auto& [label, library] = info;
                if (used.contains(id) && id != current) continue;
                if (library == "Advanced" && advanced >= 2 && id != current) continue;
                if (library == "Ultimate" && ultimate >= 2 && id != current) continue;
                QString text = qs(label);
                text.remove(rangePattern());
                row.family->addItem(QString("[%1] %2").arg(qs(library), text.simplified()), id);
                row.family->setItemData(row.family->count() - 1, qs(library), Qt::UserRole + 1);
            }
            const int index = row.family->findData(current);
            row.family->setCurrentIndex(index < 0 ? 0 : index);
            refreshTiers(row);
        }
    }

    // Corrosion upgrades (owner). Crafted gear: Arrogance 1 affix, Desecration 2, by 1 tier. Vorax limbs:
    // Hyperplastic 1 random affix, Limb-Stitched 2, Metamorphosized every prefix, Derived every suffix, by
    // 1-2 tiers. The planner lets the user pick which affixes and by how much.
    struct Rule { int rows; int maxStep; bool prefixes; bool suffixes; };
    const Rule rule = corrosion == "arrogance"         ? Rule{1, 1, true, true}
                      : corrosion == "desecration"     ? Rule{2, 1, true, true}
                      : corrosion == "hyperplastic"    ? Rule{1, 2, true, true}
                      : corrosion == "stitched"        ? Rule{2, 2, true, true}
                      : corrosion == "metamorphosized" ? Rule{3, 2, true, false}
                      : corrosion == "derived"         ? Rule{3, 2, false, true}
                                                       : Rule{0, 0, false, false};
    int upgraded = 0;
    for (std::vector<AffixRow>* rows : {&prefixes_, &suffixes_})
        for (AffixRow& row : *rows) {
            const bool sideAllowed = rows == &prefixes_ ? rule.prefixes : rule.suffixes;
            const int step = row.upgrade->currentIndex();
            if (step > 0 && (!sideAllowed || upgraded >= rule.rows || step > rule.maxStep || row.family->currentIndex() <= 0))
                row.upgrade->setCurrentIndex(0);
            upgraded += row.upgrade->currentIndex() > 0;
        }
    for (std::vector<AffixRow>* rows : {&prefixes_, &suffixes_})
        for (AffixRow& row : *rows) {
            const bool sideAllowed = rows == &prefixes_ ? rule.prefixes : rule.suffixes;
            const int keep = row.upgrade->currentIndex();
            row.upgrade->clear();
            row.upgrade->addItem("No upgrade");
            for (int s = 1; s <= rule.maxStep; ++s) row.upgrade->addItem(QString("Corrosion +%1 tier%2").arg(s).arg(s > 1 ? "s" : ""));
            row.upgrade->setCurrentIndex(std::min(keep, row.upgrade->count() - 1));
            row.upgrade->setEnabled(row.family->currentIndex() > 0 && sideAllowed &&
                                    (keep > 0 || upgraded < rule.rows));
            updateRoll(row);
        }

    // A grafted legendary line picked by Hyperplastic or Limb-Stitched turns into its corroded version
    // (tier steps do nothing to it); it uses one of the outcome's random picks (owner).
    const bool organsCanCorrode = corrosion == "hyperplastic" || corrosion == "stitched";
    for (int i = 0; i < 2; ++i) {
        QCheckBox* box = organCorroded_[i];
        if (box->isChecked() && (!organsCanCorrode || upgraded >= rule.rows)) box->setChecked(false);
        upgraded += box->isChecked();
    }
    for (int i = 0; i < 2; ++i)
        organCorroded_[i]->setEnabled(organsCanCorrode && !organLegendary_->currentData().toString().isEmpty() &&
                                      (organCorroded_[i]->isChecked() || upgraded < rule.rows));
    loading_ = wasLoading;
    updateSummary();
}

void CraftDialog::refreshTiers(AffixRow& row) {
    const bool wasLoading = loading_;
    loading_ = true;
    const QString current = row.tier->currentData().toString();
    row.tier->clear();
    const nlohmann::json* t = typeData();
    const long long id = row.family->currentData().toLongLong();
    if (t && id != 0) {
        const char* key = std::any_of(prefixes_.begin(), prefixes_.end(), [&](const AffixRow& r) { return &r == &row; })
                              ? "prefixes" : "suffixes";
        std::vector<std::string> tiers;
        for (const auto& r : (*t)[key])
            if (r.value("family", 0LL) == id && r.value("tier", "") != "0+" && r.value("level", 0) <= ilvl_->currentData().toInt())
                tiers.push_back(r.value("tier", ""));
        std::sort(tiers.begin(), tiers.end(), [](const auto& a, const auto& b) { return tierRank(a) < tierRank(b); });
        for (const auto& tier : tiers) row.tier->addItem(tierName(tier), qs(tier));
    }
    const int index = row.tier->findData(current);
    row.tier->setCurrentIndex(index < 0 ? 0 : index);
    loading_ = wasLoading;
    updateRoll(row);
}

// Shows the chosen tier's text (1-2 tiers better when upgraded by corrosion) with its sliders.
void CraftDialog::updateRoll(AffixRow& row) {
    const nlohmann::json* t = typeData();
    const long long id = row.family->currentData().toLongLong();
    if (!t || id == 0 || row.tier->count() == 0) {
        row.roll->setText({});
        row.label->clear();
        updateSummary();
        return;
    }
    const char* key = std::any_of(prefixes_.begin(), prefixes_.end(), [&](const AffixRow& r) { return &r == &row; })
                          ? "prefixes" : "suffixes";
    std::vector<const nlohmann::json*> family;
    for (const auto& r : (*t)[key])
        if (r.value("family", 0LL) == id) family.push_back(&r);
    std::sort(family.begin(), family.end(),
              [](const auto* a, const auto* b) { return tierRank(a->value("tier", "")) < tierRank(b->value("tier", "")); });
    const std::string chosen = ss(row.tier->currentData().toString());
    auto it = std::find_if(family.begin(), family.end(), [&](const auto* r) { return r->value("tier", "") == chosen; });
    if (it == family.end()) return;
    for (int s = row.upgrade->currentIndex(); s > 0 && it != family.begin(); --s) --it;   // better tiers
    const nlohmann::json& r = **it;
    const QString text = qs(r.value("text", ""));
    if (text != row.roll->text()) row.roll->setText(text);
    row.label->setText(QString("<b>%1</b> %2").arg(tierName(r.value("tier", "")), qs(r.value("library", ""))));
    updateSummary();
}

// The Sequence's and the blend's rolls: on the board's detail pages for crafted gear and limbs, in the legendary's box
// otherwise.
void CraftDialog::placeExtraRolls() {
    const bool board = kind_->currentIndex() != 2;
    (board ? towerRollBoard_ : towerRollHome_)->addWidget(towerRoll_);
    (board ? blendRollBoard_ : blendRollHome_)->addWidget(blendingRoll_);
}

// The item's picture, name, and item level and slot, over both boards.
void CraftDialog::refreshHeader() {
    if (!itemName_) return;
    const int kind = kind_->currentIndex();
    QString name, info;
    if (kind == 2) {
        name = legendary_->currentText();
        info = "Legendary  |  " + gearTypeName();
    } else {
        name = kind == 1 ? type_->currentText() : base_->currentData().toString();
        info = QString("Item Level: %1  |  Slot: %2").arg(ilvl_->currentData().toInt()).arg(kind == 1 ? "Vorax limb" : type_->currentText());
    }
    itemName_->setText(name);
    itemInfo_->setText(info);
    const QPixmap picture = gearImage(ss(name));
    itemPicture_->setPixmap(picture.isNull() ? QPixmap() : picture.scaled(72, 72, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    const QString colour = kind == 2 ? "#f2893b" : kind == 1 ? "#ff6a4c" : "#f0a4dc";
    itemName_->setStyleSheet(QString("color: %1;").arg(colour));
}

// One slot per legendary line, in the order the editors sit (the game's order); each shows its editor alone.
void CraftDialog::buildLegendaryBoard() {
    for (BoardSlot* b : legendaryButtons_) {
        b->hide();
        b->deleteLater();
    }
    legendaryButtons_.clear();
    legendaryHolders_.clear();
    while (QLayoutItem* item = legendarySlotsLayout_->takeAt(0)) {
        if (QWidget* w = item->widget(); w && !qobject_cast<BoardSlot*>(w)) w->deleteLater();
        delete item;
    }
    auto* head = new QLabel("Legendary affix");
    QFont f = head->font();
    f.setPointSizeF(f.pointSizeF() * 1.1);
    head->setFont(f);
    int firstLine = -1;
    for (int i = 0; i < legendaryLines_->count(); ++i) {
        QWidget* holder = legendaryLines_->itemAt(i)->widget();
        if (!holder) continue;
        const bool implicit = std::find(legendaryImplicit_.begin(), legendaryImplicit_.end(), holder) != legendaryImplicit_.end();
        if (!implicit && firstLine < 0) {
            firstLine = static_cast<int>(legendaryHolders_.size());
            legendarySlotsLayout_->addWidget(head);
        }
        auto* tile = new BoardSlot;
        const int index = static_cast<int>(legendaryHolders_.size());
        connect(tile, &BoardSlot::clicked, this, [this, index] { selectLegendaryLine(index); });
        legendarySlotsLayout_->addWidget(tile);
        legendaryButtons_.push_back(tile);
        legendaryHolders_.push_back(holder);
    }
    if (firstLine < 0) {
        head->deleteLater();
        firstLine = 0;
    }
    legendarySlotsLayout_->addStretch();
    legendarySel_ = -1;
    selectLegendaryLine(firstLine);
}

void CraftDialog::selectLegendaryLine(int index) {
    if (legendaryHolders_.empty()) return;
    legendarySel_ = std::clamp(index, 0, static_cast<int>(legendaryHolders_.size()) - 1);
    refreshLegendaryBoard();
}

QStringList CraftDialog::legendaryBoardLines() const {
    QStringList out;
    for (const BoardSlot* b : legendaryButtons_) out << b->text();
    return out;
}

void CraftDialog::refreshLegendaryBoard() {
    if (legendaryHolders_.empty() || legendarySel_ < 0) return;
    const bool implicitDropped = corrosion_->currentData().toString() == "aember" && hasAemberBase();
    for (std::size_t i = 0; i < legendaryHolders_.size(); ++i) {
        QWidget* holder = legendaryHolders_[i];
        BoardSlot* tile = legendaryButtons_[i];
        QString text;
        QString tier;   // empty: a plain line
        bool corroded = false;
        if (auto it = std::find(legendaryImplicit_.begin(), legendaryImplicit_.end(), holder); it != legendaryImplicit_.end()) {
            text = (*it)->resolved();
            tile->setVisible(!implicitDropped);   // a First Aember Mutation drops it (see resolvedLines)
        } else {
            for (std::size_t k = 0; k < legendaryRolls_.size(); ++k)
                if (legendaryRolls_[k]->parentWidget() == holder) {
                    text = legendaryRolls_[k]->resolved();
                    corroded = legendaryCorroded_[k]->isChecked();
                    tier = corroded ? "T0" : "T1";
                }
            for (const ChoiceRow& c : legendaryChoices_)
                if (c.roll->parentWidget() == holder) {
                    text = c.roll->resolved();
                    corroded = c.corroded->isChecked();
                    tier = corroded ? "T0" : "T1";
                }
        }
        tile->setContent(text.replace(" | ", "\n"), tier, tier.isEmpty() ? QColor() : tierColor(corroded ? 0 : 1), {}, false,
                         corroded ? QColor("#a68cf0") : QColor());
        tile->setSelected(static_cast<int>(i) == legendarySel_);
        holder->setVisible(static_cast<int>(i) == legendarySel_);
    }
    legendaryDetailHint_->setText(legendaryHolders_.size() > 1 ? "The chosen line: its rolls and corrosion" : QString());
}

CraftDialog::AffixRow& CraftDialog::rowAt(int slot) { return slot < 3 ? prefixes_[slot] : suffixes_[slot - 3]; }
const CraftDialog::AffixRow& CraftDialog::rowAt(int slot) const { return slot < 3 ? prefixes_[slot] : suffixes_[slot - 3]; }

// The slot's possible affixes: every family of its side, greyed with the game's reason when it cannot be added. With
// no tier, as the game's list: each range over the tiers the item level can craft (T1 at most; T0 is a tier option, not
// a crafted roll) and its highest tier. With a tier ("3"), each at that tier, or greyed when it has none.
std::vector<CraftDialog::Possible> CraftDialog::possibleAffixes(int slot, const std::string& tier) const {
    std::vector<Possible> out;
    const nlohmann::json* t = typeData();
    if (!t || slot < 0 || slot > 5) return out;
    const char* key = slot < 3 ? "prefixes" : "suffixes";
    const int ilvl = ilvl_->currentData().toInt();
    const AffixRow& self = rowAt(slot);
    std::set<long long> used;
    int advanced = 0, ultimate = 0;
    for (int s = 0; s < 6; ++s) {
        const AffixRow& other = rowAt(s);
        if (s == slot || other.family->currentIndex() <= 0) continue;
        used.insert(other.family->currentData().toLongLong());
        const QString lib = other.family->currentData(Qt::UserRole + 1).toString();
        advanced += lib == "Advanced";
        ultimate += lib == "Ultimate";
    }
    std::vector<long long> order;
    std::map<long long, std::vector<const nlohmann::json*>> families;
    for (const auto& r : (*t)[key]) {
        const long long id = r.value("family", 0LL);
        if (!families.contains(id)) order.push_back(id);
        families[id].push_back(&r);
    }
    for (const long long id : order) {
        std::vector<const nlohmann::json*> craftable, all;
        bool missing = false;   // the chosen tier is not one of this affix's
        auto collect = [&](bool exact) {
            for (const auto* r : families[id]) {
                const std::string rt = r->value("tier", "");
                if (exact ? rt != tier : tierRank(rt) < 1) continue;
                all.push_back(r);
                if (r->value("level", 0) <= ilvl) craftable.push_back(r);
            }
        };
        collect(!tier.empty());
        if (all.empty() && !tier.empty()) {
            missing = true;
            collect(false);
        }
        if (all.empty()) continue;
        const auto& tiers = craftable.empty() ? all : craftable;
        const auto* best = *std::min_element(tiers.begin(), tiers.end(), [](const auto* a, const auto* b) {
            return tierRank(a->value("tier", "")) < tierRank(b->value("tier", ""));
        });
        // The ranges from the lowest tier's low to the best tier's high: "+(28-180) Max Mana".
        const QString text = qs(best->value("text", ""));
        std::vector<std::pair<double, double>> span;
        for (const auto* r : tiers) {
            auto it = rangePattern().globalMatch(qs(r->value("text", "")));
            for (std::size_t i = 0; it.hasNext(); ++i) {
                const auto m = it.next();
                double lo = m.captured(1).toDouble(), hi = m.captured(2).toDouble();
                if (lo > hi) std::swap(lo, hi);
                if (i >= span.size()) span.push_back({lo, hi});
                else span[i] = {std::min(span[i].first, lo), std::max(span[i].second, hi)};
            }
        }
        QString shown;
        qsizetype last = 0;
        auto it = rangePattern().globalMatch(text);
        for (std::size_t i = 0; it.hasNext(); ++i) {
            const auto m = it.next();
            shown += text.mid(last, m.capturedStart() - last);
            shown += QString("(%1-%2)").arg(QString::number(span[i].first), QString::number(span[i].second));
            last = m.capturedEnd();
        }
        shown += text.mid(last);
        Possible p{id, shown.replace(" | ", "\n"), qs(best->value("library", "")), tierName(best->value("tier", "")), true, {}};
        const int minLevel = (*std::min_element(all.begin(), all.end(), [](const auto* a, const auto* b) {
                                 return a->value("level", 0) < b->value("level", 0);
                             }))->value("level", 0);
        if (missing) p.why = QString("No T%1 for this affix").arg(qs(tier));
        else if (craftable.empty()) p.why = QString("Unlocks at Item Lv. %1").arg(minLevel);
        else if (used.contains(id)) p.why = "The same type of affix already exists";
        else if (id != self.family->currentData().toLongLong() &&
                 ((p.library == "Advanced" && advanced >= 2) || (p.library == "Ultimate" && ultimate >= 2)))
            p.why = QString("A gear can have up to 2 %1 affix(es)").arg(p.library);
        p.enabled = p.why.isEmpty();
        out.push_back(p);
    }
    return out;
}

// The tiers the slot's side has at this item level, worst first ("7" ... "1", then "0" on Priceless gear).
std::vector<std::string> CraftDialog::boardTiers(int slot) const {
    std::set<int> ranks;
    if (const nlohmann::json* t = typeData())
        for (const auto& r : (*t)[slot < 3 ? "prefixes" : "suffixes"])
            if (const int rank = tierRank(r.value("tier", "")); rank >= 0 && r.value("level", 0) <= ilvl_->currentData().toInt())
                ranks.insert(rank);
    std::vector<std::string> out;
    for (auto it = ranks.rbegin(); it != ranks.rend(); ++it) out.push_back(std::to_string(*it));
    return out;
}

void CraftDialog::selectSlot(int slot) {
    boardSlot_ = std::clamp(slot, 0, 7);
    if (boardSlot_ < 6) {
        const AffixRow& row = rowAt(boardSlot_);
        // The tab of the slot's affix, so it shows highlighted, and its tier; an empty slot starts at the best tier
        // the item can craft (T1, or T2 below item level 86).
        const QString lib = row.family->currentData(Qt::UserRole + 1).toString();
        pendingTab_ = lib == "Advanced" ? 1 : lib == "Ultimate" ? 2 : lib == "Basic" ? 0 : -1;
        if (row.family->currentIndex() > 0) {
            tierChoice_ = ss(row.tier->currentData().toString());
        } else {
            const auto tiers = boardTiers(boardSlot_);
            tierChoice_.clear();
            for (const std::string& t : tiers)
                if (tierRank(t) >= 1) tierChoice_ = t;   // the last one: the best craftable
        }
    } else {
        pendingTab_ = -1;
    }
    boardMode_ = -1;   // the tabs are rebuilt for the slot's kind
    refreshBoard();
}

bool CraftDialog::setAffix(int slot, long long family, const std::string& tier) {
    if (slot < 0 || slot > 5) return false;
    AffixRow& row = rowAt(slot);
    const int index = family == 0 ? 0 : row.family->findData(family);
    if (index < 0) return false;
    boardSlot_ = slot;
    row.family->setCurrentIndex(index);   // refreshes tiers and the other rows' choices
    // The tier asked for, else the best the item can craft (T1 at most: T0 is picked in "Tier:").
    int chosen = tier.empty() ? -1 : row.tier->findData(qs(tier));
    for (int i = 0; chosen < 0 && i < row.tier->count(); ++i)
        if (tierRank(ss(row.tier->itemData(i).toString())) >= 1) chosen = i;
    if (chosen >= 0) row.tier->setCurrentIndex(chosen);
    updateRoll(row);
    refreshBoard();
    return true;
}

QString CraftDialog::slotText(int slot) const {
    if (slot == 6) return towerRoll_->text().isEmpty() ? QString("Empty affix") : towerRoll_->resolved().replace(" | ", "\n");
    if (slot == 7) {
        if (blendingRoll_->text().isEmpty()) return "Empty affix";
        // A ritual named after a talent shows its name, as the game's card does.
        static const QRegularExpression named(QStringLiteral("^\\[([^\\]]+)\\]"));
        const QString text = blendingRoll_->resolved();
        const auto m = named.match(text);
        return m.hasMatch() ? m.captured(1) : text;
    }
    const AffixRow& row = rowAt(slot);
    return row.family->currentIndex() > 0 ? row.roll->resolved().replace(" | ", "\n") : QString("Empty affix");
}

QStringList CraftDialog::pickerLines() const {
    QStringList out;
    for (int i = 0; i < pickLayout_->count(); ++i)
        if (auto* row = qobject_cast<PickRow*>(pickLayout_->itemAt(i)->widget()); row && row->isVisibleTo(this))
            out << row->text();
    return out;
}

void CraftDialog::pickLine(const QString& start) {
    for (int i = 0; i < pickLayout_->count(); ++i)
        if (auto* row = qobject_cast<PickRow*>(pickLayout_->itemAt(i)->widget()); row && row->text().startsWith(start)) {
            emit row->clicked();
            QCoreApplication::processEvents();   // the pick is applied once the click is done
            return;
        }
}

void CraftDialog::setPickerTab(int index) { libraryTabs_->setCurrentIndex(index); }

void CraftDialog::refreshBoard() {
    if (!libraryTabs_ || !tower_ || !blending_ || kind_->currentIndex() == 2) return;
    const bool sequence = tower_->count() > 1, blend = blending_->count() > 1;
    if ((boardSlot_ == 6 && !sequence) || (boardSlot_ == 7 && !blend)) boardSlot_ = 0;

    // The slots.
    int filled[2] = {0, 0};
    for (int s = 0; s < 6; ++s) {
        const AffixRow& row = rowAt(s);
        const bool set = row.family->currentIndex() > 0;
        filled[s / 3] += set;
        const int tier = tierRank(ss(row.tier->currentData().toString())) - row.upgrade->currentIndex();
        slotButtons_[s]->setContent(slotText(s), set ? (tier < 0 ? QString("T0+") : QString("T%1").arg(tier)) : QString(),
                                    tierColor(tier), {}, !set, row.upgrade->currentIndex() > 0 ? QColor("#a68cf0") : QColor());
    }
    const bool hasSequence = !towerRoll_->text().isEmpty(), hasBlend = !blendingRoll_->text().isEmpty();
    QPixmap ring(44, 44);   // the TOWER Sequence's ring, as on the item's card
    ring.fill(Qt::transparent);
    {
        QPainter p(&ring);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#e8c050"), 4));
        p.drawEllipse(QRectF(8, 8, 28, 28));
    }
    slotButtons_[6]->setContent(slotText(6), {}, QColor("#c9a14a"), hasSequence ? ring : QPixmap(), !hasSequence);
    const bool ultimateBlend = hasBlend && isUltimateRitual(ss(slotText(7)));
    slotButtons_[7]->setContent(slotText(7), {}, ultimateBlend ? QColor("#d8443c") : QColor("#c9a14a"),
                                hasBlend ? blendingPot(ultimateBlend, 22) : QPixmap(), !hasBlend);
    sequenceHead_->setText(QString("Sequence (%1/1)").arg(hasSequence ? 1 : 0));
    blendHead_->setText(QString("Blending Affix (%1/1)").arg(hasBlend ? 1 : 0));
    for (QWidget* w : {static_cast<QWidget*>(sequenceHead_), static_cast<QWidget*>(slotButtons_[6])}) w->setVisible(sequence);
    for (QWidget* w : {static_cast<QWidget*>(blendHead_), static_cast<QWidget*>(slotButtons_[7])}) w->setVisible(blend);
    sideHead_[0]->setText(QString("Pre-fix (%1/3)").arg(filled[0]));
    sideHead_[1]->setText(QString("Suffix (%1/3)").arg(filled[1]));
    for (int s = 0; s < 8; ++s) slotButtons_[s]->setSelected(s == boardSlot_);

    // The picker's tabs for the slot's kind: affixes, Sequences or blends.
    const int mode = boardSlot_ < 6 ? 0 : boardSlot_ == 6 ? 1 : 2;
    if (mode != boardMode_) {
        boardMode_ = mode;
        tabsUpdating_ = true;
        while (libraryTabs_->count() > 0) libraryTabs_->removeTab(0);
        const QStringList tabs = mode == 0   ? QStringList{"Basic Affix", "Advanced Affix", "Ultimate Affix"}
                                 : mode == 1 ? QStringList{"Intermediate Sequence", "Advanced Sequence"}
                                             : QStringList{"Medium Talent", "Core Talent", "Aromatic Talent"};
        for (const QString& tab : tabs) libraryTabs_->addTab(tab);
        // The tab of what the slot holds.
        int tab = mode == 0 ? std::max(0, pendingTab_) : 0;
        if (mode == 1 && tower_->currentText().startsWith("Advanced")) tab = 1;
        if (mode == 2 && hasBlend) {
            const QString text = blending_->currentData().toString();
            tab = !text.startsWith('[') ? 0 : isUltimateRitual(ss(slotText(7))) ? 2 : 1;
        }
        libraryTabs_->setCurrentIndex(tab);
        tabsUpdating_ = false;
    } else if (mode == 0 && pendingTab_ >= 0) {
        tabsUpdating_ = true;
        libraryTabs_->setCurrentIndex(pendingTab_);
        tabsUpdating_ = false;
    }
    pendingTab_ = -1;
    const int tab = libraryTabs_->currentIndex();

    // The picker's rows: hidden now, deleted later (one may be the row whose click led here).
    while (pickLayout_->count() > 1) {
        QLayoutItem* item = pickLayout_->takeAt(0);
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    auto addRow = [this](const QString& text, const QString& tier, const QColor& colour, bool enabled, const QString& why,
                         bool selected, std::function<void()> pick) {
        auto* row = new PickRow;
        row->setContent(text, tier, colour, enabled, why);
        row->setSelected(selected);
        // After the click is done: picking rebuilds these rows.
        connect(row, &PickRow::clicked, this, [this, pick] { QTimer::singleShot(0, this, pick); });
        pickLayout_->insertWidget(pickLayout_->count() - 1, row);
    };
    QString warning;
    const bool slotFilled = boardSlot_ < 6 ? rowAt(boardSlot_).family->currentIndex() > 0 : boardSlot_ == 6 ? hasSequence : hasBlend;
    boardHint_->setText(slotFilled ? "Replace the line at this location" : "Add a line at this location");
    tierBar_->setVisible(mode == 0);
    if (mode == 0) {
        tierBar_->setTiers(boardTiers(boardSlot_), tierChoice_);
        const QString library = tab == 1 ? "Advanced" : tab == 2 ? "Ultimate" : "Basic";
        const long long current = rowAt(boardSlot_).family->currentData().toLongLong();
        for (const Possible& p : possibleAffixes(boardSlot_, tierChoice_)) {
            if (p.library != library) continue;
            const bool limit = p.why.startsWith("A gear");
            if (limit) warning = p.why;
            const int rank = p.highest.mid(1).toInt();
            const long long family = p.family;
            const std::string tier = tierChoice_;
            addRow(p.text, p.highest, tierColor(rank), p.enabled, limit ? QString() : p.why, p.family == current,
                   [this, family, tier] { setAffix(boardSlot_, family, tier); });
        }
        if (library == "Ultimate" && ilvl_->currentData().toInt() < 100) warning = "Unable to add Ultimate Affixes to non-Priceless gear.";
    } else if (mode == 1) {
        // The weapon type's Sequences (the list holds only those), Intermediate or Advanced.
        const QString kind = tab == 1 ? "Advanced" : "Intermediate";
        for (int i = 1; i < tower_->count(); ++i) {
            const QString label = tower_->itemText(i);
            if (!label.startsWith(kind)) continue;
            const QString text = tower_->itemData(i).toString();
            addRow(QString(text).replace(" | ", "\n") + "\n" + label.section(':', 0, 0), {}, {}, true, {},
                   i == tower_->currentIndex(), [this, i] { tower_->setCurrentIndex(i); });
        }
    } else {
        // Blends: a plain line is a medium talent; "[Name] ..." a core talent, an aromatic one for the Ultimate rituals.
        static const QRegularExpression named(QStringLiteral("^\\[([^\\]]+)\\]\\s*"));
        for (int i = 1; i < blending_->count(); ++i) {
            const QString text = blending_->itemData(i).toString();
            const auto m = named.match(text);
            const int group = !m.hasMatch() ? 0 : isUltimateRitual(ss(m.captured(1))) ? 2 : 1;
            if (group != tab) continue;
            const QString shown = m.hasMatch() ? m.captured(1) + "\n" + text.mid(m.capturedEnd()).replace(" | ", "\n") : text;
            addRow(shown, {}, {}, true, {}, i == blending_->currentIndex(), [this, i] { blending_->setCurrentIndex(i); });
        }
    }
    boardWarning_->setText(warning);
    boardWarning_->setVisible(!warning.isEmpty());

    // The chosen line's corrosion upgrade and roll.
    slotDetail_->setCurrentIndex(boardSlot_);
    slotDetail_->setVisible(slotFilled);
    emptySlot_->setEnabled(slotFilled);
}

void CraftDialog::addBaseAffix(const QString& text, const std::vector<double>& values) {
    auto* holder = new QWidget;
    auto* line = new QHBoxLayout(holder);
    line->setContentsMargins(0, 0, 0, 0);
    auto* roll = new RollEditor;
    roll->setText(text, values);
    auto* remove = new QPushButton("Remove");
    line->addWidget(roll, 1);
    line->addWidget(remove);
    baseAffixBox_->insertWidget(baseAffixBox_->count() - 1, holder);
    baseAffixes_.push_back(roll);
    connect(roll, &RollEditor::changed, this, &CraftDialog::updateSummary);
    connect(remove, &QPushButton::clicked, this, [this, holder, roll] {
        baseAffixes_.erase(std::remove(baseAffixes_.begin(), baseAffixes_.end(), roll), baseAffixes_.end());
        holder->hide();   // its own button is the sender, so it goes once the click is done
        holder->deleteLater();
        updateSummary();
    });
    updateSummary();
}

// Organs: legendaries of the slots this limb accepts ("Graftable: Organs with Gloves, Chest Armor affixes").
void CraftDialog::fillOrganLegendaries() {
    const bool wasLoading = loading_;
    loading_ = true;
    organLegendary_->clear();
    organLegendary_->addItem("(none)", QString());
    const nlohmann::json* t = typeData();
    if (kind_->currentIndex() == 1 && t) {
        std::set<std::string> slugs;
        for (const auto& slotName : t->value("graftable", nlohmann::json::array()))
            for (auto it = data_.gearTypes.begin(); it != data_.gearTypes.end(); ++it)
                if (qs(it.key()).endsWith(qs(slotName.get<std::string>())))
                    for (const auto& slug : it->value("legendaries", nlohmann::json::array())) slugs.insert(slug);
        QStringList names;
        for (const auto& l : data_.legendaries)
            if (slugs.contains(l.value("slug", ""))) names << qs(l.value("name", ""));
        names.sort();
        for (const QString& n : names) organLegendary_->addItem(n, n);
    }
    loading_ = wasLoading;
    fillOrganLines();
}

void CraftDialog::fillOrganLines() {
    for (int i = 0; i < 2; ++i) fillOrganLine(i);
}

// Organs graft a legendary's non-corroded lines (owner).
void CraftDialog::fillOrganLine(int i) {
    organLine_[i]->clear();
    organLine_[i]->addItem("(none)", QString());
    if (const nlohmann::json* l = legendaryData(ss(organLegendary_->currentData().toString())))
        for (const auto& line : l->value("lines", nlohmann::json::array()))
            organLine_[i]->addItem(qs(line.value("text", "")), qs(line.value("text", "")));
    organLine_[i]->setEnabled(organLine_[i]->count() > 1);
}

// The grafted line as it is on the limb: its corroded counterpart when the limb's corrosion picked it.
QString CraftDialog::organText(int i) const {
    const QString text = organLine_[i]->currentData().toString();
    if (text.isEmpty() || !organCorroded_[i]->isChecked()) return text;
    if (const nlohmann::json* l = legendaryData(ss(organLegendary_->currentData().toString())))
        for (const auto& line : l->value("lines", nlohmann::json::array()))
            if (qs(line.value("text", "")) == text && line.contains("corroded")) return qs(line["corroded"].get<std::string>());
    return text;
}

const nlohmann::json* CraftDialog::legendaryData(const std::string& name) const {
    return data_.legendaries.contains(name) ? &data_.legendaries[name] : nullptr;
}

QString CraftDialog::legendaryGearType(const std::string& name) const {
    const nlohmann::json* l = legendaryData(name);
    if (!l) return {};
    for (auto it = data_.gearTypes.begin(); it != data_.gearTypes.end(); ++it) {
        const auto& slugs = it->value("legendaries", nlohmann::json::array());
        if (std::find(slugs.begin(), slugs.end(), l->value("slug", "")) != slugs.end()) return qs(it.key());
    }
    return {};
}

void CraftDialog::forEachLegendaryLine(const std::function<void(std::size_t)>& fixed,
                                       const std::function<void(const ChoiceRow&)>& random) const {
    std::size_t next = 0;   // legendaryChoices_ is sorted by its place
    for (std::size_t i = 0; i <= legendaryRolls_.size(); ++i) {
        for (; next < legendaryChoices_.size() && legendaryChoices_[next].at <= static_cast<int>(i); ++next)
            random(legendaryChoices_[next]);
        if (i < legendaryRolls_.size()) fixed(i);
    }
    for (; next < legendaryChoices_.size(); ++next) random(legendaryChoices_[next]);
}

// A legendary's implicit lines stay as they are; each other line has exactly one corroded counterpart,
// which Arrogance (1 line) or Desecration (2 lines) switches to. Mutation adds a Corrosion Base affix of
// the legendary's gear type (owner).
void CraftDialog::fillLegendaryLines(const nlohmann::json& saved) {
    // Deleted now, not later: a dialog opened with exec() would keep showing rows whose deletion waits for the
    // outer event loop (a saved legendary first fills the default one's rows, then its own).
    for (RollEditor* r : legendaryImplicit_) delete r;
    for (RollEditor* r : legendaryRolls_) delete r->parentWidget();
    for (const ChoiceRow& c : legendaryChoices_) delete c.roll->parentWidget();
    legendaryChoices_.clear();
    legendaryImplicit_.clear();
    legendaryRolls_.clear();
    legendaryCorroded_.clear();
    legendaryLineData_ = nlohmann::json::array();
    const nlohmann::json* l = legendaryData(ss(legendary_->itemText(legendary_->currentIndex())));
    const nlohmann::json lines = saved.is_object() ? saved.value("lines", nlohmann::json::array()) : nlohmann::json::array();
    if (l) {
        for (const auto& text : l->value("implicit", nlohmann::json::array())) {
            auto* roll = new RollEditor;
            roll->setText(qs(text.get<std::string>()));
            legendaryLines_->addWidget(roll);
            legendaryImplicit_.push_back(roll);
        }
        // A random line ("<You have a random Lv. 20 Precise Bonus Damage Aura>"): pick which one the item rolled.
        const nlohmann::json variants = l->value("variants", nlohmann::json::object());
        const nlohmann::json savedChoices = saved.is_object() ? saved.value("choices", nlohmann::json::array()) : nlohmann::json::array();
        for (auto it = variants.begin(); it != variants.end(); ++it) {
            const std::string group = it.key();
            if (group.empty() || group[0] != '<' || group.ends_with(" Corroded")) continue;
            nlohmann::json pickSaved = nlohmann::json::object();
            for (const auto& c : savedChoices)
                if (c.value("group", "") == group) pickSaved = c;
            auto* holder = new QWidget;
            auto* row = new QHBoxLayout(holder);
            row->setContentsMargins(0, 0, 0, 0);
            const nlohmann::json corrodedList = variants.value(group + " Corroded", nlohmann::json::array());
            ChoiceRow choice{group, new QComboBox, new RollEditor, new QCheckBox("Corroded"), !corrodedList.empty(),
                             l->value("random_at", nlohmann::json::object()).value(group, 0)};
            for (const auto& option : it.value()) choice.pick->addItem(qs(option.get<std::string>()));
            choice.pick->setCurrentIndex(std::clamp(pickSaved.value("index", 0), 0, std::max(0, choice.pick->count() - 1)));
            choice.corroded->setChecked(pickSaved.value("corroded", false));
            choice.corroded->setEnabled(!corrodedList.empty());
            auto show = [choice, list = it.value(), corrodedList](const std::vector<double>& values) {
                const int i = choice.pick->currentIndex();
                const bool corroded = choice.corroded->isChecked() && i < static_cast<int>(corrodedList.size());
                const nlohmann::json& from = corroded ? corrodedList : list;
                choice.roll->setText(i >= 0 && i < static_cast<int>(from.size()) ? qs(from[i].get<std::string>()) : QString(), values);
            };
            show(toValues(pickSaved.value("values", nlohmann::json::array())));
            row->addWidget(new QLabel(qs(group.substr(1, group.size() - 2))));
            row->addWidget(choice.pick, 1);
            row->addWidget(choice.corroded);
            auto* wrap = new QWidget;   // the pick over its roll; deleting it takes both
            auto* v = new QVBoxLayout(wrap);
            v->setContentsMargins(0, 0, 0, 0);
            v->addWidget(holder);
            v->addWidget(choice.roll);
            legendaryLines_->addWidget(wrap);
            connect(choice.pick, &QComboBox::currentIndexChanged, this, [this, show] {
                show({});
                updateSummary();
            });
            connect(choice.corroded, &QCheckBox::toggled, this, [this, show] {
                show({});
                refreshLegendaryCorrosion();
            });
            connect(choice.roll, &RollEditor::changed, this, &CraftDialog::updateSummary);
            legendaryChoices_.push_back(choice);
        }
        std::size_t i = 0;
        for (const auto& line : l->value("lines", nlohmann::json::array())) {
            const bool corroded = i < lines.size() && lines[i].value("corroded", false);
            auto* holder = new QWidget;
            auto* row = new QHBoxLayout(holder);
            row->setContentsMargins(0, 0, 0, 0);
            auto* roll = new RollEditor;
            auto* box = new QCheckBox("Corroded");
            box->setChecked(corroded);
            box->setEnabled(line.contains("corroded"));
            const QString text = qs(line.value(corroded ? "corroded" : "text", ""));
            roll->setText(text, i < lines.size() ? toValues(lines[i]["values"]) : std::vector<double>{});
            row->addWidget(roll, 1);
            row->addWidget(box);
            legendaryLines_->addWidget(holder);
            legendaryRolls_.push_back(roll);
            legendaryCorroded_.push_back(box);
            legendaryLineData_.push_back(line);
            connect(roll, &RollEditor::changed, this, &CraftDialog::updateSummary);
            connect(box, &QCheckBox::toggled, this, [this, roll, line](bool on) {
                roll->setText(qs(line.value(on ? "corroded" : "text", "")));
                refreshLegendaryCorrosion();
            });
            ++i;
        }
        // Random lines go where the game shows them among the fixed lines (Immolating World's last).
        std::stable_sort(legendaryChoices_.begin(), legendaryChoices_.end(),
                         [](const ChoiceRow& a, const ChoiceRow& b) { return a.at < b.at; });
        for (const ChoiceRow& c : legendaryChoices_) legendaryLines_->removeWidget(c.roll->parentWidget());
        int placed = 0;
        for (const ChoiceRow& c : legendaryChoices_)
            legendaryLines_->insertWidget(static_cast<int>(legendaryImplicit_.size()) + c.at + placed++, c.roll->parentWidget());
    }
    buildLegendaryBoard();
    // Mutation choices: the Corrosion Base affixes of the legendary's gear type.
    legendaryMutation_->clear();
    legendaryMutation_->addItem("(none)", QString());
    const std::string type = ss(legendaryGearType(ss(legendary_->itemText(legendary_->currentIndex()))));
    if (data_.gearTypes.contains(type))
        for (const auto& a : data_.gearTypes[type]["corrosion_base"])
            legendaryMutation_->addItem(qs(a.get<std::string>()), qs(a.get<std::string>()));
    if (saved.is_object() && saved.contains("mutation")) {
        legendaryMutation_->setCurrentIndex(std::max(0, legendaryMutation_->findData(qs(saved["mutation"].value("text", "")))));
        legendaryMutationRoll_->setText(legendaryMutationRoll_->text(), toValues(saved["mutation"]["values"]));
    }
    // Aember Bases: the same Corrosion Base affixes, up to 4.
    const nlohmann::json savedAember = saved.is_object() ? saved.value("aember", nlohmann::json::array()) : nlohmann::json::array();
    for (std::size_t i = 0; i < aemberPick_.size(); ++i) {
        QSignalBlocker block(aemberPick_[i]);
        aemberPick_[i]->clear();
        aemberPick_[i]->addItem("(none)", QString());
        for (int j = 1; j < legendaryMutation_->count(); ++j)
            aemberPick_[i]->addItem(legendaryMutation_->itemText(j), legendaryMutation_->itemData(j));
        const nlohmann::json one = i < savedAember.size() ? savedAember[i] : nlohmann::json::object();
        aemberPick_[i]->setCurrentIndex(std::max(0, aemberPick_[i]->findData(qs(one.value("text", "")))));
        aemberRoll_[i]->setText(aemberPick_[i]->currentData().toString(), toValues(one.value("values", nlohmann::json::array())));
    }
    // Only a Matchless Legendary Glove can come from First Aember.
    if (auto* model = qobject_cast<QStandardItemModel*>(corrosion_->model()))
        if (const int at = corrosion_->findData("aember"); at >= 0) {
            model->item(at)->setEnabled(aemberAllowed());
            if (!aemberAllowed() && corrosion_->currentIndex() == at) corrosion_->setCurrentIndex(0);
        }
    refreshLegendaryCorrosion();
}

bool CraftDialog::aemberAllowed() const {
    const nlohmann::json* l = legendaryData(ss(legendary_->itemText(legendary_->currentIndex())));
    if (!l || l->value("slug", "") == "First_Aember") return false;
    const std::string type = ss(legendaryGearType(l->value("name", "")));
    if (!type.ends_with("Gloves") || !data_.gearTypes.contains(type)) return false;
    const auto& matchless = data_.gearTypes[type].value("matchless", nlohmann::json::array());
    return std::find(matchless.begin(), matchless.end(), l->value("slug", "")) != matchless.end();
}

bool CraftDialog::hasAemberBase() const {
    return std::any_of(aemberRoll_.begin(), aemberRoll_.end(), [](const RollEditor* r) { return !r->text().isEmpty(); });
}

void CraftDialog::refreshLegendaryCorrosion() {
    const std::string corrosion = ss(corrosion_->currentData().toString());
    const int allowed = corrosion == "arrogance" ? 1 : corrosion == "desecration" ? 2 : corrosion == "aember" ? 3 : 0;
    int used = 0;
    std::vector<QCheckBox*> boxes = legendaryCorroded_;   // random lines count toward the corroded limit too
    for (const ChoiceRow& c : legendaryChoices_) boxes.push_back(c.corroded);
    for (QCheckBox* box : boxes) {
        if (box->isChecked() && used >= allowed) box->setChecked(false);
        used += box->isChecked();
    }
    for (std::size_t i = 0; i < legendaryCorroded_.size(); ++i)
        legendaryCorroded_[i]->setEnabled(legendaryLineData_[i].contains("corroded") &&
                                          (legendaryCorroded_[i]->isChecked() || used < allowed));
    for (const ChoiceRow& c : legendaryChoices_)
        c.corroded->setEnabled(c.canCorrode && (c.corroded->isChecked() || used < allowed));
    legendaryMutationBox_->setVisible(kind_->currentIndex() == 2 && corrosion == "mutation");
    legendaryAemberBox_->setVisible(kind_->currentIndex() == 2 && corrosion == "aember");
    updateSummary();
}

void CraftDialog::updateSummary() {
    if (loading_) return;
    int pre = 0, suf = 0, advanced = 0, ultimate = 0, upgrades = 0;
    for (std::vector<AffixRow>* rows : {&prefixes_, &suffixes_})
        for (AffixRow& row : *rows) {
            if (row.family->currentIndex() <= 0) continue;
            (rows == &prefixes_ ? pre : suf)++;
            const QString lib = row.family->currentData(Qt::UserRole + 1).toString();
            advanced += lib == "Advanced";
            ultimate += lib == "Ultimate";
            upgrades += row.upgrade->currentIndex() > 0;
        }
    QString text;
    if (kind_->currentIndex() != 2)
        text = QString("Prefixes %1/3 · Suffixes %2/3 · Advanced %3/2 · Ultimate %4/2 · Corrosion upgrades %5")
                   .arg(pre).arg(suf).arg(advanced).arg(ultimate).arg(upgrades);
    QStringList lines;
    for (const QString& l : resolvedLines()) lines << l.toHtmlEscaped();
    text += "<br><i>" + lines.join("<br>") + "</i>";
    summary_->setText(text);
    refreshHeader();
    refreshBoard();
    refreshLegendaryBoard();
}

QStringList CraftDialog::resolvedLines() const {
    QStringList out;
    auto add = [&out](const QString& s) {
        for (const QString& part : s.split(" | "))
            if (!part.trimmed().isEmpty()) out << part.trimmed();
    };
    if (kind_->currentIndex() == 2) {
        // ASSUMED (owner, 2026-10-29): made from First Aember, the legendary loses its implicit only when a Mutation
        // added Aember Bases (Mia's Israfel's Laws has no "+120 gear Energy Shield").
        if (!(corrosion_->currentData().toString() == "aember" && hasAemberBase()))
            for (const RollEditor* r : legendaryImplicit_) add(r->resolved());
        forEachLegendaryLine([&](std::size_t i) { add(legendaryRolls_[i]->resolved()); },
                             [&](const ChoiceRow& c) { add(c.roll->resolved()); });
        if (corrosion_->currentData().toString() == "mutation" && !legendaryMutationRoll_->text().isEmpty())
            add(legendaryMutationRoll_->resolved());
        if (corrosion_->currentData().toString() == "aember")
            for (const RollEditor* r : aemberRoll_)
                if (!r->text().isEmpty()) add(r->resolved());
        if (!blendingRoll_->text().isEmpty()) add(blendingRoll_->resolved());
        return out;
    }
    if (const nlohmann::json* t = typeData()) {
        const QString base = base_->currentData().toString();
        for (const auto& b : t->value("bases", nlohmann::json::array()))
            if (qs(b.value("name", "")) == base)
                for (const auto& l : b["lines"]) add(qs(l.get<std::string>()));
    }
    for (const RollEditor* r : baseAffixes_) add(r->resolved());
    for (const std::vector<AffixRow>* rows : {&prefixes_, &suffixes_})
        for (const AffixRow& row : *rows)
            if (row.family->currentIndex() > 0) add(row.roll->resolved());
    if (!blendingRoll_->text().isEmpty()) add(blendingRoll_->resolved());
    if (!towerRoll_->text().isEmpty()) add(towerRoll_->resolved());
    if (kind_->currentIndex() == 1)
        for (const RollEditor* r : organRoll_)
            if (!r->text().isEmpty()) add(r->resolved());
    return out;
}

// The same lines as resolvedLines, grouped and labelled for the Gear tab's item card.
std::vector<CraftDialog::CardRow> CraftDialog::cardRows() const {
    std::vector<CardRow> out;
    // A base affix's tier as tlidb marks it (scraper `gear`); a Corrosion Base affix (Mutation) is corroded.
    auto baseTier = [this](const QString& text, bool& corroded) {
        corroded = false;
        if (const nlohmann::json* t = typeData())
            for (const std::string key : {"base_affixes", "corrosion_base"}) {
                const auto& list = t->value(key, nlohmann::json::array());
                const auto& tiers = t->value(key + "_tiers", nlohmann::json::array());
                for (std::size_t i = 0; i < list.size(); ++i)
                    if (qs(list[i].get<std::string>()) == text) {
                        corroded = key == "corrosion_base";
                        return i < tiers.size() && tiers[i].is_number_integer() ? tiers[i].get<int>() : 2;
                    }
            }
        return 2;
    };
    auto lines = [](const QString& s) {
        QStringList parts;
        for (const QString& part : s.split(" | "))
            if (!part.trimmed().isEmpty()) parts << part.trimmed();
        return parts.join('\n');
    };
    auto addText = [&](const QString& s, const QString& ranged, const QString& kind, int tier = 0, bool corroded = false) {
        if (!lines(s).isEmpty()) out.push_back({lines(s), kind, tier, corroded, lines(ranged)});
    };
    auto add = [&](const RollEditor* r, const QString& kind, int tier = 0, bool corroded = false) {
        addText(r->resolved(), r->ranged(), kind, tier, corroded);
    };
    if (kind_->currentIndex() == 2) {
        if (!(corrosion_->currentData().toString() == "aember" && hasAemberBase()))
            for (const RollEditor* r : legendaryImplicit_) add(r, "implicit");
        forEachLegendaryLine([&](std::size_t i) { add(legendaryRolls_[i], "legendary", 0, legendaryCorroded_[i]->isChecked()); },
                             [&](const ChoiceRow& c) { add(c.roll, "choice", 0, c.corroded->isChecked()); });
        // A Mutation adds a Corrosion Base affix (all T0 on tlidb); ASSUMED: Aember Bases show the same way.
        if (corrosion_->currentData().toString() == "mutation" && !legendaryMutationRoll_->text().isEmpty())
            add(legendaryMutationRoll_, "mutation", 0, true);
        if (corrosion_->currentData().toString() == "aember")
            for (const RollEditor* r : aemberRoll_)
                if (!r->text().isEmpty()) add(r, "aember", 0, true);
        if (!blendingRoll_->text().isEmpty()) add(blendingRoll_, "blending");
        return out;
    }
    if (const nlohmann::json* t = typeData()) {
        const QString base = base_->currentData().toString();
        for (const auto& b : t->value("bases", nlohmann::json::array()))
            if (qs(b.value("name", "")) == base)
                for (const auto& l : b["lines"]) addText(qs(l.get<std::string>()), qs(l.get<std::string>()), "base");
    }
    for (const RollEditor* r : baseAffixes_) {
        bool corroded = false;
        const int tier = baseTier(r->text(), corroded);
        add(r, "base_affix", tier, corroded);
    }
    // A corrosion upgrade raises the affix's tier and marks it corroded. A Vorax limb's grafts sit in the affix slot
    // they rolled on, named after their legendary ("Silent Avowal:Absolve My Sin"; owner, 2026-10-31).
    for (const std::vector<AffixRow>* rows : {&prefixes_, &suffixes_}) {
        const bool suffix = rows == &suffixes_;
        std::vector<std::pair<int, int>> grafts;   // (slot, organ line)
        if (kind_->currentIndex() == 1)
            for (int i = 0; i < 2; ++i) {
                const QStringList slot = organSlot_[i]->currentData().toString().split(':');
                if (!organRoll_[i]->text().isEmpty() && (slot.value(0) == "suffix") == suffix)
                    grafts.emplace_back(slot.value(1).toInt(), i);
            }
        std::stable_sort(grafts.begin(), grafts.end());
        auto graft = [&](int i) {
            const QString from = organLegendary_->currentData().toString() + ":";
            addText(from + organRoll_[i]->resolved(), from + organRoll_[i]->ranged(), "organ", 0, organCorroded_[i]->isChecked());
            out.back().suffix = suffix;
        };
        std::size_t next = 0;
        int placed = 0;   // lines in this list so far: a graft goes in once the slots above it are filled
        for (const AffixRow& row : *rows) {
            if (row.family->currentIndex() <= 0) continue;
            for (; next < grafts.size() && grafts[next].first <= placed; ++next, ++placed) graft(grafts[next].second);
            add(row.roll, "affix", tierRank(ss(row.tier->currentData().toString())) - row.upgrade->currentIndex(),
                row.upgrade->currentIndex() > 0);
            out.back().suffix = suffix;
            ++placed;
        }
        for (; next < grafts.size(); ++next) graft(grafts[next].second);
    }
    if (!blendingRoll_->text().isEmpty()) add(blendingRoll_, "blending");
    if (!towerRoll_->text().isEmpty()) add(towerRoll_, "tower");
    return out;
}

QString CraftDialog::gearTypeName() const {
    if (kind_->currentIndex() == 2) return legendaryGearType(ss(legendary_->itemText(legendary_->currentIndex())));
    return type_->currentText();
}

int CraftDialog::requiredLevel() const {
    if (kind_->currentIndex() != 0) return 0;
    if (const nlohmann::json* t = typeData())
        for (const auto& b : t->value("bases", nlohmann::json::array()))
            if (qs(b.value("name", "")) == base_->currentData().toString()) return b.value("level", 0);
    return 0;
}

nlohmann::json CraftDialog::craftJson() const {
    nlohmann::json c = {{"kind", kind_->currentIndex() == 0 ? "crafted" : kind_->currentIndex() == 1 ? "vorax" : "legendary"}};
    if (kind_->currentIndex() == 2) {
        nlohmann::json lines = nlohmann::json::array();
        for (std::size_t i = 0; i < legendaryRolls_.size(); ++i)
            lines.push_back({{"corroded", legendaryCorroded_[i]->isChecked()}, {"values", legendaryRolls_[i]->values()}});
        c["legendary"] = {{"name", ss(legendary_->itemText(legendary_->currentIndex()))}, {"lines", lines}};
        if (!legendaryChoices_.empty()) {
            c["legendary"]["choices"] = nlohmann::json::array();
            for (const ChoiceRow& r : legendaryChoices_)
                c["legendary"]["choices"].push_back({{"group", r.group}, {"index", r.pick->currentIndex()},
                                                     {"corroded", r.corroded->isChecked()}, {"values", r.roll->values()}});
        }
        c["corrosion"] = ss(corrosion_->currentData().toString());
        if (c["corrosion"] == "mutation" && !legendaryMutationRoll_->text().isEmpty())
            c["legendary"]["mutation"] = rollJson(legendaryMutationRoll_);
        if (c["corrosion"] == "aember") {
            c["legendary"]["aember"] = nlohmann::json::array();
            for (const RollEditor* r : aemberRoll_)
                if (!r->text().isEmpty()) c["legendary"]["aember"].push_back(rollJson(r));
        }
        if (!blendingRoll_->text().isEmpty()) c["blending"] = rollJson(blendingRoll_);
        return c;
    }
    c["type"] = ss(type_->currentText());
    c["base"] = ss(base_->currentData().toString());
    c["ilvl"] = ilvl_->currentData().toInt();
    c["corrosion"] = ss(corrosion_->currentData().toString());
    c["base_affixes"] = nlohmann::json::array();
    for (const RollEditor* r : baseAffixes_) c["base_affixes"].push_back(rollJson(r));
    for (auto [rows, key] : {std::pair{&prefixes_, "prefixes"}, std::pair{&suffixes_, "suffixes"}}) {
        c[key] = nlohmann::json::array();
        for (const AffixRow& row : *rows) {
            if (row.family->currentIndex() <= 0) continue;
            c[key].push_back({{"family", row.family->currentData().toLongLong()},
                              {"tier", ss(row.tier->currentData().toString())},
                              {"upgrade", row.upgrade->currentIndex()},
                              {"values", row.roll->values()}});
        }
    }
    if (!blendingRoll_->text().isEmpty()) c["blending"] = rollJson(blendingRoll_);
    if (!towerRoll_->text().isEmpty()) c["tower"] = rollJson(towerRoll_);
    if (kind_->currentIndex() == 1 && !organLegendary_->currentData().toString().isEmpty()) {
        c["organ"] = {{"legendary", ss(organLegendary_->currentData().toString())}, {"lines", nlohmann::json::array()}};
        for (int i = 0; i < 2; ++i) {
            if (organRoll_[i]->text().isEmpty()) continue;
            nlohmann::json line = rollJson(organRoll_[i]);
            line["text"] = ss(organLine_[i]->currentData().toString());   // the non-corroded line
            line["corroded"] = organCorroded_[i]->isChecked();
            const QStringList slot = organSlot_[i]->currentData().toString().split(':');
            line["side"] = ss(slot.value(0));
            line["at"] = slot.value(1).toInt();
            c["organ"]["lines"].push_back(line);
        }
    }
    return c;
}

// Restores a previously crafted item, choice by choice.
void CraftDialog::loadCraft(const nlohmann::json& c) {
    loading_ = true;
    const std::string kind = c.value("kind", "crafted");
    kind_->setCurrentIndex(kind == "vorax" ? 1 : kind == "legendary" ? 2 : 0);
    loading_ = false;
    fillTypes();
    loading_ = true;
    if (kind == "legendary") {
        const auto& l = c.value("legendary", nlohmann::json::object());
        legendary_->setCurrentIndex(std::max(0, legendary_->findText(qs(l.value("name", "")))));
        corrosion_->setCurrentIndex(std::max(0, corrosion_->findData(qs(c.value("corrosion", "none")))));
        loading_ = false;
        fillLegendaryLines(l);
        if (c.contains("blending")) {
            blending_->setCurrentIndex(std::max(0, blending_->findData(qs(c["blending"].value("text", "")))));
            blendingRoll_->setText(blendingRoll_->text(), toValues(c["blending"]["values"]));
        }
        updateSummary();
        return;
    }
    type_->setCurrentText(qs(c.value("type", "")));
    loading_ = false;
    typeChanged();
    loading_ = true;
    base_->setCurrentIndex(std::max(0, base_->findData(qs(c.value("base", "")))));
    ilvl_->setCurrentIndex(std::max(0, ilvl_->findData(c.value("ilvl", 100))));
    corrosion_->setCurrentIndex(std::max(0, corrosion_->findData(qs(c.value("corrosion", "none")))));
    loading_ = false;
    for (const auto& a : c.value("base_affixes", nlohmann::json::array()))
        addBaseAffix(qs(a.value("text", "")), toValues(a["values"]));

    // Affix rows: set the families first (choices depend on each other), then tiers and values.
    for (auto [rows, key] : {std::pair{&prefixes_, "prefixes"}, std::pair{&suffixes_, "suffixes"}}) {
        const auto& saved = c.value(key, nlohmann::json::array());
        for (std::size_t i = 0; i < saved.size() && i < rows->size(); ++i) {
            AffixRow& row = (*rows)[i];
            row.family->addItem("saved", saved[i].value("family", 0LL));   // placeholder so the refresh keeps it
            row.family->setCurrentIndex(row.family->count() - 1);
        }
    }
    refreshAffixChoices();
    loading_ = true;
    for (auto [rows, key] : {std::pair{&prefixes_, "prefixes"}, std::pair{&suffixes_, "suffixes"}}) {
        const auto& saved = c.value(key, nlohmann::json::array());
        for (std::size_t i = 0; i < saved.size() && i < rows->size(); ++i) {
            AffixRow& row = (*rows)[i];
            row.tier->setCurrentIndex(std::max(0, row.tier->findData(qs(saved[i].value("tier", "")))));
            row.upgrade->setCurrentIndex(saved[i].value("upgrade", 0));
        }
    }
    loading_ = false;
    refreshAffixChoices();
    for (auto [rows, key] : {std::pair{&prefixes_, "prefixes"}, std::pair{&suffixes_, "suffixes"}}) {
        const auto& saved = c.value(key, nlohmann::json::array());
        for (std::size_t i = 0; i < saved.size() && i < rows->size(); ++i)
            (*rows)[i].roll->setText((*rows)[i].roll->text(), toValues(saved[i]["values"]));
    }
    if (c.contains("blending")) {
        blending_->setCurrentIndex(std::max(0, blending_->findData(qs(c["blending"].value("text", "")))));
        blendingRoll_->setText(blendingRoll_->text(), toValues(c["blending"]["values"]));
    }
    if (c.contains("tower")) {
        tower_->setCurrentIndex(std::max(0, tower_->findData(qs(c["tower"].value("text", "")))));
        towerRoll_->setText(towerRoll_->text(), toValues(c["tower"]["values"]));
    }
    if (c.contains("organ")) {
        organLegendary_->setCurrentIndex(std::max(0, organLegendary_->findData(qs(c["organ"].value("legendary", "")))));
        const auto& lines = c["organ"]["lines"];
        for (std::size_t i = 0; i < 2 && i < lines.size(); ++i) {
            loading_ = true;
            organCorroded_[i]->setChecked(lines[i].value("corroded", false));
            // Older items have no slot: the first free prefix slots (the owner's Vorax chest has them so), then the
            // suffixes. Set it in the Crafter where the game shows otherwise.
            QString slot;
            if (lines[i].contains("side")) {
                slot = QString("%1:%2").arg(qs(lines[i].value("side", "prefix"))).arg(lines[i].value("at", 0));
            } else {
                int prefixes = 0;
                for (const AffixRow& row : prefixes_) prefixes += row.family->currentIndex() > 0;
                const int earlierPrefixGrafts = i > 0 && organSlot_[0]->currentData().toString().startsWith("prefix") ? 1 : 0;
                slot = prefixes + earlierPrefixGrafts < 3 ? QString("prefix:%1").arg(earlierPrefixGrafts)
                                                          : QString("suffix:%1").arg(i > 0 && !earlierPrefixGrafts ? 1 : 0);
            }
            organSlot_[i]->setCurrentIndex(std::max(0, organSlot_[i]->findData(slot)));
            loading_ = false;
            organLine_[i]->setCurrentIndex(std::max(0, organLine_[i]->findData(qs(lines[i].value("text", "")))));
            organRoll_[i]->setText(organRoll_[i]->text(), toValues(lines[i]["values"]));
        }
    }
    updateSummary();
}

nlohmann::json CraftDialog::item() const {
    nlohmann::json out = item_;
    out["slot"] = ss(slot_);
    out["craft"] = craftJson();
    nlohmann::json lines = nlohmann::json::array();
    for (const QString& l : resolvedLines()) lines.push_back(ss(l));
    out["lines"] = lines;
    if (kind_->currentIndex() == 2) out["name"] = ss(legendary_->itemText(legendary_->currentIndex()));
    else if (kind_->currentIndex() == 1) out["name"] = ss(type_->currentText());
    else out["name"] = ss(base_->currentData().toString());
    return out;
}
