#pragma once

#include <QObject>

#include <functional>
#include <vector>

#include <nlohmann/json.hpp>

class QPushButton;
class QTimer;
class QWidget;

// Undo and Redo inside a crafting window (owner, 2026-11-23: the Crafter, Hero Memory Enhancing and Slate crafting),
// apart from the main window's history. The history is snapshots of what the window edits (`capture`); `restore` puts
// one back the way an edit would, so the window (and its DPS strip) follows. Each edit calls note(): it becomes one
// step once control is back in the event loop, so an edit's knock-on changes join it, and a slider dragged with the
// mouse is one step when let go. Ctrl+Z undoes, Ctrl+Y and Ctrl+Shift+Z redo (in the window); buttons() makes the
// window's Undo and Redo buttons.
class CraftUndo : public QObject {
    Q_OBJECT

public:
    CraftUndo(QWidget* window, std::function<nlohmann::json()> capture, std::function<void(const nlohmann::json&)> restore);

    void reset();   // the history starts again at what the window shows now
    void note();    // an edit was made
    void flush();   // an edit still waiting becomes its step now
    bool undo();    // false when there is nothing to undo
    bool redo();
    bool canUndo() const;
    bool canRedo() const;
    int steps() const { return static_cast<int>(states_.size()) - 1; }   // edits kept (self-test)
    bool restoring() const { return restoring_; }
    QWidget* buttons();   // "Undo" and "Redo" side by side, enabled as the history allows (made once)

signals:
    void historyChanged();

private:
    void commit();
    void take();
    void apply(int at);
    void refreshButtons();

    QWidget* window_;
    std::function<nlohmann::json()> capture_;
    std::function<void(const nlohmann::json&)> restore_;
    std::vector<nlohmann::json> states_;
    int at_ = 0;
    bool restoring_ = false;
    QTimer* timer_ = nullptr;
    QWidget* buttons_ = nullptr;
    QPushButton* undoButton_ = nullptr;
    QPushButton* redoButton_ = nullptr;
};
