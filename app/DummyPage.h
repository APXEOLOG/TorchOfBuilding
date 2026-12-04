#pragma once

#include "tob/Dummy.h"
#include "tob/SkillDps.h"

#include <QElapsedTimer>
#include <QWidget>

#include <nlohmann/json.hpp>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTimer;
class DummyChart;
class DummyTimeline;
class DefenceGlance;

// Dummy tab: the game's damage meter on a simulated training-dummy run (tob/Dummy.h), beside the app's long-run
// average. As in game (owner, 2026-11-09), nothing runs until "Recount". Live: the run then plays out (at the speed
// picked) with the meter's rows and its "Average DPS in 5s" over time updating, until "Stop recounting" or the run
// length. Instant: the whole run length at once. Once stopped, many runs of the same length show how this one compares.
// The Advanced Dummy (owner, 2026-11-09: a window of its own, opened from the tab's "Advanced Dummy" button, the tab left
// as it was) adds how the run starts (Pre-buffed or Cold Start) and the timeline of buffs and the cycle.
class DummyPage : public QWidget {
    Q_OBJECT

public:
    explicit DummyPage(bool advanced = false, QWidget* parent = nullptr);
    // The skills whose damage the dummy takes (the main skill, or each Full DPS part); empty clears the page. A run in
    // progress or shown is dropped (the build changed under it).
    void setResults(std::vector<tob::SkillDpsResult> results);
    // The build file the results come from (Cold Start recalculates it with its combat states built up over time).
    void setBuild(const tob::GameData* data, nlohmann::json build);
    void recount();   // starts a run
    void stop();      // "Stop recounting": the run ends where it is

    // For the window check.
    bool running() const;
    QStringList rows() const;   // the spread, one figure a line ("name|this run|5%|...|95%"); empty until a run stops
    QString meterText() const;  // the meter's four rows, "name: value" a line
    double shownLife() const;   // the Life the hexagon shows now (negative: full)
    double shownMana() const;   // the Mana the hexagon shows now (negative: full)
    int chartPoints() const;
    int timelineRows() const;
    const tob::DummyReport& report() const { return report_; }
    const tob::DummyRun& currentRun() const { return run_; }

signals:
    void advancedRequested();   // the tab's "Advanced Dummy" button

private:
    QWidget* meterPanel();   // the game's damage meter: its four rows and Recount
    void tick();
    void showMeter();
    void showSpread();
    void clearRun();
    const tob::DummyPlan& plan();   // the start picked, worked out when first needed

    std::vector<tob::SkillDpsResult> results_;
    double averageDps_ = 0.0;
    tob::DummyRun run_;           // the run being played (simulated ahead to the run length)
    std::size_t shownFrames_ = 0; // frames of it played so far
    double played_ = 0.0;         // seconds of it played so far
    QElapsedTimer clock_;
    QTimer* timer_;
    tob::DummyReport report_;     // the spread, once stopped
    QSpinBox* seconds_;
    QComboBox* mode_;    // Live (as in game) or Instant
    QComboBox* start_;   // Pre-buffed or Cold Start
    const tob::GameData* data_ = nullptr;
    nlohmann::json build_;
    tob::DummyPlan plan_;
    int planFor_ = -1;   // the start (and run length) plan_ was worked out for; -1: none
    DummyTimeline* timeline_;   // the Buff Timeline
    DummyTimeline* debuffs_;    // the Debuff Timeline
    QComboBox* speed_;
    QSpinBox* runs_;
    QCheckBox* cap_;   // the dummy's damage cap, window by window
    QPushButton* recount_;
    QLabel* summary_;
    QLabel* span_;
    QLabel* duration_;
    QLabel* highest_;
    QLabel* last_;
    DefenceGlance* defences_;   // Life, Mana and Energy Shield over the run
    QTableWidget* table_;
    DummyChart* chart_;
};
