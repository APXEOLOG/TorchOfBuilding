#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QPixmap>
#include <QRegion>
#include <QStringList>
#include <QWidget>

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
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
// refused. Slates are moved in Edit layout, where they may overlap or hang off the board until Done, which
// refuses a board that still breaks those rules.
class SlateEditor : public QWidget {
    Q_OBJECT

public:
    SlateEditor(const nlohmann::json& slates, QWidget* parent = nullptr);
    // keepView (Undo/Redo): the selection stays where it is when it still exists.
    void setBuild(nlohmann::json* build, bool keepView = false);

    // Board cells of a shape, flipped left to right if asked, then turned (0-3 quarter turns), top-left at `cell`.
    static std::vector<std::pair<int, int>> shapeCells(const std::string& shape, int rotation, std::pair<int, int> cell,
                                                       bool flip = false);
    static bool onBoard(std::pair<int, int> cell);
    // Placement and slate rule breaks, as warnings.
    static QStringList problems(const nlohmann::json& build);

    // Main-skill DPS of a build; when set, hovering a slate shows the DPS without it and its best spot.
    void setDpsFunction(std::function<double(const nlohmann::json&)> dps) { dpsOf_ = std::move(dps); }
    // One way to place slate `index`: an anchor cell, turn and flip, or trading places with slate `swapWith`.
    struct Placement {
        std::vector<int> cell;
        int rotation = 0;
        bool flip = false;
        int swapWith = -1;   // the other slate, which moves to otherCell / otherRotation / otherFlip
        std::vector<int> otherCell;
        int otherRotation = 0;
        bool otherFlip = false;
        double dps = 0.0;
        QString text;   // "Move to column 3, row 2, turned 90°" / "Trade places with ..."
    };
    // Every legal placement of the slate, best DPS first, the board's copies and Nether King worked out for each
    // (other slates stay put, except a traded one). `checked` gets how many were calculated.
    std::vector<Placement> placements(int index, int* checked = nullptr);
    // The board with slate `index` placed so, copies and Nether King updated; applied to the build when `apply`.
    nlohmann::json withPlacement(int index, const Placement& p, bool apply = false);
    QString slateTooltip(int index);
    nlohmann::json withoutSlate(int index);

signals:
    void changed();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void changeEvent(QEvent* event) override;   // a new theme redraws the board's still parts

private:
    nlohmann::json& slates();
    nlohmann::json* selected();
    void refresh();
    void refreshBoard();
    void showSlate();
    void slateEdited();
    void writeLines(nlohmann::json& slate);
    void updateSparks();
    void updateNetherKing();
    void showNetherKing(const nlohmann::json& s);
    void readNetherKing(nlohmann::json& s);
    void commit();
    int slateAt(std::pair<int, int> cell);
    bool fits(int index);
    void startLayout();
    void finishLayout();
    void cancelLayout();
    void layoutChanged();
    void setLayoutControls();
    bool layoutKey(int key);
    QStringList layoutConflicts();
    void notify(const QString& reason);
    void pedigreeEdited();
    QString pickMod(const std::string& type, int legendaryMods);
    std::vector<std::pair<std::string, std::string>> talents(const nlohmann::json& slate) const;
    QStringList poolTexts(const QString& god, bool allPools, bool cores) const;

    const nlohmann::json& data_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;

    QToolButton* cells_[6][6];
    QWidget* board_;
    QWidget* boardArea_;                 // the cells, square and sized to fit it (see layoutCells())
    QWidget* below_;                     // Edit layout, hint and warnings, right under the cells
    // The slates are painted on a layer above the cell buttons (which still take the mouse and tooltips): each
    // slate as one shape set in evenly from its cells, filled with its colour and picture, with one outline round
    // it, faint lines between its own cells and each cell's label.
    struct BoardSlate {
        std::string look;                                      // its nebula: a god, "legendary", "prairie", ...
        QColor tint;                                           // custom slates' own colour (no god named)
        QImage portrait;                                       // Pedigree of Gods' portrait, drawn upright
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
    } art_;
    void buildArt();
    double paintMs_ = 0;   // the last frame's cost; a slow machine gets fewer frames
    int cellPx_ = 64;
    void layoutCells();
    int dragSlate_ = -1;                 // slate being dragged on the board
    bool dragMoved_ = false;
    std::pair<int, int> dragGrab_;       // grabbed cell relative to the slate's top-left
    std::pair<int, int> dragFrom_;
    QListWidget* list_;
    QLabel* warnings_;
    QLineEdit* name_;
    QLabel* picture_;
    QComboBox* kind_;
    QComboBox* shape_;
    QSpinBox* rotation_;
    QCheckBox* flip_;
    QSpinBox* col_;
    QSpinBox* row_;
    QComboBox* god_;
    QWidget* godPage_;
    QComboBox* fixed_[2];
    QComboBox* branded_[3];
    QWidget* legendaryPage_;
    QListWidget* mods_;
    QLabel* modsLabel_;
    QPushButton* addMod_;
    QWidget* pedigreeBox_;
    QComboBox* coreCount_;
    QComboBox* pedigreeCore_[2];
    QLabel* notice_;   // why the last change was refused, or the Edit layout help
    bool layoutMode_ = false;          // Edit layout: free placement, checked on Done
    nlohmann::json layoutBackup_;      // the slates before Edit layout, for Cancel
    QPushButton* layoutButton_;
    QPushButton* bestSpot_ = nullptr;   // moves the selected slate to its best spot
    std::function<double(const nlohmann::json&)> dpsOf_;
    void moveToBestSpot();
    void boardEffects(nlohmann::json& build);   // copies and Nether King worked out on another build (a copy)
    // The last search, kept while the build is unchanged (hovering again costs nothing).
    std::size_t searchKey_ = 0;
    int searchIndex_ = -1;
    std::vector<Placement> searchResult_;
    int searchChecked_ = 0;
    QPushButton* cancelLayout_;
    QPushButton* takeOff_;
    QPushButton* addSlate_;
    QPushButton* removeSlate_;
    QWidget* sparksPage_;
    QComboBox* side_;
    QLabel* sideLabel_;
    QLabel* sparksCopy_;
    QWidget* customPage_;
    QPlainTextEdit* lines_;
    QWidget* netherPage_;
    QComboBox* divinity_;
    QComboBox* banishEffect_;
    QComboBox* nkFixed_[2];
    QComboBox* nkBrand_[3];
    QLabel* nkStatus_;
};
