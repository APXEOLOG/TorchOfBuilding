#include "HeroBoard.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

constexpr double kWidth = 1000, kHeight = 640;

QPainterPath hexagon(QPointF c, double r) {
    QPainterPath path;
    for (int k = 0; k < 6; ++k) {
        const double a = (60.0 * k - 90.0) * std::numbers::pi / 180.0;
        const QPointF p(c.x() + r * std::cos(a), c.y() + r * std::sin(a));
        if (k == 0) path.moveTo(p);
        else path.lineTo(p);
    }
    path.closeSubpath();
    return path;
}

// A padlock, as the game puts on traits that cannot be reached yet.
void drawPadlock(QPainter& p, QPointF c, double r) {
    p.save();
    p.setPen(QPen(QColor(200, 200, 205, 200), r * 0.12));
    p.setBrush(Qt::NoBrush);
    p.drawArc(QRectF(c.x() - r * 0.28, c.y() - r * 0.55, r * 0.56, r * 0.6), 0, 180 * 16);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(200, 200, 205, 210));
    p.drawRoundedRect(QRectF(c.x() - r * 0.42, c.y() - r * 0.25, r * 0.84, r * 0.62), r * 0.1, r * 0.1);
    p.setBrush(QColor(40, 40, 46));
    p.drawEllipse(QPointF(c.x(), c.y() + r * 0.04), r * 0.08, r * 0.08);
    p.restore();
}

// "LV.3" in a dark pill.
void drawPill(QPainter& p, QPointF top, const QString& text, double height) {
    QFont f = p.font();
    f.setPixelSize(static_cast<int>(height * 0.68));
    f.setBold(true);
    p.setFont(f);
    const double w = QFontMetricsF(f).horizontalAdvance(text) + height;
    const QRectF r(top.x() - w / 2, top.y(), w, height);
    p.setPen(QPen(QColor(150, 150, 170, 160), 1));
    p.setBrush(QColor(18, 20, 30, 230));
    p.drawRoundedRect(r, height / 2, height / 2);
    p.setPen(QColor("#e8e4f0"));
    p.drawText(r, Qt::AlignCenter, text);
}

// A picture at its own shape, as large as fits w x h, centred on c (the memory pictures are 112 x 160).
void drawFitted(QPainter& p, QPointF c, double w, double h, const QPixmap& pm) {
    const QSizeF size = QSizeF(pm.size()).scaled(w, h, Qt::KeepAspectRatio);
    p.drawPixmap(QRectF(c.x() - size.width() / 2, c.y() - size.height() / 2, size.width(), size.height()), pm, pm.rect());
}

// The game's Memory Revival mark: a white half moon in a blue disc.
void drawMoon(QPainter& p, QPointF c, double r) {
    p.save();
    QRadialGradient disc(c, r);
    disc.setColorAt(0.0, QColor("#7ab8ff"));
    disc.setColorAt(1.0, QColor("#2a64d8"));
    p.setPen(QPen(QColor("#cfe4ff"), 1.6));
    p.setBrush(disc);
    p.drawEllipse(c, r, r);
    QPainterPath moon;
    moon.addEllipse(c, r * 0.62, r * 0.62);
    QPainterPath bite;
    bite.addEllipse(c + QPointF(r * 0.34, -r * 0.22), r * 0.52, r * 0.52);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255));
    p.drawPath(moon.subtracted(bite));
    p.restore();
}

} // namespace

TraitBoard::TraitBoard(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setAttribute(Qt::WA_TranslucentBackground);
}

void TraitBoard::setScene(std::vector<BoardNode> nodes, std::vector<BoardLink> links, const QString& footer, bool swirl,
                          QPointF swirlAt) {
    nodes_ = std::move(nodes);
    links_ = std::move(links);
    footer_ = footer;
    swirl_ = swirl;
    swirlAt_ = swirlAt;
    hover_ = -1;
    update();
}

void TraitBoard::setAccent(const QColor& accent) {
    accent_ = accent;
    update();
}

double TraitBoard::scale() const { return std::min(width() / kWidth, height() / kHeight); }

QPointF TraitBoard::origin() const {
    const double s = scale();
    return {(width() - kWidth * s) / 2, (height() - kHeight * s) / 2};
}

QPointF TraitBoard::toWidget(QPointF p) const { return origin() + p * scale(); }

QRect TraitBoard::nodeRect(int index) const {
    if (index < 0 || index >= static_cast<int>(nodes_.size())) return {};
    const BoardNode& n = nodes_[index];
    const QPointF c = toWidget(n.at);
    const double r = n.radius * scale();
    return QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r).toAlignedRect();
}

int TraitBoard::nodeAt(QPointF pos) const {
    // Orbs sit over their group: the last drawn wins.
    for (int i = static_cast<int>(nodes_.size()) - 1; i >= 0; --i) {
        const QPointF c = toWidget(nodes_[i].at);
        const double r = nodes_[i].radius * scale();
        if (QLineF(c, pos).length() <= r) return i;
    }
    return -1;
}

