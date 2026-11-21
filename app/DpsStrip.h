#pragma once

#include <QFrame>
#include <QString>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <thread>

#include <nlohmann/json.hpp>

class QLabel;
class QShowEvent;
class QTimer;

// The editors' DPS strip (owner, 2026-11-21: the Crafter, Hero Memory Enhancing and Slate crafting): the build's DPS
// with what is being edited, the change against a base build (DPS and %), and the base's DPS. schedule() after each
// edit restarts a short timer; when it runs out the edited build is asked for (window's thread) and both DPS are worked
// out on a worker thread with the main window's DPS function (the main skill, or Full DPS when ticked), cached by the
// build's text. With no DPS function the strip stays hidden.
class DpsStrip : public QFrame {
    Q_OBJECT

public:
    explicit DpsStrip(QWidget* parent = nullptr);
    ~DpsStrip() override;

    // dps: run on worker threads. edited: the build as edited now (window's thread).
    void setFunctions(std::function<double(const nlohmann::json&)> dps, std::function<nlohmann::json()> edited);
    bool active() const { return dps_ && edited_; }
    void setTitle(const QString& title);   // "DPS with this item in Main Hand"
    // The build the edit is weighed against, and what the strip calls it ("Worn now: ...", "Before these changes").
    void setBase(nlohmann::json base, const QString& label);
    // Editors that change the build as they go: the base is the edited build as it is when the strip's window opens.
    void setBaseOnShow(const QString& label) { baseOnShow_ = label; }
    void snapshotBase();   // the base is the edited build as it is now
    void schedule();       // debounced
    void refreshNow();     // at once (setBase does this)

    struct Shown {
        bool visible = false;
        bool pending = true;   // a figure is still being worked out
        double base = 0.0, now = 0.0;
        QString text;          // the strip's text, as shown
    };
    Shown shown() const;

protected:
    void showEvent(QShowEvent* event) override;

private:
    void startJob();
    void show_();

    std::function<double(const nlohmann::json&)> dps_;
    std::function<nlohmann::json()> edited_;
    nlohmann::json base_;
    QString baseLabel_;
    QString baseOnShow_;
    QLabel* title_ = nullptr;
    QLabel* now_ = nullptr;
    QLabel* change_ = nullptr;
    QLabel* worn_ = nullptr;
    QTimer* timer_ = nullptr;
    std::thread job_;
    std::shared_ptr<std::atomic<bool>> cancel_;
    bool running_ = false;
    bool again_ = false;                 // an edit came while a run was going
    std::map<std::size_t, double> cache_;   // by the build's text
    std::size_t baseKey_ = 0, nowKey_ = 0;
};
