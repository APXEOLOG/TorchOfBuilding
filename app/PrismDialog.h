#pragma once

#include <QDialog>

#include <nlohmann/json.hpp>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QPlainTextEdit;
class RollEditor;

// Ethereal Prism on one talent page (owner's rules): a slot, rarity (Rare/purple or Legendary), a base
// affix (core talent addition, replacement, or +75% to slot 2), slot 1 area, slot 2 "within the area"
// effect and, on Legendary prisms only, slot 3. Writes the page's "prism" object with the resolved lines
// the engine reads ("core_add", "core_replace", "slot2", "slot3", "amplify").
class PrismDialog : public QDialog {
    Q_OBJECT

public:
    PrismDialog(const nlohmann::json& prisms, const nlohmann::json& board, const nlohmann::json& page,
                QWidget* parent = nullptr);
    nlohmann::json prism() const;   // null when removed
    bool removed() const { return removed_; }

private:
    void updateRolls();

    const nlohmann::json& prisms_;
    nlohmann::json old_;
    bool removed_ = false;
    QComboBox* slot_;
    QComboBox* rarity_;
    QComboBox* base_;
    RollEditor* baseRoll_;
    QComboBox* area_;
    QComboBox* slot2_;
    RollEditor* slot2Roll_;
    QComboBox* slot3_;
    RollEditor* slot3Roll_;
    QPlainTextEdit* extra_;
};

// Inverse Image: a slot and, for Micro / Medium / Legendary Medium, whether that line is Tempered and its
// rolled effect (untempered: -100%, nothing).
class InverseDialog : public QDialog {
    Q_OBJECT

public:
    InverseDialog(const nlohmann::json& board, const nlohmann::json& page, QWidget* parent = nullptr);
    nlohmann::json inverse() const;
    bool removed() const { return removed_; }

private:
    bool removed_ = false;
    QComboBox* slot_;
    QCheckBox* tempered_[3];
    QDoubleSpinBox* effect_[3];
};
