#include "SkillBoard.h"

#include <QApplication>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>

#include <algorithm>
#include <cmath>

namespace {

QPainterPath hexagon(QPointF c, double r) {
    QPainterPath p;
    for (int i = 0; i < 6; ++i) {
        const double a = M_PI / 180.0 * (60.0 * i - 90.0);   // pointy top
        const QPointF v(c.x() + r * std::cos(a), c.y() + r * std::sin(a));
        if (i == 0) p.moveTo(v);
        else p.lineTo(v);
    }
    p.closeSubpath();
    return p;
}

bool hasTag(const nlohmann::json* card, const char* tag) {
    if (!card) return false;
    const auto tags = card->value("tags", nlohmann::json::array());
    return std::find(tags.begin(), tags.end(), tag) != tags.end();
}

// "Spectral Slash" -> "SS", "Precise: Weapon Amplification" -> "WA".
QString initials(const QString& name) {
    QString n = name.contains(':') ? name.section(':', 1).trimmed() : name;
    QString out;
    for (const QString& w : n.split(' ', Qt::SkipEmptyParts))
        if (w[0].isLetter() && out.size() < 2) out += w[0].toUpper();
    return out.isEmpty() ? n.left(2) : out;
}

} // namespace

namespace {
QString& iconDir() {
    static QString dir;
    return dir;
}
} // namespace

void setSkillIconDir(const QString& dir) { iconDir() = dir; }

QPixmap skillIcon(const nlohmann::json* card) {
    static QHash<QString, QPixmap> cache;
    if (!card || iconDir().isEmpty()) return {};
    // A hand-kept card may name another picture under data/icons ("icon": Cold Pulse shows its trait's).
    const QString file = card->contains("icon") ? QString::fromStdString(card->value("icon", ""))
                                                : QString::fromStdString(card->value("slug", "")) + ".png";
    if (file.isEmpty() || file == ".png") return {};
    auto it = cache.find(file);
    if (it == cache.end()) it = cache.insert(file, QPixmap(QDir(iconDir()).filePath(file)));
    return *it;
}

QPixmap skillIcon(const nlohmann::json* card, const QString& name) {
    if (card) return skillIcon(card);
    // Supports with no card, such as Clockwork Core from Youga's traits: an icon saved under the name's slug.
    QString slug = name;
    slug.remove('\'').replace(' ', '_');
    if (slug.isEmpty()) return {};
    const nlohmann::json byName = {{"slug", slug.toStdString()}};
    return skillIcon(&byName);
}

QColor skillColor(const nlohmann::json* card) {
    if (hasTag(card, "Support")) return QColor(46, 160, 120);
    if (card && card->value("category", "") == "passive") return QColor(150, 120, 120);
    if (hasTag(card, "Fire")) return QColor(222, 104, 40);
    if (hasTag(card, "Cold")) return QColor(70, 150, 230);
    if (hasTag(card, "Lightning")) return QColor(214, 170, 40);
    if (hasTag(card, "Erosion")) return QColor(150, 80, 200);
    if (hasTag(card, "Physical")) return QColor(170, 175, 190);
    return QColor(120, 130, 150);
}

namespace {
constexpr const char* kSlotMime = "application/x-tob-skill-slot";
}

HexButton::HexButton(int hexSize, bool showName, QWidget* parent)
    : QAbstractButton(parent), hex_(hexSize), showName_(showName) {
    setCursor(Qt::PointingHandCursor);
    setAcceptDrops(true);
}

void HexButton::mousePressEvent(QMouseEvent* e) {
    pressPos_ = e->pos();
    QAbstractButton::mousePressEvent(e);
}

// Dragging a filled slot carries its id; the slot under the cursor decides whether it can take it.
void HexButton::mouseMoveEvent(QMouseEvent* e) {
    if (!(e->buttons() & Qt::LeftButton) || dragId_.isEmpty() || name_.isEmpty() ||
        (e->pos() - pressPos_).manhattanLength() < QApplication::startDragDistance()) {
        QAbstractButton::mouseMoveEvent(e);
        return;
    }
    setDown(false);
    auto* mime = new QMimeData;
    mime->setData(kSlotMime, dragId_.toUtf8());
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    QPixmap face = grab(QRect(0, 0, width(), hex_ + 6));
    drag->setPixmap(face);
    drag->setHotSpot(QPoint(width() / 2, hex_ / 2));
    drag->exec(Qt::MoveAction);
}

