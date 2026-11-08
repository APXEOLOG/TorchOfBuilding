#include "SkillCard.h"
#include "HoverStyle.h"

#include "GearView.h"
#include "SkillBoard.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

constexpr int kCardWidth = 380;
constexpr double kBubblePadX = 9.0;
constexpr double kBubbleGap = 5.0;

QFont bubbleFont(const QFont& base) {
    QFont f = base;
    f.setPointSizeF(std::max(7.5, base.pointSizeF() * 0.9));
    f.setBold(true);
    return f;
}

QLabel* text(const QString& t, const QString& style) {
    auto* l = new QLabel(t);
    l->setStyleSheet(style + " background: transparent;");
    l->setWordWrap(true);
    return l;
}

} // namespace

QPixmap starRow(int count, int of, int size) {
    const qreal dpr = 2.0;
    const int gap = 2;
    QPixmap row(static_cast<int>((of * size + (of - 1) * gap) * dpr), static_cast<int>(size * dpr));
    row.setDevicePixelRatio(dpr);
    row.fill(Qt::transparent);
    QPainter p(&row);
    p.setRenderHint(QPainter::Antialiasing);
    for (int i = 0; i < of; ++i) {
        // A five-pointed star in a size x size box.
        QPainterPath star;
        const QPointF c(i * (size + gap) + size / 2.0, size / 2.0 + 0.5);
        for (int k = 0; k < 10; ++k) {
            const double r = (k % 2 ? 0.42 : 1.0) * size / 2.0;
            const double a = M_PI / 5.0 * k - M_PI / 2.0;
            const QPointF v(c.x() + r * std::cos(a), c.y() + r * std::sin(a));
            if (k == 0) star.moveTo(v);
            else star.lineTo(v);
        }
        star.closeSubpath();
        const bool lit = i < count;
        p.setPen(QPen(lit ? QColor(150, 100, 20) : QColor(90, 92, 104), 0.8));
        if (lit) {
            QLinearGradient g(c.x(), c.y() - size / 2.0, c.x(), c.y() + size / 2.0);
            g.setColorAt(0, QColor(255, 226, 120));
            g.setColorAt(1, QColor(226, 150, 30));
            p.setBrush(g);
        } else {
            p.setBrush(QColor(52, 55, 66));
        }
        p.drawPath(star);
    }
    return row;
}

QColor tagColor(const QString& tag) {
    // Damage types as their skills' hexagons; then the skill kinds by theme.
    static const QHash<QString, QColor> colours = {
        {"Fire", QColor(232, 108, 44)},          {"Cold", QColor(80, 160, 240)},
        {"Lightning", QColor(230, 186, 50)},     {"Erosion", QColor(166, 92, 214)},
        {"Physical", QColor(176, 182, 196)},     {"Spell", QColor(120, 128, 250)},
        {"Attack", QColor(222, 84, 78)},         {"Melee", QColor(206, 120, 64)},
        {"Ranged", QColor(70, 190, 170)},        {"Projectile", QColor(64, 196, 186)},
        {"Area", QColor(140, 196, 80)},          {"Horizontal", QColor(100, 200, 210)},
        {"Vertical", QColor(100, 170, 220)},     {"Parabolic", QColor(120, 180, 200)},
        {"Chain", QColor(220, 210, 90)},         {"Beam", QColor(250, 220, 130)},
        {"Barrage", QColor(210, 150, 90)},       {"Support", QColor(52, 178, 128)},
        {"Activation Medium", QColor(232, 180, 64)}, {"Aura", QColor(244, 200, 70)},
        {"Curse", QColor(170, 80, 200)},         {"Summon", QColor(190, 146, 90)},
        {"Synthetic Troop", QColor(170, 160, 120)}, {"Spirit Magus", QColor(150, 190, 240)},
        {"Sentry", QColor(176, 136, 100)},       {"Empower", QColor(255, 140, 70)},
        {"Mobility", QColor(92, 200, 255)},      {"Warcry", QColor(232, 98, 70)},
        {"Defensive", QColor(130, 160, 196)},    {"Restoration", QColor(96, 200, 110)},
        {"Persistent", QColor(150, 168, 180)},   {"Channeled", QColor(200, 160, 230)},
        {"Demolisher", QColor(200, 92, 60)},     {"Slash-Strike", QColor(230, 130, 110)},
        {"Shadow Strike", QColor(140, 110, 200)}, {"Terra", QColor(140, 176, 70)},
        {"Elixir", QColor(90, 210, 170)},        {"Focus", QColor(110, 200, 240)},
        {"Combo", QColor(240, 150, 100)},        {"Base Skill", QColor(160, 170, 180)},
        {"Enhanced Skill", QColor(120, 210, 230)}, {"Ultimate", QColor(250, 120, 160)},
    };
    if (const auto it = colours.find(tag); it != colours.end()) return *it;
    return QColor::fromHsv(static_cast<int>(qHash(tag) % 360), 110, 210);
}

