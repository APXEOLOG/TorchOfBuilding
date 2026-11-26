#include "LoadoutBar.h"

#include "DpsAsk.h"

#include "tob/Loadouts.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QCoreApplication>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>
#include <thread>

namespace {

constexpr int kEditRow = -1;   // the drop-down's "Edit Loadouts..." entry

// 7.941e12 -> "7.94T" (as the results panel shows DPS).
QString shortDps(double v) {
    static const char* kSuffix[] = {"", "K", "M", "B", "T", "Qa", "Qi"};
    int k = 0;
    while (std::abs(v) >= 1000.0 && k < 6) {
        v /= 1000.0;
        ++k;
    }
    return QString::number(v, 'f', k == 0 ? 0 : 2) + kSuffix[k];
}

QString names(const std::vector<std::string>& parts) {
    QStringList out;
    for (const auto& p : parts) out << QString::fromStdString(p);
    return out.join(", ");
}

} // namespace

LoadoutBar::LoadoutBar(QWidget* parent) : QWidget(parent) {
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(4, 4, 4, 2);
    auto* label = new QLabel("Build Loadouts");
    QFont f = label->font();
    f.setBold(true);
    label->setFont(f);
    row->addWidget(label);
    picker_ = new QComboBox;
    picker_->setObjectName("loadoutPicker");
    picker_->setToolTip("Variations of this build to compare: each wears and picks its own gear, slates, Pactspirits, "
                        "talents, follower, hero, skills and Config, while the inventories stay shared, so a switch never "
                        "deletes anything (Ctrl+Tab: the next one, Ctrl+1 to Ctrl+9: that one; Undo takes a switch back)");
    row->addWidget(picker_, 1);
    connect(picker_, &QComboBox::activated, this, [this](int i) {
        const int index = picker_->itemData(i).toInt();
        if (index == kEditRow) {
            fill();   // the drop-down shows the active loadout again
            openEditor();
        } else {
            switchTo(index);
        }
    });
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(500);   // a pause in editing before the loadouts' DPS are worked out again
    connect(timer_, &QTimer::timeout, this, &LoadoutBar::startDps);
    fill();
}

LoadoutBar::~LoadoutBar() {
    if (job_.valid()) job_.wait();   // its queued result is dropped with the bar
}

void LoadoutBar::setBuild(const nlohmann::json& build) {
    const std::size_t key = std::hash<std::string>{}(build.dump());
    if (key == buildKey_) return;
    build_ = build;
    buildKey_ = key;
    keys_.clear();
    fill();
    if (dps_) timer_->start();
    emit refreshed();
}

int LoadoutBar::count() const { return static_cast<int>(tob::loadoutNames(build_).size()); }
int LoadoutBar::active() const { return tob::activeLoadout(build_); }

std::vector<std::optional<double>> LoadoutBar::dps() const {
    std::vector<std::optional<double>> out(count());
    if (keys_.size() != out.size()) {   // being worked out: the last figures, by name
        const auto list = tob::loadoutNames(build_);
        for (std::size_t i = 0; i < out.size(); ++i)
            if (auto it = lastByName_.find(list[i]); it != lastByName_.end()) out[i] = it->second;
        return out;
    }
    for (std::size_t i = 0; i < out.size(); ++i)
        if (auto it = cache_.find(keys_[i]); it != cache_.end()) out[i] = it->second;
    return out;
}

void LoadoutBar::waitForJob() {
    if (job_.valid()) job_.wait();
}

void LoadoutBar::waitForDps() {
    if (!dps_) return;
    if (timer_->isActive()) {
        timer_->stop();
        startDps();
    }
    while (running_ || keys_.size() != static_cast<std::size_t>(count())) {
        if (job_.valid()) job_.wait();
        QCoreApplication::processEvents();
        if (!running_ && keys_.size() != static_cast<std::size_t>(count())) startDps();
    }
}