void HexButton::dragEnterEvent(QDragEnterEvent* e) {
    const QString source = QString::fromUtf8(e->mimeData()->data(kSlotMime));
    if (source.isEmpty() || source == dragId_ || !canDrop || !canDrop(source)) return;
    dropTarget_ = true;
    update();
    e->acceptProposedAction();
}

void HexButton::dragLeaveEvent(QDragLeaveEvent*) {
    dropTarget_ = false;
    update();
}

void HexButton::dropEvent(QDropEvent* e) {
    dropTarget_ = false;
    update();
    const QString source = QString::fromUtf8(e->mimeData()->data(kSlotMime));
    e->acceptProposedAction();
    if (onDrop) onDrop(source);
}

void HexButton::setSkill(const QString& name, const QColor& color, const QPixmap& icon) {
    name_ = name;
    color_ = color;
    icon_ = icon;
    setToolTip(name);
    update();
}

void HexButton::setBadge(const QString& badge, bool warn) {
    badge_ = badge;
    warn_ = warn;
    update();
}

void HexButton::setLocked(bool locked) {
    locked_ = locked;
    update();
}

void HexButton::setPill(const QString& pill, const QColor& color) {
    pill_ = pill;
    pillColor_ = color;
    update();
}

QSize HexButton::sizeHint() const {
    const int lines = showName_ ? 1 + (badge_.isEmpty() ? 0 : 1) + (pill_.isEmpty() ? 0 : 1) : 0;
    return {std::max(hex_ + 8, showName_ ? 150 : 0), hex_ + 6 + lines * (fontMetrics().height() + 2)};
}

void HexButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF c(width() / 2.0, hex_ / 2.0 + 3);
    const double r = hex_ / 2.0;

    // Glow under the selected slot, or under a slot that can take what is being dragged.
    if (dropTarget_) {
        QRadialGradient glow(c, r * 1.5);
        glow.setColorAt(0, QColor(255, 210, 110, 170));
        glow.setColorAt(1, QColor(255, 210, 110, 0));
        p.setBrush(glow);
        p.setPen(Qt::NoPen);
        p.drawEllipse(c, r * 1.5, r * 1.5);
    } else if (isChecked()) {
        QRadialGradient glow(c, r * 1.4);
        glow.setColorAt(0, QColor(120, 200, 255, 140));
        glow.setColorAt(1, QColor(120, 200, 255, 0));
        p.setBrush(glow);
        p.setPen(Qt::NoPen);
        p.drawEllipse(c, r * 1.4, r * 1.4);
    }
    const QPainterPath hex = hexagon(c, r);
    const bool empty = name_.isEmpty();
    if (empty) {
        p.setBrush(QColor(25, 45, 75, locked_ ? 150 : 220));
        p.setPen(QPen(QColor(90, 140, 200, locked_ ? 120 : 220), 1.5));
    } else {
        QLinearGradient fill(c.x(), c.y() - r, c.x(), c.y() + r);
        fill.setColorAt(0, color_.lighter(135));
        fill.setColorAt(1, color_.darker(170));
        p.setBrush(fill);
        p.setPen(QPen(isChecked() ? QColor(220, 240, 255) : QColor(230, 230, 230, 170), isChecked() ? 2.5 : 1.5));
    }
    p.drawPath(hex);

    p.setPen(QColor(235, 240, 250));
    QFont f = font();
    if (empty && locked_) {
        // A small padlock: shackle and body.
        const double s = r * 0.32;
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(150, 190, 240), 2));
        p.drawArc(QRectF(c.x() - s * 0.6, c.y() - s * 1.2, s * 1.2, s * 1.3), 0, 180 * 16);
        p.setBrush(QColor(150, 190, 240));
        p.drawRoundedRect(QRectF(c.x() - s * 0.85, c.y() - s * 0.4, s * 1.7, s * 1.3), 2, 2);
    } else if (empty) {
        f.setPointSizeF(r * 0.55);
        p.setFont(f);
        p.drawText(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), Qt::AlignCenter, "+");
    } else if (!icon_.isNull()) {
        p.save();
        p.setClipPath(hexagon(c, r - 1.5));
        p.drawPixmap(QRectF(c.x() - r * 0.95, c.y() - r * 0.95, r * 1.9, r * 1.9), icon_, icon_.rect());
        p.restore();
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(isChecked() ? QColor(220, 240, 255) : QColor(230, 230, 230, 170), isChecked() ? 2.5 : 1.5));
        p.drawPath(hex);
    } else {
        f.setPointSizeF(std::max(7.0, r * 0.38));
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(0, 0, 0, 120));
        p.drawText(QRectF(c.x() - r + 1, c.y() - r + 1, 2 * r, 2 * r), Qt::AlignCenter, initials(name_));
        p.setPen(QColor(250, 252, 255));
        p.drawText(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), Qt::AlignCenter, initials(name_));
    }
    if (!showName_) return;

    // Name, badge and pill underneath.
    p.setFont(font());
    const QFontMetrics fm = fontMetrics();
    double y = hex_ + 6;
    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    p.setPen(onDark_ ? QColor(235, 240, 250) : palette().color(QPalette::WindowText));
    const QString label = empty ? (locked_ ? "Locked" : "Select skill") : name_;
    p.drawText(QRectF(0, y, width(), fm.height()), Qt::AlignHCenter | Qt::AlignTop,
               QFontMetrics(bold).elidedText(label, Qt::ElideRight, width() - 4));
    y += fm.height() + 2;
    p.setFont(font());
    if (!badge_.isEmpty()) {
        p.setPen(warn_ ? QColor(230, 90, 90) : QColor(120, 175, 235));
        p.drawText(QRectF(0, y, width(), fm.height()), Qt::AlignHCenter | Qt::AlignTop, badge_);
        y += fm.height() + 2;
    }
    if (!pill_.isEmpty()) {
        const int w = fm.horizontalAdvance(pill_) + 18;
        const QRectF pill((width() - w) / 2.0, y, w, fm.height() + 2);
        p.setPen(Qt::NoPen);
        p.setBrush(pillColor_.darker(250));
        p.drawRoundedRect(pill, pill.height() / 2, pill.height() / 2);
        p.setPen(pillColor_.lighter(140));
        p.drawText(pill, Qt::AlignCenter, pill_);
    }
}

