#pragma once

#include <nlohmann/json.hpp>

#include <QDialog>
#include <QStringList>

#include <atomic>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <thread>
#include <vector>

class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class SkillTile;

// The game's skill shop as a pop-up (owner, 2026-11-02): every skill a slot takes as a tile (hex icon and name, its
// DPS change in the corner when known), a search over names and card lines, and a tag filter beside it ("All" at the
// start; picking tags shows only the skills that have every picked tag). Hovering a tile shows its card. A skill picker
// takes one click. A support picker shows the skill and its five slots at the bottom, with what is on them: picks fill
// the free slots in order, or, with a slot clicked, go in that slot only (changing just that support); each change
// shows the Energy it adds, and Equip puts them all on the skill. Supports with their own slot (Activation Medium,
// Magnificent, Noble) are listed only when the next pick goes in that slot.
class SkillPicker : public QDialog {
    Q_OBJECT

public:
    struct Option {
        QString name;
        double change = std::numeric_limits<double>::quiet_NaN();   // DPS change of taking it, as a fraction
    };
    // A queued support: its slot (0-4) and the Energy unlocking that slot adds.
    struct Placement {
        int slot = -1;
        double energy = 0.0;
        QString name;
    };
    // One of the skill's support slots as it is now.
    struct Slot {
        QString name;             // empty: no support
        bool locked = false;      // held by a trait: not changed here
        bool removable = false;   // "Remove" may take it off
    };
    struct SupportSetup {
        QString skill;
        std::vector<Slot> current;                          // all five
        std::vector<double> energy;                        // the Energy unlocking each slot adds
        std::function<int(const QString&)> requiredSlot;   // 1-5 for a support with its own slot, else 0
        double energyLeft = -1.0;                          // what the character has to spend (negative: unknown)
        int target = -1;                                   // the slot picks go in (-1: the free slots in order)
    };

    // DPS changes for the picker's tiles, worked out away from the window: a job made on the GUI thread (it copies
    // what it needs), run on another, stopping early when `cancel` is set. Each name's change as a fraction.
    using RankJob = std::function<std::map<QString, double>(const std::atomic<bool>& cancel)>;
    // The job for supports going in `slot` with `pending` already in place; a picked one's change is what it adds.
    using Ranker = std::function<RankJob(int slot, const std::vector<Placement>& pending, const QStringList& names)>;

    SkillPicker(const nlohmann::json& skillData, const QString& title, std::vector<Option> options, QWidget* parent = nullptr);
    ~SkillPicker() override;
    // Makes it a support picker.
    void setSupportSlots(SupportSetup setup);
    // Keeps the tiles' DPS changes live (owner, 2026-11-02): worked out again, in the background, for the slot the next
    // pick goes in and with the picked supports in place. `opened` is the options' changes for `openedSlot` as it is.
    void setRanker(Ranker ranker, int openedSlot);
    // Offers "Remove" (a skill picker on a filled slot).
    void setRemovable(bool removable);
    // The level a hover card shows for a skill (20 when unset).
    std::function<int(const QString&)> levelOf;

    QStringList picked() const { return picked_; }
    // The queued supports, in slot order, with each one's Energy.
    std::vector<Placement> placements() const;
    bool removeChosen() const { return remove_; }
    int removeSlot() const { return removeSlot_; }

    // Self-test hooks.
    QStringList shownForTest() const;
    QStringList tagsForTest() const;
    void searchForTest(const QString& text);
    void setTagPickedForTest(const QString& tag, bool picked);
    void allTagsForTest();
    void clickForTest(const QString& name);
    void clickSlotForTest(int slot);
    QString noteForTest() const;
    bool canEquipForTest() const;
    QStringList stripForTest() const;
    void waitRanksForTest();
    double changeForTest(const QString& name) const;

protected:
    bool eventFilter(QObject* watched, QEvent* e) override;

private:
    void filter();
    int activeSlot() const;
    void layoutTiles();
    void setChanges(const std::map<QString, double>& changes);   // the tiles' DPS changes, then best first again
    void tileClicked(const QString& name);
    void showSlots();
    void rerank();
    void stopRanking(bool waitAll = false);   // cancels the run; waitAll joins every run (for closing)

    const nlohmann::json& skillData_;
    std::vector<Option> options_;
    std::vector<SkillTile*> tiles_;
    std::map<QString, QPushButton*> tagButtons_;
    QPushButton* allTags_ = nullptr;
    QLineEdit* search_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    QWidget* grid_ = nullptr;
    QGridLayout* gridLayout_ = nullptr;
    QLabel* count_ = nullptr;
    QPushButton* remove_btn_ = nullptr;

    // Support slots.
    bool supports_ = false;
    SupportSetup setup_;
    std::vector<QString> pending_;   // per slot: the support going in (empty: unchanged)
    QString note_;
    QWidget* strip_ = nullptr;
    QHBoxLayout* stripLayout_ = nullptr;
    QLabel* energyLabel_ = nullptr;
    QPushButton* equip_ = nullptr;

    // Live DPS changes.
    Ranker ranker_;
    QString rankKey_;
    std::map<QString, std::map<QString, double>> rankCache_;
    std::thread rankThread_;
    std::shared_ptr<std::atomic<bool>> rankCancel_;
    std::shared_ptr<std::atomic<bool>> rankDone_;
    std::vector<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> rankCancelled_;   // with their done flags

    QStringList picked_;
    bool remove_ = false;
    int removeSlot_ = -1;
    int columns_ = 0;
};
