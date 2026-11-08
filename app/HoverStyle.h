#pragma once

#include <QProxyStyle>

// Fusion with clear hover and press feedback (tester: buttons and dropdowns felt dead): a hovered button, dropdown,
// spin box or tab gets a tint and an outline in the highlight colour, a pressed one a stronger tint, and buttons
// show the hand cursor. Widgets with their own style sheets set their own :hover.
// Qt's own tooltips get rounded corners (6 px), as the app's hover cards have (owner, 2026-11-08: one corner style).
class QWidget;

// A hover card window with rounded corners: see-through outside its style sheet's "border-radius" box. A see-through
// window skips the style sheet background (Qt sets WA_NoSystemBackground with it), so the card paints it itself.
void roundHoverCard(QWidget* card);

class HoverStyle : public QProxyStyle {
public:
    HoverStyle();

    void polish(QWidget* w) override;
    using QProxyStyle::polish;

    void drawPrimitive(PrimitiveElement pe, const QStyleOption* o, QPainter* p, const QWidget* w) const override;
    void drawComplexControl(ComplexControl cc, const QStyleOptionComplex* o, QPainter* p, const QWidget* w) const override;
    void drawControl(ControlElement ce, const QStyleOption* o, QPainter* p, const QWidget* w) const override;
    int pixelMetric(PixelMetric m, const QStyleOption* o = nullptr, const QWidget* w = nullptr) const override;
};
