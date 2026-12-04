#pragma once

#include "CraftDialog.h"

#include <QColor>
#include <QRect>
#include <QWidget>

#include <nlohmann/json.hpp>

#include <functional>
#include <set>
#include <string>

// "+(39–45)% Skill Area" -> "+#% Skill Area": rows of one memory affix share this key across tiers (the build's
// "family"). A sign outside a range stays ("-#% ..."), and a full stop is not a number.
QString familyKey(const QString& text);

class CraftUndo;
class DpsStrip;
class QCheckBox;
class QComboBox;
class QDialog;
class QVBoxLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTabBar;
class QVBoxLayout;
class TraitBoard;
class TileGrid;
class ItemTile;

// Hero, trait tree, the three trait picks and the three Hero Memories that activate them (Origin ->
// Discipline -> Progress, unlocked at 45/60/75). Each pick's trait level comes from its memory:
// +1 at memory levels 0, 30 and 50, +2 from a "+2 to Hero Trait Level" fixed affix (owner).
// A memory is either built from its pools (rarity, level, base stat, fixed and random affixes) or kept as
// custom lines with a set trait level, as older build files have it.
//
// Memory Revival (owner): one memory in the build may carry one revival line (both halves of an "A | B"
// line apply). A line that opens a Base Trait slot adds a 4th memory, of the type and up to the rarity the
// line names; its base stat and random affixes are reduced by the line's %, its fixed affixes are not, and
// it levels the base trait like the other slots. The base trait's "Artificial Moon:" affixes come with
// level 5 (an Ultimate memory with "+2 Hero Trait Level").
//
// Ranger of Glory's Special Ammo (owner, 2026-11-08): a hex slot round the base trait for each Special Ammo slot the
// picked traits give (Ammo Expert 2, Well Prepared 1, its slot also taking Projectile skills' Magnificent
// and Noble supports), as the game's Hero Trait screen has them; a slot opens the support picker. Build file:
// "traits": {"special_ammo": [support entry or null, x3]} (an entry as on a skill: name, and a Magnificent or Noble one's
// stars, tier and lines) (slots 1-2 Ammo Expert's, 3 Well Prepared's).
//
// Build file: "hero", "traits" {"tree", "picks", "nodes"}, "hero_memories" [{slot, name, lines,
// trait_level_bonus, "memory": {...}, "revival": {text, values}}], with slot "Base" 4th when open.
// "nodes" (name + level) is what the engine reads. The memories kept like gear (owner, 2026-10-31):
// "memory_inventory" [{id, and a hero_memories entry's fields}] and "memory_equipped" {slot: id}; the worn ones are
// mirrored to "hero_memories", which stays what the engine and the game log import read and write.
//
// The page is the game's Hero Trait screen: the hero's portrait, Change Hero, and the trait board in one of two
// layouts the data gives (columns of two traits per level with the memory between them, or a tree for trees with
// "tree_links"), the memory slots, hover cards for traits and memories, a memory inventory per slot and the Memory
// Enhancing window. Sage gets a Scent Bottle page for the Ingredients of her Scent Bottles.
class HeroEditor : public QWidget {
    Q_OBJECT

public:
    HeroEditor(const nlohmann::json& traitData, const nlohmann::json& crafting, QWidget* parent = nullptr);
    void setBuild(nlohmann::json* build);
    // Main-skill DPS of a build (Full DPS when ticked); when set, each Memory Enhancing window shows the DPS with its
    // memory as edited against the build as it was when the window opened.
    void setDpsFunction(std::function<double(const nlohmann::json&)> dps);
    DpsStrip* enhancingDps(int slot) const { return enhanceDps_[slot]; }   // self-test
    CraftUndo* enhancingUndo(int slot) const { return enhanceUndo_[slot]; }   // the Enhancing window's Undo / Redo
    // Rewrites the lines and trait levels of the memories built from pools (after an import set only their
    // "memory" part). An imported memory's logged base stat value ("logged_base") turns on the +60% revival boost
    // when it matches the boosted value and not the plain one.
    void refreshMemoryLines();