void TraitBoard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const double s = scale();
    p.translate(origin());
    p.scale(s, s);

    // The column layout's swirl behind the base trait.
    if (swirl_) {
        for (int k = 0; k < 4; ++k) {
            QColor c = accent_;
            c.setAlpha(110 - k * 22);
            p.setPen(QPen(c, 1.6));
            p.setBrush(Qt::NoBrush);
            const double r = 70 + k * 26;
            p.drawArc(QRectF(swirlAt_.x() - r, swirlAt_.y() - r * 0.92, 2 * r, 2 * r * 0.92), (k * 70) * 16, 250 * 16);
        }
    }

    for (const BoardLink& l : links_) {
        if (l.from < 0 || l.to < 0 || l.from >= static_cast<int>(nodes_.size()) || l.to >= static_cast<int>(nodes_.size())) continue;
        QColor c = l.lit ? QColor(235, 230, 245) : QColor(150, 150, 175, 90);
        p.setPen(QPen(c, l.lit ? 3 : 1.6));
        if (l.bent) {
            QPainterPath curve(nodes_[l.from].at);
            curve.quadTo(l.via, nodes_[l.to].at);
            p.setBrush(Qt::NoBrush);
            p.drawPath(curve);
        } else {
            p.drawLine(nodes_[l.from].at, nodes_[l.to].at);
        }
    }

    for (int i = 0; i < static_cast<int>(nodes_.size()); ++i) {
        const BoardNode& n = nodes_[i];
        const double r = n.radius;
        const bool hot = i == hover_;
        QPainterPath shape;
        if (n.hex) shape = hexagon(n.at, r);
        else shape.addEllipse(n.at, r, r);

        if (n.kind == BoardNode::Ammo) {
            // A Special Ammo slot: its support's icon in a hex, or a blue "+" on black when empty.
            shape = hexagon(n.at, r);
            p.save();
            p.setClipPath(shape);
            p.fillPath(shape, n.icon.isNull() ? QColor(10, 12, 18) : QColor(18, 26, 44));
            if (!n.icon.isNull()) p.drawPixmap(QRectF(n.at.x() - r, n.at.y() - r, 2 * r, 2 * r), n.icon, n.icon.rect());
            p.restore();
            p.setPen(QPen(hot ? QColor("#f2d070") : n.icon.isNull() ? QColor("#3c4250") : QColor("#8fb8f0"), hot ? 3 : 2.2));
            p.setBrush(Qt::NoBrush);
            p.drawPath(shape);
            if (n.icon.isNull()) {
                p.setPen(QPen(QColor("#4f8fe6"), r * 0.2, Qt::SolidLine, Qt::FlatCap));
                p.drawLine(QPointF(n.at.x() - r * 0.5, n.at.y()), QPointF(n.at.x() + r * 0.5, n.at.y()));
                p.drawLine(QPointF(n.at.x(), n.at.y() - r * 0.5), QPointF(n.at.x(), n.at.y() + r * 0.5));
            }
            continue;
        }
        if (n.kind == BoardNode::Memory) {
            // A memory slot: a dark ring, the memory's picture, or a "+" to add one.
            QRadialGradient glow(n.at, r * 1.35);
            QColor g = n.icon.isNull() ? QColor(0, 0, 0, 0) : QColor(240, 140, 40, 120);
            glow.setColorAt(0.6, g);
            glow.setColorAt(1.0, QColor(0, 0, 0, 0));
            p.setPen(Qt::NoPen);
            p.setBrush(glow);
            p.drawEllipse(n.at, r * 1.35, r * 1.35);
            if (n.fill.isValid()) {
                // The installed memory's rarity, deeper in the middle as in the game.
                QRadialGradient inside(n.at, r);
                inside.setColorAt(0.0, n.fill.darker(260));
                inside.setColorAt(0.75, n.fill.darker(150));
                inside.setColorAt(1.0, n.fill);
                p.setBrush(inside);
            } else {
                p.setBrush(QColor(14, 14, 18));
            }
            p.setPen(QPen(hot ? QColor("#f2d070") : QColor(n.icon.isNull() ? "#3a3a44" : "#d88a2c"), hot ? 3 : 2.5));
            p.drawEllipse(n.at, r, r);
            if (!n.icon.isNull()) {
                // As in the game: the memory fills the ring, a little taller than it.
                drawFitted(p, QPointF(n.at.x(), n.at.y() - r * 0.08), r * 2.0, r * 2.1, n.icon);
            } else {
                p.setPen(QPen(QColor("#f0b030"), r * 0.16, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(n.at.x() - r * 0.42, n.at.y()), QPointF(n.at.x() + r * 0.42, n.at.y()));
                p.drawLine(QPointF(n.at.x(), n.at.y() - r * 0.42), QPointF(n.at.x(), n.at.y() + r * 0.42));
            }
            if (!n.below.isEmpty()) drawPill(p, QPointF(n.at.x(), n.at.y() + r * 0.72), n.below, 20);
            if (n.revived) drawMoon(p, QPointF(n.at.x() - r * 0.72, n.at.y() - r * 0.72), r * 0.36);
            continue;
        }

        if (n.picked) {
            // Lit: a glow in the tree's colour.
            QRadialGradient glow(n.at, r * 1.6);
            QColor a = accent_;
            a.setAlpha(170);
            glow.setColorAt(0.55, a);
            glow.setColorAt(1.0, QColor(0, 0, 0, 0));
            p.setPen(Qt::NoPen);
            p.setBrush(glow);
            p.drawEllipse(n.at, r * 1.6, r * 1.6);
        }
        p.save();
        p.setClipPath(shape);
        p.fillPath(shape, QColor(16, 16, 24));
        if (!n.icon.isNull()) {
            p.setOpacity(n.locked ? 0.35 : n.dim ? 0.5 : 1.0);
            const double inset = n.hex ? r * 0.86 : r;
            p.drawPixmap(QRectF(n.at.x() - inset, n.at.y() - inset, 2 * inset, 2 * inset), n.icon, n.icon.rect());
            p.setOpacity(1.0);
        }
        if (n.locked) p.fillPath(shape, QColor(0, 0, 0, 110));
        p.restore();
        const QColor edge = hot ? QColor("#f2d070") : n.picked ? QColor(240, 236, 250) : QColor(150, 150, 170, n.dim ? 130 : 200);
        p.setPen(QPen(edge, n.picked || hot ? 2.6 : 1.6));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
        if (n.locked) drawPadlock(p, n.at, r);
        if (n.kind == BoardNode::Group && !n.picked) {
            // A group whose trait is still to choose: its orbs open on a click.
            QFont f = p.font();
            f.setPixelSize(12);
            p.setFont(f);
            p.setPen(QColor("#e8e4f0"));
            p.drawText(QRectF(n.at.x() - r, n.at.y() + r * 0.15, 2 * r, r * 0.8), Qt::AlignHCenter | Qt::AlignTop, "choose");
        }
        if (n.picked) {
            // The game's tick at the bottom of a picked hex.
            if (n.hex) {
                p.setPen(QPen(QColor(240, 240, 245), 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                const QPointF b(n.at.x(), n.at.y() + r * 0.78);
                p.drawPolyline(QPolygonF({b + QPointF(-6, -5), b + QPointF(-1, 0), b + QPointF(7, -8)}));
            }
            if (n.level > 0) drawPill(p, QPointF(n.at.x(), n.at.y() + r + (n.hex ? 3 : -8)), QString("LV.%1").arg(n.level),
                                      n.kind == BoardNode::Option ? 16 : 22);
        }
        if (!n.badge.isNull()) {
            const QPointF b(n.at.x() + r * 0.74, n.at.y() - r * 0.74);
            const double br = std::max(11.0, r * 0.34);
            p.setPen(QPen(QColor("#c03a30"), 2));
            p.setBrush(QColor(60, 16, 14));
            p.drawEllipse(b, br, br);
            drawFitted(p, b, br * 1.7, br * 1.7, n.badge);
        } else if (n.revived) {
            // The trait a Memory Revival opens (the fourth trait): the revival's half moon where a memory's badge goes.
            drawMoon(p, QPointF(n.at.x() + r * 0.74, n.at.y() - r * 0.74), std::max(11.0, r * 0.34));
        }
    }

    // Captions over the memory slots.
    QFont f = font();
    f.setPixelSize(17);
    p.setFont(f);
    for (const BoardNode& n : nodes_)
        if (n.kind == BoardNode::Memory && !n.name.isEmpty()) {
            p.setPen(n.name == "Special" ? QColor("#f0a050") : QColor("#dcd8e4"));
            p.drawText(QRectF(n.at.x() - 80, n.at.y() - n.radius - 30, 160, 24), Qt::AlignCenter, n.name);
        }
    if (!footer_.isEmpty()) {
        p.setPen(QColor("#dcd8e4"));
        p.drawText(QRectF(0, kHeight - 28, kWidth, 24), Qt::AlignCenter, footer_);
    }
}

void TraitBoard::mouseMoveEvent(QMouseEvent* e) {
    const int at = nodeAt(e->position());
    setCursor(at >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (at == hover_) return;
    hover_ = at;
    update();
    emit hovered(at);
}

void TraitBoard::mousePressEvent(QMouseEvent* e) {
    const int at = nodeAt(e->position());
    if (at < 0) return;
    if (e->button() == Qt::LeftButton) emit clicked(at);
    else if (e->button() == Qt::RightButton) emit rightClicked(at);
}

void TraitBoard::leaveEvent(QEvent*) {
    if (hover_ < 0) return;
    hover_ = -1;
    update();
    emit hovered(-1);
}
