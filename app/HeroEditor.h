#pragma once

#include "CraftDialog.h"

#include <QWidget>

#include <nlohmann/json.hpp>

// "+(39–45)% Skill Area" -> "+#% Skill Area": rows of one memory affix share this key across tiers (the build's
// "family"). A sign outside a range stays ("-#% ..."), and a full stop is not a number.
QString familyKey(const QString& text);

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QPlainTextEdit;
class QSpinBox;
class QTabWidget;
class QVBoxLayout;

// Hero, trait tree, the three trait picks and the three Hero Memories that activate them (Origin ->
// Discipline -> Progress, unlocked at 45/60/75). Each pick's trait level comes from its memory:
// +1 at memory levels 0, 30 and 50, +2 from a "+2 to Hero Trait Level" fixed affix (owner).
// A memory is either built from its pools (rarity, level, base stat, fixed and random affixes) or kept as
// custom lines with a set trait level, as older build files have it.
//
// Memory Revival (owner): one memory in the build may carry one revival line (both halves of an "A | B"
// line apply). A line that opens a Base Trait slot adds a 4th memory, of the type and up to the rarity the
// line names; its base stat and random affixes are reduced by the line's %, its fixed affixes are not, and
// it levels the base trait like the other slots. The base trait's "Artificial Moon:" affixes come with
// level 5 (an Ultimate memory with "+2 Hero Trait Level").
//
// Build file: "hero", "traits" {"tree", "picks", "nodes"}, "hero_memories" [{slot, name, lines,
// trait_level_bonus, "memory": {...}, "revival": {text, values}}], with slot "Base" 4th when open.
// "nodes" (name + level) is what the engine reads.
class HeroEditor : public QWidget {
    Q_OBJECT

public:
    HeroEditor(const nlohmann::json& traitData, const nlohmann::json& crafting, QWidget* parent = nullptr);
    void setBuild(nlohmann::json* build);
    // Rewrites the lines and trait levels of the memories built from pools (after an import set only their
    // "memory" part). An imported memory's logged base stat value ("logged_base") turns on the +60% revival boost
    // when it matches the boosted value and not the plain one.
    void refreshMemoryLines();

    // Base stat value of a memory: the attribute curve for its rarity and level, scaled to the stat.
    static double baseStatValue(const std::string& statText, int rarity, int level);

    // The Base Trait memory slot a revival line opens: memory type (0 Origin, 1 Discipline, 2 Progress),
    // best rarity allowed and the factor left on base stat and random affix values.
    struct BaseSlot {
        bool open = false;
        int type = 0;
        int maxRarity = 4;
        double factor = 1.0;
    };
    static BaseSlot baseSlotOf(const QString& revivalLine);
    // A revival line as modifier lines: "[Name]" dropped, split at " | ", "Hero Trait Exclusive" cut off.
    static QStringList revivalModLines(const QString& revivalLine);
    // A memory affix with its rolls (or, without ranges, its first number) times `scale`, rounded to whole
    // numbers when reduced (the base trait slot's memory).
    static QString scaledAffix(const QString& text, const std::vector<double>& values, double scale);

signals:
    void changed();

private:
    struct AffixRow {
        QComboBox* family;
        QComboBox* tier;
        RollEditor* roll;
    };
    struct MemoryPanel {
        QComboBox* revival;       // Memory Revival affix, main slots only (searchable, grouped)
        QComboBox* revivalTier;   // its tier, when it has several
        RollEditor* revivalRoll;
        QLabel* revivalNote;
        QComboBox* kind;          // Custom lines / Built from pools
        QWidget* customPage;
        QPlainTextEdit* customLines;
        QSpinBox* customLevel;
        QWidget* poolPage;
        QComboBox* rarity;
        QSpinBox* level;
        QComboBox* baseStat;
        QCheckBox* baseBoost;     // Memory Revival's +60% to the base affix (owner)
        QLabel* baseValue;
        AffixRow fixed[2];
        AffixRow random[2];
        QLabel* summary;
    };

    const nlohmann::json* tree() const;
    nlohmann::json& memory(int i);
    int memoryType(int i) const;
    BaseSlot baseSlot() const;
    // What memory i's base stat is multiplied by: the base trait slot's reduction, and Memory Revival's +60%.
    double baseFactor(int i) const;
    void migrate();
    void refreshTrees();
    void refreshPicks();
    // One revival affix: tlidb lines that differ only in numbers, best tier first; group 0 opens a base
    // trait slot, 1 is exclusive to this trait tree, 2 is the rest.
    struct RevivalFamily {
        QString key;
        QString label;
        QStringList tiers;
        int group;
    };
    std::vector<RevivalFamily> revivalFamilies() const;
    void fillRevivalTiers(int i, const QString& current);
    void applyRevival(int i, const QString& text);
    void refreshRevival(bool lists);
    void syncBaseSlot();
    void showBaseTab();
    void fillBaseStats(int i);
    void showMemory(int i);
    void refreshAffixRows(int i);
    void memoryEdited(int i);
    void writeTraits();
    int traitLevel(int i);
    int baseTraitLevel();
    QString summary(int i);
    QStringList memoryLines(int i) const;

    const nlohmann::json& traitData_;
    const nlohmann::json& crafting_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;

    QComboBox* hero_;
    QComboBox* tree_;
    QLabel* baseTrait_;
    QComboBox* picks_[3];
    QComboBox* picksB_[3];
    QLabel* pickLevels_[3];
    MemoryPanel panels_[4];   // Origin, Discipline, Progress, Base Trait slot
    QTabWidget* memoryTabs_;
    int baseType_ = -1;       // memory type the base slot panel's pools were filled for
};
