#pragma once

#include <QDialog>
#include <QString>

#include <functional>
#include <vector>

#include <nlohmann/json.hpp>

#include "GearView.h"

class BoardSlot;
class PickRow;
class TierBar;
class QCheckBox;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QTabBar;
class DpsStrip;
class CraftUndo;
class QComboBox;
class QFormLayout;
class QGroupBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QVBoxLayout;

// Game data the crafter draws from (data/json): gear_types.json, vorax.json, crafting.json, legendaries.json.
// Adds legendary_tiers.json's lower tiers to legendaries.json's fixed lines, as each line's "lower" (tier 2, 3 texts).
void addLegendaryTiers(nlohmann::json& legendaries, const nlohmann::json& tiers);
// A legendary line's text at a tier: 0 its corroded text, 1 its normal one, 2 and 3 its lower ones ("lower"); the
// normal text when the line has no such tier.
std::string legendaryLineText(const nlohmann::json& line, int tier);
// Adds affix_tiers.json's rows (tools/scraper/affix_tiers.py: tli-dps-calc's tiers of crafted affixes that tlidb lacks, e.g.
// a Scepter's Intelligence T8-T12) to gear_types.json's prefixes and suffixes, by gear type. Rows with "crafted": false
// (the tiers past T7) stay off the crafting board's ranges and Tier: list.
void addAffixTiers(nlohmann::json& gearTypes, const nlohmann::json& tiers);

struct CraftData {
    nlohmann::json gearTypes;
    nlohmann::json vorax;
    nlohmann::json crafting;
    nlohmann::json legendaries;
    nlohmann::json prisms;   // prisms.json: Ethereal Prism pools
    nlohmann::json slates;   // slates.json: Divinity Slate talent pools
    nlohmann::json pactspirits;   // pactspirits.json: Pactspirit levels and nodes
    nlohmann::json fates;         // fates.json: Micro/Medium Fates, Kismets, Dual Kismets
    nlohmann::json followers;     // {"letters": followers.json, "mods": follower_mods.json (Tartarus skill pools)}
    nlohmann::json itemIds;       // item_ids.json: the game's item ids (scraper `ids`), for importing gear from the game log
};

// One modifier text with rolled ranges, "+(154–220) Max Life", and a value chosen for each range.
class RollEditor : public QWidget {
    Q_OBJECT

public:
    explicit RollEditor(QWidget* parent = nullptr);
    void setText(const QString& text, const std::vector<double>& values = {});
    QString text() const { return text_; }
    std::vector<double> values() const { return values_; }
    QString resolved() const;   // the text with each range replaced by its value
    QString ranged() const;     // each range as the game's Details view shows it: "+52(43-60) Intelligence"
    // What the line under the sliders shows, when it is not the resolved text (the Hero tab's base trait slot shows
    // its reduced value); refreshPreview() redraws it when what it depends on changes.
    void setPreviewFormat(std::function<QString(const QString& text, const std::vector<double>& values)> format) {
        format_ = std::move(format);
        refreshPreview();
    }
    void refreshPreview();

signals:
    void changed();

private:
    QString text_;
    std::vector<double> values_;
    QGridLayout* grid_;
    QLabel* preview_;
    std::function<QString(const QString&, const std::vector<double>&)> format_;
};

// Builds one item the way the game does: a gear type and base, item level, up to 3 prefixes and 3
// suffixes from that type's pools (tier limited by item level, at most 2 Advanced and 2 Ultimate),
// base affixes, corrosion, Blending (belts), TOWER Sequence (weapons) and organ grafts (Vorax limbs);
// or a legendary with each rolled value set. The item keeps a "craft" block so it can be edited again,
// and "lines" with the resolved modifier text the engine reads.
class CraftDialog : public QDialog {
    Q_OBJECT

public:
    CraftDialog(const CraftData& data, const QString& slot, nlohmann::json item, QWidget* parent = nullptr);
    nlohmann::json item() const;

