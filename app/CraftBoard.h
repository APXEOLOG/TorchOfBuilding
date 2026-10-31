#pragma once

#include <QColor>
#include <QPixmap>
#include <QString>
#include <QWidget>

#include <vector>

class QHBoxLayout;

// The Crafter's game-style pieces (owner's screenshots, 2026-10-31).

// One affix slot of the item, as the game's crafting screen draws it: a strip of the tier's colour on the left with
// the tier box (or a blend's pot, a Sequence's ring) inside it, the line in large wrapped text, and a ring on the
// right that shows a check when the slot is selected. An empty slot reads "Empty affix".
class BoardSlot : public QWidget {
    Q_OBJECT

public:
    explicit BoardSlot(QWidget* parent = nullptr);
    // tier: "T1", "T0+"...; empty with no icon for a plain line. icon: drawn in the strip instead of a tier box.
    void setContent(const QString& text, const QString& tier, const QColor& colour, const QPixmap& icon = {},
                    bool empty = false, const QColor& textColour = {});
    void setSelected(bool selected);
    QString text() const { return text_; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override { return {380, heightForWidth(380)}; }

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    QFont textFont() const;
    QString text_, tier_;
    QColor colour_, textColour_;
    QPixmap icon_;
    bool empty_ = false, selected_ = false, hover_ = false;
};

// One possible affix in the picker: white wrapped text on a grey box, the tier box on the right; dimmed with the
// game's reason in brackets when it cannot be added.
class PickRow : public QWidget {
    Q_OBJECT

public:
    explicit PickRow(QWidget* parent = nullptr);
    void setContent(const QString& text, const QString& tier, const QColor& colour, bool enabled, const QString& why = {});
    void setSelected(bool selected);
    QString text() const { return text_; }
    bool available() const { return enabled_; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override { return {420, heightForWidth(420)}; }

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    QString shown() const;
    QFont textFont() const;
    QString text_, tier_, why_;
    QColor colour_;
    bool enabled_ = true, selected_ = false, hover_ = false;
};

// "Tier:" and a row of tier boxes to pick from; the chosen one is lit.
class TierBar : public QWidget {
    Q_OBJECT

public:
    explicit TierBar(QWidget* parent = nullptr);
    void setTiers(const std::vector<std::string>& tiers, const std::string& chosen);   // "7" ... "1", "0"
    std::string chosen() const { return chosen_; }

signals:
    void tierChosen(const std::string& tier);

private:
    QHBoxLayout* boxes_;
    std::string chosen_;
};
