#pragma once

#include <map>

#include "CraftDialog.h"
#include "GearView.h"

#include <QStringList>
#include <QWidget>

#include "SkillCard.h"
#include "SkillPicker.h"

#include <memory>

#include <nlohmann/json.hpp>

#include <functional>
#include <vector>

// A Divinity Canvas support's (Noble, Magnificent) lines for a tier: the card's fixed lines, then the tier's rolled
// ones (skills.json "tiers", scraper `canvas`). Without tiers, the card text's lines.
std::vector<std::string> canvasLines(const nlohmann::json& card, const std::string& tier);
// The tier a canvas support entry uses: its "tier"; else the tier whose lines the card text shows (entries made
// before tiers, whose rolls were read against that text); else the best (the last).
std::string canvasTier(const nlohmann::json& card, const nlohmann::json& sup);
// A slotted support's roll for its hover card: a Noble or Magnificent one's stars and lines, an Activation Medium's
// rolled lines (empty for any other support).
SkillCard::Roll supportRollOf(const nlohmann::json& skillData, const nlohmann::json& sup);

class QButtonGroup;
class QGridLayout;
class QFormLayout;
class HexButton;
class SkillBoard;
class QCheckBox;
class QGroupBox;
class QSpinBox;
class QLabel;
class QComboBox;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

// The editors change the build JSON in place and emit changed(); the window recalculates from it,
// so saving writes back exactly what is shown.

