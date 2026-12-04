#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QPainterPath>
#include <QPixmap>
#include <QRegion>
#include <QStringList>
#include <QVariant>
#include <QWidget>

#include <nlohmann/json.hpp>

#include "GearView.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <thread>
#include <tuple>
#include <vector>

class QComboBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPainter;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QCheckBox;
class CraftUndo;
class DpsStrip;
class DpsAsker;
struct DpsAsk;
class QDialog;
class QToolButton;
class QVBoxLayout;

// A talent line with its values times `factor` (slate boosts, an Inverse Image's reflected effect).
QString scaleLine(const QString& line, double factor);

// Divinity Slates (owner's rules): a 24-cell board (rows of 2, 4, 6, 6, 4, 2 cells), Tetris-shaped slates
// (L, T, box, S/Z) that can be rotated and flipped, and named legendary slates with fixed shapes (Pedigree of
// Gods, Fallen Starlight, A Corner of Divinity, Space Rift, Residence of Stars, 1x1 Sparks); the shape only
// decides how a slate fits. A god slate has 2 fixed
// and up to 3 branded mods from its god's pool, never core talents. Pedigree of Gods has 4 mods with up to
// 2 core talents; Fallen Starlight up to 2 legendary mods, the rest Micro or Medium. Talents marked
// "(Max Active Divinity: 1)" apply once for the whole board. Sparks of Moth Fire (one variant per side)
// copies the bottom mod of the slate touching that side, Prairie of every slate touching it; neither copies
// core talents. Space Rift (two variants) copies the Medium, Legendary Medium and Ultimate Nether King talents
// of the slate on its left or right; Residence of Stars the Medium talents of every slate touching it. Older
// build files' slates are custom lines. God slates are only the six gods; a god slate rolls its professions'
// talents too. Named slates are picked by name and keep their fixed shape. A board holds at most 3 A Corner
// of Divinity, 3 Sparks of Moth Fire and 1 each of Prairie, Pedigree of Gods, Nether King's Divinity, Space
// Rift and Residence of Stars.
//
// Nether King's Divinity (Judgment, Contamination or Banishment): up to 2 Fixed nodes and 3 Brands from the
// Nether King pool (Fixed and Brand nodes each from their own part of it; the Fixed nodes sit on no cell, each
// cell holds only its Brand); a Source cell plus one Offspring cell per further Brand, shaped by the anchor cell the
// Source was last placed on (never turned by hand). Once all three Brands are inscribed: Judgment boosts the
// slates on the lines between its cells by 40% plus its Effect Increase Multipliers, and its own Brands get
// -30%; Contamination projects its Brands onto every touching slate at -88% plus its Projection Effect, copying
// slates included; Banishment's chosen effect needs at least 3 touching and 3 non-touching slates. A copying
// slate copies its neighbours' base values, never what Judgment or Contamination made of them (owner).
//
// Build file: "slates" [{name, kind (god|legendary|sparks|netherking|custom), slate (named slate), god, side, shape, rotation, flip, cell [col,row],
// fixed, branded, mods, core_count, core_talents (Pedigree of Gods, by name), divinity, effect (Banishment), lines,
// effective_lines, core_talent_effect, inactive_lines, status}]; the engine reads "effective_lines" (when the
// board changes a slate) or "lines", "core_talents" and "core_talent_effect". Mods a slate cannot roll are
// refused.
//
// The tab (owner, 2026-11-02): the board, and beside it the Slate Inventory (the slates not on the board, as the Gear
// tab's inventory). Add Slate crafts a new one into the inventory (a god slate in the god and shape chosen). Slates are
// dragged from the inventory onto the board, around it, and back; a drop that would overlap another slate or leave
// the board is refused. Right-click a slate (on the board or in the inventory) to turn, flip or reshape it (a god
// slate), choose what a copying slate copies, rename, take off or delete it; double-click to inscribe its talents.
class SlateEditor : public QWidget {
    Q_OBJECT

public:
    SlateEditor(const nlohmann::json& slates, QWidget* parent = nullptr);
    ~SlateEditor() override;
    // keepView (Undo/Redo): the selection stays where it is when it still exists.
    void setBuild(nlohmann::json* build, bool keepView = false);

    // Board cells of a shape, flipped left to right if asked, then turned (0-3 quarter turns), top-left at `cell`.
    static std::vector<std::pair<int, int>> shapeCells(const std::string& shape, int rotation, std::pair<int, int> cell,
                                                       bool flip = false);
    static bool onBoard(std::pair<int, int> cell);
    // Placement and slate rule breaks, as warnings.
    static QStringList problems(const nlohmann::json& build);

