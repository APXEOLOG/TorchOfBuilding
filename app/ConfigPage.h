#pragma once

#include "ConfigCatalog.h"

#include <QFrame>
#include <QWidget>

#include <nlohmann/json.hpp>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace tob {
struct BuildState;
}

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QToolButton;
class QTimer;
class QVBoxLayout;
class ConfigColumns;

// One option of the Config tab: its label (right-aligned), an Off / On pair or a number box with - and +, a reset
// that drops the build's own setting, and what hovering it would do to the DPS (worked out in the background).
class ConfigRow : public QFrame {
    Q_OBJECT

public:
    ConfigRow(std::string name, ConfigEntry entry, QWidget* parent = nullptr);
    const std::string& name() const { return name_; }
    const ConfigEntry& entry() const { return entry_; }
    // What the calculation uses (a switch's 0 / 1; nullopt: a value it never worked out) and whether the build sets it.
    void setValue(std::optional<double> value, bool overridden);
    std::optional<double> value() const { return value_; }
    bool overridden() const { return overridden_; }
    void setDelta(const QString& text, double change);   // "" clears; change > 0 green, < 0 red
    void setHighlighted(bool on);

signals:
    void hovered(ConfigRow* row, bool in);
    void edited(ConfigRow* row, std::optional<double> value);   // nullopt: back to the engine's own value

protected:
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void commitText();

    std::string name_;
    ConfigEntry entry_;
    std::optional<double> value_;
    bool overridden_ = false;
    QLabel* label_ = nullptr;
    QPushButton* off_ = nullptr;
    QPushButton* on_ = nullptr;
    QLineEdit* edit_ = nullptr;
    QToolButton* reset_ = nullptr;
    QLabel* delta_ = nullptr;
};

// The Config tab (owner, 2026-11-11), laid out as Path of Building's Configuration tab and drawn as Torchlight
// Infinite's Settings menu: titled boxes of compact rows in as many columns as fit, a search and "Show all
// configurations" on top, and a line under them with what the hovered option would do to the DPS.
class ConfigPage : public QWidget {
    Q_OBJECT

public:
    explicit ConfigPage(QWidget* parent = nullptr);
    ~ConfigPage() override;
    void setDpsFunction(std::function<double(const nlohmann::json&)> dps) { dpsOf_ = std::move(dps); }
    void setBuild(nlohmann::json* build) { build_ = build; }
    // After each recalculation: the state it loaded, the names it read and what it read them as
    // (tob::ConfigReadLog). Keeps the rows when the same ones show, so a box being typed in keeps its focus.
    void refresh(const tob::BuildState& state, const std::set<std::string>& reads, const std::map<std::string, double>& used);

    // For the window check: the Config names shown, and the Custom modifiers box.
    std::vector<std::string> shownNames() const;
    QPlainTextEdit* extraLines() const { return extraLines_; }
    bool relevanceBusy() const { return relevanceBusy_; }   // a pass is running or waiting to be applied
    // The Parsed lines column: one "line | what the parser makes of it | DPS change" per Custom modifier line, and
    // whether its DPS figures are still being worked out.
    QStringList parsedLinesShown() const;
    bool parsedLinesBusy() const { return linesBusy_; }

signals:
    void changed(bool linesChanged);
    void relevanceSettled();   // a pass was applied: the rows that change nothing are hidden

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    struct Option {
        std::string name;
        ConfigEntry entry;
        std::optional<double> value;
        bool overridden = false;
    };
    // Every option the calculation read, and those of them that show.
    std::vector<Option> options(const tob::BuildState& state, const std::set<std::string>& reads,
                                const std::map<std::string, double>& used) const;
    std::vector<Option> shownOptions(std::vector<Option> all) const;
    void showOptions(const std::vector<Option>& list);
    void startRelevancePass(const std::vector<Option>& all);
    void stopRelevancePass();
    void applyRelevance();
    void showParsedLines();
    void startLinesJob();
    void stopLinesJob();
    void rebuildRows(const std::vector<Option>& shown);
    void applyFilter();
    void setOption(const std::string& name, const ConfigEntry& entry, std::optional<double> value);
    nlohmann::json withOption(const std::string& name, const ConfigEntry& entry, std::optional<double> value) const;
    void rowHovered(ConfigRow* row, bool in);
    void startHoverJob();
    void showHover();
    void stopJobs(bool waitAll = false);

    std::function<double(const nlohmann::json&)> dpsOf_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;
    bool showAll_ = false;
    tob::BuildState const* state_ = nullptr;
    std::set<std::string> reads_;
    std::map<std::string, double> used_;
    std::vector<std::string> rowNames_;

    QLineEdit* search_ = nullptr;
    QPushButton* showAllButton_ = nullptr;
    QLabel* hoverLine_ = nullptr;
    ConfigColumns* columns_ = nullptr;
    std::map<ConfigGroup, QFrame*> boxes_;
    std::vector<ConfigRow*> rows_;
    QFrame* extraBox_ = nullptr;
    QVBoxLayout* parsedRows_ = nullptr;   // in Custom modifiers: each line, what it parses to, the DPS it gives
    QPlainTextEdit* extraLines_ = nullptr;

    // Hover: the row, the variants it is worked out for, and their DPS by the variant's text (cleared per build).
    ConfigRow* hoverRow_ = nullptr;
    QTimer* hoverTimer_ = nullptr;
    std::map<std::size_t, double> dpsCache_;
    std::size_t buildKey_ = 0;
    std::thread job_;
    std::shared_ptr<std::atomic<bool>> jobCancel_, jobDone_;
    std::vector<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> oldJobs_;

    // Which rows change the DPS (tested in the background after each edit; untested rows show).
    std::map<std::string, bool> matters_, pendingMatters_;
    bool relevanceBusy_ = false;
    bool relevancePending_ = false;   // pendingMatters_ holds a finished pass not applied yet
    QTimer* relevanceTimer_ = nullptr;
    std::thread relevanceJob_;
    std::shared_ptr<std::atomic<bool>> relevanceCancel_;

    // The DPS each Custom modifier line gives (the build with and without it), by the line's place; NaN while being
    // worked out or for a line that is not used.
    std::vector<double> lineGain_;
    bool linesBusy_ = false;
    std::thread linesJob_;
    std::shared_ptr<std::atomic<bool>> linesCancel_;
};