// Skills as the game slots them: 5 active skill slots (slot 1 is the main skill), passive skills, and 5
// support slots per skill. Slot-bound supports only appear in their slot: Activation Mediums in 1, the
// skill's Magnificent canvas supports in 3, its Noble ones in 5. Mediums pick tier, bonus and rolls;
// canvas supports pick stars and rolls. Every skill and leveled support has a gem level (1-20, 20 when
// unset), for leveling builds; "+X Skill Level" mods add on top in the engine.
class SkillsEditor : public QWidget {
    Q_OBJECT

public:
    SkillsEditor(const nlohmann::json& skillData, const nlohmann::json& traitData, QWidget* parent = nullptr);
    // keepView (Undo/Redo): the selection stays where it is when it still exists.
    void setBuild(nlohmann::json* build, bool keepView = false);
    // Synthetic Troop Module affixes (module_affixes.json), offered for a selected Module skill.
    void setModuleAffixes(const nlohmann::json& affixes);
    // Supports a hero trait puts in a fixed slot, e.g. "Tanglable Main Active Spell Skills are supported
    // by Clockwork Core, replacing the support skill in the second support skill slot". Returns true if
    // the build changed.
    static bool applyTraitSupports(nlohmann::json& build, const nlohmann::json& skillData, const nlohmann::json& traitData);
    // A skill a picked trait node puts in an Active slot in place of whatever was there (tlidb hovers): Youga's
    // Spacetime Dictator, Conqueror and Overlord. `effect` is the node's line, `text` what its hover says.
    struct TraitSkill {
        const char* tree;
        const char* node;
        const char* effect;
        int slot;   // 0-based Active slot
        const char* skill;
        const char* text;
    };
    static const std::vector<TraitSkill>& traitSkills();
    // A worn item's "Replaces the Main Skill with Lv. N <skill>" (Immolating World) puts that skill in slot 1 at that
    // level, keeping the slot's supports, and takes it out again when the item comes off. True when the build changed.
    static bool applyGrantedMain(nlohmann::json& build, const nlohmann::json& skillData);
    // Moves a build's skills and supports into the slots (used on load; keeps every entry).
    static void normalize(nlohmann::json& build, const nlohmann::json& skillData);
    // Energy from the last calculation (character level + gear), for the board's count and locked slots.
    void setEnergy(double total, double spent);
    // Each skill's level with its "+X Skill Level" modifiers (BuildState::skillLevels), shown after its gem level.
    void setSkillLevels(const std::map<std::string, int>& levels);
    // Drag and drop (also used by the self-test). Skills swap within their own list ("active" or "passive");
    // supports swap within the selected skill. A move that breaks a slot rule changes nothing and returns false:
    // Activation Mediums, Magnificent and Noble supports stay in their own slot, and a slot a hero trait
    // filled can be neither moved nor replaced.
    bool moveSkill(const std::string& kind, int from, int to);
    bool canMoveSupport(int from, int to);
    bool moveSupport(int from, int to);
    // Empties a slot; the later supports move up into it, those with a required slot staying put.
    bool canRemoveSupport(int slot);
    bool removeSupport(int slot);
    // Main-skill DPS of a build; when set, hovering a support in a slot's dropdown shows the DPS change of
    // putting it there (or that its card rules this skill out).
    void setDpsFunction(std::function<double(const nlohmann::json&)> dps) { dpsOf_ = std::move(dps); }
    // That tooltip for support `name` ("(empty)" to clear) in support slot `slot` of the selected skill.
    QString supportTooltip(int slot, const QString& name);
    void selectSkillForTest(const std::string& kind, int index) { selectSkill(kind, index); }
    std::pair<std::string, int> selectedSkillForTest() const { return {selKind_, selIndex_}; }
    void selectSupportForTest(int slot) {
        selSupport_ = slot;
        selAmmo_ = -1;
        showSupportDetails();
    }
    // The skill and level a hexagon's hover card shows ("active:0", "passive:1", "centre", "support:2").
    std::pair<QString, int> cardForTest(const QString& where);
    SkillCard::Roll supportRollForTest(int slot) {
        const nlohmann::json* sup = hexEntry(QString("support:%1").arg(slot));
        return sup ? supportRoll(*sup) : SkillCard::Roll{};
    }
    // The pickers that replace the dropdowns (owner, 2026-11-02), also for the self-test: a skill slot's picker, and
    // the selected skill's support picker opened from support slot `slot` (supports that fit it and are not on it yet,
    // best DPS first; picks go in that slot when it holds a support). setSkillAt and applySupports put their picks in.
    std::unique_ptr<SkillPicker> skillPicker(const std::string& kind, int index);
    std::unique_ptr<SkillPicker> supportPicker(int slot);
    bool setSkillAt(const std::string& kind, int index, const QString& name);   // "" empties the slot
    // Ranger of Glory's Special Ammo (owner, 2026-11-08): a section under the passive skills while the traits open its
    // slots, mirroring the Hero tab's (HeroEditor's rules): each slot's support, its gem level and the level with
    // "+X Skill Level" modifiers. The rows shown ("1: Test Power Lv 20 (23)"), and putting a support in a slot.
    QStringList ammoRowsForTest() const;
    bool setSpecialAmmo(int slot, const QString& support);
    // A single click on a slot selects it (a Magnificent or Noble support opens the stars and roll pane below the
    // board); a double click opens its picker. The pane's title when shown, and its stars box.
    void clickAmmoForTest(int slot);
    QString canvasPaneForTest() const;
    void setCanvasStarsForTest(int stars);
    bool skillLocked(const std::string& kind, int index) const;   // given by an item or a trait: not replaced here
    int applySupports(const std::vector<SkillPicker::Placement>& places);
    SkillPicker::RankJob supportRankJob(int slot, const std::vector<SkillPicker::Placement>& pending, const QStringList& names);
    QComboBox* rankSupportsForTest(int slot) {
        rankSupports(slot);
        return supportSlots_[slot];
    }

signals:
    void changed();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    std::function<double(const nlohmann::json&)> dpsOf_;
    void selectSkill(const std::string& kind, int index);
    nlohmann::json* selectedSkill();
    nlohmann::json* selectedSupport();
    void refresh();
    void showSupports();
    void placeBoard();
    void showSupportDetails();
    QStringList supportsForSlot(int k, const QString& skill, const std::vector<std::string>& alongside) const;
    void initSupport(nlohmann::json& sup);
    void storeCanvasLines(nlohmann::json& sup);
    void showMedium();
    void mediumEdited();
    void showModuleAffixes();
    void rankSupports(int slot);
    void openSkillPicker(const std::string& kind, int index);
    void openSupportPicker(int slot);
    void refreshAmmo();
    void addSlotChecks(int i, QGridLayout* activeGrid);   // slot i's Full DPS and Hand Cast boxes
    void showRotationBoxes();   // the rotation boxes only where a rotation counts
    void selectAmmo(int slot);   // -1: none (a skill or support slot is selected)
    void openAmmoPicker(int slot);
    nlohmann::json* ammoEntry(int slot);   // the slot's support entry in the build (made an object), or null
    // Hover cards: a hexagon (`where` as cardOnHex takes it) or a dropdown's lists.
    void watchCardHover(QWidget* hex, const QString& where);
    void watchCardHover(QComboBox* combo);
    std::pair<QString, int> cardOnHex(const QString& where);
    const nlohmann::json* hexEntry(const QString& where);
    // A slotted Noble/Magnificent support's or Activation Medium's roll for its card (stars 0 and nothing rolled for
    // other supports).
    SkillCard::Roll supportRoll(const nlohmann::json& sup) const;

