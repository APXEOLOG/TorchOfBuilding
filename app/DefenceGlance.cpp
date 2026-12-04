#include "DefenceGlance.h"

#include <QApplication>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {

constexpr int kHexHeight = 140;   // at most; smaller when the pane is narrow
constexpr int kTop = 2;
constexpr int kTextGap = 8;      // hexagon to its text
constexpr int kMidGap = 24;      // Life column to Mana column
constexpr double kTextScale = 1.25;
constexpr double kRim = 0.11;   // glass rim width, as a share of the height
// Energy Shield's gold share of the Life hexagon: half the Energy Shield / Life ratio, up to 90%. Read off the
// owner's in-game screenshots (146, 714, 1132 and 2967 Energy Shield against 1311 Life), not a game formula.
constexpr double kShieldPerLifeRatio = 0.5;
constexpr double kShieldCap = 0.9;
constexpr double kGlintSeconds = 6.0;   // one trip of the rim glint round the hexagon
constexpr double kPi = std::numbers::pi;

constexpr double kWidthPerHeight = 0.8660254;   // a pointy-topped hexagon's width over its height

QFont textFont(QFont f) {
    f.setPointSizeF(f.pointSizeF() * kTextScale);
    return f;
}

// A pointy-topped hexagon filling `r`: top, upper right, lower right, bottom, lower left, upper left.
std::array<QPointF, 6> corners(const QRectF& r) {
    const double cx = r.center().x(), w = r.width() / 2.0, h = r.height();
    return {QPointF(cx, r.top()),           QPointF(cx + w, r.top() + h * 0.25), QPointF(cx + w, r.top() + h * 0.75),
            QPointF(cx, r.bottom()),        QPointF(cx - w, r.top() + h * 0.75), QPointF(cx - w, r.top() + h * 0.25)};
}

QPainterPath hexagon(const QRectF& r) {
    const auto c = corners(r);
    QPainterPath p;
    p.addPolygon(QPolygonF({c[0], c[1], c[2], c[3], c[4], c[5], c[0]}));
    return p;
}

QRectF inset(const QRectF& r, double by) { return r.adjusted(by * 0.866, by, -by * 0.866, -by); }

QLinearGradient vertical(const QRectF& r, const QColor& top, const QColor& bottom) {
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0.0, top);
    g.setColorAt(1.0, bottom);
    return g;
}

QColor alpha(QColor c, double a) {
    c.setAlphaF(std::clamp(a, 0.0, 1.0));
    return c;
}

// A soft round blob of `c`, fading out at `radius`.
void blob(QPainter& p, const QRectF& area, QPointF at, double radius, const QColor& c) {
    QRadialGradient g(at, radius);
    g.setColorAt(0.0, c);
    g.setColorAt(1.0, alpha(c, 0.0));
    p.fillRect(area, g);
}

struct Liquid {
    QColor light, dark, cloud, crest;
};

// The churning liquid: a dark body, drifting lighter and darker clouds, and a bright crest near the top that pulses.
void paintLiquid(QPainter& p, const QRectF& r, const Liquid& look, double t, double seed) {
    p.fillRect(r, vertical(r, look.light, look.dark));
    const double w = r.width(), h = r.height();
    for (int i = 0; i < 3; ++i) {
        const double s = seed + i * 2.1;
        const QPointF at(r.left() + w * (0.5 + 0.28 * std::sin(t * 0.31 + s)),
                         r.top() + h * (0.55 + 0.22 * std::cos(t * 0.23 + s * 1.7)));
        blob(p, r, at, w * (0.32 + 0.06 * std::sin(t * 0.5 + s)), alpha(look.cloud, 0.45));
    }
    blob(p, r, QPointF(r.left() + w * (0.5 + 0.2 * std::sin(t * 0.27 + seed + 1.0)), r.top() + h * 0.8), w * 0.35,
         alpha(look.dark, 0.6));
    const QPointF crest(r.left() + w * (0.47 + 0.07 * std::sin(t * 0.6 + seed)), r.top() + h * 0.2);
    blob(p, r, crest, w * 0.34, alpha(look.crest, 0.55 + 0.25 * std::sin(t * 1.3 + seed)));
    blob(p, r, crest + QPointF(w * 0.05 * std::cos(t * 0.9 + seed), h * 0.02), w * 0.14,
         alpha(look.crest.lighter(130), 0.5 + 0.3 * std::sin(t * 1.7 + seed * 2.0)));
}

