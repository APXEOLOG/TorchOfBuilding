#pragma once

#include <QProxyStyle>

// Fusion with clear hover and press feedback (tester: buttons and dropdowns felt dead): a hovered button, dropdown,
// spin box or tab gets a tint and an outline in the highlight colour, a pressed one a stronger tint, and buttons
// show the hand cursor. Widgets with their own style sheets set their own :hover.
class HoverStyle : public QProxyStyle {
public:
    HoverStyle();

    void polish(QWidget* w) override;
    using QProxyStyle::polish;

    void drawPrimitive(PrimitiveElement pe, const QStyleOption* o, QPainter* p, const QWidget* w) const override;
    void drawComplexControl(ComplexControl cc, const QStyleOptionComplex* o, QPainter* p, const QWidget* w) const override;
    void drawControl(ControlElement ce, const QStyleOption* o, QPainter* p, const QWidget* w) const override;
};