// Every loadout's Full DPS on a worker thread, those already known (by their build's text) taken from the cache.
void LoadoutBar::startDps() {
    if (!dps_ || running_) return;
    running_ = true;
    jobKey_ = buildKey_;
    if (job_.valid()) job_.wait();
    job_ = std::async(std::launch::async, [this, dps = dps_, build = build_, known = cache_, key = buildKey_] {
        std::vector<std::size_t> keys;
        std::map<std::size_t, double> found;
        const int n = static_cast<int>(tob::loadoutNames(build).size());
        for (int i = 0; i < n; ++i) {
            const nlohmann::json b = tob::loadoutBuild(build, i);
            const std::size_t k = std::hash<std::string>{}(b.dump());
            keys.push_back(k);
            if (!known.contains(k) && !found.contains(k)) found[k] = dps(b);
        }
        QMetaObject::invokeMethod(this, [this, key, keys = std::move(keys), found = std::move(found)] {
            running_ = false;
            for (const auto& [k, v] : found) cache_[k] = v;
            if (key != buildKey_) {   // edited meanwhile: once more for the build as it is now
                startDps();
                return;
            }
            keys_ = keys;
            lastByName_.clear();
            const auto list = tob::loadoutNames(build_);
            for (std::size_t i = 0; i < keys_.size() && i < list.size(); ++i) lastByName_[list[i]] = cache_[keys_[i]];
            fill();
            emit refreshed();
        }, Qt::QueuedConnection);
    });
}

void LoadoutBar::fill() {
    const QSignalBlocker block(picker_);
    picker_->clear();
    const auto list = tob::loadoutNames(build_);
    const auto known = dps();
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        QString text = QString::fromStdString(list[i]);
        if (known[i] && std::isfinite(*known[i])) text += "  -  " + shortDps(*known[i]);
        picker_->addItem(text, i);
    }
    picker_->insertSeparator(picker_->count());
    picker_->addItem("Edit Loadouts...", kEditRow);
    picker_->setCurrentIndex(active());
}

void LoadoutBar::request(nlohmann::json build) {
    if (build == build_) return;
    emit changeRequested(build);
}

const nlohmann::json& LoadoutBar::current() {
    emit wantsBuild();
    return build_;
}

void LoadoutBar::switchTo(int index) { request(tob::switchLoadout(current(), index)); }

void LoadoutBar::cycle(int step) {
    current();
    const int n = count();
    if (n > 1) switchTo(((active() + step) % n + n) % n);
}

void LoadoutBar::addNew(bool copy) {
    const nlohmann::json& b = current();
    request(tob::addLoadout(b, copy ? tob::loadoutNames(b)[tob::activeLoadout(b)] + " copy" : "Loadout", copy));
}

void LoadoutBar::duplicate(int index) { request(tob::duplicateLoadout(current(), index)); }
void LoadoutBar::rename(int index, const QString& name) {
    request(tob::renameLoadout(current(), index, name.trimmed().toStdString()));
}
void LoadoutBar::remove(int index) { request(tob::removeLoadout(current(), index)); }
void LoadoutBar::move(int from, int to) { request(tob::moveLoadout(current(), from, to)); }

LoadoutDialog* LoadoutBar::openEditor() {
    if (!dialog_) dialog_ = new LoadoutDialog(this, window());
    dialog_->refresh();
    dialog_->open();
    dialog_->raise();
    return dialog_;
}

// --- Edit Loadouts ---

LoadoutDialog::LoadoutDialog(LoadoutBar* bar, QWidget* parent) : QDialog(parent), bar_(bar) {
    setWindowTitle("Edit Loadouts");
    setObjectName("loadoutDialog");
    resize(820, 360);
    auto* layout = new QHBoxLayout(this);
    table_ = new QTableWidget(0, 4);
    table_->setHorizontalHeaderLabels({"Loadout", "Full DPS", "vs active", "Differs from the active one"});
    table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    for (int col : {0, 1, 2}) table_->horizontalHeader()->setSectionResizeMode(col, QHeaderView::ResizeToContents);
    table_->verticalHeader()->hide();
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    table_->setWordWrap(true);
    layout->addWidget(table_, 1);
    connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (filling_ || item->column() != 0) return;
        bar_->rename(item->row(), item->text());
    });
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this] {
        const int row = selected();
        const int n = table_->rowCount();
        buttons_["Switch To"]->setEnabled(row >= 0 && row != bar_->active());
        buttons_["Delete"]->setEnabled(row >= 0 && n > 1);
        buttons_["Move Up"]->setEnabled(row > 0);
        buttons_["Move Down"]->setEnabled(row >= 0 && row < n - 1);
        for (const char* k : {"Duplicate", "Rename"}) buttons_[k]->setEnabled(row >= 0);
    });
    auto* side = new QVBoxLayout;
    const std::pair<const char*, const char*> buttons[] = {
        {"Switch To", "Wear and pick what this loadout does"},
        {"New Copy", "A new loadout with what the active one wears and picks, made active"},
        {"New Empty", "A new loadout with the active one's hero and nothing worn or picked, made active (the slates go to "
                      "the inventory)"},
        {"Duplicate", "A copy of the selected loadout, put after it"},
        {"Rename", "Rename the selected loadout (or double-click its name)"},
        {"Delete", "Delete the selected loadout: its gear, memories, slates and prisms stay in the inventories (Undo "
                   "brings it back)"},
        {"Move Up", "Move the selected loadout up the list"},
        {"Move Down", "Move the selected loadout down the list"},
    };
    for (const auto& [name, tip] : buttons) {
        auto* b = new QPushButton(name);
        b->setToolTip(tip);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, [this, name] { act(name); });
        buttons_[name] = b;
        side->addWidget(b);
    }
    side->addStretch(1);
    auto* close = new QPushButton("Close");
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    side->addWidget(close);
    layout->addLayout(side);
    connect(bar_, &LoadoutBar::refreshed, this, [this] {
        if (isVisible()) refresh();
    });
}