SkillBoard::SkillBoard(QWidget* parent) : QWidget(parent) {
    setMinimumSize(720, 600);
    setAutoFillBackground(false);
}

void SkillBoard::setPassive(bool passive) {
    passive_ = passive;
    update();
}

void SkillBoard::setEnergy(double total, double spent) {
    total_ = total;
    spent_ = spent;
    update();
}

QPoint SkillBoard::centre() const { return {width() / 2, height() / 2 + 10}; }

// The slots keep one spacing whatever the window's size (owner, 2026-11-02: as in game, not growing with it).
int SkillBoard::radius() const { return 215; }

// The slots sit on a hexagon stretched sideways (x 1.25), so the side slots clear the top and bottom ones.
QPoint SkillBoard::slotCentre(int slot) const {
    static const double kAngles[] = {-90, -150, 150, 30, -30};
    const double a = M_PI / 180.0 * kAngles[std::clamp(slot, 0, 4)];
    const QPoint c = centre();
    return {c.x() + static_cast<int>(1.25 * radius() * std::cos(a)), c.y() + static_cast<int>(radius() * std::sin(a))};
}

void SkillBoard::resizeEvent(QResizeEvent*) { emit resized(); }

namespace {

// A faint rune: a few strokes chosen by `seed` in a box of `size` (the game's background script, drawn, not a font).
void drawRune(QPainter& p, QPointF at, double size, unsigned seed) {
    static const QLineF strokes[] = {
        {0.5, 0.0, 0.5, 1.0}, {0.0, 0.0, 1.0, 0.5}, {1.0, 0.0, 0.0, 0.5}, {0.5, 0.0, 1.0, 0.35}, {0.5, 0.35, 0.0, 0.7},
        {0.0, 0.3, 1.0, 0.3},  {0.2, 0.0, 0.2, 1.0}, {0.8, 0.0, 0.8, 1.0}, {0.2, 0.5, 0.8, 0.5}, {0.5, 0.5, 1.0, 1.0},
    };
    for (int i = 0; i < 3; ++i) {
        const QLineF& l = strokes[(seed >> (i * 4)) % std::size(strokes)];
        p.drawLine(QPointF(at.x() + l.x1() * size * 0.6, at.y() + l.y1() * size),
                   QPointF(at.x() + l.x2() * size * 0.6, at.y() + l.y2() * size));
    }
}

} // namespace