TagBubbles::TagBubbles(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    setAttribute(Qt::WA_TranslucentBackground);
}

void TagBubbles::setTags(const QStringList& tags) {
    tags_ = tags;
    updateGeometry();
    update();
}

std::vector<QRectF> TagBubbles::place(int width) const {
    const QFontMetricsF fm(bubbleFont(font()));
    const double h = fm.height() + 6.0;
    std::vector<QRectF> out;
    double x = 0, y = 0;
    for (const QString& t : tags_) {
        const double w = fm.horizontalAdvance(t) + 2 * kBubblePadX;
        if (x > 0 && x + w > width) {
            x = 0;
            y += h + kBubbleGap;
        }
        out.emplace_back(x, y, w, h);
        x += w + kBubbleGap;
    }
    return out;
}

int TagBubbles::heightForWidth(int width) const {
    const auto rects = place(width);
    return rects.empty() ? 0 : static_cast<int>(std::ceil(rects.back().bottom())) + 1;
}

QSize TagBubbles::sizeHint() const { return {kCardWidth - 28, heightForWidth(kCardWidth - 28)}; }

void TagBubbles::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(bubbleFont(font()));
    const auto rects = place(width());
    for (std::size_t i = 0; i < rects.size(); ++i) {
        const QColor c = tagColor(tags_[static_cast<int>(i)]);
        const QRectF r = rects[i].adjusted(0.5, 0.5, -0.5, -0.5);
        QColor fill = c.darker(330);
        fill.setAlpha(235);
        p.setBrush(fill);
        p.setPen(QPen(c, 1.2));
        p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
        p.setPen(c.lighter(135));
        p.drawText(r, Qt::AlignCenter, tags_[static_cast<int>(i)]);
    }
}

// Qt::WindowTransparentForInput: the mouse passes through to what is under the card (a card under the pointer would
// otherwise take the hover from the hexagon and blink off and on).
SkillCard::SkillCard()
    : QFrame(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput) {
    setObjectName("skillCard");
    roundHoverCard(this);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFixedWidth(kCardWidth);
    layout_ = new QVBoxLayout(this);
    layout_->setContentsMargins(14, 12, 14, 12);
    layout_->setSpacing(6);
    hideTimer_.setSingleShot(true);
    hideTimer_.setInterval(150);
    connect(&hideTimer_, &QTimer::timeout, this, [this] {
        hide();
        shown_.clear();
    });
}

SkillCard* SkillCard::instance() {
    static SkillCard* card = new SkillCard;
    return card;
}

QStringList SkillCard::linesAt(const nlohmann::json& card, int level) {
    QStringList out;
    const nlohmann::json levels = card.value("levels", nlohmann::json::array());
    const nlohmann::json* best = nullptr;
    for (const auto& l : levels)
        if (l.is_object() && (!best || (l.value("level", 0) <= std::max(level, 1) && l.value("level", 0) > best->value("level", 0))))
            best = &l;
    if (best && best->contains("text")) {
        for (const auto& t : (*best)["text"])
            if (t.is_string()) out << qs(t.get<std::string>());
        return out;
    }
    const nlohmann::json desc = card.value("description", nlohmann::json::array());
    if (!desc.empty() && desc[0].is_array())
        for (const auto& t : desc[0])
            if (t.is_string()) out << qs(t.get<std::string>());
    return out;
}