    bool traitLocked(int supportSlot) const;   // the selected skill's support slot holds what something else placed
    QSpinBox* levelBox(std::function<nlohmann::json*()> entry);
    // `key` names the skill in setSkillLevels' map ("<skill>|<support>" for a support).
    void showLevel(QSpinBox* box, const nlohmann::json* entry, bool leveled, const std::string& key);
    void showModifiedLevel(QSpinBox* box);
    std::map<std::string, int> skillLevels_;
    std::map<QSpinBox*, std::string> levelKeys_;
    std::map<QSpinBox*, QLabel*> levelLabels_;   // "(24)" after the box
    QWidget* withModifiedLevel(QSpinBox* box);

    const nlohmann::json& skillData_;
    const nlohmann::json& traitData_;
    nlohmann::json* build_ = nullptr;
    QStringList activeNames_;
    QStringList passiveNames_;
    QStringList magusNames_;   // the "Summon ... Magus" skills: Iris's base traits let them in the Active slots too
    bool magiInActiveSlots() const;
    void collectSkillNames();
    QStringList supportNames_;
    std::string selKind_ = "active";
    int selIndex_ = 0;
    int selSupport_ = 0;
    QButtonGroup* skillGroup_;
    // The slot dropdowns stay as the slots' state (hidden; the pickers set them) until a later pass replaces them.
    QComboBox* activeSlots_[5];
    QPushButton* activePick_[5];    // the skill's name: a click opens the picker
    QPushButton* passivePick_[4];
    QComboBox* passiveSlots_[4];
    QCheckBox* passiveEnabled_[4];
    QSpinBox* activeLevel_[5];
    QCheckBox* activeFullDps_[5];   // "Include in full DPS"; the main skill (slot 1) always is
    QSpinBox* activeRotation_[5];   // casts per rotation: "rotation_casts" (0 / "-": not in a rotation)
    QCheckBox* activeHandCast_[5];  // "Hand Cast": off writes "hand_cast": false (only Media, Preparation or triggers cast it)
    QSpinBox* passiveLevel_[4];
    QCheckBox* passiveFullDps_[4];   // a Spirit Magus' damage in the full DPS; other passive skills deal none
    QSpinBox* supportLevel_[5];
    QGroupBox* ammoBox_ = nullptr;
    int selAmmo_ = -1;   // the selected Special Ammo slot: the pane below the board edits its support
    QWidget* ammoRow_[3] = {};
    HexButton* ammoHex_[3] = {};
    QPushButton* ammoPick_[3] = {};
    QSpinBox* ammoLevel_[3] = {};
    QLabel* ammoNote_[3] = {};
    HexButton* activeHex_[5];
    HexButton* passiveHex_[4];
    SkillBoard* board_;
    HexButton* centreHex_;
    QWidget* supportCell_[5];
    HexButton* supportHex_[5];
    double energyTotal_ = -1, energySpent_ = 0;
    QButtonGroup* supportGroup_;
    QComboBox* supportSlots_[5];
    QGroupBox* mediumBox_;
    QFormLayout* mediumTierForm_;
    std::vector<QComboBox*> mediumTierBoxes_;   // one per line group (tob::mediumGroups)
    QComboBox* mediumBonus_;
    RollEditor* mediumRoll_;
    QGroupBox* canvasBox_ = nullptr;
    QSpinBox* canvasStars_;
    QComboBox* canvasTier_;
    QLabel* canvasTierLabel_;
    RollEditor* canvasRoll_;
    // The support dropdowns ranked by DPS: per slot, the build it was worked out for and each option's DPS change.
    std::map<int, std::pair<std::size_t, std::vector<std::pair<QString, double>>>> supportRanks_;
    std::map<int, double> supportRankBase_;   // the build's DPS those changes are from
    // The ranks' key for the build and selected skill now.
    std::size_t rankKey() const;
    // A hover card for the hexagon or list row under `pos` in `widget`; false when there is nothing there.
    void showCardAt(QWidget* widget, const QPoint& pos);
    nlohmann::json moduleAffixes_ = nlohmann::json::object();   // module_affixes.json
    QGroupBox* moduleBox_;
    QGroupBox* magiBox_;          // Spirit Magi in the map: how many of each summon skill's Magi are out (2 across them all)
    QFormLayout* magiForm_;
    QStringList magiShown_;       // the skills magiForm_ has rows for (rebuilt only when they change, never under a spin box's own signal)
    QWidget* mergedRow_;          // Iris's Vigilant Breeze: the Spirit Magus you are Merged with
    QComboBox* mergedMagus_;
    QFormLayout* moduleForm_;
    QComboBox* moduleVariant_;   // Normal (2 affixes), Ultimate (3), Single-affix (1)
    std::vector<QComboBox*> moduleBoxes_;
    std::string moduleLayout_;
    bool updating_ = false;
};

