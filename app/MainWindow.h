#pragma once

#include "CraftDialog.h"
#include "tob/Build.h"
#include "tob/GameData.h"
#include "tob/SkillDps.h"

#include <QMainWindow>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <set>
#include <vector>
#include <string>

#include <nlohmann/json.hpp>

class GearEditor;
class LoadoutBar;
class HeroEditor;
class TalentEditor;
class ConfigPage;
class UpgradesPage;
class DummyPage;
class QTabWidget;
class DefenceGlance;
class SlateEditor;
class PactEditor;
class FollowerEditor;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QAction;
class QMenu;
class QPlainTextEdit;
class QTableWidget;
class QTextBrowser;
class QTreeWidget;
class QTimer;
class SkillsEditor;

// Build planner window. The build JSON is the single source of truth: the editors (skills, gear,
// config) change it in place, the engine recalculates from it, and Save writes it back.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;
    // The window check: an import's checks on the tab named (Gear, Hero, ...), as the game import shows them.
    void showImportChecks(const QString& tab, const QStringList& checks);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void newBuild();
    void openBuild();
    enum class GamePart { Gear, Skills, Talents, Hero, Pacts, Slates };
    // "Import from game...": a dialog with a box per tab; the ticked parts are read from the game's log in one go.
    void openGameImport();
    // One part from the log's text into the build, without dialogs: what was imported (empty: nothing, and `failure`
    // says why) and the checks the player should make.
    struct PartImport {
        QStringList done, checks;
        QString failure;
    };
    PartImport importPart(GamePart part, const std::string& text);
    QString gameLogPath(bool ask);   // empty when not set (ask: let the owner pick the folder first)
    bool chooseGameFolder();
    // A text file shipped next to the exe (PATCH_NOTES.txt, README.txt), shown read-only.
    void showTextFile(const QString& file, const QString& title);
    QWidget* withBanner(QWidget* editor, GamePart part);
    void showImportBanner(GamePart part, const QStringList& checks);
    // The checks an import asks for stay on its tab, in an amber banner, until dismissed (testers missed the dialog),
    // and the tab's title is marked in amber meanwhile (owner, 2026-12-04).
    std::map<GamePart, QLabel*> importBanners_;
    std::map<GamePart, QWidget*> importPages_;   // each banner's page in the editing tabs
    void markImportTab(GamePart part, bool on);
    bool saveBuild();
    bool saveBuildAs();
    bool confirmDiscard();
    void loadBuildPath(const QString& path);
    void openStartBuild();   // the build the window opens on: a fresh new one, the package's, or a dev hook's
    QString packageStartBuild() const;   // data/start_build.txt's build, empty when none
    // A build into the editors. A new document (open, new, reload) starts a fresh undo history and is clean; with
    // keepHistory (a game-log import) the build it replaces is one undo step.
    void setBuild(nlohmann::json build, bool keepHistory = false);
    // Loads a build into the editors and recalculates; committed_ becomes it. Leaves the undo history alone. keepView
    // (Undo/Redo): each tab keeps what is selected in it.
    void applyBuild(nlohmann::json build, bool keepView = false);
    // Undo / Redo: whole-build snapshots. Edits made before the recalculation pause (300 ms) are one step.
    void commitEdit();
    void undoRedo(bool redo);
    void updateHistoryActions();
    // Recent builds (QSettings "recentBuilds") and the autosave of unsaved changes (see autosavePath).
    void addRecent(const QString& path);
    void fillRecentMenu();
    void writeAutosave();
    void removeAutosave();
    void offerRecovery(const nlohmann::json& autosave);
    void buildEdited(bool linesChanged);
    void heroChanged();   // the Hero tab changed the traits
    void setDirty(bool dirty);
    void rebuildConfigPanel();
    void calculateBuild();
    void addAnalysisTabs(QTabWidget* tabs);   // Upgrades and Dummy
    void recalculate();
    // Build Loadouts (LoadoutBar.h): the bar above the results panel, its shortcuts, and a switch or an edit of the
    // loadouts applied as one Undo step.
    QWidget* withLoadouts(QWidget* results);
    void applyLoadoutChange(const nlohmann::json& build);
    void showLines();
    // The Sheet and Calcs of the skill picked above them: the main skill, or a skill ticked "Full DPS".
    void showSkillDetails();
    void showDpsRows(const tob::SkillDpsResult& shown);
    // Feedback (MainWindowFeedback.cpp, Feedback.h): Help -> Report a bug, Settings -> Share builds, the first-start
    // question and the crash report offer; an opted-in upload of the build as it is (with an import's notes).
    void addFeedbackMenus(QMenu* settingsMenu, QMenu* help);
    void startFeedback();
    // After an import, `logText` (the log's last character) gives the in-game sheet to send along.
    void shareCurrentBuild(const QStringList& logNotes = {}, const std::string* logText = nullptr);
    double headlineDps_ = 0.0;   // the DPS panel's headline (Full DPS when shown), 0 with no main skill
    // Updates (MainWindowUpdate.cpp, Updater.h): Help -> Check for updates, the daily check of a packaged copy, and
    // the hand-over: the build as it is (unsaved edits too), its file and the open tabs are written aside, the window
    // closes without asking, and the new version reopens there.
    void addUpdateMenus(QMenu* settingsMenu, QMenu* help);
    void startUpdateCheck();
    bool closeForUpdate();
    bool writeResume();         // the build, its file and the open tabs, for the next start
    friend void checkUpdates(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines);
    bool resumeAfterUpdate();   // true when it reopened a build an update left
    // Where builds are saved and opened by default: Documents\TorchOfBuilding in a packaged copy (an update replaces
    // the app's own folder), data/builds otherwise. Opening falls back to the example builds while that is empty.
    QString buildsFolder(bool forOpening) const;
    bool closingForUpdate_ = false;
    // torchofbuilding:// links (MainWindowLinks.cpp, LinkHandler.h): Settings -> Open torchofbuilding:// links, links
    // handed over by a later start and the one this copy started with; each opens as a new, unsaved build.
    void addLinkMenus(QMenu* settingsMenu);
    void openLink(const QString& link);
    friend void checkLinkScheme(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines);

    tob::GameData data_;
    CraftData craftData_;
    QString dataDir_;
    QString buildPath_;
    nlohmann::json build_;
    bool loaded_ = false;
    bool dirty_ = false;
    bool updating_ = false;
    bool rebuildPending_ = false;
    // The Config names the last recalculation read, and what it read each as (a value set or its own default; a
    // switch 1 when on): the Config tab shows only what the calculation reads, with the values it used.
    std::set<std::string> configReads_;
    std::map<std::string, double> configValues_;
    bool linesStale_ = true;
    std::vector<nlohmann::json> undo_, redo_;
    nlohmann::json committed_;   // the build as of the last undo step
    nlohmann::json saved_;       // the build as last opened or saved (undoing back to it is clean again)
    QAction* undoAction_ = nullptr;
    QAction* redoAction_ = nullptr;
    QMenu* recentMenu_ = nullptr;
    QTimer* autosaveTimer_ = nullptr;

    SkillsEditor* skillsEditor_ = nullptr;
    GearEditor* gearEditor_ = nullptr;
    HeroEditor* heroEditor_ = nullptr;
    TalentEditor* talentEditor_ = nullptr;
    SlateEditor* slateEditor_ = nullptr;
    PactEditor* pactEditor_ = nullptr;
    FollowerEditor* followerEditor_ = nullptr;
    UpgradesPage* upgrades_ = nullptr;
    LoadoutBar* loadouts_ = nullptr;
    DummyPage* dummy_ = nullptr;
    DummyPage* advancedDummy_ = nullptr;   // the Advanced Dummy window's page, once opened
    void openAdvancedDummy();
    ConfigPage* configPage_ = nullptr;
    QTextBrowser* output_;
    DefenceGlance* defences_ = nullptr;
    QTextBrowser* defenceStats_ = nullptr;   // Armor, Evasion, resistances and Block under the orbs
    QTreeWidget* sheet_;    // character sheet: totals by group, each expanding to its sources
    QTreeWidget* calcs_;    // the calculation breakdown, one collapsible section per part
    // Above the Sheet and Calcs: which Full DPS skill they show (hidden with the main skill alone); kept in step.
    QComboBox* sheetSkill_ = nullptr;
    QComboBox* calcsSkill_ = nullptr;
    // The DPS panel: the headline and each Full DPS skill above, a picker, and the picked skill's rows under it.
    QComboBox* dpsSkill_ = nullptr;
    QTextBrowser* dpsRows_ = nullptr;
    std::vector<std::pair<QString, tob::SkillDpsResult>> detailResults_;
    QTableWidget* lines_;
    QComboBox* lineFilter_;
    QLineEdit* lineSearch_;
    QTimer* recalcTimer_;
    tob::BuildState state_;
};
