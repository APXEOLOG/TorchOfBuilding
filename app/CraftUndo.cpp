#include "CraftUndo.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QPushButton>
#include <QShortcut>
#include <QTimer>
#include <QWidget>

namespace {
constexpr std::size_t kMaxSteps = 200;
constexpr int kHeldPollMs = 60;   // a mouse button still down (a slider being dragged): look again this often
} // namespace

CraftUndo::CraftUndo(QWidget* window, std::function<nlohmann::json()> capture, std::function<void(const nlohmann::json&)> restore)
    : QObject(window), window_(window), capture_(std::move(capture)), restore_(std::move(restore)) {
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, &CraftUndo::commit);
    // The window's own keys. A text box keeps Ctrl+Z while it has typing of its own to undo (the main window's
    // UndoKeyFilter sees to that for every window).
    auto* undoKey = new QShortcut(QKeySequence::Undo, window);
    undoKey->setContext(Qt::WindowShortcut);
    connect(undoKey, &QShortcut::activated, this, [this] { undo(); });
    auto* redoKey = new QShortcut(window);
    redoKey->setKeys({QKeySequence(Qt::CTRL | Qt::Key_Y), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)});
    redoKey->setContext(Qt::WindowShortcut);
    connect(redoKey, &QShortcut::activated, this, [this] { redo(); });
    states_.emplace_back();   // the window calls reset() once it shows what it edits
}

void CraftUndo::reset() {
    timer_->stop();
    states_.assign(1, capture_());
    at_ = 0;
    refreshButtons();
}

void CraftUndo::note() {
    if (restoring_) return;
    timer_->start(0);
    if (undoButton_) undoButton_->setEnabled(true);
    if (redoButton_) redoButton_->setEnabled(false);
}

void CraftUndo::flush() {
    if (!timer_->isActive()) return;
    timer_->stop();
    take();
}

void CraftUndo::commit() {
    // A slider (or anything) still held down: its drag is one step, taken when it is let go.
    if (QGuiApplication::mouseButtons() != Qt::NoButton) {
        timer_->start(kHeldPollMs);
        return;
    }
    take();
}

// What the window shows now, as a step after the current one when it differs (the steps undone are dropped).
void CraftUndo::take() {
    nlohmann::json now = capture_();
    if (now != states_[at_]) {
        states_.resize(at_ + 1);
        states_.push_back(std::move(now));
        if (states_.size() > kMaxSteps + 1) states_.erase(states_.begin());
        at_ = static_cast<int>(states_.size()) - 1;
    }
    refreshButtons();
}

bool CraftUndo::canUndo() const { return at_ > 0 || timer_->isActive(); }
bool CraftUndo::canRedo() const { return !timer_->isActive() && at_ + 1 < static_cast<int>(states_.size()); }

bool CraftUndo::undo() {
    flush();
    if (at_ <= 0) return false;
    apply(at_ - 1);
    return true;
}

bool CraftUndo::redo() {
    flush();
    if (at_ + 1 >= static_cast<int>(states_.size())) return false;
    apply(at_ + 1);
    return true;
}

// Puts state `at` back. What the window shows after it is kept as that state (a restore may tidy what it is given),
// and the edits the restore itself makes are not steps.
void CraftUndo::apply(int at) {
    restoring_ = true;
    restore_(states_[at]);
    restoring_ = false;
    timer_->stop();
    at_ = at;
    states_[at_] = capture_();
    refreshButtons();
}

QWidget* CraftUndo::buttons() {
    if (buttons_) return buttons_;
    buttons_ = new QWidget;
    auto* row = new QHBoxLayout(buttons_);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(6);
    undoButton_ = new QPushButton("Undo");
    redoButton_ = new QPushButton("Redo");
    undoButton_->setToolTip("Undo the last change in this window (Ctrl+Z)");
    redoButton_->setToolTip("Redo the change undone last (Ctrl+Y or Ctrl+Shift+Z)");
    for (QPushButton* b : {undoButton_, redoButton_}) {
        b->setAutoDefault(false);   // Enter in the window stays OK
        b->setFocusPolicy(Qt::TabFocus);
        row->addWidget(b);
    }
    connect(undoButton_, &QPushButton::clicked, this, [this] { undo(); });
    connect(redoButton_, &QPushButton::clicked, this, [this] { redo(); });
    refreshButtons();
    return buttons_;
}

void CraftUndo::refreshButtons() {
    if (undoButton_) undoButton_->setEnabled(canUndo());
    if (redoButton_) redoButton_->setEnabled(canRedo());
    emit historyChanged();
}
