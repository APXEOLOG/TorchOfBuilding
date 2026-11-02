#pragma once

#include <QAbstractButton>
#include <QColor>
#include <QPixmap>
#include <QString>

#include <functional>

#include <nlohmann/json.hpp>

// Game-style pieces of the Skills tab: hexagon buttons for skills and supports, and the board that lays the
// five support slots out around the selected skill.

// A skill's colour from its card tags (the damage type it deals, or support/passive colours), for slots without an icon.
QColor skillColor(const nlohmann::json* card);

// Skill icons from the scraper's "icons" command (data/icons/<slug>.png), when they were downloaded.
void setSkillIconDir(const QString& dir);
QPixmap skillIcon(const nlohmann::json* card);
QPixmap skillIcon(const nlohmann::json* card, const QString& name);   // falls back to <name slug>.png without a card

// A pointy-top hexagon with the skill's initials, and its name underneath. Empty slots show a "+", locked
// ones a padlock; `badge` is a small line under the name (e.g. "+50 Energy").
class HexButton : public QAbstractButton {
    Q_OBJECT

public:
    explicit HexButton(int hexSize, bool showName = true, QWidget* parent = nullptr);
    void setSkill(const QString& name, const QColor& color, const QPixmap& icon = {});   // empty name: an empty slot
    void setBadge(const QString& badge, bool warn = false);
    void setLocked(bool locked);
    void setPill(const QString& pill, const QColor& color);     // "Active Skill" under the centre skill
    void setOnDark(bool onDark) { onDark_ = onDark; }           // light text, for the board's dark backdrop
    // Drag and drop between slots: `id` names this slot ("active:2", "support:4"); empty means it cannot be
    // dragged. A drop is offered only where `canDrop(sourceId)` allows it, then `onDrop(sourceId)` runs.
    void setDragId(const QString& id) { dragId_ = id; }
    std::function<bool(const QString&)> canDrop;
    std::function<void(const QString&)> onDrop;
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    int hex_;
    QString dragId_;
    QPoint pressPos_;
    bool dropTarget_ = false;
    bool showName_;
    QString name_, badge_, pill_;
    QColor color_, pillColor_;
    QPixmap icon_;
    bool warn_ = false, locked_ = false, onDark_ = false;
};

// The backdrop behind the support slots: a dark blue (active) or red (passive) glow with the hexagon's
// spokes, and the Energy count in the top-right corner. Children are placed by the owner.
class SkillBoard : public QWidget {
    Q_OBJECT

public:
    explicit SkillBoard(QWidget* parent = nullptr);
    void setPassive(bool passive);
    void setEnergy(double total, double spent);
    // Centre of the board and the distance from it to each support slot (fixed: the slots do not spread as the window grows).
    QPoint centre() const;
    int radius() const;
    QPoint slotCentre(int slot) const;   // 0-based support slot: 0 on top, then counter-clockwise

signals:
    void resized();

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    bool passive_ = false;
    double total_ = -1, spent_ = 0;
};
