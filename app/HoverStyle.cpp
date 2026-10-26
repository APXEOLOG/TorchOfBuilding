#include "HoverStyle.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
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

}  // namespace

HoverStyle::HoverStyle() : QProxyStyle(QStyleFactory::create("Fusion")) {}

void HoverStyle::polish(QWidget* w) {
    QProxyStyle::polish(w);
    if (qobject_cast<QAbstractButton*>(w) || qobject_cast<QComboBox*>(w) || qobject_cast<QAbstractSpinBox*>(w) ||
        qobject_cast<QTabBar*>(w))
        w->setAttribute(Qt::WA_Hover);
    if (qobject_cast<QPushButton*>(w) || qobject_cast<QToolButton*>(w) || qobject_cast<QCheckBox*>(w))
        if (!w->testAttribute(Qt::WA_SetCursor)) w->setCursor(Qt::PointingHandCursor);
}

void HoverStyle::drawPrimitive(PrimitiveElement pe, const QStyleOption* o, QPainter* p, const QWidget* w) const {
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