// Gear, laid out as the game's: the worn slots in two columns (Helmet and Chest, Necklace and Gloves, Belt and Boots,
// the rings L and R, the weapons M and S) and the inventory beside them as a grid of item cards. Hovering a card
// shows the item as the game's tooltip shows it, with the DPS change of wearing or removing it. Double-click or drag
// an item onto a slot to wear it; right-click for the other actions. The build keeps "inventory" (items with an "id")
// and "equipped" (slot -> id); the worn items are also written to "items", which is what the engine reads.
class GearEditor : public QWidget {
    Q_OBJECT

public:
    GearEditor(const CraftData& data, QWidget* parent = nullptr);
    const CraftData& craftData() const { return data_; }
    // keepView (Undo/Redo): the selection stays where it is when it still exists.
    void setBuild(nlohmann::json* build, bool keepView = false);
    // Main-skill DPS of a build; when set, hovering an item shows the DPS change of wearing or removing it.
    void setDpsFunction(std::function<double(const nlohmann::json&)> dps) { dpsOf_ = std::move(dps); }
    // The DPS rows of inventory item `id`'s card (also used by the self-test).
    QString dpsTooltip(long long id) const;
    // The DPS change of wearing item `id` (0 = nothing) in `slot`.
    QString slotTooltip(const QString& slot, long long id) const;
    // The Crafter's DPS strip for `item` (inventory item `id` being edited, or a new one with a fresh id): worn in its
    // slot, or else in the first open slot it fits (an empty one first), against the build as it is
    // (also used by the self-test).
    void previewDps(CraftDialog& dialog, long long id, const nlohmann::json& item);
    QStringList slotChoices(const QString& slot) const;   // what a slot's menu offers, "(empty)" first (self-test)
    QStringList inventoryLabels() const;                  // every inventory item, with where it is worn (self-test)
    ItemCard cardFor(long long id) const;                 // item `id`'s card as the game shows it (self-test)
    ItemCard cardForItem(const nlohmann::json& item) const;   // any item's card (the New item wizard's bases)
    void searchInventory(const QString& text);   // as typing in the inventory's search box
    int inventoryShown() const;                    // tiles the inventory grid shows
    // Wears item `id` in `slot` (0 empties it); an item worn elsewhere moves. False when it does not fit.
    bool wear(const QString& slot, long long id);
    void select(long long id);
    // Adds items read from the game log (gamelog::importGear: slot + craft block) to the inventory and wears each in
    // its slot, with `energy[i]` (when given) as item i's Energy. Returns how many were added.
    int importItems(const std::vector<std::pair<std::string, nlohmann::json>>& items, const std::vector<int>& energy = {});
    // Batch delete (owner, 2026-11-22): the inventory items ticked in the picker, after one question (`ask`); worn
    // items are never in the grid, so never deleted. One change, so one Undo brings them all back. How many went.
    int deletePicked(bool ask = true);
    InventoryPicker* pickerForTest() const { return picker_; }
    void clickTileForTest(long long id, Qt::KeyboardModifiers mods);   // as clicking its inventory tile

signals:
    void changed();

private:
    // A copy of the build with `id` worn in `slot` (0 = slot emptied), its worn items rewritten for the engine.
    nlohmann::json withWorn(const QString& slot, long long id) const;
    const nlohmann::json* findItem(long long id) const;
    // "Headless Cleric Wand #2 (+30% Cast Speed)" when another inventory item has the same name: a number, and
    // the first line no same-named item shares.
    QString itemLabel(const nlohmann::json& item) const;
    nlohmann::json& inventory();
    nlohmann::json* selectedItem();
    nlohmann::json* itemById(long long id);
    long long nextId();
    void migrate();
    void moveCustomItems();
    void syncEquipped();
    void refresh();
    void showItem();
    void newItem();
    void editItem();
    void duplicateItem();
    void deleteItem();
    void clickTile(long long id, Qt::KeyboardModifiers mods);
    bool fits(const QString& slot, const nlohmann::json& item) const;
    bool isTwoHanded(const nlohmann::json& item) const;
    bool slotOpen(const QString& slot) const;   // false for the off hand under a two-handed weapon
    QString wornSlot(long long id) const;
    // Only 1 Vorax Gear can be worn (tlidb's limb pages): the slot of a worn Vorax item other than `id`, if `id` is one
    // (empty otherwise), and taking it off.
    QString otherVoraxSlot(const nlohmann::json& equipped, long long id) const;
    void takeOffOtherVorax(nlohmann::json& equipped, long long id) const;
    QString rarityOf(const nlohmann::json& item) const;
    QPixmap pictureOf(const nlohmann::json& item) const;
    void hoverTile(ItemTile* tile);
    void slotMenu(const QString& slot, const QPoint& at);
    void itemMenu(long long id, const QPoint& at);
    void wearBest(long long id);

