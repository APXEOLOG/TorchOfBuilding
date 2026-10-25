#pragma once

#include <QMap>
#include <QStringList>
#include <QWidget>

#include <nlohmann/json.hpp>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QSpinBox;

// The follower (owner's rules): one follower, from a Recommendation Letter (type, rarity, a named ULT letter's
// own lines). It comes with an innate skill from its letter's Tartarus pool and equips Tartarus or Origin
// Tartarus skills of its type in its Active Skill Slots (2 for most letters). Each skill's random supports come
// with the drop from that skill's drop pool (at most 2), and the equipped ones can be tempered for a 3rd mod from
// its tempering pool (mods that never drop). Lines that mention allies reach the player, and so do debuffs on enemies;
// every candidate line has a tick, preset by that rule, so the owner can correct it.
//
// Build file: "follower" {name, letter {title, rarity, slots}, innate {name, supports, stacks}, skills [{name,
// supports, tempered, stacks}], line_choices {"source|text": bool}, custom_lines, player_lines, ailments,
// projectile_amplification_stacks}. Supports and tempered are pool mod names; stacks are those of a stacking buff
// the skill grants. Ailments and Projectile Amplification stacks are worked out from the skills and their mods.
// A player line is its text, or {text, uptime} when its skill's buff is not always up (see skillUptime).
// The engine reads player_lines, the stacks and the ailments. Without a letter, custom_lines (or an older file's
// player_lines), ailments and stacks are used as written.
class FollowerEditor : public QWidget {
    Q_OBJECT

public:
    FollowerEditor(const nlohmann::json& followers, const nlohmann::json& skills, QWidget* parent = nullptr);
    void setBuild(nlohmann::json* build);

    struct Candidate {
        QString source;
        QString text;
        bool preset;   // ticked by the allies / enemy-debuff rule
        double uptime = 1.0;   // share of the time its skill's buff or debuff is up
    };
    // A follower skill used as soon as it is off cooldown (owner): its buff or debuff is up duration / cooldown of
    // the time, at most 1. Duration is the card's "Lasts Xs" / "for Xs"; its mods' "+X% (additional) Duration for
    // this skill", "+X% (additional) Cooldown Recovery Speed for this skill" and "+Xs Cooldown for this skill"
    // change them. A skill without a cooldown, or without a duration, is always up.
    static double skillUptime(const nlohmann::json& card, const QStringList& modLines);
    // followers: {"letters": followers.json, "mods": follower_mods.json {skill: {drop, temper}}}.
    // Every line the follower's letter, skills, supports and tempering bring, in order.
    static std::vector<Candidate> candidates(const nlohmann::json& follower, const nlohmann::json& followers,
                                             const nlohmann::json& skills);
    struct Effects {
        QMap<QString, QStringList> ailments;   // ailment -> sources
        int amplificationStacks = 0;
        QStringList amplificationSources;
    };
    static Effects effects(const nlohmann::json& follower, const nlohmann::json& followers, const nlohmann::json& skills);
    static void writeLines(nlohmann::json& build, const nlohmann::json& followers, const nlohmann::json& skills);
    static QStringList problems(const nlohmann::json& build, const nlohmann::json& followers, const nlohmann::json& skills);

signals:
    void changed();

private:
    static constexpr int kSkills = 3;     // innate + up to 2 equipped
    static constexpr int kSupports = 2;   // random supports that come with a Tartarus skill drop (owner)

    nlohmann::json& follower();
    void refresh();
    void edited();
    void finish();

    const nlohmann::json& followers_;
    const nlohmann::json& skills_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;

    QComboBox* letter_;
    QLabel* letterLines_;
    QWidget* skillBox_[kSkills];
    QComboBox* skill_[kSkills];
    QLabel* skillText_[kSkills];
    QComboBox* support_[kSkills][kSupports];
    QComboBox* tempered_[kSkills];
    QSpinBox* stacks_[kSkills];   // stacks of the stacking buff a skill grants (Projectile Amplification)
    QListWidget* lines_;
    QPlainTextEdit* custom_;
    QLabel* effects_;
    QLabel* warnings_;
};