    // Main-skill DPS of a build; when set, hovering a slate shows the DPS without it and its best spot, and the slate
    // crafting window the DPS with the slate as crafted against the build as it was when the window opened.
    void setDpsFunction(std::function<double(const nlohmann::json&)> dps);
    // One way to place slate `index`: an anchor cell, turn and flip, or trading places with slate `swapWith`.
    struct Placement {
        std::vector<int> cell;
        int rotation = 0;
        bool flip = false;
        int swapWith = -1;   // the other slate, which moves to otherCell / otherRotation / otherFlip
        std::vector<int> otherCell;
        int otherRotation = 0;
        bool otherFlip = false;
        std::string shape, otherShape;   // a god slate made in another shape ("" keeps it)
        double dps = 0.0;
        QString text;   // "Move to column 3, row 2, turned 90°" / "Trade places with ..."
    };
    // Every legal placement of the slate, best DPS first, the board's copies and Nether King worked out for each
    // (other slates stay put, except a traded one). `checked` gets how many were calculated.
    std::vector<Placement> placements(int index, int* checked = nullptr);
    // The board with slate `index` placed so, copies and Nether King updated; applied to the build when `apply`.
    nlohmann::json withPlacement(int index, const Placement& p, bool apply = false);
    QString slateTooltip(int index);   // the DPS without it
    // Inventory hover (owner, 2026-11-22): what an inventory slate's own lines would add to the build as it is, wherever
    // it may go: its lines as written off the board (a god or legendary slate's mods, a custom slate's lines, a Nether
    // King's Fixed and Brand nodes without the ones its Authority needs) and Pedigree of Gods' core talents. What the
    // board makes of a slate (copies, Judgment's boost, projections, Nether King's Authority) is left out; a copying slate
    // has no lines of its own. withOwnLines: the build with them counted.
    nlohmann::json withOwnLines(int index);
    DpsAsk inventoryAsk(int index);
    // The card's note: the change (worked out off the window's thread: "Working out ..." until it comes), or none.
    std::optional<QString> inventoryDpsNote(int index);
    void waitForDps();   // for the inventory hover's job, if one runs
    // Optimize board (owner, 2026-11-02, in place of each slate's best spot): every legal move of every slate, and
    // every rearrangement with one other slate, tried; the best that raises the DPS made; again until none does (or
    // Stop). The moves go in as one change. Interactive: a progress window and a summary.
    struct OptimizeResult {
        double from = 0.0, to = 0.0;
        int moves = 0, tried = 0;
        bool stopped = false;
        QStringList steps;   // each move made, in order
    };
    OptimizeResult optimizeBoard(bool interactive = true);
    // The slate's hover card, as the game's (owner, 2026-11-02): name, kind and shape, the board's effect on it, its
    // Fixed and Brand Talent Nodes with their tiers' diamonds and the board's values, what it copies, its cap, and
    // (withDps) the DPS without it and its best spot. A Nether King Offspring cell (cell != its Source) shows that
    // cell's Brand only.
    // sourceOnly: a Nether King's Source cell shows its Brand only (Alt held while hovering it).
    ItemCard slateCard(int index, std::pair<int, int> cell = {-1, -1}, bool withDps = false, bool sourceOnly = false);