// The Life missing below the seal (the Dummy tab's run): dark glass from the seal down to the liquid's surface, the surface
// glowing as under a seal.
void paintDrained(QPainter& p, const QRectF& body, double right, double sealed, double empty, const Liquid& look, double t, double seed) {
    const double from = body.top() + body.height() * std::min(sealed, 1.0);
    const double surface = body.top() + body.height() * std::min(sealed + empty, 1.0);
    if (surface <= from) return;
    const QRectF s(body.left(), from, right - body.left(), surface - from);
    p.fillRect(s, vertical(s, QColor(38, 16, 14, 235), QColor(22, 8, 8, 235)));
    if (sealed + empty < 1.0) {
        const QColor line = look.crest.lighter(115);
        QLinearGradient glow(0, surface - 4, 0, surface + 4);
        glow.setColorAt(0.0, alpha(line, 0.0));
        glow.setColorAt(0.5, alpha(line, 0.55 + 0.15 * std::sin(t * 2.0 + seed)));
        glow.setColorAt(1.0, alpha(line, 0.0));
        p.fillRect(QRectF(s.left(), surface - 4, s.width(), 8), glow);
        p.fillRect(QRectF(s.left(), surface - 1, s.width(), 2), line);
    }
}

// One hexagon. `gold`: the Energy Shield share from the right. `sealed`: the share of the rest greyed from the top.
// `empty`: the share missing below the seal (current Life under its top).
void paintHexagon(QPainter& p, const QRectF& r, const Liquid& look, double gold, double sealed, double t, double seed,
                  double empty = 0.0) {
    const QRectF in = inset(r, r.height() * kRim);
    const QRectF body = r;   // the liquid runs under the translucent rim
    p.save();
    p.setClipPath(hexagon(body));
    paintLiquid(p, body, look, t, seed);

    const double goldLeft = body.right() - body.width() * gold;
    if (gold > 0.0) {
        const QRectF g(goldLeft, body.top(), body.right() - goldLeft, body.height());
        p.fillRect(g, vertical(g, QColor(250, 210, 90), QColor(190, 125, 18)));
        blob(p, g, QPointF(g.center().x() + g.width() * 0.2 * std::sin(t * 0.4 + 2.0), g.top() + g.height() * 0.3),
             std::max(g.width(), 20.0) * 0.6, QColor(255, 240, 170, 120));
        // A band of light running down the gold.
        const double band = std::fmod(t / 2.8, 1.0) * (g.height() + 40.0) - 20.0;
        QLinearGradient shimmer(0, g.top() + band - 18, 0, g.top() + band + 18);
        shimmer.setColorAt(0.0, QColor(255, 250, 220, 0));
        shimmer.setColorAt(0.5, QColor(255, 250, 220, 90));
        shimmer.setColorAt(1.0, QColor(255, 250, 220, 0));
        p.fillRect(g, shimmer);
        // Blend the edge into the Life colour.
        QLinearGradient edge(goldLeft - 5, 0, goldLeft + 5, 0);
        edge.setColorAt(0.0, QColor(230, 150, 40, 0));
        edge.setColorAt(1.0, QColor(230, 150, 40, 190));
        p.fillRect(QRectF(goldLeft - 5, body.top(), 10, body.height()), edge);
    }
    if (empty > 0.0) paintDrained(p, body, goldLeft, sealed, empty, look, t, seed);
    if (sealed > 0.0) {
        const double surface = body.top() + body.height() * std::min(sealed, 1.0);
        const QRectF s(body.left(), body.top(), goldLeft - body.left(), surface - body.top());
        p.fillRect(s, vertical(body, QColor(140, 140, 144), QColor(62, 62, 66)));
        // Frosted speckles that twinkle.
        for (int i = 0; i < 18; ++i) {
            const double x = s.left() + s.width() * std::fmod(0.137 + i * 0.618034, 1.0);
            const double y = s.top() + s.height() * std::fmod(0.31 + i * 0.414214, 1.0);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(235, 235, 240, static_cast<int>(70 + 70 * std::sin(t * 1.5 + i * 1.3))));
            p.drawEllipse(QPointF(x, y), 0.8, 0.8);
        }
        if (sealed < 1.0) {   // the liquid's surface: a bright line with a soft glow
            const QColor line = look.crest.lighter(115);
            QLinearGradient glow(0, surface - 4, 0, surface + 4);
            glow.setColorAt(0.0, alpha(line, 0.0));
            glow.setColorAt(0.5, alpha(line, 0.55 + 0.15 * std::sin(t * 2.0 + seed)));
            glow.setColorAt(1.0, alpha(line, 0.0));
            p.fillRect(QRectF(s.left(), surface - 4, s.width(), 8), glow);
            p.fillRect(QRectF(s.left(), surface - 1, s.width(), 2), line);
        }
    }
    p.restore();

    // The glass rim: six facets lit from the upper left, and a glint running round them.
    const auto outer = corners(r), inner = corners(in);
    const double glint = std::fmod(t / kGlintSeconds, 1.0) * 2.0 * kPi;
    p.setPen(Qt::NoPen);
    for (int i = 0; i < 6; ++i) {
        const int j = (i + 1) % 6;
        const QPointF mid = (outer[i] + outer[j]) / 2.0 - r.center();
        const double angle = std::atan2(mid.y(), mid.x());   // the facet's outward direction
        const double lit = 0.5 + 0.5 * std::cos(angle - (-kPi * 0.75));
        double off = std::remainder(angle - (glint - kPi), 2.0 * kPi);
        const double shine = std::exp(-off * off / 0.45);
        p.setBrush(QColor(230, 235, 245, static_cast<int>(30 + 55 * lit + 120 * shine)));
        p.drawPolygon(QPolygonF({outer[i], outer[j], inner[j], inner[i]}));
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(205, 205, 215, 200), 1.4));
    p.drawPath(hexagon(r));
    p.setPen(QPen(QColor(255, 255, 255, 90), 1.0));
    p.drawPath(hexagon(in));
    p.setPen(QPen(QColor(0, 0, 0, 60), 1.0));
    p.drawPath(hexagon(inset(in, 1.0)));
}