    nlohmann::json* build_ = nullptr;
    const CraftData& data_;
    std::vector<std::pair<QString, ItemTile*>> slots_;   // slot name -> its tile
    TileGrid* bag_;
    QLineEdit* bagSearch_;   // filters the inventory grid by name or line
    QLabel* bagTitle_;
    InventoryPicker* picker_;   // batch selection in the inventory grid
    QCheckBox* details_;   // the cards' Details view (tiers, section counts, roll ranges)
    long long selectedId_ = 0;
    QLabel* selectedTitle_;
    QLineEdit* name_;
    QSpinBox* energy_;
    QPlainTextEdit* lines_;
    QWidget* linesBox_;
    QPushButton* editButton_;
    QPushButton* duplicateButton_;
    QPushButton* deleteButton_;
    QPushButton* wearButton_;
    QLabel* warning_;
    ItemCardPopup* popup_;
    bool updating_ = false;
    std::function<double(const nlohmann::json&)> dpsOf_;
    // Cards of crafted items by their saved form: reading one goes through the crafter, so it is done once.
    mutable std::map<std::string, ItemCard> cards_;
    // While previewDps builds a copy, findItem sees this item (the one in the Crafter) as inventory item craftedId_.
    mutable const nlohmann::json* crafted_ = nullptr;
    mutable long long craftedId_ = 0;
};
