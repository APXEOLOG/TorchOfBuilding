#pragma once

#include <QColor>
#include <QFrame>
#include <QPixmap>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <map>
#include <set>
#include <vector>

class QPushButton;
class QPainter;
class QRectF;
class TileGrid;

// The Gear tab's game-style pieces: item tiles (the worn slots and the inventory grid) and the item card shown on
// hover, laid out as the game's (owner's screenshots, 2026-10-31).

// What an item's card shows.
struct ItemCard {
    QString name;
    QString rarity;       // the card's colours: "crafted", "legendary", "ultimate" (as "vorax"), "vorax", "base" (grey,
                          // uncrafted), "netherking" (a Nether King slate's magenta) or "custom"
    QString typeLine;     // "INT Helmet(Helmet)"
    int requiredLevel = 0;
    int energy = 0;
    int energyMax = 0;
    bool corroded = false;
    struct Row {
        QString text;
        QColor marker;        // the diamond's colour; invalid for a plain line (a base's or legendary's implicit)
        bool circle = false;  // TOWER Sequence lines have a ring, not a diamond
        int section = 0;      // rows of one section sit together; a rule separates sections
        QColor textColor;     // invalid: the card's usual text colour (corroded lines are purple)
        bool ritual = false;  // a Blending Ritual: its name as a link, beside the ritual's mark
        bool ultimate = false;   // an Ultimate ritual: its pot is red, not orange
        QString detailText;   // the Details view's text: each rolled value with its range, "+52(43-60) Intelligence"
        QString tierLabel;    // the Details view's tier box ("T1", "T0+"); empty keeps the diamond (base affixes)
        bool brand = false;   // a slate's Brand Talent Node: a framed diamond
    };
    std::vector<Row> rows;
    // The Details view's section headings, by section: "Base Affix (1/2)", "Pre-fix (3/3)", "Legendary affix".
    std::map<int, QString> headings;
    bool bands = false;   // the headings' bands in the plain view too (slate cards: "Fixed Talent Nodes")
    QString wornIn;       // "M", "S", "L", "R" or the slot name, when worn
    QStringList notes;    // rich text under the card (DPS changes)
    QPixmap picture;
};

// A modifier's diamond colour for a tier: T0 (and 0+) red, T1 orange, T2-T4 purple, T5-T7 teal.
QColor tierColor(int tier);

// The Details view's tier box: the tier ("T1") in its colour, framed in it, on a dark ground.
QPixmap tierBox(const QString& label, const QColor& color, double scale = 1.0);   // scale: a bigger box

// The small flat pot the game draws beside a Blending Ritual's name, `size` pixels square: orange, or red for an
// Ultimate ritual (owner's in-game screenshots, 2026-10-31; not on tlidb, so drawn here).
QPixmap blendingPot(bool ultimate, int size = 18);

// A main action that has to stand out (New item..., Change Follower): big and gold, like the game's buttons (owner,
// 2026-10-31: the plain ones were too small and blended in).
void stylePrimaryButton(QPushButton* button);