    // The slate crafting window (owner, 2026-11-02: like Hero Memory enhancing): the selected slate's Fixed and Brand
    // Talent Nodes (a named slate's talents, Pedigree of Gods' core talents) on the left; picking one lists what it
    // can hold on the right, searchable and filtered by Micro, Medium, Legendary (and Ultimate for a Nether King
    // slate); a click inscribes it. Changes go through the same checks as the panel's.
    void openCrafter();
    // A new slate as Add Slate crafts it: `type` "god", "custom" or a named slate; a god slate's god and shape ("L",
    // "T", "Box", "S", "Z"), a copying slate's side, a Nether King slate's Divinity. Not yet in the build.
    nlohmann::json newSlate(const std::string& type, const std::string& god = {}, const std::string& shape = "L",
                            const std::string& variant = {}) const;
    void addSlate(nlohmann::json slate);   // into the inventory, selected
    QDialog* addSlateDialog();             // Add Slate's window (built, not shown)
    // Puts slate `index` with its cell `grab` (from its anchor; none: the first of its cells that fits) on board cell
    // `target`. It lands even where it does not fit, but counts (for the engine) only once it sits clear of the counted
    // slates, on the board and within its kind's cap ("unsettled": why not); true if it counts.
    // `as`: the slate turned or flipped as dragged.
    bool placeSlate(int index, std::pair<int, int> target, std::optional<std::pair<int, int>> grab = std::nullopt,
                    const nlohmann::json* as = nullptr);
    void takeOffBoard(int index);
    // Right-click actions on slate `index`: "Rotate", "Flip", "Shape: Box", "Side: Left", "Take off the board",
    // "Place on the board", "Delete" (false when not offered, or the slate does not count after).
    bool slateAction(int index, const QString& action);
    QStringList slateActionsForTest(int index);
    QStringList inventoryForTest() const;   // the inventory's tiles, by slate name
    // Batch delete (owner, 2026-11-22): the inventory slates ticked in the picker, after one question (`ask`); slates on
    // the board are never in the inventory, so never deleted. One change, so one Undo. How many went.
    int deletePicked(bool ask = true);
    InventoryPicker* pickerForTest() const { return picker_; }
    void clickTileForTest(int index, Qt::KeyboardModifiers mods) { clickTile(index, mods); }   // its inventory tile
    // Self-test hooks: the slots ("Section|text"), selecting one, the shown options, a filter, picking, removing.
    QStringList craftSlotsForTest();
    void craftSelectForTest(int slot);
    QStringList craftOptionsForTest() const;
    void craftFilterForTest(const QString& filter, bool on);
    void craftSearchForTest(const QString& text);
    void craftPickForTest(const QString& text);
    void craftRemoveForTest();
    void selectSlateForTest(int index);
    QDialog* crafterForTest() const { return crafter_; }
    DpsStrip* crafterDpsForTest() const { return craftDps_; }
    CraftUndo* crafterUndoForTest() const { return craftUndo_; }
    // The slate drag, for checks: started on slate `index` (grabbing board cell `grab` when it is on the board), moved
    // to a screen point, turned or flipped, dropped or cancelled; and the picture following the pointer.
    void dragStartForTest(int index, const QPoint& global, std::optional<std::pair<int, int>> grab = std::nullopt) {
        startDrag(index, grab, global);
    }
    void dragMoveForTest(const QPoint& global) { moveDrag(global); }
    void dragTurnForTest(bool flip) { turnDrag(flip); }
    void dragEndForTest(bool drop) { endDrag(drop); }
    QWidget* dragGhostForTest() const { return ghost_; }
    QPoint boardCellCentreForTest(std::pair<int, int> cell) const;
    nlohmann::json withoutSlate(int index);

signals:
    void changed();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void changeEvent(QEvent* event) override;   // a new theme redraws the board's still parts
    void hideEvent(QHideEvent* event) override;

private:
    nlohmann::json& slates();
    nlohmann::json* selected();
    void select(int index);
    void refresh();
    void refreshBoard();
    void refreshInventory();
    void clickTile(int index, Qt::KeyboardModifiers mods);
    // Changes slate `index`, then its lines, copies and the views follow. `moves`: its cells change, so it counts only
    // where it now fits (see settle() in the .cpp). Whether it counts on the board after.
    bool editSlate(int index, const std::function<void(nlohmann::json&)>& change, bool moves = false);
    void slateMenu(int index, const QPoint& global);
    // Where slate `index` would lie dropped on `target` (see placeSlate), and whether it fits there.
    // `as`: the slate as it is being dragged (turned or flipped on the way) in place of the saved one.
    std::pair<nlohmann::json, bool> dropAt(int index, std::pair<int, int> target, std::optional<std::pair<int, int>> grab,
                                           const nlohmann::json* as = nullptr);
    void writeLines(nlohmann::json& slate);
    void updateSparks();
    nlohmann::json copiedTalents(const nlohmann::json& list, std::size_t i) const;
    void updateNetherKing();
    void commit();
    int slateAt(std::pair<int, int> cell);
    void notify(const QString& reason);
    std::vector<std::pair<std::string, std::string>> talents(const nlohmann::json& slate) const;

    const nlohmann::json& data_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;

