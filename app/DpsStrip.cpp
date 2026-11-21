#include "DpsStrip.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>
#include <future>
#include <limits>
#include <optional>

namespace {

// 7.941e12 -> "7.941T" (as the Config tab shows DPS).
QString shortDps(double v) {
    if (!std::isfinite(v)) return QString::fromUtf8("–");
    static const char* kSuffix[] = {"", "K", "M", "B", "T", "Qa", "Qi"};
    int i = 0;
    while (std::abs(v) >= 1000.0 && i < 6) {
        v /= 1000.0;
        ++i;
    }
    return QString::number(v, 'f', i == 0 ? 1 : 3) + kSuffix[i];
}

// The Config tab's colours: green a gain, red a loss, grey no change.
QString changeColour(double change) {
    if (!std::isfinite(change) || std::abs(change) < 0.0005) return "#8e9ab0";
    return change > 0 ? "#7ad37a" : "#e46a6a";
}

std::size_t keyOf(const nlohmann::json& build) { return std::hash<std::string>{}(build.dump()); }

constexpr int kDebounceMs = 150;

} // namespace

// A dark strip: the DPS with the edit (large), its change, and on the right the base's DPS.
DpsStrip::DpsStrip(QWidget* parent) : QFrame(parent) {
    setObjectName("dpsStrip");
    setStyleSheet("QFrame#dpsStrip { background: #1c2027; border: 1px solid #454a52; }"
                  "QFrame#dpsStrip QLabel { background: transparent; border: none; }");
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(14, 6, 14, 6);
    row->setSpacing(18);
    auto* left = new QVBoxLayout;
    left->setSpacing(0);
    title_ = new QLabel;
    title_->setStyleSheet("color: #c9b37e;");
    left->addWidget(title_);
    now_ = new QLabel;
    QFont big = now_->font();
    big.setPointSizeF(big.pointSizeF() * 1.5);
    big.setBold(true);
    now_->setFont(big);
    now_->setStyleSheet("color: #f0e6d0;");
    left->addWidget(now_);
    row->addLayout(left);
    change_ = new QLabel;
    QFont mid = change_->font();
    mid.setPointSizeF(mid.pointSizeF() * 1.2);
    mid.setBold(true);
    change_->setFont(mid);
    row->addWidget(change_, 0, Qt::AlignBottom);
    row->addStretch(1);
    worn_ = new QLabel;
    worn_->setStyleSheet("color: #8e9ab0;");
    worn_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row->addWidget(worn_, 0, Qt::AlignBottom);
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(kDebounceMs);
    connect(timer_, &QTimer::timeout, this, &DpsStrip::startJob);
    hide();   // until it has a DPS function
}

DpsStrip::~DpsStrip() {
    if (cancel_) *cancel_ = true;
    if (job_.joinable()) job_.join();
}

void DpsStrip::setFunctions(std::function<double(const nlohmann::json&)> dps, std::function<nlohmann::json()> edited) {
    dps_ = std::move(dps);
    edited_ = std::move(edited);
    setVisible(active());
}

void DpsStrip::setTitle(const QString& title) { title_->setText(title.toHtmlEscaped()); }

void DpsStrip::setBase(nlohmann::json base, const QString& label) {
    base_ = std::move(base);
    baseLabel_ = label;
    baseKey_ = keyOf(base_);
    nowKey_ = 0;
    refreshNow();
}

void DpsStrip::snapshotBase() {
    if (active()) setBase(edited_(), baseOnShow_.isEmpty() ? baseLabel_ : baseOnShow_);
}

void DpsStrip::showEvent(QShowEvent* event) {
    QFrame::showEvent(event);
    if (!baseOnShow_.isEmpty() && !event->spontaneous()) snapshotBase();   // the window opened (not un-minimised)
}

void DpsStrip::schedule() {
    if (!active() || isHidden()) return;
    if (!baseOnShow_.isEmpty() && !window()->isVisible()) return;   // its window is closed: weighed again when it opens
    timer_->start();
}

void DpsStrip::refreshNow() {
    timer_->stop();
    startJob();
}