// One card in the slot or inventory grid. An empty tile shows its slot's name. Inventory tiles can be dragged onto
// slot tiles, and worn ones back to the inventory.
class ItemTile : public QWidget {
    Q_OBJECT

public:
    explicit ItemTile(QWidget* parent = nullptr);
    void setItem(long long id, const QString& rarity, const QPixmap& picture, const QString& title);
    void setEmpty(const QString& label);
    void setCorner(const QString& letter);   // "L", "R", "M", "S"
    // A short word under the picture (Change Hero: the tree's shorthand, "Y3"); the corner letter then sits top right.
    void setCaption(const QString& caption);
    QString caption() const { return caption_; }
    // Colours the card from one colour instead of its rarity's (Change Hero: each tree's page colour); invalid undoes it.
    void setTint(const QColor& accent);
    QColor tint() const { return tint_; }
    void setSelected(bool selected);
    void setDisabledText(const QString& text);   // greyed with a reason (the off hand under a two-handed weapon)
    // Batch selection (InventoryPicker): a gold tick in the top corner when picked; `checkable` shows the empty ring
    // (select mode), so every tile shows it can be picked.
    void setPick(bool checkable, bool picked);
    bool picked() const { return picked_; }
    void setAcceptsDrops(bool accepts) { setAcceptDrops(accepts); }
    void setDraggable(bool draggable) { draggable_ = draggable; }   // off in the New item wizard
    // A drag of the owner's own in place of the system one (the Slates tab: the slate's shape follows the pointer and
    // turns while dragged); called with the pointer's screen position once the mouse has moved far enough.
    void setDragStarter(std::function<void(const QPoint& global)> start) { dragStarter_ = std::move(start); }
    long long id() const { return id_; }
    QSize sizeHint() const override { return {92, 126}; }

signals:
    void clicked();
    void doubleClicked();
    void menuRequested(const QPoint& global);
    void hovered();
    void left();
    void dropped(long long id);

protected:
    void paintEvent(QPaintEvent*) override;
    void paintPickMark(QPainter& p, const QRectF& r) const;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void enterEvent(QEnterEvent* e) override;
    void leaveEvent(QEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    long long id_ = 0;
    QString rarity_;
    QPixmap picture_;
    QString title_;
    QString emptyLabel_;
    QString corner_;
    QString caption_;
    QColor tint_;
    QString disabledText_;
    bool selected_ = false;
    bool checkable_ = false;
    bool picked_ = false;
    bool draggable_ = true;
    std::function<void(const QPoint&)> dragStarter_;
    bool hover_ = false;
    bool dropHover_ = false;
    QPoint pressPos_;
    bool pressed_ = false;
};

// The inventory: tiles in as many columns as fit, reflowed on resize.
class TileGrid : public QWidget {
public:
    explicit TileGrid(QWidget* parent = nullptr) : QWidget(parent) {}
    void setTiles(const std::vector<ItemTile*>& tiles);   // takes ownership; deletes the previous ones
    const std::vector<ItemTile*>& tiles() const { return tiles_; }
    // Items dragged onto the grid: `accepts(id)` says whether item `id` may land here (a worn item, taken off);
    // `dropped(id)` when it does.
    void setDropHandler(std::function<bool(long long)> accepts, std::function<void(long long)> dropped);
    QSize sizeHint() const override;
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override;

protected:
    void resizeEvent(QResizeEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    void place();
    std::vector<ItemTile*> tiles_;
    std::function<bool(long long)> accepts_;
    std::function<void(long long)> dropped_;
    bool dropHover_ = false;
};

// Batch selection for an inventory grid (owner, 2026-11-22: "batch delete items from the inventories, both slate and
// gear"): Ctrl-click adds or removes a tile, Shift-click adds the tiles from the last one clicked, and Select turns on
// a select mode where a plain click ticks. Select all ticks every tile the grid shows (the search's), Clear unticks;
// Delete asks the editor to delete the ticked ones (deleteRequested). Only shown tiles stay ticked: the grids hold what
// is not worn or not on the board, so worn items and placed slates are never deleted.
// The batch Delete's one question: "Delete 3 items from the inventory?" with their names (the first 10) and `note`.
bool confirmBatchDelete(QWidget* parent, const QString& title, const QString& question, const QStringList& names,
                        const QString& note);

class InventoryPicker : public QWidget {
    Q_OBJECT

public:
    explicit InventoryPicker(QWidget* parent = nullptr);
    // After the editor fills `grid`: its tiles in order (Select all, Shift ranges); ticks on tiles it no longer shows go.
    void setShown(TileGrid* grid);
    // A tile clicked with `mods` held; `current` is the editor's selected tile (0 none), where a first Ctrl-click or
    // a Shift range starts. True when it was a pick (the editor then leaves its selection alone).
    bool click(long long id, Qt::KeyboardModifiers mods, long long current = 0);
    std::vector<long long> picked() const;   // in the grid's order
    bool selectMode() const;
    void setSelectMode(bool on);
    void selectAll();
    void clear();

signals:
    void deleteRequested();

private:
    void showPicks();
    TileGrid* grid_ = nullptr;
    std::vector<long long> shown_;
    std::set<long long> picked_;
    long long anchor_ = 0;
    QPushButton* mode_;
    QPushButton* all_;
    QPushButton* clear_;
    QPushButton* delete_;
};

// The hover card, a borderless tool window beside the tile it describes.
class ItemCardPopup : public QFrame {
    Q_OBJECT

public:
    explicit ItemCardPopup(QWidget* parent = nullptr);
    void showCard(const ItemCard& card, const QRect& tileGlobal);
    // The game's Details view: tier boxes, section headings with their counts and each roll's range.
    void setDetails(bool on) { details_ = on; }
    bool details() const { return details_; }

private:
    QWidget* content_ = nullptr;
    bool details_ = false;
};