QString whole(double v) { return QString::number(std::llround(v)); }

const Liquid kLife{QColor(205, 60, 34), QColor(96, 16, 10), QColor(236, 92, 52), QColor(255, 120, 70)};
const Liquid kMana{QColor(34, 82, 150), QColor(12, 30, 70), QColor(52, 108, 178), QColor(70, 190, 255)};

} // namespace

DefenceGlance::DefenceGlance(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    frame_.setInterval(33);
    connect(&frame_, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    clock_.start();
}

void DefenceGlance::showEvent(QShowEvent*) { frame_.start(); }
void DefenceGlance::hideEvent(QHideEvent*) { frame_.stop(); }

QSize DefenceGlance::sizeHint() const {
    const bool over = d_.manaSealNeeded > 100.0 + 1e-9 || d_.lifeSealNeeded > 100.0 + 1e-9;
    const int line = fontMetrics().lineSpacing();
    const int text = 3 * QFontMetrics(textFont(font())).lineSpacing();
    return {260, kTop + kHexHeight + kTextGap + text + 6 + (over ? 3 * line + 4 : 0)};
}

QSize DefenceGlance::minimumSizeHint() const { return {220, sizeHint().height()}; }

void DefenceGlance::setDefences(const tob::Defences& d) {
    d_ = d;
    updateGeometry();
    update();
}

void DefenceGlance::setCurrentLife(double life) {
    if (life == currentLife_) return;
    currentLife_ = life;
    update();
}

void DefenceGlance::setCurrentMana(double mana) {
    if (mana == currentMana_) return;
    currentMana_ = mana;
    update();
}

void DefenceGlance::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double t = clock_.elapsed() / 1000.0;
    const QColor text = QApplication::palette().color(QPalette::Text);
    const int w = width();

    const double current = currentLife_ >= 0.0 ? std::min(currentLife_, d_.unsealedLife) : d_.unsealedLife;
    QStringList lifeRows{QString("Life: %1/%2").arg(whole(current), whole(d_.maxLife))};
    if (d_.maxEnergyShield > 0.0) lifeRows << QString("Energy Shield: %1/%1").arg(whole(d_.maxEnergyShield));
    if (d_.sealedLife > 0.0) lifeRows << QString("Sealed Life: %1").arg(whole(d_.sealedLife));
    const double currentMana = currentMana_ >= 0.0 ? std::min(currentMana_, d_.unsealedMana) : d_.unsealedMana;
    QStringList manaRows{QString("Mana: %1/%2").arg(whole(currentMana), whole(d_.maxMana))};
    if (d_.sealedMana > 0.0) manaRows << QString("Sealed Mana: %1").arg(whole(d_.sealedMana));

    // Life (and Energy Shield) on the left, Mana on the right, each with its text under it; the pair is centred,
    // and the text, then the hexagons, shrink when the pane is narrow.
    QFont font = textFont(p.font());
    auto widest = [&](const QStringList& rows) {
        const QFontMetrics fm(font);
        int most = 0;
        for (const QString& r : rows) most = std::max(most, fm.horizontalAdvance(r));
        return most;
    };
    const double room = (w - kMidGap - 8) / 2.0;   // one column at most
    const double hexH = std::min<double>(kHexHeight, room / kWidthPerHeight);
    const double hw = hexH * kWidthPerHeight;
    while (std::max(widest(lifeRows), widest(manaRows)) > room && font.pointSizeF() > 7.0)
        font.setPointSizeF(font.pointSizeF() - 0.5);
    p.setFont(font);
    const int line = QFontMetrics(font).lineSpacing();
    const double column = std::min(room, std::max({hw, double(widest(lifeRows)), double(widest(manaRows))}) + 8.0);
    const double lifeCentre = w / 2.0 - kMidGap / 2.0 - column / 2.0, manaCentre = w / 2.0 + kMidGap / 2.0 + column / 2.0;
    const double top = kTop + (kHexHeight - hexH);   // hexagons sit on the text

    auto rows = [&](const QStringList& list, double centre) {
        p.setPen(text);
        for (int i = 0; i < list.size(); ++i)
            p.drawText(QRectF(centre - column / 2.0, top + hexH + kTextGap + i * line, column, line),
                       Qt::AlignHCenter | Qt::AlignVCenter, list[i]);
    };

    const double life = std::max(d_.maxLife, 1.0);
    const double gold =
        d_.maxEnergyShield > 0.0 ? std::min(kShieldCap, kShieldPerLifeRatio * d_.maxEnergyShield / life) : 0.0;
    paintHexagon(p, QRectF(lifeCentre - hw / 2.0, top, hw, hexH), kLife, gold, d_.sealedLifePercent / 100.0, t, 0.0,
                 std::max(0.0, d_.unsealedLife - current) / life);
    rows(lifeRows, lifeCentre);
    paintHexagon(p, QRectF(manaCentre - hw / 2.0, top, hw, hexH), kMana, 0.0, d_.sealedManaPercent / 100.0, t, 1.7,
                 std::max(0.0, d_.unsealedMana - currentMana) / std::max(d_.maxMana, 1.0));
    rows(manaRows, manaCentre);

    // Seals the game would not allow: the enabled passive skills need more than all the Mana (or Life).
    QStringList over;
    if (d_.manaSealNeeded > 100.0 + 1e-9) over << QString("%1% of Mana").arg(d_.manaSealNeeded, 0, 'f', 1);
    if (d_.lifeSealNeeded > 100.0 + 1e-9) over << QString("%1% of Life").arg(d_.lifeSealNeeded, 0, 'f', 1);
    if (!over.isEmpty()) {
        p.setFont(this->font());
        p.setPen(QColor(224, 85, 85));
        p.drawText(QRect(4, kTop + kHexHeight + kTextGap + 3 * line + 6, w - 8, 3 * fontMetrics().lineSpacing()),
                   Qt::TextWordWrap,
                   "The enabled passive skills seal " + over.join(" and ") +
                       ": not all of them can be on in game. Their DPS effects still count.");
    }
}