    QToolButton* cells_[6][6];
    QWidget* board_;
    QWidget* boardArea_;                 // the cells, square and sized to fit it (see layoutCells())
    QWidget* below_;                     // Optimize board, hint and warnings, right under the cells
    // The slates are painted on a layer above the cell buttons (which still take the mouse and tooltips): each
    // slate as one shape set in evenly from its cells, filled with its colour and picture, with one outline round
    // it, faint lines between its own cells and each cell's label.
    struct BoardSlate {
        std::string look;                                      // its nebula: a god, "legendary", "prairie", ...
        std::string loop;                                      // the game's moving nebula it plays instead ("" none)
        std::map<std::pair<int, int>, std::string> cellLoops;  // a Nether King cell's own film ("" none)
        QColor tint;                                           // custom slates' own colour (no god named)
        QImage portrait;                                       // Pedigree of Gods' portrait, drawn upright
        bool perCell = false;                                  // the picture in each cell (Nether King's skulls)
        bool chain = false;                                    // on Judgment's lines or projected onto: a teal chain
        bool flip = false;
        int seed = 0;                                          // where its stars sit
        QColor line, inner;
        std::vector<std::pair<int, int>> shape;                // every cell (the picture spans them all)
        std::vector<std::vector<std::pair<int, int>>> groups;  // cells outlined together (Nether King: one each)
        std::map<std::pair<int, int>, QString> labels;
    };
    std::vector<BoardSlate> drawn_;
    QWidget* artLayer_;
    void paintArt(QPainter& painter);
    double animationSeconds() const;   // the nebulae drift and the stars twinkle while the board is shown
    QElapsedTimer clock_;
    // What stays still between frames, drawn once (again when the board, its size or the screen's scale changes):
    // the board's background, empty cells and portraits under the nebulae, the emblems, lines, outlines and labels
    // over the stars, each slate's area and where its stars sit. Each frame only paints the drifting nebulae and
    // the stars.
    struct Star {
        QPointF at;
        double size, speed, phase;
    };
    struct ArtCache {
        bool valid = false;
        QSize size;
        double dpr = 0;
        int cellPx = 0;
        QPoint origin;
        QPixmap under, over;
        std::vector<QRegion> areas;   // one per drawn_ slate
        std::vector<QRectF> wholes;
        std::vector<std::vector<Star>> stars;
        std::vector<std::pair<QPainterPath, QColor>> chains;   // Judgment's chains, drawn moving each frame
        std::vector<std::pair<QPainterPath, QRectF>> skulls;   // Nether King cells playing their loop (shape, cell)
        std::vector<std::tuple<QPainterPath, QRectF, std::string>> cellLoops;   // Nether King cells with their own film
        QPainterPath emblems;   // every nebula slate's emblems, drawn over the nebulae each frame
        double chainPen = 2.0;
    } art_;
    void buildArt();
    double paintMs_ = 0;   // the last frame's cost; a slow machine gets fewer frames
    int cellPx_ = 64;
    void layoutCells();
    int selected_ = -1;
    int dragSlate_ = -1;                 // slate pressed on the board, dragged once the mouse moves far enough
    std::pair<int, int> dragGrab_;       // its grabbed cell relative to its anchor
    QPoint pressAt_;
    bool boardDrag_ = false;             // a system drag that started on the board (it keeps its grab)
    // The slate drag (owner, 2026-11-09, in place of the system's, which showed a square picture and could not turn
    // the slate): the slate's own shape, drawn as on the board, follows the pointer and lies on the cells it would
    // land on while over the board (its outline blue where it counts, red where not). R or a right-click turns it, F
    // flips it, Esc cancels. Dropped on the board it lands there turned so; on the inventory it is taken off.
    struct Drag {
        int index = -1;
        int rotation = 0;
        bool flip = false;
        int grabbed = 0;           // which of its cells the pointer holds (their order is the shape's, turned or not)
        bool fromBoard = false;
        QPoint at;                 // the pointer, on the screen
        std::optional<std::pair<int, int>> target;   // the board cell under the grabbed one
        nlohmann::json landing;    // where it would lie dropped there
        bool fits = false;
    } drag_;
    QWidget* ghost_ = nullptr;     // the slate's picture over everything, see-through to the mouse
    QObject* dragWatch_ = nullptr; // the app's mouse and keys while dragging
    QString ghostKey_;
    nlohmann::json dragged() const;                         // the slate turned and flipped as dragged
    std::vector<std::pair<int, int>> dragOffsets() const;   // its cells from its anchor, as dragged
    void startDrag(int index, std::optional<std::pair<int, int>> grab, const QPoint& global);
    void moveDrag(const QPoint& global);
    void turnDrag(bool flip);
    void endDrag(bool drop);
    QPixmap ghostPicture(const nlohmann::json& slate, const QColor& line) const;
    std::vector<std::pair<int, int>> dropCells_;   // where a dragged slate would land, shown on the board
    bool dropFits_ = false;
    TileGrid* bag_;
    QLabel* bagTitle_;
    QLineEdit* bagSearch_;
    InventoryPicker* picker_;        // batch selection in the inventory; its ids are slate index + 1
    std::size_t pickedFor_ = 0;      // how many slates the build had when the ticks were made (indices shift)
    QLabel* warnings_;
    QLabel* notice_;   // why the last change was refused
    QPushButton* optimize_ = nullptr;
    std::function<double(const nlohmann::json&)> dpsOf_;
    DpsAsker* dpsAsker_ = nullptr;   // the inventory hover's DPS
    void boardEffects(nlohmann::json& build);   // copies and Nether King worked out on another build (a copy)
    // The last search, kept while the build is unchanged (hovering again costs nothing).
    std::size_t searchKey_ = 0;
    int searchIndex_ = -1;
    std::vector<Placement> searchResult_;
    int searchChecked_ = 0;
    ItemCardPopup* card_ = nullptr;

