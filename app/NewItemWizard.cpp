#include "NewItemWizard.h"
#include "GameImages.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string ss(const QString& s) { return s.toStdString(); }

// What each base type's main stat gives (owner): STR Armor, DEX Evasion, INT Energy Shield.
QString typeLabel(const std::string& type) {
    const QString t = qs(type);
    if (t.startsWith("STR ")) return t + "  ·  Armor";
    if (t.startsWith("DEX ")) return t + "  ·  Evasion";
    if (t.startsWith("INT ")) return t + "  ·  Energy Shield";
    return t;
}

const QString kVorax = "Vorax Limb";

QLabel* heading(const QString& text) {
    auto* l = new QLabel(text);
    QFont f = l->font();
    f.setBold(true);
    l->setFont(f);
    return l;
}

} // namespace

NewItemWizard::NewItemWizard(const CraftData& data, CardFor cardFor, QWidget* parent)
    : QDialog(parent), data_(data), cardFor_(std::move(cardFor)) {
    setWindowTitle("New item");
    resize(980, 640);
    // Helmet to Weapon in two rows, each with a well-known rare base's picture (owner, 2026-10-31). One-handed
    // weapons go in either hand and shields only in the off hand, so the slots are Shield and Weapon, not hands.
    slots_ = {{"Helmet", "Helmet", "Long Night Sorcerer's Mask", "Head"},
              {"Chest", "Chest", "Long Night Sorcerer's Robe", "Chest"},
              {"Gloves", "Gloves", "Long Night Sorcerer's Wristband", "Hands"},
              {"Boots", "Boots", "Long Night Sorcerer's Boots", "Legs"},
              {"Belt", "Belt", "Elder Sage Girdle", "Waist"},
              {"Necklace", "Amulet", "Sacrificer's Necklace", "Neck"},
              // The Aberrant Digits limb is a minion ring: it goes with the Spirit Rings (owner, 2026-10-31).
              {"Ring", "Ring", "Eternal Gloom Darkness Ring", "Digits", 1},
              {"Spirit Ring", "Ring", "Essence Spirit Ring", "Digits", 2},
              {"Shield", "Off Hand", "Ninth Apostle's Magic Shield", ""},
              {"Weapon", "Main Hand", "Shadowless Swordsman's Blade", ""}};

    auto* outer = new QVBoxLayout(this);
    pages_ = new QStackedWidget;
    outer->addWidget(pages_, 1);
    popup_ = new ItemCardPopup(this);
    popup_->setDetails(true);
    popup_->hide();

    // Page 1: the slots, grey (uncrafted).
    auto* slotPage = new QWidget;
    auto* slotLayout = new QVBoxLayout(slotPage);
    slotLayout->addWidget(heading("Which slot is the item for?"));
    auto* grid = new QGridLayout;
    grid->setSpacing(14);
    for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
        auto* cell = new QVBoxLayout;
        auto* tile = new ItemTile;
        tile->setDraggable(false);   // nothing to drop it on here
        tile->setItem(i + 1, "base", gearImage(ss(slots_[i].picture)), slots_[i].label);
        tile->setToolTip(slots_[i].label);
        connect(tile, &ItemTile::clicked, this, [this, i] { showSlot(i); });
        cell->addWidget(tile, 0, Qt::AlignHCenter);
        auto* name = new QLabel(slots_[i].label);
        name->setAlignment(Qt::AlignHCenter);
        cell->addWidget(name);
        grid->addLayout(cell, i / 5, i % 5);
    }
    slotLayout->addLayout(grid);
    slotLayout->addStretch();
    pages_->addWidget(slotPage);

    // Page 2: base type (and hand for weapons), rarity, then the items that fit.
    auto* pickPage = new QWidget;
    auto* pick = new QHBoxLayout(pickPage);
    auto* left = new QVBoxLayout;
    slotTitle_ = heading("");
    left->addWidget(slotTitle_);
    hands_ = new QListWidget;
    hands_->addItems({"One-Handed", "Two-Handed"});
    hands_->setMaximumHeight(52);
    left->addWidget(hands_);
    search_ = new QLineEdit;
    search_->setPlaceholderText("Search base types");
    search_->setClearButtonEnabled(true);
    left->addWidget(search_);
    types_ = new QListWidget;
    left->addWidget(types_, 1);
    rarityLabel_ = heading("Rarity");
    left->addWidget(rarityLabel_);
    rarities_ = new QListWidget;
    rarities_->addItems({"Rare", "Legendary"});
    rarities_->setMaximumHeight(52);
    left->addWidget(rarities_);
    auto* leftBox = new QWidget;
    leftBox->setLayout(left);
    leftBox->setFixedWidth(280);
    pick->addWidget(leftBox);
    auto* right = new QVBoxLayout;
    itemsTitle_ = heading("");
    right->addWidget(itemsTitle_);
    itemSearch_ = new QLineEdit;
    itemSearch_->setPlaceholderText("Search items by name or affix");
    itemSearch_->setClearButtonEnabled(true);
    right->addWidget(itemSearch_);
    items_ = new TileGrid;
    auto* scroll = new QScrollArea;
    scroll->setWidget(items_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    right->addWidget(scroll, 1);
    pick->addLayout(right, 1);
    pages_->addWidget(pickPage);

    auto* buttons = new QHBoxLayout;
    back_ = new QPushButton("Back");
    next_ = new QPushButton("Next: craft it");
    auto* cancel = new QPushButton("Cancel");
    buttons->addWidget(back_);
    buttons->addStretch();
    buttons->addWidget(next_);
    buttons->addWidget(cancel);
    outer->addLayout(buttons);
    next_->setDefault(true);
    connect(back_, &QPushButton::clicked, this, [this] {
        popup_->hide();
        pages_->setCurrentIndex(0);
        back_->setEnabled(false);
        next_->setEnabled(false);
    });
    connect(next_, &QPushButton::clicked, this, [this] {
        if (selected_ >= 0) accept();
    });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(hands_, &QListWidget::currentRowChanged, this, [this] { fillTypes(); });
    connect(search_, &QLineEdit::textChanged, this, [this] { fillTypes(); });
    connect(types_, &QListWidget::currentRowChanged, this, [this] {
        const bool vorax = types_->currentItem() && types_->currentItem()->data(Qt::UserRole).toString() == kVorax;
        // A Vorax limb has no rarity choice: its limbs show straight away.
        rarityLabel_->setVisible(types_->currentItem() && !vorax);
        rarities_->setVisible(types_->currentItem() && !vorax);
        fillItems();
    });
    connect(rarities_, &QListWidget::currentRowChanged, this, [this] { fillItems(); });
    connect(itemSearch_, &QLineEdit::textChanged, this, [this] { fillItems(); });
    back_->setEnabled(false);
    next_->setEnabled(false);
}

