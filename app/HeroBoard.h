#pragma once

#include <QColor>
#include <QPixmap>
#include <QPointF>
#include <QWidget>

#include <vector>

// One circle on the Hero Trait board: a trait, a trait group (Creative Genius: one hex holding several traits, opened
// as small orbs around it), one of those orbs, a Hero Memory slot, or one of Ranger of Glory's Special Ammo slots
// (hexes round the base trait, each holding a support or a "+"). Positions are in the board's 1000 x 640 canvas,
// which is scaled to fit the widget.
struct BoardNode {
    enum Kind { Trait, Group, Option, Memory, Ammo };
    Kind kind = Trait;
    QString name;          // the trait; for a memory slot its caption ("Origin", "Special")
    QPixmap icon;
    QPointF at;
    double radius = 34;
    bool hex = false;      // drawn in a hexagon frame (the column layout's trait slots)
    bool picked = false;   // lit, with its level under it
    bool dim = false;      // can be picked, not picked
    bool locked = false;   // not reachable yet (padlock)
    int level = 0;         // "LV.n" under a picked trait
    QPixmap badge;         // the memory that levels it (tree layout), top right
    QString below;         // text under a memory slot ("Lv 50"); empty with no memory: a "+"
    QColor fill;           // a memory slot's colour: its memory's rarity (none: dark)
    bool revived = false;  // a memory slot's memory carries a revival: the game's half moon, top left; a trait the
                           // revival opens (the fourth trait): the half moon top right, as in game
    int tier = -1;         // trait column (0-2), memory slot (0-3) or Special Ammo slot (0-2)
    int group = 0;         // 0 the first trait group of its column, 1 the second
};

struct BoardLink {
    int from;
    int to;
    bool lit;
    bool bent = false;   // drawn as a curve through `via` (a quadratic curve's control point), as the game draws some
    QPointF via;
};

// The Hero Trait board, drawn as the game draws it: lines between traits, lit picked traits, dimmed choices, padlocks.
class TraitBoard : public QWidget {
    Q_OBJECT

public:
    explicit TraitBoard(QWidget* parent = nullptr);
    void setScene(std::vector<BoardNode> nodes, std::vector<BoardLink> links, const QString& footer, bool swirl,
                  QPointF swirlAt);
    void setAccent(const QColor& accent);
    const std::vector<BoardNode>& nodes() const { return nodes_; }
    const std::vector<BoardLink>& links() const { return links_; }
    QRect nodeRect(int index) const;   // in widget coordinates
    QSize sizeHint() const override { return {860, 560}; }
    QSize minimumSizeHint() const override { return {620, 420}; }

signals:
    void clicked(int index);
    void hovered(int index);   // -1: off every node
    void rightClicked(int index);

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;

private:
    double scale() const;
    QPointF origin() const;
    QPointF toWidget(QPointF p) const;
    int nodeAt(QPointF widgetPos) const;

    std::vector<BoardNode> nodes_;
    std::vector<BoardLink> links_;
    QString footer_;
    bool swirl_ = false;
    QPointF swirlAt_;
    QColor accent_ = QColor("#b07ae8");
    int hover_ = -1;
};
