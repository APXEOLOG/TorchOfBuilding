#pragma once

#include <nlohmann/json.hpp>

#include <QColor>
#include <QFrame>
#include <QRect>
#include <QString>
#include <QPixmap>
#include <QStringList>
#include <QPointer>
#include <QScreen>
#include <QTimer>

#include <vector>

class QLabel;
class QVBoxLayout;

// A tag's colour on skill cards: damage types and skill kinds each have their own theme colour; any other tag
// gets a steady colour from its name.
QColor tagColor(const QString& tag);

// `count` gold stars of `of`, the rest dim, `size` pixels high.
QPixmap starRow(int count, int of = 5, int size = 15);

// A row of tags, each in a rounded bubble of its colour, wrapping onto more rows when needed.
class TagBubbles : public QWidget {
public:
    explicit TagBubbles(QWidget* parent = nullptr);
    void setTags(const QStringList& tags);
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    // Each bubble's place for this width.
    std::vector<QRectF> place(int width) const;
    QStringList tags_;
};

// The hover card for a skill or support, as the game shows it: icon and name, its kind and level, a Tags section,
// its stats and the card's lines at that level. One card is shared; it follows the hover and never takes focus.
class SkillCard : public QFrame {
public:
    // A slotted Noble/Magnificent support's or Activation Medium's roll: its stars (canvas supports, 1-5) with their
    // "+X% additional damage", the card's own lines, and the rolled lines with each one's tier (-1: no tier).
    struct Roll {
        int stars = 0;
        double starBonus = 0.0;
        QStringList fixed;
        std::vector<std::pair<QString, int>> rolled;
    };

    // `card` from skills.json (nullptr for a support with no card, which shows its name only), `level` 0 when no
    // level applies, `note` rich text under the lines (a dropdown's DPS change), `roll` a slotted support's roll in
    // place of the card's level text. Shown beside `anchor` (global), kept on its screen.
    static void showFor(const nlohmann::json* card, const QString& name, int level, const QString& note,
                        const QRect& anchor, const Roll* roll = nullptr, QScreen* screen = nullptr);
    // Hides after a moment, unless another hover shows a card first (moving between rows and hexagons does not blink).
    static void hideCard();
    static void hideNow();
    static SkillCard* instance();

    // The card's lines at `level`: that level's text, else the card's first description block.
    static QStringList linesAt(const nlohmann::json& card, int level);

private:
    SkillCard();
    void fill(const nlohmann::json* card, const QString& name, int level, const QString& note, const Roll* roll);
    QVBoxLayout* layout_ = nullptr;
    // Where a card of `size` goes: beside the anchor on the side with room, wholly on the anchor's screen.
    QPoint placeFor(const QSize& size) const;
    QRect anchor_;
    QPointer<QScreen> screen_;   // the hovered widget's screen (found by position, a screen can be missed)
    QString shown_;   // what the card holds now, so the same hover does not rebuild it
    QTimer hideTimer_;
};