bool NewItemWizard::twoHanded(const std::string& type) const {
    for (const auto& b : data_.gearTypes[type].value("bases", nlohmann::json::array()))
        if (qs(b.value("category", "")).contains("two", Qt::CaseInsensitive)) return true;
    return false;
}

bool NewItemWizard::typeFits(const std::string& type) const {
    const Slot& s = slots_[slot_];
    const QString t = qs(type);
    if (s.label == "Weapon") {
        const bool armour = t.endsWith("Helmet") || t.endsWith("Chest Armor") || t.endsWith("Gloves") || t.endsWith("Boots") ||
                            t.endsWith("Shield") || t == "Belt" || t == "Necklace" || t.endsWith("Ring");
        return !armour;
    }
    if (s.label == "Helmet") return t.endsWith("Helmet");
    if (s.label == "Chest") return t.endsWith("Chest Armor");
    if (s.label == "Gloves") return t.endsWith("Gloves");
    if (s.label == "Boots") return t.endsWith("Boots");
    if (s.label == "Shield") return t.endsWith("Shield");
    if (s.label == "Belt") return t == "Belt";
    if (s.label == "Necklace") return t == "Necklace";
    if (s.label == "Ring") return t == "Ring";
    if (s.label == "Spirit Ring") return t == "Spirit Ring";
    return false;
}

void NewItemWizard::showSlot(int index) {
    slot_ = index;
    popup_->hide();
    const bool weapon = slots_[index].label == "Weapon";
    slotTitle_->setText(slots_[index].label + ": base type");
    hands_->setVisible(weapon);
    hands_->setCurrentRow(-1);
    search_->clear();
    itemSearch_->clear();
    fillTypes();
    pages_->setCurrentIndex(1);
    back_->setEnabled(true);
}

