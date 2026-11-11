#pragma once

#include <QStringList>
#include <QWidget>

#include <nlohmann/json.hpp>

#include <QPointer>

#include <functional>
#include <future>
#include <map>
#include <optional>
#include <tuple>
#include <vector>

class QAbstractButton;
class QComboBox;
class QGridLayout;
class QLabel;
class QSpinBox;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class ItemCardPopup;
class LinkCanvas;
class PanelPicker;
class TalentNode;
class TalentScreen;

// Talent pages as the game lays them out: page 1 the main god, page 2 one of that god's four professions, pages 3
// and 4 any professions; pages open at character level 1, 26, 50 and 70 (owner; level 100 when the build does
// not say). Each panel is a 7x5 grid: column c needs 3c points in the columns to its left, a linked node needs
// its prerequisite fully allocated, Micro/Medium nodes take 3 points and Legendary Medium 1. Core talents: two on
// the main god (at 12 and 24 points), one on other panels; a page that drops below a core talent's points loses
// it. A character has one talent point per level from level 2 plus 16 from other sources, 115 at most (owner):
// spending more than the level gives is allowed with a "Level required" reminder, more than 115 never. Other
// changes that would break a rule are refused; what a loaded build already breaks is listed as a warning.
//
// Drawn as in game: the pages listed down the left, one shown at a time in its god's colours, a points ruler
// (0, 3, ... 18) over the columns, round talents (white once allocated, grey when they can take points, dark
// when locked) with their points in a badge, and core talents picked from cards. Install Prism shows the crafted
// prisms (the build's "prism_inventory") as cards; after Install a click on a talent places it there, previewing
// its area on hover; Install Inverse Image works the same with its own (red) inventory, previewing what it
// reflects, and installing one resets its page (owner). An installed one stays put: clicking it edits its
// affixes or takes it back to the inventory, which is refused while that would leave a talent without its
// prerequisites (as in game). The Inverse Image reflects
// the 3x3 round its slot half a turn about the page's centre, replacing whatever the page has there; reflected
// talents need no linked prerequisites but their column's points (owner). Both areas are framed red.
//
// Build file: "talents" [{board, slot, core, nodes [[col,row,points]], prism}], "character_level" (an older "talent_points" is ignored),
// "prism_inventory" and "inverse_inventory" [prisms and Inverse Images not installed].
class TalentEditor : public QWidget {
    Q_OBJECT

public:
    TalentEditor(const nlohmann::json& boards, const nlohmann::json& prisms, QWidget* parent = nullptr);
    void setBuild(nlohmann::json* build);

    // Every rule a build's talents break, empty when valid (used by the self-test).
    static QStringList problems(const nlohmann::json& build, const nlohmann::json& boards);
    // Talent points a character has at a level (one per level from 2, the extra points, capped; owner).
    static int availablePoints(int level);
    void showPage(int page);
    // Sets a page's core talent (tier 0: the first, or the main god's 12-point one; 1: the main god's 24-point
    // one); refused, and false, when it breaks a rule. An empty name removes it.
    bool setCore(int page, int tier, const std::string& name);
    // Installs prism `index` of the build's "prism_inventory" on a talent page's (col, row), or takes a page's
    // prism back into the inventory; false (and the reason shown) when that breaks a rule.
    bool installPrism(int page, int index, int col, int row);
    bool removePrism(int page);
    bool installInverse(int page, int index, int col, int row);   // the same for "inverse_inventory"
    bool removeInverse(int page);
    // Main-skill DPS of a build; when set, a talent's tooltip shows the DPS change of filling or emptying it.
    void setDpsFunction(std::function<double(const nlohmann::json&)> dps) { dpsOf_ = std::move(dps); }
    // That tooltip part for one talent (empty when there is nothing to compare).
    QString nodeDpsText(int page, int col, int row) const;
    // Waits for a hover's DPS work still running (the window calls it on closing, before the data goes).
    void waitForDps();
    ~TalentEditor() override;
    // The core picker's DPS line for a page's core slot (tier): "Selecting this core talent: +2.10% DPS" for another
    // core talent, "Removing this core talent: -2.05% DPS" for the chosen one. A what-if: it ignores the page's points.
    QString coreDpsText(int page, int tier, const QString& name) const;
    // The hover card for a talent, core talent, prism or Inverse Image button, at the pointer; with dps, its DPS
    // what-ifs (a few seconds' worth of calculations on big builds).
    void showCard(QAbstractButton* b, bool dps = true);
    // After a change: the card shown again for what is under the pointer, so it shows the new points.
    void refreshCard();
    void traitsChanged() { if (build_) refresh(); }   // Prophecy of Revelation changes the 4th page's talents

signals:
    void changed();

private:
    struct Row {
        QWidget* box;
        QPushButton* tab;     // the page's entry in the list on the left
        QComboBox* board;
        QPushButton* core[2];
        QLabel* points;
        QGridLayout* grid;
        LinkCanvas* canvas;   // draws the ruler and the links between talents behind them
        TalentNode* nodes[7][5];
        QPushButton* prism;
        QPushButton* inverse;
        QPushButton* reselect;
        QPushButton* reset;
    };