    // Base stat value of a memory for its rarity and level: tli-dps-calc's table (setBaseStatTable) when it has
    // the stat, else the attribute curve scaled to the stat.
    static double baseStatValue(const std::string& statText, int rarity, int level);
    // memory_base_stats.json (crafting["memory_base_stats"]); the constructor sets it from the crafting data.
    static void setBaseStatTable(const nlohmann::json& table);
    // What Memory Revival multiplies a memory's base stat by, for its rarity (1.6 Ultimate, 1.3 the others).
    static double revivalBoost(int rarity);

    // The Base Trait memory slot a revival line opens: memory type (0 Origin, 1 Discipline, 2 Progress),
    // best rarity allowed and the factor left on base stat and random affix values.
    struct BaseSlot {
        bool open = false;
        int type = 0;
        int maxRarity = 4;
        double factor = 1.0;
    };
    static BaseSlot baseSlotOf(const QString& revivalLine);
    // A revival line as modifier lines: "[Name]" dropped, split at " | ", "Hero Trait Exclusive" cut off.
    static QStringList revivalModLines(const QString& revivalLine);
    // A memory affix with its rolls (or, without ranges, its first number) times `scale`, rounded to whole
    // numbers when reduced (the base trait slot's memory).
    static QString scaledAffix(const QString& text, const std::vector<double>& values, double scale);
    // Special Ammo: the slots the picked traits open (0-2), what a slot's picker lists, and putting a support in one
    // (empty: take it out; false when the slot is not open or the support not listed).
    std::vector<int> ammoSlots() const;
    QStringList ammoOptions(int slot) const;
    bool setSpecialAmmo(int slot, const QString& support);
    // The same on any build (the Skills tab's Special Ammo section uses them too): the open slots, a slot's entry (null
    // when empty; an older string entry as {"name"}), what its picker lists, and putting a support in (empty: out).
    static std::vector<int> ammoSlotsOf(const nlohmann::json& build);
    static nlohmann::json specialAmmoEntry(const nlohmann::json& build, int slot);
    static QStringList ammoOptionsOf(const nlohmann::json& build, const nlohmann::json& skillsData, int slot);
    static bool putSpecialAmmo(nlohmann::json& build, const nlohmann::json& skillsData, int slot, const QString& support);
    // The game's skill data, for the Scent Bottle page's Elixir pictures and the Special Ammo picker.
    void setSkills(const nlohmann::json& skills) { skills_ = &skills; }