    // Slate crafting window.
    struct CraftSlot {
        QString section;    // "Fixed Talent Nodes", "Brand Talent Nodes (2/3)", "Talent Nodes", "Core Talents"
        int group = 0;      // 0 fixed, 1 brand, 2 a named slate's talent, 3 Pedigree of Gods' core talent
        int index = 0;      // within its group
        QString text;       // what it holds ("" empty)
        std::string cls;    // its talent class (the diamond's colour)
        bool open = true;   // can take a talent now (a Nether King Brand waits for the one before it)
    };
    struct CraftOption {
        QString text, pool, name, why;
        std::string kind, cls;
        QVariant data;   // a core talent's combo data
        bool enabled = true;
    };
    std::vector<CraftSlot> craftSlots();
    std::vector<CraftOption> craftOptions(const CraftSlot& slot);
    std::vector<CraftOption> coreTalentOptions() const;   // Pedigree of Gods: every god and profession tree's cores
    void refreshCrafter();
    void showCraftOptions();
    void craftPick(const CraftOption& option);
    void craftRemove();
    QDialog* crafter_ = nullptr;
    DpsStrip* craftDps_ = nullptr;   // the crafting window's DPS strip
    CraftUndo* craftUndo_ = nullptr;   // and its Undo / Redo
    QWidget* makeCraftUndo();
    QComboBox* craftDivinity_ = nullptr;   // a Nether King slate's Divinity
    QComboBox* craftEffect_ = nullptr;     // and Banishment's effect
    QComboBox* craftCores_ = nullptr;      // Pedigree of Gods: 1 or 2 core talents
    QLabel* craftPicture_ = nullptr;
    QLabel* craftTitle_ = nullptr;
    QLabel* craftKind_ = nullptr;
    QVBoxLayout* craftSlotsBox_ = nullptr;
    QLineEdit* craftSearch_ = nullptr;
    std::map<QString, QPushButton*> craftFilters_;
    QWidget* craftRowsHost_ = nullptr;
    QVBoxLayout* craftRows_ = nullptr;
    QLabel* craftNote_ = nullptr;
    QPushButton* craftClear_ = nullptr;
    int craftSlot_ = 0;
    std::vector<CraftOption> craftShown_;
    QString cardShown_;   // what the card shows now ("index|col|row|dps")
    void showSlateCard(int index, std::pair<int, int> cell, const QRect& anchor, bool withDps);
    // The hover's DPS part on other threads (owner, 2026-11-02: working it out on the window's thread made hovering
    // choppy): the board without the slate is made here, its DPS worked out away from the window, and the card
    // filled in when it comes, if it still shows that slate.
    std::vector<Placement> candidatePlacements(int index);
    bool dpsReady(int index);
    void startDpsSearch(int index);
    // Cancels the job; it finishes on its own (the window never waits for it: a wait froze it for a moment when the
    // pointer went from slate to slate). waitAll joins every job, for closing.
    void stopDpsSearch(bool waitAll = false);
    std::thread dpsThread_;
    std::shared_ptr<std::atomic<bool>> dpsCancel_;
    std::shared_ptr<std::atomic<bool>> dpsDone_;
    std::vector<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> dpsCancelled_;   // with their done flags
    std::size_t dpsJobKey_ = 0;
    int dpsJobIndex_ = -1;
    // The last hover's DPS: the build (by its hash), the slate, the DPS and the DPS without it.
    std::size_t withoutKey_ = 0;
    int withoutIndex_ = -1;
    double searchBase_ = 0.0, searchWithout_ = 0.0;
    int cardIndex_ = -1;   // the slate the card shows, its cell, anchor and whether it is to show the DPS
    bool cardDps_ = false;
    bool altHeld_ = false;
    QRect cardAnchor_;
    std::pair<int, int> cardCell_{-1, -1};
    void hideSlateCard();
    std::string classOfText(const std::string& text) const;
};