void SkillCard::fill(const nlohmann::json* card, const QString& name, int level, const QString& note, const Roll* roll) {
    // The last card's rows, nested layouts and all.
    const std::function<void(QLayout*)> clear = [&clear](QLayout* l) {
        while (QLayoutItem* item = l->takeAt(0)) {
            delete item->widget();
            if (QLayout* inner = item->layout()) clear(inner);
            delete item;
        }
    };
    clear(layout_);
    const QStringList tags = [&] {
        QStringList t;
        if (card)
            for (const auto& tag : card->value("tags", nlohmann::json::array()))
                if (tag.is_string()) t << qs(tag.get<std::string>());
        return t;
    }();
    const bool support = tags.contains("Support");
    const QColor accent = skillColor(card);
    setStyleSheet(QString("#skillCard { border: 1px solid %1; border-radius: 6px; background: qlineargradient(x1:0, y1:0, "
                          "x2:0, y2:1, stop:0 %2, stop:0.25 #242733, stop:1 #1b1d26); }")
                      .arg(accent.name(), accent.darker(300).name()));

    // Head: icon, name, kind and level.
    auto* head = new QHBoxLayout;
    head->setSpacing(10);
    const QPixmap icon = skillIcon(card, name);
    if (!icon.isNull()) {
        auto* pic = new QLabel;
        pic->setPixmap(icon.scaled(52, 52, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        pic->setStyleSheet("background: transparent;");
        head->addWidget(pic, 0, Qt::AlignTop);
    }
    auto* titles = new QVBoxLayout;
    titles->setSpacing(1);
    auto* title = text(name.toHtmlEscaped(), QString("color: %1; font-weight: bold;").arg(accent.lighter(140).name()));
    QFont big = title->font();
    big.setPointSizeF(big.pointSizeF() * 1.25);
    title->setFont(big);
    titles->addWidget(title);
    const QString kind = !card ? QString("Support Skill")
                         : support ? QString("Support Skill")
                         : card->value("category", "") == "passive" ? QString("Passive Skill")
                                                                   : QString("Active Skill");
    titles->addWidget(text(kind + (level > 0 ? QString("  ·  Lv. %1").arg(level) : QString()), "color: #a9b0c2;"));
    // A Noble or Magnificent support's stars and the damage they give.
    if (roll && roll->stars > 0) {
        auto* stars = new QHBoxLayout;
        stars->setSpacing(8);
        auto* row = new QLabel;
        row->setPixmap(starRow(roll->stars));
        row->setStyleSheet("background: transparent;");
        row->setToolTip(QString("%1 of 5 stars").arg(roll->stars));
        stars->addWidget(row, 0, Qt::AlignVCenter);
        if (roll->starBonus > 0)
            stars->addWidget(text(QString("+%1% additional damage").arg(roll->starBonus), "color: #f5cf6a;"), 1);
        else
            stars->addStretch(1);
        titles->addLayout(stars);
    }
    head->addLayout(titles, 1);
    layout_->addLayout(head);

    if (!tags.isEmpty()) {
        layout_->addWidget(text("Tags", "color: #8d94a8; font-size: 8pt; font-weight: bold; letter-spacing: 1px;"));
        auto* bubbles = new TagBubbles;
        bubbles->setTags(tags);
        bubbles->setFixedSize(kCardWidth - 28, bubbles->heightForWidth(kCardWidth - 28));
        layout_->addWidget(bubbles);
    }

    if (card) {
        QStringList stats;
        const nlohmann::json statList = card->value("stats", nlohmann::json::object());
        for (const auto& [key, value] : statList.items())
            stats << QString("%1: <span style='color:#e8ecf4;'>%2</span>")
                         .arg(qs(key).toHtmlEscaped(),
                              (value.is_string() ? qs(value.get<std::string>()) : qs(value.dump())).toHtmlEscaped());
        if (!stats.isEmpty()) {
            auto* s = text(stats.join("<br>"), "color: #8d94a8;");
            s->setTextFormat(Qt::RichText);
            layout_->addWidget(s);
        }
        const QStringList lines = roll ? roll->fixed : linesAt(*card, level);
        if (!lines.isEmpty() || (roll && !roll->rolled.empty())) {
            auto* rule = new QFrame;
            rule->setFixedHeight(1);
            rule->setStyleSheet(QString("background: %1;").arg(accent.darker(160).name()));
            layout_->addWidget(rule);
        }
        if (!lines.isEmpty()) {
            QStringList html;
            for (const QString& l : lines)
                html << (l.endsWith(':') ? QString("<b style='color:#f2d38a;'>%1</b>").arg(l.toHtmlEscaped()) : l.toHtmlEscaped());
            auto* body = text(html.join("<br>"), "color: #e6e9f0;");
            body->setTextFormat(Qt::RichText);
            layout_->addWidget(body);
        }
        // The rolled lines, each with its tier's box as the gear section shows a modifier's.
        if (roll)
            for (const auto& [line, tier] : roll->rolled) {
                auto* row = new QHBoxLayout;
                row->setSpacing(7);
                if (tier >= 0) {
                    auto* box = new QLabel;
                    box->setPixmap(tierBox(QString("T%1").arg(tier), tierColor(tier)));
                    box->setStyleSheet("background: transparent;");
                    row->addWidget(box, 0, Qt::AlignTop);
                }
                row->addWidget(text(line.toHtmlEscaped(), "color: #8fe0f2;"), 1);
                layout_->addLayout(row);
            }
    }
    if (!note.isEmpty()) {
        auto* n = text(note, "color: #cfd6e6; background: transparent; border-top: 1px solid #3a3f50; padding-top: 5px;");
        n->setTextFormat(Qt::RichText);
        layout_->addWidget(n);
    }
}

void SkillCard::showFor(const nlohmann::json* card, const QString& name, int level, const QString& note, const QRect& anchor,
                        const Roll* roll, QScreen* screen) {
    if (name.isEmpty()) {
        hideCard();
        return;
    }
    SkillCard* c = instance();
    c->hideTimer_.stop();
    QStringList key = {name, QString::number(level), note};
    if (roll) {
        key << QString::number(roll->stars) << roll->fixed;
        for (const auto& [line, tier] : roll->rolled) key << line + "|" + QString::number(tier);
    }
    const QString shown = key.join('\n');
    c->anchor_ = anchor;
    c->screen_ = screen;
    if (shown == c->shown_ && c->isVisible()) {   // the same card: at most a move
        const QRect to(c->placeFor(c->size()), c->size());
        if (c->geometry() != to) c->setGeometry(to);
        c->raise();
        return;
    }
    if (screen && c->screen() != screen) c->setScreen(screen);   // made at that screen's scale
    // The new card in one step: its rows built with painting held, its height worked out from them, then its window
    // moved and sized at once (a resize at the old place and a later move showed it on the wrong side for a moment),
    // its rows shown now rather than on the next pass (an empty frame for a moment), and painted.
    const bool first = !c->isVisible();
    if (first) c->setWindowOpacity(0.0);   // a new window shows black until painted
    c->setUpdatesEnabled(false);
    c->fill(card, name, level, note, roll);
    c->shown_ = shown;
    for (QWidget* child : c->findChildren<QWidget*>()) child->setVisible(true);
    c->layout_->invalidate();
    const int height = (c->layout_->hasHeightForWidth() ? c->layout_->totalHeightForWidth(kCardWidth)
                                                         : c->layout_->totalSizeHint().height());
    const QSize size(kCardWidth, std::max(height, 40));
    c->setGeometry(QRect(c->placeFor(size), size));
    c->layout_->activate();
    c->setUpdatesEnabled(true);
    if (first) c->show();
    c->raise();
    c->repaint();
    if (first) c->setWindowOpacity(1.0);
}

QPoint SkillCard::placeFor(const QSize& size) const {
    const QScreen* screen = screen_ ? screen_.data() : QGuiApplication::screenAt(anchor_.center());
    if (!screen) screen = QGuiApplication::screenAt(anchor_.topLeft());
    if (!screen) screen = QGuiApplication::primaryScreen();
    QPoint at = anchor_.topRight() + QPoint(12, 0);
    if (screen) {
        const QRect area = screen->availableGeometry();
        // Right of the anchor, else left of it, else as far right as the screen allows.
        if (at.x() + size.width() > area.right() + 1) at.setX(anchor_.left() - size.width() - 12);
        at.setX(std::clamp(at.x(), area.left(), std::max(area.left(), area.right() + 1 - size.width())));
        at.setY(std::clamp(at.y(), area.top(), std::max(area.top(), area.bottom() + 1 - size.height())));
    }
    return at;
}

void SkillCard::hideCard() {
    if (instance()->isVisible()) instance()->hideTimer_.start();
}

void SkillCard::hideNow() {
    instance()->hideTimer_.stop();
    instance()->hide();
    instance()->shown_.clear();
}
