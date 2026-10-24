#pragma once

#include <QStringList>
#include <QWidget>

#include <nlohmann/json.hpp>

class QComboBox;
class QGroupBox;
class QLabel;
class QPlainTextEdit;
class QSpinBox;
class RollEditor;

// The Pact page (owner's rules): 3 battle Pactspirits. Each branch has 6 Micro nodes, 3 Medium nodes and the
// major node, whose effect depends on the Pactspirit's level (1-6). Micro nodes can be replaced by Micro
// Fates and Medium nodes by Medium Fates, Kismets or Dual Kismets (at most 9 Micro and 4 Medium on the
// page). The Undetermined Fate slot gives +6% damage, or holds an Undetermined Fate that opens extra Fate
// slots (which do not count toward the limits). Dual Kismets work only with two copies on the page.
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

signals:
    void changed();

private:
    struct Slot {
        QGroupBox* box;
        QComboBox* pact;
        QSpinBox* level;
        QLabel* major;
        QLabel* nodeName[9];
        QComboBox* nodeFate[9];
        RollEditor* nodeRoll[9];
        QComboBox* undetermined;
        QComboBox* extraFate[5];
        RollEditor* extraRoll[5];
        QWidget* custom;
        QPlainTextEdit* customLines;
        QWidget* branch;
    };

    nlohmann::json& entry(int i);
    void showSlot(int i);
    void slotEdited(int i);
    void finish();

    const nlohmann::json& pacts_;
    const nlohmann::json& fates_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;
    Slot slots_[3];
    QLabel* warnings_;
};
