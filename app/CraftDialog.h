#pragma once

#include <QDialog>
#include <QString>

#include <functional>
#include <vector>

#include <nlohmann/json.hpp>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QGroupBox;
class QGridLayout;
class QLabel;
class QVBoxLayout;

// Game data the crafter draws from (data/json): gear_types.json, vorax.json, crafting.json, legendaries.json.
struct CraftData {
    nlohmann::json gearTypes;
    nlohmann::json vorax;
    nlohmann::json crafting;
    nlohmann::json legendaries;
    nlohmann::json prisms;   // prisms.json: Ethereal Prism pools
    nlohmann::json slates;   // slates.json: Divinity Slate talent pools
    nlohmann::json pactspirits;   // pactspirits.json: Pactspirit levels and nodes
    nlohmann::json fates;         // fates.json: Micro/Medium Fates, Kismets, Dual Kismets
    nlohmann::json followers;     // {"letters": followers.json, "mods": follower_mods.json (Tartarus skill pools)}
    nlohmann::json itemIds;       // item_ids.json: the game's item ids (scraper `ids`), for importing gear from the game log
};

// One modifier text with rolled ranges, "+(154–220) Max Life", and a value chosen for each range.
class RollEditor : public QWidget {
    Q_OBJECT

public:
    explicit RollEditor(QWidget* parent = nullptr);
    void setText(const QString& text, const std::vector<double>& values = {});
    QString text() const { return text_; }
    std::vector<double> values() const { return values_; }
    QString resolved() const;   // the text with each range replaced by its value
    QString ranged() const;     // each range as the game's Details view shows it: "+52(43-60) Intelligence"
    // What the line under the sliders shows, when it is not the resolved text (the Hero tab's base trait slot shows
    // its reduced value); refreshPreview() redraws it when what it depends on changes.
    void setPreviewFormat(std::function<QString(const QString& text, const std::vector<double>& values)> format) {
        format_ = std::move(format);
        refreshPreview();
    }
    void refreshPreview();

signals:
    void changed();

private:
    QString text_;
    std::vector<double> values_;
    QGridLayout* grid_;
    QLabel* preview_;
    std::function<QString(const QString&, const std::vector<double>&)> format_;
};

// Builds one item the way the game does: a gear type and base, item level, up to 3 prefixes and 3
// suffixes from that type's pools (tier limited by item level, at most 2 Advanced and 2 Ultimate),
// base affixes, corrosion, Blending (belts), TOWER Sequence (weapons) and organ grafts (Vorax limbs);
// or a legendary with each rolled value set. The item keeps a "craft" block so it can be edited again,
// and "lines" with the resolved modifier text the engine reads.
class CraftDialog : public QDialog {
    Q_OBJECT

public:
    CraftDialog(const CraftData& data, const QString& slot, nlohmann::json item, QWidget* parent = nullptr);
    nlohmann::json item() const;

    // The item's lines as its in-game card groups them, in the order of item()["lines"]: one row per modifier (a
    // "a | b" modifier is one row of two lines). kind: "base" (the base type's own lines), "implicit" (a legendary's),
    // "base_affix", "affix" (a prefix or suffix, with its tier after corrosion upgrades: -1 is "0+"), "blending",
    // "tower", "organ" (a Vorax limb's graft, "Silent Avowal:Absolve My Sin"), "legendary", "choice", "mutation", "aember".
    struct CardRow {
        QString text;
        QString kind;
        int tier = 0;
        bool corroded = false;
        QString ranged;        // the text with each roll's range after its value (the card's Details view)
        bool suffix = false;   // an "affix" row that is a suffix (else a prefix)
    };
    std::vector<CardRow> cardRows() const;
    QString gearTypeName() const;   // "INT Helmet", "Necklace", "Vorax Limb: Chest"
    int requiredLevel() const;      // the base's level requirement; 0 when tlidb has none (legendaries, Vorax)

private:
    struct AffixRow {
        QComboBox* family;
        QComboBox* tier;
        QComboBox* upgrade;   // corrosion upgrade: 0, +1 or +2 tiers
        RollEditor* roll;
        QLabel* label;
    };

