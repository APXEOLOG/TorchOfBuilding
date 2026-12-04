#pragma once

#include "tob/Defence.h"

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

// The Main tab's Defences at a glance, drawn like the game's HUD in one row: Life text, a red Life hexagon, a blue
// Mana hexagon, Mana text. Energy Shield covers Life in gold from the right, more as it grows
// against Life; Sealed Life and Sealed Mana grey their hexagons from the top by the sealed share.
// Animated like the game (owner's clips): the liquid churns under a pulsing crest, a glint runs round the glass rim,
// the gold shimmers, and a bright line marks the liquid's surface under a seal. It runs only while shown.
class DefenceGlance : public QWidget {
public:
    explicit DefenceGlance(QWidget* parent = nullptr);
    void setDefences(const tob::Defences& d);
    // Current Life below its top (the Dummy tab's run): the hexagon drains from the top, under any seal. Negative: full.
    void setCurrentLife(double life);
    // Current Mana below its top (the Dummy tab's run, Rosa's Mana cycle), the same way. Negative: full.
    void setCurrentMana(double mana);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;

private:
    tob::Defences d_;
    double currentLife_ = -1.0;
    double currentMana_ = -1.0;
    QTimer frame_;
    QElapsedTimer clock_;
};