void NewItemWizard::fillTypes() {
    if (slot_ < 0) return;
    const QString before = types_->currentItem() ? types_->currentItem()->data(Qt::UserRole).toString() : QString();
    const QSignalBlocker quiet(types_);
    types_->clear();
    const QString hand = hands_->currentItem() ? hands_->currentItem()->text() : QString();
    const QString filter = search_->text().trimmed();
    auto add = [&](const QString& label, const QString& type) {
        if (!filter.isEmpty() && !label.contains(filter, Qt::CaseInsensitive)) return;
        auto* row = new QListWidgetItem(label, types_);
        row->setData(Qt::UserRole, type);
    };
    // STR, DEX, INT as the game lists them; other types (weapons) by name.
    std::vector<std::string> types;
    for (auto it = data_.gearTypes.begin(); it != data_.gearTypes.end(); ++it) {
        if (it.key().starts_with("_") || !typeFits(it.key())) continue;
        if (!hand.isEmpty() && twoHanded(it.key()) != (hand == "Two-Handed")) continue;
        types.push_back(it.key());
    }
    auto rank = [](const std::string& t) { return t.starts_with("STR ") ? 0 : t.starts_with("DEX ") ? 1 : t.starts_with("INT ") ? 2 : 3; };
    std::stable_sort(types.begin(), types.end(), [&](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
    for (const std::string& t : types) add(typeLabel(t), qs(t));
    if (!slots_[slot_].vorax.isEmpty()) add(kVorax + "  ·  Vorax crafting", kVorax);
    for (int i = 0; i < types_->count(); ++i)
        if (types_->item(i)->data(Qt::UserRole).toString() == before) types_->setCurrentRow(i);
    const bool vorax = before == kVorax && types_->currentItem();
    rarityLabel_->setVisible(types_->currentItem() && !vorax);
    rarities_->setVisible(types_->currentItem() && !vorax);
    fillItems();
}

void NewItemWizard::fillItems() {
    popup_->hide();
    choices_.clear();
    selected_ = -1;
    next_->setEnabled(false);
    const Slot& s = slot_ >= 0 ? slots_[slot_] : Slot{};
    const QString type = types_->currentItem() ? types_->currentItem()->data(Qt::UserRole).toString() : QString();
    const QString rarity = rarities_->currentItem() ? rarities_->currentItem()->text() : QString();
    QString title;
    if (type == kVorax) {
        // Every limb for this body part: "Vorax Limb: Legs" and "Vorax Aberrant Limb: Legs".
        for (auto it = data_.vorax.begin(); it != data_.vorax.end(); ++it)
            if (qs(it.key()).endsWith(": " + s.vorax) &&
                (s.aberrant == 0 || qs(it.key()).contains("Aberrant") == (s.aberrant == 2)))
                choices_.push_back({qs(it.key()), {{"slot", ss(s.craftSlot)}, {"name", it.key()},
                                                   {"craft", {{"kind", "vorax"}, {"type", it.key()}}}}});
        std::stable_sort(choices_.begin(), choices_.end(), [](const Choice& a, const Choice& b) {
            return !a.name.contains("Aberrant") && b.name.contains("Aberrant");   // the plain limb first
        });
        title = "Vorax limbs";
    } else if (!type.isEmpty() && rarity == "Rare") {
        // The type's bases, highest level first.
        std::vector<nlohmann::json> bases;
        for (const auto& b : data_.gearTypes[ss(type)].value("bases", nlohmann::json::array())) bases.push_back(b);
        std::stable_sort(bases.begin(), bases.end(),
                         [](const nlohmann::json& a, const nlohmann::json& b) { return a.value("level", 0) > b.value("level", 0); });
        for (const auto& b : bases) {
            const std::string name = b.value("name", "");
            choices_.push_back({qs(name), {{"slot", ss(s.craftSlot)}, {"name", name},
                                           {"craft", {{"kind", "crafted"}, {"type", ss(type)}, {"base", name}, {"ilvl", 100}}}},
                                qs(name + " " + b.value("lines", nlohmann::json::array()).dump())});
        }
        title = type + ": rare bases";
    } else if (!type.isEmpty() && rarity == "Legendary") {
        const auto& slugs = data_.gearTypes[ss(type)].value("legendaries", nlohmann::json::array());
        for (auto it = data_.legendaries.begin(); it != data_.legendaries.end(); ++it) {
            if (!it->is_object() || std::find(slugs.begin(), slugs.end(), it->value("slug", "")) == slugs.end()) continue;
            choices_.push_back({qs(it.key()), {{"slot", ss(s.craftSlot)}, {"name", it.key()},
                                               {"craft", {{"kind", "legendary"}, {"legendary", {{"name", it.key()}}}}}},
                                qs(it.key() + " " + it->value("variants", nlohmann::json::object()).dump())});
        }
        title = type + ": legendaries";
    }
    // The search box keeps the items whose name or lines hold every word typed.
    const QStringList words = itemSearch_->text().split(' ', Qt::SkipEmptyParts);
    std::erase_if(choices_, [&](const Choice& c) {
        const QString text = c.text.isEmpty() ? c.name : c.text;
        return std::any_of(words.begin(), words.end(), [&](const QString& w) { return !text.contains(w, Qt::CaseInsensitive); });
    });
    itemSearch_->setVisible(!title.isEmpty());
    if (!title.isEmpty())
        title += QString(" (%1) — hover for the card, double-click or Next to craft").arg(choices_.size());
    else if (!type.isEmpty())
        title = "Pick a rarity";
    else
        title = "Pick a base type";
    itemsTitle_->setText(title);

    std::vector<ItemTile*> tiles;
    for (int i = 0; i < static_cast<int>(choices_.size()); ++i) {
        const Choice& c = choices_[i];
        const std::string kind = c.item["craft"].value("kind", "");
        auto* tile = new ItemTile;
        tile->setDraggable(false);   // nothing to drop it on here
        // Rare bases are grey (uncrafted); legendaries and limbs keep their colours.
        static const std::vector<std::string> ultimate = {"Pantheon's Elegy", "Eternity", "Lone Walker's Boots"};
        const QString colour = kind == "vorax"       ? "vorax"
                               : kind == "crafted"   ? "base"
                               : std::find(ultimate.begin(), ultimate.end(), ss(c.name)) != ultimate.end() ? "ultimate"
                                                                                                          : "legendary";
        tile->setItem(i + 1, colour, gearImage(ss(c.name)), c.name);
        tile->setToolTip(c.name);
        connect(tile, &ItemTile::clicked, this, [this, i] { select(i); });
        connect(tile, &ItemTile::doubleClicked, this, [this, i] {
            select(i);
            accept();
        });
        connect(tile, &ItemTile::hovered, this, [this, i, tile] {
            ItemCard card = cardFor_(choices_[i].item);
            if (choices_[i].item["craft"].value("kind", "") == "crafted") card.rarity = "base";
            popup_->showCard(card, QRect(tile->mapToGlobal(QPoint(0, 0)), tile->size()));
        });
        connect(tile, &ItemTile::left, popup_, &QWidget::hide);
        tiles.push_back(tile);
    }
    items_->setTiles(tiles);
}

void NewItemWizard::select(int index) {
    selected_ = index;
    for (int i = 0; i < static_cast<int>(items_->tiles().size()); ++i) items_->tiles()[i]->setSelected(i == index);
    next_->setEnabled(index >= 0);
}

nlohmann::json NewItemWizard::item() const {
    return selected_ >= 0 && selected_ < static_cast<int>(choices_.size()) ? choices_[selected_].item : nlohmann::json();
}

QString NewItemWizard::craftSlot() const { return slot_ >= 0 ? slots_[slot_].craftSlot : QString(); }

QStringList NewItemWizard::slotNames() const {
    QStringList out;
    for (const Slot& s : slots_) out << s.label;
    return out;
}

bool NewItemWizard::chooseSlot(const QString& label) {
    for (int i = 0; i < static_cast<int>(slots_.size()); ++i)
        if (slots_[i].label == label) {
            showSlot(i);
            return true;
        }
    return false;
}

QStringList NewItemWizard::typeNames() const {
    QStringList out;
    for (int i = 0; i < types_->count(); ++i) out << types_->item(i)->data(Qt::UserRole).toString();
    return out;
}

bool NewItemWizard::chooseHand(const QString& hand) {
    const auto found = hands_->findItems(hand, Qt::MatchExactly);
    if (found.isEmpty()) return false;
    hands_->setCurrentItem(found.first());
    return true;
}

bool NewItemWizard::chooseType(const QString& type) {
    for (int i = 0; i < types_->count(); ++i)
        if (types_->item(i)->data(Qt::UserRole).toString() == type) {
            types_->setCurrentRow(i);
            return true;
        }
    return false;
}

bool NewItemWizard::chooseRarity(const QString& rarity) {
    const auto found = rarities_->findItems(rarity, Qt::MatchExactly);
    if (found.isEmpty()) return false;
    rarities_->setCurrentItem(found.first());
    return true;
}

QStringList NewItemWizard::itemNames() const {
    QStringList out;
    for (const Choice& c : choices_) out << c.name;
    return out;
}

void NewItemWizard::searchItems(const QString& text) { itemSearch_->setText(text); }

bool NewItemWizard::chooseItem(const QString& name) {
    for (int i = 0; i < static_cast<int>(choices_.size()); ++i)
        if (choices_[i].name == name) {
            select(i);
            return true;
        }
    return false;
}

QWidget* NewItemWizard::page() const { return pages_->currentWidget(); }
