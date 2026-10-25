#include "UpgradesPage.h"

#include "tob/Upgrades.h"

#include <QApplication>
#include <QColor>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>

namespace {

// 7.941e12 -> "7.941T".
QString shortNumber(double v) {
    static const char* kSuffix[] = {"", "K", "M", "B", "T", "Qa", "Qi"};
    int i = 0;
    double a = std::abs(v);
    while (a >= 1000.0 && i < 6) {
        a /= 1000.0;
        v /= 1000.0;
        ++i;
    }
    return QString::number(v, 'f', i == 0 ? 1 : 3) + kSuffix[i];
}

QString percent(double change) {
    return (change >= 0 ? "+" : "") + QString::number(change * 100.0, 'f', 2) + " %";
}

QTableWidgetItem* cell(const QString& text, bool right = false) {
    auto* item = new QTableWidgetItem(text);
    if (right) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    return item;
}

QTableWidget* table(const QStringList& headers) {
    auto* t = new QTableWidget(0, static_cast<int>(headers.size()));
    t->setHorizontalHeaderLabels(headers);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    t->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    t->verticalHeader()->setVisible(false);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    return t;
}

QStringList rowsOf(const QTableWidget* t) {
    QStringList out;
    for (int r = 0; r < t->rowCount(); ++r) {
        QStringList cells;
        for (int c = 0; c < t->columnCount(); ++c) cells << (t->item(r, c) ? t->item(r, c)->text() : QString());
        out << cells.join(" | ");
    }
    return out;
}

} // namespace

UpgradesPage::UpgradesPage(const tob::GameData& data, QWidget* parent) : QWidget(parent), data_(data) {
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel("What each modifier line would add to DPS, and what each part of the build is worth "
                             "(DPS with it against DPS without it). Both re-run the normal calculation.");
    intro->setWordWrap(true);
    layout->addWidget(intro);
    calculate_ = new QPushButton("Calculate");
    layout->addWidget(calculate_);
    status_ = new QLabel("Press Calculate.");
    status_->setWordWrap(true);
    layout->addWidget(status_);

    auto* splitter = new QSplitter(Qt::Vertical);
    auto* weightsBox = new QWidget;
    auto* weightsLayout = new QVBoxLayout(weightsBox);
    weightsLayout->setContentsMargins(0, 0, 0, 0);
    weightsLayout->addWidget(new QLabel("<b>Stat weights</b>: lines to try, one per line (edit freely)"));
    lines_ = new QPlainTextEdit;
    QStringList defaults;
    for (const std::string& l : tob::defaultUpgradeLines()) defaults << QString::fromStdString(l);
    lines_->setPlainText(defaults.join('\n'));
    lines_->setMaximumHeight(110);
    weightsLayout->addWidget(lines_);
    weights_ = table({"Line", "DPS", "Change"});
    weightsLayout->addWidget(weights_);
    splitter->addWidget(weightsBox);

    auto* partsBox = new QWidget;
    auto* partsLayout = new QVBoxLayout(partsBox);
    partsLayout->setContentsMargins(0, 0, 0, 0);
    partsLayout->addWidget(new QLabel("<b>What each part is worth</b>: DPS without it"));
    parts_ = table({"Part", "Kind", "DPS without", "Worth"});
    partsLayout->addWidget(parts_);
    splitter->addWidget(partsBox);
    layout->addWidget(splitter, 1);

    connect(calculate_, &QPushButton::clicked, this, &UpgradesPage::calculate);
}

void UpgradesPage::setBuild(const nlohmann::json* build) {
    build_ = build;
    buildChanged();
}

void UpgradesPage::buildChanged() {
    if (weights_->rowCount() > 0 || parts_->rowCount() > 0) status_->setText("The build changed: press Calculate to update.");
}

void UpgradesPage::calculate() {
    if (!build_) return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QElapsedTimer clock;
    clock.start();
    std::vector<std::string> lines;
    for (const QString& l : lines_->toPlainText().split('\n'))
        if (!l.trimmed().isEmpty()) lines.push_back(l.trimmed().toStdString());
    double base = 0.0;
    std::vector<tob::StatWeight> weights;
    std::vector<tob::Contribution> parts;
    try {
        base = tob::buildDps(data_, *build_);
        weights = tob::statWeights(data_, *build_, lines);
        parts = tob::contributions(data_, *build_);
    } catch (const std::exception& e) {
        QApplication::restoreOverrideCursor();
        status_->setText(QString("Calculation failed: ") + e.what());
        return;
    }

    weights_->setRowCount(0);
    for (const tob::StatWeight& w : weights) {
        const int r = weights_->rowCount();
        weights_->insertRow(r);
        weights_->setItem(r, 0, cell(QString::fromStdString(w.line)));
        weights_->setItem(r, 1, cell(shortNumber(w.dps), true));
        auto* change = cell(w.used ? percent(w.gain) : "not used", true);
        if (!w.used) {
            change->setForeground(QColor(200, 50, 50));
            change->setToolTip("The calculator does not read this line (unsupported or no DPS effect).");
        }
        weights_->setItem(r, 2, change);
    }
    parts_->setRowCount(0);
    for (const tob::Contribution& c : parts) {
        const int r = parts_->rowCount();
        parts_->insertRow(r);
        parts_->setItem(r, 0, cell(QString::fromStdString(c.name)));
        parts_->setItem(r, 1, cell(QString::fromStdString(c.group)));
        parts_->setItem(r, 2, cell(shortNumber(c.dpsWithout), true));
        const QString worth = c.worth == 0.0 ? "needed" : "x" + QString::number(c.worth, 'f', 3);
        auto* w = cell(worth, true);
        w->setToolTip(c.worth == 0.0 ? "Without it the main skill deals no damage."
                                     : QString("Removing it changes DPS by %1.").arg(percent(c.worth > 0 ? 1.0 / c.worth - 1.0 : -1.0)));
        parts_->setItem(r, 3, w);
    }
    QApplication::restoreOverrideCursor();
    status_->setText(QString("Base DPS %1. Calculated %2 variations in %3 ms.")
                         .arg(shortNumber(base))
                         .arg(weights.size() + parts.size())
                         .arg(clock.elapsed()));
}

QStringList UpgradesPage::weightRows() const { return rowsOf(weights_); }
QStringList UpgradesPage::partRows() const { return rowsOf(parts_); }