int LoadoutDialog::selected() const {
    const auto rows = table_->selectionModel()->selectedRows();
    return rows.isEmpty() ? -1 : rows.first().row();
}

void LoadoutDialog::refresh() {
    const QSignalBlocker block(table_);
    filling_ = true;
    const int keep = selected();
    const nlohmann::json& build = bar_->build();
    const auto list = tob::loadoutNames(build);
    const int active = tob::activeLoadout(build);
    const auto dps = bar_->dps();
    const std::optional<double> base = active < static_cast<int>(dps.size()) ? dps[active] : std::nullopt;
    table_->setRowCount(static_cast<int>(list.size()));
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        auto* name = new QTableWidgetItem(QString::fromStdString(list[i]));
        QFont f = name->font();
        f.setBold(i == active);
        name->setFont(f);
        name->setToolTip(i == active ? "The active loadout" : "Double-click to rename");
        table_->setItem(i, 0, name);
        auto cell = [this, i](int col, const QString& text, const QString& colour = {}) {
            auto* item = new QTableWidgetItem(text);
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
            if (!colour.isEmpty()) item->setForeground(QColor(colour));
            table_->setItem(i, col, item);
        };
        const bool known = i < static_cast<int>(dps.size()) && dps[i];
        cell(1, !known ? "..." : std::isfinite(*dps[i]) ? shortDps(*dps[i]) : "failed");
        QString change, colour;
        if (i == active) change = "active";
        else if (known && base && *base > 0 && std::isfinite(*dps[i])) {
            const double c = *dps[i] / *base - 1.0;
            change = dpsPercent(c) + "  (" + (*dps[i] >= *base ? "+" : "-") + shortDps(std::abs(*dps[i] - *base)) + ")";
            colour = dpsColourName(c);
        }
        cell(2, change, colour);
        const auto diff = i == active ? std::vector<std::string>{} : tob::loadoutDifferences(build, active, i);
        cell(3, i == active ? QString() : diff.empty() ? "the same" : names(diff));
    }
    table_->resizeRowsToContents();
    const int row = keep >= 0 && keep < table_->rowCount() ? keep : active;
    table_->selectRow(row);
    filling_ = false;
    emit table_->itemSelectionChanged();
}

void LoadoutDialog::act(const QString& what) {
    const int row = selected();
    if (what == "New Copy") bar_->addNew(true);
    else if (what == "New Empty") bar_->addNew(false);
    if (row < 0) return;
    if (what == "Switch To") bar_->switchTo(row);
    else if (what == "Duplicate") bar_->duplicate(row);
    else if (what == "Rename") table_->editItem(table_->item(row, 0));
    else if (what == "Move Up") {
        bar_->move(row, row - 1);
        table_->selectRow(row - 1);
    } else if (what == "Move Down") {
        bar_->move(row, row + 1);
        table_->selectRow(row + 1);
    } else if (what == "Delete") {
        const QString name = table_->item(row, 0)->text();
        if (QMessageBox::question(this, "Delete loadout",
                                  "Delete the loadout \"" + name + "\"? Its gear, memories, slates and prisms stay in the "
                                  "inventories; Undo brings the loadout back.") == QMessageBox::Yes)
            bar_->remove(row);
    }
}
