#pragma once

#include "CraftDialog.h"
#include "GearView.h"

#include <QDialog>

#include <functional>
#include <vector>

#include <nlohmann/json.hpp>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QStackedWidget;

// The Gear tab's "New item..." wizard (owner, 2026-10-31): pick a slot from the game's uncrafted pictures, then the
// base type (STR/DEX/INT, a Vorax Limb; weapons also one- or two-handed) and the rarity (Rare or Legendary), then an
// item from those that fit, with its hover card. Next hands the item to the Crafter.
class NewItemWizard : public QDialog {
    Q_OBJECT

public:
    using CardFor = std::function<ItemCard(const nlohmann::json& item)>;
    NewItemWizard(const CraftData& data, CardFor cardFor, QWidget* parent = nullptr);

    // The chosen item, ready for the Crafter: {"slot", "name", "craft": {kind, type, base | legendary}}.
    nlohmann::json item() const;
    QString craftSlot() const;   // the Crafter's slot: "Helmet", "Amulet", "Ring", "Off Hand", "Main Hand", ...

    // The same steps as clicking (self-test and screenshots).
    QStringList slotNames() const;
    bool chooseSlot(const QString& label);
    QStringList typeNames() const;   // the base types the list shows now
    bool chooseHand(const QString& hand);   // weapons: "One-Handed" or "Two-Handed"
    bool chooseType(const QString& type);
    bool chooseRarity(const QString& rarity);   // "Rare" or "Legendary"
    QStringList itemNames() const;   // the items the grid shows (after the search box's filter)
    void searchItems(const QString& text);
    bool chooseItem(const QString& name);
    QWidget* page() const;   // the page showing now

private:
    struct Slot {
        QString label;       // "Helmet", "Spirit Ring", "Weapon"
        QString craftSlot;   // the Crafter's slot
        QString picture;     // a well-known rare base of the slot
        QString vorax;       // the Vorax limbs' body part ("Head"); empty when there is none
        int aberrant = 0;    // which Digits limbs: 0 both, 1 the plain one only (Ring), 2 the Aberrant one only (Spirit Ring)
    };
    struct Choice {
        QString name;
        nlohmann::json item;
        QString text;   // its name and lines, for the search box
    };

    void showSlot(int index);
    void fillTypes();
    void fillItems();
    void select(int index);
    bool typeFits(const std::string& type) const;
    bool twoHanded(const std::string& type) const;

    const CraftData& data_;
    CardFor cardFor_;
    std::vector<Slot> slots_;
    int slot_ = -1;
    std::vector<Choice> choices_;
    int selected_ = -1;

    QStackedWidget* pages_;
    QLabel* slotTitle_;
    QListWidget* hands_;
    QLineEdit* search_;
    QListWidget* types_;
    QLabel* rarityLabel_;
    QListWidget* rarities_;
    QLabel* itemsTitle_;
    QLineEdit* itemSearch_;
    TileGrid* items_;
    ItemCardPopup* popup_;
    QPushButton* back_;
    QPushButton* next_;
};