    // The page's pieces, for the self-test and screenshots.
    // The board's traits: "name|picked|LV" or "name|open" / "name|dim" / "name|locked", in board order.
    QStringList boardTraits() const;
    bool clickTrait(const QString& name);   // as clicking it on the board (picks or unpicks); false when it cannot
    void resetTraits();                     // Reset All
    void chooseTree(const QString& slug);   // as Change Hero
    QDialog* changeHeroDialog();            // built, not shown
    // A trait tree's name as the page shows it, after the shorthand players use for it when it has one
    // (hero_shorthand_owner.json): "Y3 · The Ultimate One".
    QString treeTitle(const std::string& slug) const;
    QString treeShorthand(const std::string& slug) const;   // "Y3", or empty; shown under Change Hero's portraits
    void showTraitCard(const QString& name);
    void showMemoryCard(int slot);
    QWidget* hoverCard() const { return card_; }
    // The memory inventory: every memory, "Memory of Origin #3 (worn: Origin)".
    QStringList memoryInventoryLabels() const;
    long long newMemory(int slot);          // a new memory for the slot, worn there
    bool wearMemory(int slot, long long id);   // 0 takes the slot's memory off; false when it does not fit
    void deleteMemory(long long id);
    QDialog* memoryInventoryDialog(int slot);   // built, not shown
    QDialog* enhancingDialog(int slot);         // built, not shown; edits the slot's worn memory
    void closeOtherMemorySlots(int slot);       // closes every other slot's inventory and Enhancing window
    void selectAffix(int slot, int row);        // the Enhancing window's selected affix: 0-1 fixed, 2-3 random
    QStringList possibleAffixes(int slot) const;   // the Reconstruction list for the selected affix
    void reconstruct(int slot, const QString& family);   // puts that affix (its best tier) on the selected row
    // The Scent Bottle page: one row per Ingredient slot of the bottle ("basic" or "special"), its options.
    std::vector<QStringList> ingredientSlots(const QString& bottle) const;
    void pickIngredient(const QString& bottle, int k, const QString& ingredient);
    QWidget* scentPage() const { return scentPage_; }
    void showScentPage(bool on);

signals:
    void changed();

protected:
    void showEvent(QShowEvent* e) override;

private:
    struct AffixRow {
        QComboBox* family;
        QComboBox* tier;
        RollEditor* roll;
    };
    struct MemoryPanel {
        QComboBox* revival;       // Memory Revival affix, main slots only (searchable, grouped)
        QComboBox* revivalTier;   // its tier, when it has several
        RollEditor* revivalRoll;
        QLabel* revivalNote;
        QComboBox* kind;          // Custom lines / Built from pools
        QWidget* customPage;
        QPlainTextEdit* customLines;
        QSpinBox* customLevel;
        QWidget* poolPage;
        QComboBox* rarity;
        QSpinBox* level;
        QComboBox* baseStat;
        QCheckBox* baseBoost;     // Memory Revival's boost to the base affix: +60% Ultimate, +30% the others (owner)
        QLabel* baseValue;
        AffixRow fixed[2];
        AffixRow random[2];
        QLabel* summary;
    };

    const nlohmann::json* tree() const;
    nlohmann::json& memory(int i);
    int memoryType(int i) const;
    BaseSlot baseSlot() const;
    // What memory i's base stat is multiplied by: the base trait slot's reduction, and Memory Revival's +60%.
    double baseFactor(int i) const;
    void migrate();
    void refreshTrees();
    void refreshPicks();
    // "[+1 Max Youga Count in the Universe]" (Memory Revival, The Ultimate One): once the three picks are made, a fourth
    // trait reachable from them, always at level 5 (it is tied to no memory; owner, 2026-11-10). Saved as
    // traits.extra_pick.
    bool fourthTraitOpen() const;
    void refreshFourthPick(const std::set<std::string>& taken);
    QStringList fourthOptions_;
    // One revival affix: tlidb lines that differ only in numbers, best tier first; group 0 opens a base
    // trait slot, 1 is exclusive to this trait tree, 2 is the rest.
    struct RevivalFamily {
        QString key;
        QString label;
        QStringList tiers;
        int group;
    };
    std::vector<RevivalFamily> revivalFamilies() const;
    void fillRevivalTiers(int i, const QString& current);
    void applyRevival(int i, const QString& text);
    void refreshRevival(bool lists);
    // `picked`: the revival was just chosen here, so an empty slot gets a memory; on loading, an empty slot stays empty.
    void syncBaseSlot(bool picked = false);
    void showBaseTab();
    void fillBaseStats(int i);
    void showMemory(int i);
    void refreshAffixRows(int i);
    void memoryEdited(int i);
    void writeTraits();
    int traitLevel(int i);
    int baseTraitLevel();
    QString summary(int i);
    QStringList memoryLines(int i) const;