    const nlohmann::json* typeData() const;
    void fillCorrosion();
    void fillTypes();
    void typeChanged();
    void refreshAffixChoices();
    void refreshTiers(AffixRow& row);
    void updateRoll(AffixRow& row);
    void addBaseAffix(const QString& text, const std::vector<double>& values = {});
    void fillOrganLegendaries();
    void fillOrganLines();
    void fillOrganLine(int i);
    void fillLegendaryLines(const nlohmann::json& saved = {});
    void refreshLegendaryCorrosion();
    const nlohmann::json* legendaryData(const std::string& name) const;
    QString legendaryGearType(const std::string& name) const;
    QString organText(int i) const;
    void updateSummary();
    void loadCraft(const nlohmann::json& craft);
    nlohmann::json craftJson() const;
    QStringList resolvedLines() const;

    const CraftData& data_;
    QString slot_;
    nlohmann::json item_;
    bool loading_ = false;

    QComboBox* kind_;
    QComboBox* type_;
    QComboBox* base_;
    QComboBox* ilvl_;
    QComboBox* corrosion_;
    QComboBox* blending_;
    QComboBox* tower_;
    QComboBox* legendary_;
    QWidget* legendaryMutationBox_;
    QComboBox* legendaryMutation_;
    RollEditor* legendaryMutationRoll_;
    // Made from First Aember: up to 4 Aember (Corrosion) Base affixes kept through its Desecration.
    QWidget* legendaryAemberBox_;
    std::vector<QComboBox*> aemberPick_;
    std::vector<RollEditor*> aemberRoll_;
    bool aemberAllowed() const;   // the legendary is a Matchless Legendary Glove (not First Aember itself)
    bool hasAemberBase() const;
    QVBoxLayout* body_;
    QWidget* affixPage_;
    QGroupBox* extraBox_;      // Blending and TOWER Sequence, under either page
    QFormLayout* extraForm_;
    QWidget* legendaryPage_;
    QVBoxLayout* legendaryLines_;
    QVBoxLayout* baseAffixBox_;
    QWidget* organPage_;
    QComboBox* organLegendary_;   // both grafted lines come from this one legendary
    QComboBox* organLine_[2];
    QCheckBox* organCorroded_[2];
    RollEditor* organRoll_[2];
    // The affix slot each graft rolled on ("prefix:0" ... "suffix:2"); the card shows it there (owner, 2026-10-31).
    QComboBox* organSlot_[2];
    QLabel* summary_;
    std::vector<AffixRow> prefixes_;
    std::vector<AffixRow> suffixes_;
    std::vector<RollEditor*> baseAffixes_;
    std::vector<RollEditor*> legendaryImplicit_;
    std::vector<RollEditor*> legendaryRolls_;
    std::vector<QCheckBox*> legendaryCorroded_;
    nlohmann::json legendaryLineData_ = nlohmann::json::array();   // {text, corroded} per line
    // "<You have a random ...>" lines: one pick per group from its list (and its Corroded list), with rolls.
    struct ChoiceRow {
        std::string group;
        QComboBox* pick;
        RollEditor* roll;
        QCheckBox* corroded;
        bool canCorrode;   // the group has a Corroded list
        int at = 0;        // fixed lines above it (legendaries.json random_at, the game's order)
    };
    std::vector<ChoiceRow> legendaryChoices_;
    // The legendary's lines in the game's order: each fixed line (its index) and random line (its ChoiceRow).
    void forEachLegendaryLine(const std::function<void(std::size_t)>& fixed,
                              const std::function<void(const ChoiceRow&)>& random) const;
    RollEditor* blendingRoll_;
    RollEditor* towerRoll_;
};