// The board as the game's: a deep blue (red for a passive skill) ground lit from the centre, faint runes, hexagon
// frames round the skill, light streaks and two waves crossing behind it, and the spokes to the support slots.
void SkillBoard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor deep = passive_ ? QColor(30, 14, 20) : QColor(11, 21, 38);
    const QColor glow = passive_ ? QColor(120, 38, 48) : QColor(32, 78, 140);
    const QColor line = passive_ ? QColor(255, 150, 150) : QColor(130, 190, 255);
    p.fillRect(rect(), deep);
    const QPointF c = centre();
    const double r = radius();
    QRadialGradient g(c, r * 1.7);
    g.setColorAt(0, glow);
    g.setColorAt(0.55, glow.darker(170));
    g.setColorAt(1, deep);
    p.setBrush(g);
    p.setPen(Qt::NoPen);
    p.drawEllipse(c, r * 1.7, r * 1.7);

    // Runes, scattered the same way every time.
    unsigned seed = 2166136261u;
    QColor rune = line;
    rune.setAlpha(22);
    p.setPen(QPen(rune, 1.4));
    for (int i = 0; i < 70; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const double x = (seed >> 8) % 10000 / 10000.0 * width();
        seed = seed * 1664525u + 1013904223u;
        const double y = (seed >> 8) % 10000 / 10000.0 * height();
        if (std::hypot(x - c.x(), y - c.y()) < r * 0.75) continue;   // clear round the skill
        drawRune(p, QPointF(x, y), 14 + (seed % 9), seed);
    }

    // Light streaks from the edges, as the screenshot's.
    for (int i = 0; i < 9; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const double x = (seed >> 8) % 10000 / 10000.0 * width();
        seed = seed * 1664525u + 1013904223u;
        const double y = (seed >> 8) % 10000 / 10000.0 * height();
        const double len = 60 + seed % 90;
        QColor streak = line;
        streak.setAlpha(55);
        QLinearGradient sg(x, y, x + len, y - len * 0.45);
        sg.setColorAt(0, QColor(streak.red(), streak.green(), streak.blue(), 0));
        sg.setColorAt(0.5, streak);
        sg.setColorAt(1, QColor(streak.red(), streak.green(), streak.blue(), 0));
        p.setPen(QPen(QBrush(sg), 1.3));
        p.drawLine(QPointF(x, y), QPointF(x + len, y - len * 0.45));
    }

    // Hexagon frames round the skill: a wide faint one through the support slots and a brighter inner one.
    p.setBrush(Qt::NoBrush);
    QColor frame = line;
    frame.setAlpha(34);
    p.setPen(QPen(frame, 1.2));
    p.drawPath(hexagon(c, r * 1.02));
    frame.setAlpha(70);
    p.setPen(QPen(frame, 1.4));
    p.drawPath(hexagon(c, r * 0.58));
    frame.setAlpha(28);
    p.setPen(QPen(frame, 8));
    p.drawPath(hexagon(c, r * 0.58));

    // Two waves crossing behind the skill.
    for (int w = 0; w < 2; ++w) {
        QPainterPath wave;
        const double span = r * 2.1;
        for (int i = 0; i <= 80; ++i) {
            const double t = i / 80.0;
            const double x = c.x() - span + t * span * 2;
            const double y = c.y() + 26 + (w ? -1 : 1) * 22 * std::sin(t * M_PI * 2.0);
            if (i == 0) wave.moveTo(x, y);
            else wave.lineTo(x, y);
        }
        QLinearGradient wg(c.x() - span, 0, c.x() + span, 0);
        QColor wc = line;
        wc.setAlpha(0);
        wg.setColorAt(0, wc);
        wc.setAlpha(90);
        wg.setColorAt(0.5, wc);
        wc.setAlpha(0);
        wg.setColorAt(1, wc);
        p.setPen(QPen(QBrush(wg), 1.2));
        p.drawPath(wave);
    }

    // Spokes from the centre skill to its support slots.
    p.setPen(QPen(passive_ ? QColor(255, 140, 140, 60) : QColor(120, 180, 255, 80), 1.2));
    for (int k = 0; k < 5; ++k) p.drawLine(c, QPointF(slotCentre(k)));

    if (total_ >= 0) {
        QFont f = font();
        p.setFont(f);
        p.setPen(QColor(170, 190, 215));
        const QRectF box(width() - 190, 10, 175, 20);
        p.drawText(box, Qt::AlignRight, "Energy");
        f.setPointSizeF(f.pointSizeF() * 1.5);
        f.setBold(true);
        p.setFont(f);
        p.setPen(spent_ > total_ ? QColor(240, 100, 100) : QColor(235, 240, 250));
        p.drawText(QRectF(width() - 190, 30, 175, 30), Qt::AlignRight,
                   QString("%1/%2").arg(spent_, 0, 'f', 0).arg(total_, 0, 'f', 0));
    }
}