    // The game-style page.
    void refreshBoard();
    void boardClicked(int index);
    void boardHovered(int index);
    void openAmmoPicker(int slot);
    QString specialAmmo(int slot) const;
    void applyTheme();
    // A tree's page colour: the strongest hue of its base trait's icon, or its layout's "accent".
    QColor treeColour(const nlohmann::json* tree) const;
    void fitPortrait();   // the portrait's size from the page's width
    void showCardAt(const QRect& globalAnchor);
    void clearCard();
    void buildEnhancing(int i);
    void refreshEnhancing(int i);
    void refreshInventory(int i);
    void syncInventory();   // the worn memories into the inventory (after a load or an import)
    void storeWorn();       // the worn memories' edits back into their inventory entries
    void reloadMemories();  // after the worn memories changed: panels, revival, base slot, picks, board
    nlohmann::json& inventory();
    nlohmann::json* inventoryItem(long long id);
    long long equippedId(int slot) const;
    QString slotKey(int slot) const;
    void refreshScent();
    struct MemoryView {   // what a memory's card shows
        QString name;
        int rarity = -1;   // -1: custom affixes
        int level = 0;
        int traitLevel = 1;
        QString base;
        QString baseNote;   // "(+60%)", "(-60%)"
        std::vector<std::pair<int, QString>> fixed, random;   // tier, text
        QString randomNote;
        QStringList revival;
        QString revivalName;
        QStringList custom;
    };
    MemoryView viewOf(const nlohmann::json& entry, int slot) const;
    void fillMemoryCard(const MemoryView& view, int slot);

    const nlohmann::json& traitData_;
    const nlohmann::json& crafting_;
    const nlohmann::json* skills_ = nullptr;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;

    // The page: Hero Trait / Scent Bottle, the portrait, the board.
    QWidget* page_;
    QTabBar* pageTabs_;
    QStackedWidget* pages_;
    QLabel* portrait_;
    QPixmap portraitPicture_;   // the hero's picture at full size, scaled to the portrait by fitPortrait
    QWidget* traitPage_ = nullptr;
    QLabel* heroName_;
    QLabel* treeName_;
    TraitBoard* board_;
    QPushButton* reset_;
    QWidget* card_;
    QRect anchor_;   // the hovered node or tile, in screen coordinates
    QColor accent_;
    int openGroup_ = -1;   // Creative Genius: the column * 2 + group whose orbs are open, -1 none
    QDialog* inventoryDialogs_[4] = {};
    TileGrid* inventoryGrids_[4] = {};
    QLabel* inventoryInfo_[4] = {};
    long long inventorySelected_[4] = {};
    QDialog* enhancing_[4] = {};
    QWidget* enhanceCard_[4] = {};
    DpsStrip* enhanceDps_[4] = {};   // the Enhancing windows' DPS strips
    CraftUndo* enhanceUndo_[4] = {};  // and their Undo / Redo
    bool undoingMemory_ = false;      // an Enhancing window's Undo is putting a memory back
    void buildEnhancingUndo(int i, QVBoxLayout* column);
    void resetEnhancingUndo(int slot = -1);   // -1: every slot
    int affixRow_[4] = {2, 2, 2, 2};   // the Enhancing window's selected affix
    QListWidget* possible_[4] = {};
    QLineEdit* possibleSearch_[4] = {};
    QWidget* tierRow_[4] = {};
    QWidget* rollBoxes_[4][4] = {};
    QStackedWidget* enhanceTabs_[4] = {};
    QWidget* revivalBoxes_[4] = {};
    ItemTile* rarityTiles_[4][5] = {};   // Memory Upgrade's rarity choice
    QLabel* levelCap_[4] = {};
    QWidget* customNote_[4] = {};
    QWidget* scentPage_;
    QWidget* scentBody_;

    QComboBox* hero_;
    QComboBox* tree_;
    QLabel* baseTrait_;
    QComboBox* picks_[3];
    QComboBox* picksB_[3];
    QLabel* pickLevels_[3];
    MemoryPanel panels_[4];   // Origin, Discipline, Progress, Base Trait slot (each in its Enhancing window)
    int baseType_ = -1;       // memory type the base slot panel's pools were filled for
};
