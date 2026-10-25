#pragma once

#include "tob/GameData.h"

#include <QWidget>

#include <nlohmann/json.hpp>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

// Upgrades tab: what common modifier lines would add to DPS (stat weights), and what each part of the build
// is worth (DPS without it). Calculated on request, since it re-runs the calculation once per row.
class UpgradesPage : public QWidget {
    Q_OBJECT

public:
    UpgradesPage(const tob::GameData& data, QWidget* parent = nullptr);
    void setBuild(const nlohmann::json* build);
    void buildChanged();   // marks the shown numbers as out of date
    void calculate();

    // The rows as shown, for the self-test: {line, change text} and {part, worth text}.
    QStringList weightRows() const;
    QStringList partRows() const;

private:
    const tob::GameData& data_;
    const nlohmann::json* build_ = nullptr;
    QLabel* status_;
    QPushButton* calculate_;
    QPlainTextEdit* lines_;
    QTableWidget* weights_;
    QTableWidget* parts_;
};
