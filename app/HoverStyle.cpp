#include "HoverStyle.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QPainter>
#include <QPushButton>
#include <QStyleFactory>
#include <QStyleOption>
#include <QTabBar>
#include <QToolButton>

namespace {

void feedback(const QStyleOption* o, QPainter* p, const QRect& r) {
    if (!(o->state & QStyle::State_Enabled)) return;
    const bool pressed = o->state & (QStyle::State_Sunken | QStyle::State_On) && o->state & QStyle::State_MouseOver;
    if (!(o->state & QStyle::State_MouseOver) && !pressed) return;
    QColor tint = o->palette.color(QPalette::Highlight);
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    tint.setAlpha(pressed ? 80 : 40);
    p->setBrush(tint);
    tint.setAlpha(230);
    p->setPen(QPen(tint, 1.5));
    p->drawRoundedRect(QRectF(r).adjusted(1, 1, -1, -1), 3, 3);
    p->restore();
}

// Paints the card's style sheet box (background, border, rounded corners) before its own paint event.
class CardBackground : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() == QEvent::Paint) {
            auto* w = static_cast<QWidget*>(o);
            QStyleOption opt;
            opt.initFrom(w);
            QPainter p(w);
            p.setRenderHint(QPainter::Antialiasing);
            w->style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, w);
        }
        return false;
    }
};

}  // namespace

void roundHoverCard(QWidget* card) {
    card->setAttribute(Qt::WA_TranslucentBackground);
    card->installEventFilter(new CardBackground(card));
}

HoverStyle::HoverStyle() : QProxyStyle(QStyleFactory::create("Fusion")) {}

void HoverStyle::polish(QWidget* w) {
    QProxyStyle::polish(w);
    if (qobject_cast<QAbstractButton*>(w) || qobject_cast<QComboBox*>(w) || qobject_cast<QAbstractSpinBox*>(w) ||
        qobject_cast<QTabBar*>(w))
        w->setAttribute(Qt::WA_Hover);
    // Qt's tooltip window: see-through outside the rounded panel PE_PanelTipLabel draws.
    if (w->inherits("QTipLabel")) w->setAttribute(Qt::WA_TranslucentBackground);
    if (qobject_cast<QPushButton*>(w) || qobject_cast<QToolButton*>(w) || qobject_cast<QCheckBox*>(w))
        if (!w->testAttribute(Qt::WA_SetCursor)) w->setCursor(Qt::PointingHandCursor);
}

void HoverStyle::drawPrimitive(PrimitiveElement pe, const QStyleOption* o, QPainter* p, const QWidget* w) const {
    if (pe == PE_PanelTipLabel) {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(o->palette.color(QPalette::ToolTipText).darker(160), 1));
        p->setBrush(o->palette.color(QPalette::ToolTipBase));
        p->drawRoundedRect(QRectF(o->rect).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        p->restore();
        return;
    }
    QProxyStyle::drawPrimitive(pe, o, p, w);
    if (pe == PE_PanelButtonCommand || pe == PE_PanelButtonTool || pe == PE_PanelButtonBevel) feedback(o, p, o->rect);
}

void HoverStyle::drawComplexControl(ComplexControl cc, const QStyleOptionComplex* o, QPainter* p, const QWidget* w) const {
    QProxyStyle::drawComplexControl(cc, o, p, w);
    if (cc == CC_ComboBox || cc == CC_SpinBox) feedback(o, p, o->rect);
}

void HoverStyle::drawControl(ControlElement ce, const QStyleOption* o, QPainter* p, const QWidget* w) const {
    QProxyStyle::drawControl(ce, o, p, w);
    if (ce == CE_TabBarTabShape && !(o->state & State_Selected)) feedback(o, p, o->rect.adjusted(1, 1, -1, 0));
}

int HoverStyle::pixelMetric(PixelMetric m, const QStyleOption* o, const QWidget* w) const {
    // Room inside a tooltip for its rounded corners.
    if (m == PM_ToolTipLabelFrameWidth) return 4;
    return QProxyStyle::pixelMetric(m, o, w);
}