    nlohmann::json& panel(int row);
    const nlohmann::json* boardData(const std::string& slug) const;
    const nlohmann::json* pageBoard(int page) const;   // the board as the page shows it (Prophecy of Revelation)
    int panelPoints(int row);
    int spent();
    void refresh();
    void refreshRow(int row);
    void refreshNodes(int row);
    void refreshWarnings();
    void click(int row, int col, int r, int delta);
    QStringList newProblems(const nlohmann::json& after) const;
    void refuse(const QStringList& reasons);
    void editPrism(int row, bool inverse);
    void pickCore(int row, int tier);
    static const char* inventory_key(bool inverse);
    void startPlacing(int page, bool inverse, int index);
    void stopPlacing();
    bool install(int page, bool inverse, int index, int col, int row);
    bool takeOff(int page, bool inverse);
    void slotMenu(int page, bool inverse);
    QString placementPreview(int page, int col, int row) const;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void fitBoard();   // talents sized to the space the page has
    // The panel selection page for a talent page (Reselect, or an empty page): its god and profession banners.
    void showSelection(int row);
    void resetPage(int row);   // Reset: every point and core talent off the page
    void updateMessages();     // the warnings box above the ruler shown, hidden and placed
    QScrollArea* scroll_ = nullptr;
    int nodeSize_ = 96;

    const nlohmann::json& boards_;
    mutable nlohmann::json revelationBoard_;   // pageBoard: the 4th page's board under Prophecy of Revelation
    const nlohmann::json& prisms_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;
    QSpinBox* level_;   // character level: which Talent Pages are open
    QLabel* spent_;
    TalentScreen* screen_ = nullptr;
    ItemCardPopup* prismCard_ = nullptr;   // an installed prism's or Inverse Image's card, as the Gear tab's
    PanelPicker* picker_ = nullptr;
    int pickerRow_ = -1;
    QLabel* warnings_;
    QLabel* notice_;   // why the last change was refused
    Row rows_[4];
    std::function<double(const nlohmann::json&)> dpsOf_;
    // A hover's DPS what-ifs (owner, 2026-11-11: hovering stuttered while they ran): the card shows at once and
    // its DPS lines come from a worker thread. `labels` and `builds` (the build first, then each variant) from
    // the main thread; `format` turns the worker's DPS into the card's lines.
    struct NodeDpsAsk {
        QStringList labels;
        std::vector<nlohmann::json> builds;
    };
    NodeDpsAsk nodeDpsAsk(int page, int col, int row) const;
    static QString formatNodeDps(const NodeDpsAsk& ask, const std::vector<double>& dps);
    // The talent's DPS lines when worked out for this build; else starts the work (or queues it behind the one
    // running) and the card is shown again with them when they come.
    std::optional<QString> askNodeDps(QAbstractButton* b, int page, int col, int row);
    using DpsKey = std::tuple<int, int, int>;   // page, col, row
    std::map<DpsKey, QString> dpsLines_;        // worked out for the build `dpsBuild_` hashes to
    std::size_t dpsBuild_ = 0;
    std::future<void> dpsJob_;                  // the one running
    bool dpsRunning_ = false;
    bool dpsPending_ = false;                   // a newer hover waits for it
    DpsKey dpsPendingKey_{};
    QPointer<QAbstractButton> dpsHover_;        // the talent whose card waits for its lines
    QStackedWidget* pages_;
    int placingPage_ = -1;    // a prism waiting for a click on this page's talents
    int placingIndex_ = -1;   // which one of the inventory
    bool placingInverse_ = false;   // an Inverse Image rather than a prism
    QPushButton* cancelPlace_;
};
