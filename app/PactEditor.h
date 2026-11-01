#pragma once

#include <QStringList>
#include <QWidget>

#include <nlohmann/json.hpp>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabBar;
class PactBoard;
class RollEditor;

// The Pact page (owner's rules): 3 battle Pactspirits. Each branch has 6 Micro nodes, 3 Medium nodes and the
// major node, whose effect depends on the Pactspirit's level (1-6). Micro nodes can be replaced by Micro
// Fates and Medium nodes by Medium Fates, Kismets or Dual Kismets (at most 9 Micro and 4 Medium on the
// page). The Undetermined Fate slot gives +6% damage, or holds an Undetermined Fate that opens extra Fate
// slots (which do not count toward the limits). Dual Kismets work only with two copies on the page.
//
// Drawn as in game: the three Pactspirits round a central triangle, each branch running from its portrait
// through two Micro nodes and a Medium node, three times, to the major node, with the Undetermined slot and its
// extra Fate slots beside it. Clicking a node edits it in the panel beside the board: the node's original effect or
// its Fate, and below it the Fate inventory (every Fate the slot takes, with a search; a click puts one there).
//
// Build file: "pactspirits" [{name, level, kind "pact", fates {node index: {name, values}}, undetermined
// {variant, slots [{name, values}]}, lines}]; "lines" is what the engine reads. Entries without kind keep
// their lines as written (older build files).
class PactEditor : public QWidget {
    Q_OBJECT

public:
    PactEditor(const nlohmann::json& pactspirits, const nlohmann::json& fates, QWidget* parent = nullptr);
    void setBuild(nlohmann::json* build);

    // Resolves every Pactspirit's "lines" (Dual Kismets need the whole page) and lists rule breaks.
    static void writeLines(nlohmann::json& build, const nlohmann::json& pactspirits, const nlohmann::json& fates);
    static QStringList problems(const nlohmann::json& build, const nlohmann::json& fates);

    // A place on the page: a Pactspirit's portrait, major node, branch node (tlidb index 0-8: 6 Micro, then 3
    // Medium), Undetermined slot or extra Fate slot (0-4).
    enum class Part { Portrait, Major, Node, Undetermined, Extra };
    struct Pick {
        int pact = 0;
        Part part = Part::Portrait;
        int index = 0;
        bool operator==(const Pick&) const = default;
    };
    void select(const Pick& pick);

signals:
    void changed();

private:
    friend class PactBoard;

    nlohmann::json& entry(int i);
    const nlohmann::json& entry(int i) const;
    void showDetails();
    void showInventory(const std::string& slot, const QString& current);
    void filterInventory();
    void detailsEdited(QObject* from);
    void finish();

    const nlohmann::json& pacts_;
    const nlohmann::json& fates_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;
    Pick pick_;

    PactBoard* board_;
    QLabel* title_;
    QWidget* pactPage_;
    QComboBox* pact_;
    QSpinBox* level_;
    QLabel* major_;
    QWidget* customPage_;
    QPlainTextEdit* customLines_;
    QWidget* nodePage_;
    QLabel* nodeText_;
    RollEditor* roll_;
    QWidget* undPage_;
    QComboBox* undetermined_;
    QWidget* extraPage_;
    QLabel* extraText_;
    RollEditor* extraRoll_;
    // The Fate inventory, shown for a branch node or an extra Fate slot.
    QWidget* inventory_;
    QLineEdit* fateSearch_;
    QTabBar* fateKinds_;
    QListWidget* fateList_;
    QPushButton* fateRemove_;
    std::string inventorySlot_;   // "micro" or "medium": the Fates the list holds
    QString pickedFate_;          // what a click in the inventory (or Remove: empty) puts in the slot
    QLabel* lines_;
    QLabel* warnings_;
};