    // The DPS strip under the board: the build's DPS with the item as edited worn in `slot`, against the build as it is,
    // updated as the item changes (debounced, worked out on a worker thread). Without one (the self-check's standalone
    // dialogs) the strip is not shown.
    struct DpsPreview {
        QString slot;          // "Ring 2"
        QString wornLabel;     // what the build has there now: "Worn now: Malign Embrace", "Ring 2 empty"
        nlohmann::json base;   // the build as it is
        std::function<nlohmann::json(const nlohmann::json& item)> with;   // the build with `item` in `slot` (window's thread)
        std::function<double(const nlohmann::json& build)> dps;           // the main window's DPS (worker threads)
    };
    void setDpsPreview(DpsPreview preview);
    struct DpsShown {
        bool visible = false;
        bool pending = true;   // a figure is still being worked out
        double base = 0.0, now = 0.0;
        QString text;          // the strip's text, as shown
    };
    DpsShown dpsShown() const;
    // The window's own Undo / Redo (Ctrl+Z, Ctrl+Y): each edit one step, apart from the main window's history.
    CraftUndo* undoHistory() const { return undo_; }

    // The item's lines as its in-game card groups them, in the order of item()["lines"]: one row per modifier (a
    // "a | b" modifier is one row of two lines). kind: "base" (the base type's own lines), "implicit" (a legendary's),
    // "base_affix", "affix" (a prefix or suffix, with its tier after corrosion upgrades: -1 is "0+"), "blending",
    // "tower", "organ" (a Vorax limb's graft, "Silent Avowal:Absolve My Sin"), "legendary", "choice", "mutation", "aember".
    struct CardRow {
        QString text;
        QString kind;
        int tier = 0;
        bool corroded = false;
        QString ranged;        // the text with each roll's range after its value (the card's Details view)
        bool suffix = false;   // an "affix" row that is a suffix (else a prefix)
    };
    std::vector<CardRow> cardRows() const;
    QString gearTypeName() const;   // "INT Helmet", "Necklace", "Vorax Limb: Chest"
    int requiredLevel() const;      // the base's level requirement; 0 when tlidb has none (legendaries, Vorax)