// Works out what is not cached yet; one run at a time (an edit during a run starts another once it is done).
void DpsStrip::startJob() {
    if (!active() || base_.is_null()) return;
    if (running_) {
        again_ = true;
        return;
    }
    nlohmann::json now = edited_();
    nowKey_ = keyOf(now);
    std::vector<nlohmann::json> todo;
    std::vector<std::size_t> keys;
    if (!cache_.contains(baseKey_)) {
        todo.push_back(base_);
        keys.push_back(baseKey_);
    }
    if (nowKey_ != baseKey_ && !cache_.contains(nowKey_)) {
        todo.push_back(std::move(now));
        keys.push_back(nowKey_);
    }
    show_();
    if (todo.empty()) return;
    if (job_.joinable()) job_.join();   // finished: its result is already in
    if (cache_.size() > 500) cache_.clear();
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    cancel_ = cancel;
    running_ = true;
    job_ = std::thread([this, dps = dps_, todo = std::move(todo), keys = std::move(keys), cancel] {
        std::vector<std::future<double>> runs;
        for (const nlohmann::json& b : todo) runs.push_back(std::async(std::launch::async, [&dps, &b] { return dps(b); }));
        std::vector<double> results;
        for (auto& r : runs) {
            try {
                results.push_back(r.get());
            } catch (...) {
                results.push_back(std::numeric_limits<double>::quiet_NaN());
            }
        }
        if (*cancel) return;
        // Back on the window's thread (the destructor cancels and joins first).
        QMetaObject::invokeMethod(this, [this, keys, results] {
            for (std::size_t i = 0; i < keys.size(); ++i) cache_[keys[i]] = results[i];
            running_ = false;
            if (again_) {
                again_ = false;
                startJob();
            } else {
                show_();
            }
        }, Qt::QueuedConnection);
    });
}

void DpsStrip::show_() {
    const auto find = [this](std::size_t key) -> std::optional<double> {
        const auto it = cache_.find(key);
        return it == cache_.end() ? std::nullopt : std::optional(it->second);
    };
    const std::optional<double> base = find(baseKey_);
    const std::optional<double> now = nowKey_ == baseKey_ ? base : find(nowKey_);
    worn_->setText(baseLabel_.toHtmlEscaped() + ": " + (base ? shortDps(*base) : QString::fromUtf8("…")));
    if (!now) {   // the last figure stays, greyed, until the new one is in
        now_->setStyleSheet("color: #8e8a80;");
        if (now_->text().isEmpty()) now_->setText(QString::fromUtf8("…"));
        change_->setText("<span style='color:#8e9ab0'>working out…</span>");
        return;
    }
    now_->setStyleSheet("color: #f0e6d0;");
    now_->setText(shortDps(*now));
    if (!base || !std::isfinite(*now) || !std::isfinite(*base)) {
        change_->setText(base ? "<span style='color:#8e9ab0'>–</span>" : "<span style='color:#8e9ab0'>working out…</span>");
        return;
    }
    const double diff = *now - *base;
    const double change = *base > 0.0 ? *now / *base - 1.0 : std::numeric_limits<double>::quiet_NaN();
    QString text;
    if (std::abs(diff) <= std::abs(*base) * 1e-9) {
        text = "no change";
    } else {
        text = QString(diff > 0 ? "+" : "−") + shortDps(std::abs(diff));
        if (std::isfinite(change))
            text += QString(" (%1%2%)").arg(change > 0 ? "+" : "−").arg(std::abs(change) * 100.0, 0, 'f', 2);
    }
    change_->setText(QString("<span style='color:%1'>%2</span>").arg(changeColour(change), text));
}

DpsStrip::Shown DpsStrip::shown() const {
    Shown out;
    out.visible = active() && isVisibleTo(window());
    if (!out.visible) return out;
    const auto base = cache_.find(baseKey_);
    const auto now = cache_.find(nowKey_);
    out.pending = running_ || timer_->isActive() || base == cache_.end() || now == cache_.end();
    if (base != cache_.end()) out.base = base->second;
    if (now != cache_.end()) out.now = now->second;
    out.text = title_->text() + " | " + now_->text() + " | " + change_->text() + " | " + worn_->text();
    return out;
}
