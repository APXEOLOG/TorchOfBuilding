#pragma once

#include <QMap>
#include <QStringList>
#include <QWidget>

#include <nlohmann/json.hpp>

class HexButton;
class QDialog;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabBar;
class QVBoxLayout;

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
    // keepView (Undo/Redo): the selection stays where it is when it still exists.
    void setBuild(nlohmann::json* build, bool keepView = false);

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
    // Slash-Strike follower skills (owner, 2026-11-01): a follower's base speed is 5 attacks and 3 casts a second, raised
    // by a skill's own speed lines (Instant Judgment); it takes turns between its skills, one use each, using a skill
    // with a cooldown as soon as it is off it. Each attack is a Steep Strike at the skill's Steep Strike chance ("+50%
    // Steep Strike Chance for this skill"), otherwise a Sweep Slash.
    static constexpr double kAttacksPerSecond = 5.0, kCastsPerSecond = 3.0;
    struct SlashCounts {
        double steepsRecently = 0.0;   // the follower's Steep Strikes in the last 4 s, every skill
        double sweepsRecently = 0.0;   // Sweep Slashes of the skills whose lines count their own
    };
    static SlashCounts slashCounts(const nlohmann::json& follower, const nlohmann::json& followers, const nlohmann::json& skills);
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

    // The tab's pieces, for the self-test and screenshots: the follower's skill hexes (innate first), opening a
    // slot's Tartarus panel, its skills with why each is greyed, equipping one, picking a support or tempered mod,
    // and choosing a follower with its Initial Skill (as Change Follower does).
    QStringList slotSkills() const;
    void openSlot(int slot);   // 0 the Initial Skill (its supports only), 1-2 the Skill Slots; -1 closes the panel
    struct Choice {
        QString name;
        QString why;   // empty: it can be equipped
    };
    std::vector<Choice> tartarusChoices() const;   // the open slot's grid, in order (the category picked)
    void setCategory(const QString& category);
    void searchTartarus(const QString& text);
    void equip(const QString& skill);
    void pickMod(int which, const QString& mod);   // 0-1 the supports, 2 the tempered mod ("" removes it)
    void chooseFollower(int letterIndex, const QString& initialSkill);   // -1: no follower (custom affixes)
    QDialog* changeFollowerDialog();   // built, not shown
    void showSkillCard(int slot);      // as hovering the slot's hex
    QWidget* skillCard() const { return card_; }

signals:
    void changed();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    static constexpr int kSkills = 3;     // innate + up to 2 equipped

    nlohmann::json& follower();
    nlohmann::json skillAt(int slot) const;
    void setSkillAt(int slot, const nlohmann::json& entry);
    QString whyNot(int slot, const nlohmann::json& card) const;
    void refresh();
    void refreshPanel();
    void apply();   // after an edit: lines, warnings, the view, and changed()
    void finish();
    void changeFollower();
    void showCard(const std::string& name, const nlohmann::json& entry, const QRect& anchor);

    const nlohmann::json& followers_;
    const nlohmann::json& skills_;
    nlohmann::json* build_ = nullptr;
    bool updating_ = false;
    int slot_ = -1;          // the slot whose Tartarus panel is open
    int modTab_ = 0;         // the panel's mod tab: support 1, support 2, tempered
    QString category_ = "All";

    // The follower, as the game's page: its picture, name and line, its letter's affixes, the skill hexes.
    QWidget* page_;    // the page and the name plate take the follower's rarity colour
    QWidget* plate_;
    QLabel* portrait_;
    QLabel* name_;
    QLabel* info_;
    QLabel* letterLines_;
    QLabel* initialHead_;
    QLabel* slotHead_;
    HexButton* hex_[kSkills];
    QLabel* effects_;
    QLabel* warnings_;
    // The Tartarus panel: categories, the skills as hexes, and the open slot's supports and tempered mod.
    QWidget* panel_;
    QLabel* panelTitle_;
    QListWidget* categories_;
    QLineEdit* tartarusSearch_;
    QWidget* gridHolder_;
    QGridLayout* grid_;
    QLabel* panelNote_;
    QWidget* gridArea_;
    QPushButton* remove_;
    QTabBar* modTabs_;
    QVBoxLayout* modRows_;
    QSpinBox* stacks_;   // stacks of the stacking buff the open slot's skill grants (Projectile Amplification)
    QLabel* stacksLabel_;
    QWidget* card_;   // the hover card (a frame)
    // Affixes that reach you, on their own.
    QDialog* reachDialog_;
    QPushButton* reachButton_;
    QListWidget* lines_;
    QPlainTextEdit* custom_;
};