    // The crafting board's slots: 0-2 the prefixes, 3-5 the suffixes. A slot's possible affixes as the game's list
    // shows them (all three libraries), with the range up to the highest craftable tier and why one is greyed.
    struct Possible {
        long long family = 0;
        QString text;      // "+(28-180) Max Mana"
        QString library;   // "Basic", "Advanced", "Ultimate"
        QString highest;   // "T1"
        bool enabled = true;
        QString why;       // "The same type of affix already exists", "Unlocks at Item Lv. 100", ...
    };
    // With a tier ("3"), each affix at that tier (the board's "Tier:"); without, the game's own list.
    std::vector<Possible> possibleAffixes(int slot, const std::string& tier = {}) const;
    // As picking it in the list (0 empties the slot), at `tier` when it has it, else the best craftable one.
    bool setAffix(int slot, long long family, const std::string& tier = {});
    void selectSlot(int slot);                   // 0-5 affixes, 6 the TOWER Sequence, 7 the Blending, 8-9 base affixes
    QString slotText(int slot) const;            // the slot's line, or "Empty affix"
    QStringList pickerLines() const;             // the picker's rows as shown now
    void pickLine(const QString& start);         // as clicking the picker row that starts so
    void setPickerTab(int index);
    // A legendary's board: its lines in the game's order (the buttons' text), and picking one to edit.
    QStringList legendaryBoardLines() const;
    void selectLegendaryLine(int index);
    // A Vorax limb's Organ Grafts tab: its graftable legendaries (the search applied), and choosing one to see its lines.
    QStringList organNames() const;
    void chooseOrgan(const QString& legendary);
    void searchOrgans(const QString& text);
    // Hovering the item's picture shows its card in the Details view, made by this (the Gear tab's cardForItem).
    void setCardMaker(std::function<ItemCard(const nlohmann::json&)> maker) { cardMaker_ = std::move(maker); }
    void showPreview();   // as hovering the picture
    ItemCardPopup* preview() const { return previewPopup_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct AffixRow {
        QComboBox* family;
        QComboBox* tier;
        QComboBox* upgrade;   // corrosion upgrade: 0, +1 or +2 tiers
        RollEditor* roll;
        QLabel* label;
    };

    const nlohmann::json* typeData() const;
    void fillCorrosion();
    void fillTypes();
    void typeChanged();
    void refreshAffixChoices();
    void refreshTiers(AffixRow& row);
    void updateRoll(AffixRow& row);
    void addBaseAffix(const QString& text, const std::vector<double>& values = {});
    void fillOrganLegendaries();
    void fillOrganLines();
    void fillOrganLine(int i);
    void fillLegendaryLines(const nlohmann::json& saved = {});
    void refreshLegendaryCorrosion();
    const nlohmann::json* legendaryData(const std::string& name) const;
    QString legendaryGearType(const std::string& name) const;
    QString organText(int i) const;
    void updateSummary();
    void loadCraft(const nlohmann::json& craft);
    nlohmann::json craftJson(bool keepEmptyRows = false) const;
    QStringList resolvedLines() const;

    const CraftData& data_;
    QString slot_;
    nlohmann::json item_;
    bool loading_ = false;

    QComboBox* kind_;
    QComboBox* type_;
    QComboBox* base_;
    QComboBox* ilvl_;
    QComboBox* corrosion_;
    QComboBox* blending_;
    QComboBox* tower_;
    QComboBox* legendary_;
    QWidget* legendaryMutationBox_;
    QComboBox* legendaryMutation_;
    RollEditor* legendaryMutationRoll_;
    // Made from First Aember: up to 4 Aember (Corrosion) Base affixes kept through its Desecration.
    QWidget* legendaryAemberBox_;
    std::vector<QComboBox*> aemberPick_;
    std::vector<RollEditor*> aemberRoll_;
    bool aemberAllowed() const;   // the legendary is a Matchless Legendary Glove (not First Aember itself)
    bool hasAemberBase() const;
    QVBoxLayout* body_;
    QWidget* affixPage_;
    QGroupBox* extraBox_;      // Blending and TOWER Sequence, under either page
    QFormLayout* extraForm_;
    QWidget* legendaryPage_;
    QVBoxLayout* legendaryLines_;
    QWidget* organPage_;
    QComboBox* organLegendary_;   // both grafted lines come from this one legendary
    QComboBox* organLine_[2];
    QCheckBox* organCorroded_[2];
    RollEditor* organRoll_[2];
    // The affix slot each graft rolled on ("prefix:0" ... "suffix:2"); the card shows it there (owner, 2026-10-31).
    QComboBox* organSlot_[2];
    QLabel* summary_;
    std::vector<AffixRow> prefixes_;
    std::vector<AffixRow> suffixes_;
    std::vector<RollEditor*> baseAffixes_;
    std::vector<RollEditor*> legendaryImplicit_;
    std::vector<RollEditor*> legendaryRolls_;
    std::vector<QCheckBox*> legendaryCorroded_;
    // Per line, its tier picker (Tier 1 the normal line, 2 and 3 the lower ones; legendary_tiers.json), null when the
    // line has no lower tiers.
    std::vector<QComboBox*> legendaryTier_;
    int legendaryTier(std::size_t i) const;   // 1 unless a lower tier is picked
    nlohmann::json legendaryLineData_ = nlohmann::json::array();   // {text, corroded, lower} per line
    // "<You have a random ...>" lines: one pick per group from its list (and its Corroded list), with rolls.
    struct ChoiceRow {
        std::string group;
        QComboBox* pick;
        RollEditor* roll;
        QCheckBox* corroded;
        bool canCorrode;   // the group has a Corroded list
        int at = 0;        // fixed lines above it (legendaries.json random_at, the game's order)
        QListWidget* list = nullptr;   // the group's options beside the line; picking one sets `pick`
    };
    std::vector<ChoiceRow> legendaryChoices_;
    // An option one random line holds cannot roll on another (owner, 2026-11-11: Pantheon's Elegy's Dirges).
    void refreshChoiceDuplicates();
    void addLegendaryChoice(const nlohmann::json& legendary, const std::string& group, const nlohmann::json& saved);
    // One fixed line's row: its roll, Corroded and, for a line with lower tiers, its tier; saved: {corroded, tier, values}.
    void addLegendaryLine(const nlohmann::json& line, const nlohmann::json& saved);
    // The crafting board (crafted gear and Vorax limbs).
    AffixRow& rowAt(int slot);
    const AffixRow& rowAt(int slot) const;
    void refreshBoard();
    void refreshHeader();
    void placeExtraRolls();
    std::vector<std::string> boardTiers(int slot) const;
    BoardSlot* slotButtons_[10] = {};   // 0-5 the affixes, 6 the TOWER Sequence, 7 the Blending, 8-9 the base affixes
    QVBoxLayout* baseRollPage_[2] = {};   // the base affixes' rolls, on detail pages 8 and 9
    void placeBaseRolls();
    int baseAffixTier(const QString& text, bool* corroded = nullptr) const;   // tlidb's tier; a Corrosion Base is corroded
    int maxBaseAffixes() const;
    QLabel* baseHead_ = nullptr;
    QWidget* detailBox_ = nullptr;
    std::function<ItemCard(const nlohmann::json&)> cardMaker_;
    ItemCardPopup* previewPopup_ = nullptr;
    QLabel* sideHead_[2] = {};
    QLabel* sequenceHead_ = nullptr;
    QLabel* blendHead_ = nullptr;
    QTabBar* libraryTabs_ = nullptr;
    QLabel* boardHint_ = nullptr;
    TierBar* tierBar_ = nullptr;
    QScrollArea* pickArea_ = nullptr;
    QVBoxLayout* pickLayout_ = nullptr;
    QLabel* boardWarning_ = nullptr;
    QPushButton* emptySlot_ = nullptr;
    QStackedWidget* slotDetail_ = nullptr;
    QVBoxLayout* towerRollBoard_ = nullptr;   // where the Sequence's and the blend's rolls go: on the board ...
    QVBoxLayout* blendRollBoard_ = nullptr;
    QVBoxLayout* towerRollHome_ = nullptr;    // ... or in the legendary's box
    QVBoxLayout* blendRollHome_ = nullptr;
    QLabel* itemPicture_ = nullptr;
    QLabel* itemName_ = nullptr;
    QLabel* itemInfo_ = nullptr;
    int boardSlot_ = 0;
    int boardMode_ = -1;    // the picker's tabs: 0 affixes (4 with Organ Grafts), 1 Sequences, 2 blends, 3 base affixes
    // Organ grafts on the board.
    int graftAt(int slot) const;   // the graft (0, 1) on affix slot 0-5, or -1
    void graftLine(int slot, const QString& legendary, const QString& line);
    void refreshOrganGrid();
    void reflowGrafts();
    QWidget* organChooser_ = nullptr;
    QLineEdit* organSearch_ = nullptr;
    TileGrid* organGrid_ = nullptr;
    QLabel* organNote_ = nullptr;
    QString organChoice_;     // the legendary shown in the Organ Grafts tab before a line is grafted
    QString organGridKey_;    // what the grid shows now (rebuilt only when it changes)
    int pendingTab_ = -1;   // the tab a newly selected slot opens on
    bool tabsUpdating_ = false;
    std::string tierChoice_;   // "Tier:" ("1")
    // The legendary board: one button per line, each showing that line's editor alone.
    void buildLegendaryBoard();
    void refreshLegendaryBoard();
    QVBoxLayout* legendarySlotsLayout_ = nullptr;
    QFormLayout* headForm_ = nullptr;   // Item, Gear type, Base, Item level, Corrosion
    QLabel* legendaryDetailHint_ = nullptr;
    std::vector<BoardSlot*> legendaryButtons_;
    std::vector<QWidget*> legendaryHolders_;
    int legendarySel_ = -1;
    // The legendary's lines in the game's order: each fixed line (its index) and random line (its ChoiceRow).
    void forEachLegendaryLine(const std::function<void(std::size_t)>& fixed,
                              const std::function<void(const ChoiceRow&)>& random) const;
    RollEditor* blendingRoll_;
    RollEditor* towerRoll_;
    // The DPS strip (setDpsPreview).
    DpsPreview dpsPreview_;
    DpsStrip* dpsStrip_ = nullptr;
    CraftUndo* undo_ = nullptr;
    void addButtons(QVBoxLayout* outer);   // Undo, Redo, OK, Cancel
    void openFirstSlot();
};
