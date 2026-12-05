// Headless check of the item crafter: opens it on saved craft choices for each item kind and prints the
// modifier lines it produces. Run with QT_QPA_PLATFORM=offscreen; exits non-zero on a failed check.
#include "CraftDialog.h"
#include "CraftUndo.h"
#include "DpsStrip.h"
#include "Editors.h"
#include "NewItemWizard.h"
#include "HeroEditor.h"
#include "HeroBoard.h"
#include "PrismDialog.h"
#include "TalentEditor.h"
#include "SlateEditor.h"
#include "PactEditor.h"
#include "FollowerEditor.h"
#include "Effects.h"
#include "GameImages.h"
#include "HoverStyle.h"
#include "SkillBoard.h"
#include "SkillCard.h"
#include "SkillPicker.h"
#include "ShareCode.h"
#include "UpgradesPage.h"
#include "GameLog.h"
#include "LoadoutBar.h"
#include <functional>

#include "tob/Build.h"
#include "tob/GameData.h"
#include "tob/Loadouts.h"
#include "tob/SkillDps.h"
#include "tob/Upgrades.h"

#include <QShortcut>
#include <QTimer>
#include <QToolTip>
#include <QHelpEvent>
#include <QEnterEvent>
#include <QRegularExpression>
#include <QToolButton>
#include <QElapsedTimer>
#include <QThread>
#include <QApplication>
#include <QScreen>
#include <QAbstractItemView>
#include <QComboBox>
#include <QLabel>
#include <QPalette>
#include <QStyle>
#include <QStyleOption>
#include <QTabBar>
#include <QTableWidget>
#include <QPainter>
#include <QImage>
#include <QGroupBox>
#include <QLineEdit>
#include <QListWidget>
#include <QSpinBox>
#include <QSlider>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QCheckBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QDir>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <thread>

#ifdef _WIN32
#include <crtdbg.h>
#include <stdlib.h>
#endif

namespace {

nlohmann::json readJson(const std::filesystem::path& p) {
    std::ifstream in(p);
    return nlohmann::json::parse(in);
}

int failures = 0;

// A dev switch's value (an environment variable), or nullptr when it is not set. Read through Qt, which has no CRT
// deprecation warning; each value stays alive for the run.
const char* env(const char* name) {
    static std::map<std::string, QByteArray> values;
    if (!qEnvironmentVariableIsSet(name)) return nullptr;
    return (values[name] = qgetenv(name)).constData();
}

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << std::endl;
    failures += ok ? 0 : 1;
}

// A Hero Memory's scaled values: a reduced slot's rounding, and Memory Revival's base affix boost.
void checkMemoryScaling() {
    // Reduced values round to whole numbers (owner's Memory of Progress at -60%).
    check(HeroEditor::scaledAffix("+104% Spell Critical Strike Rating", {}, 0.4) == "+42% Spell Critical Strike Rating" &&
              HeroEditor::scaledAffix("+(36–44)% Spell Critical Strike Damage", {44}, 0.4) == "+18% Spell Critical Strike Damage" &&
              HeroEditor::baseStatValue("+30% Movement Speed", 4, 50) * 0.4 == 12,
          "a reduced memory's values round to whole numbers");
    // Revival's base affix boost by rarity (owner, 2026-11-20): +60% Ultimate, +30% Epic and below.
    check(HeroEditor::revivalBoost(4) == 1.6 && HeroEditor::revivalBoost(3) == 1.3 && HeroEditor::revivalBoost(2) == 1.3 &&
              HeroEditor::revivalBoost(0) == 1.3,
          "Memory Revival: +60% Ultimate, +30% Epic and below base affix");
}

// The tables the app adds to tlidb's (MainWindow): the owner's hand-kept ones, the game's memory base stats and the
// legendary lines' lower tiers.
// Judgment's boost skips Prairie, and scales Fallen Starlight's Mana consumed (not its interval) and restore (owner, 2026-12-05).
void checkJudgmentScaling(const nlohmann::json& js) {
    check(!js[3].contains("effective_lines"), "Judgment does not boost Prairie, which only copies (owner)");
    check(scaleLine("Consumes 4% of current Mana when casting a Main Skill. Interval: 0.03s", 1.4) ==
              "Consumes 5.6% of current Mana when casting a Main Skill. Interval: 0.03s",
          "Judgment boosts Fallen Starlight's Mana consumed, not its interval");
    check(scaleLine("Restores 1% Missing Life and Energy Shield when Blocking", 1.4) ==
              "Restores 1.4% Missing Life and Energy Shield when Blocking",
          "Judgment boosts Fallen Starlight's restore on Block");
    check(scaleLine("+1 Mana per 6 Intelligence(Max Active Divinity: 1)", 1.47) == "+1.47 Mana per 6 Intelligence(Max Active Divinity: 1)",
          "Judgment keeps a rate's fraction (GRosa2_Mana's sheet: 161 Mana from 1.47 per 6 Intelligence)");
    check(scaleLine("+1 Max Focus Blessing Stacks", 1.47) == "+1 Max Focus Blessing Stacks", "a count still rounds");
    check(scaleLine("0.3% Attack Speed for every 1% of Life lost(Max Active Divinity: 1)", 1.4) ==
              "0.42% Attack Speed for every 1% of Life lost(Max Active Divinity: 1)",
          "Judgment keeps a % rate's two decimals, not the \"every 1%\" (A Corner of Divinity, GRosa2_Mana's sheet)");
}

void addExtraTables(CraftData& data, const std::filesystem::path& json) {
    data.crafting["memory_tiers_owner"] = readJson(json / "memory_tiers_owner.json");
    data.crafting["hero_tree_layouts_owner"] = readJson(json / "hero_tree_layouts_owner.json");
    data.crafting["hero_shorthand_owner"] = readJson(json / "hero_shorthand_owner.json");
    data.crafting["memory_base_stats"] = readJson(json / "memory_base_stats.json");
    addLegendaryTiers(data.legendaries, readJson(json / "legendary_tiers.json"));
    addAffixTiers(data.gearTypes, readJson(json / "affix_tiers.json"));
}

// Hero Memory base stats against the owner's in-game readings, from tli-dps-calc's table (memory_base_stats.json) and
// from the curve the Hero tab falls back on without it; then a value only the table has.
void checkBaseStats(const nlohmann::json& table) {
    struct Reading { const char* stat; int rarity; int level; double value; };
    for (const bool withTable : {true, false}) {
        HeroEditor::setBaseStatTable(withTable ? table : nlohmann::json::object());
        const std::string from = withTable ? " (table)" : " (curve)";
        for (const Reading& r : {Reading{"+90 Intelligence", 4, 50, 110}, Reading{"+90 Intelligence", 4, 21, 67},
                                 Reading{"+90 Intelligence", 4, 10, 50}, Reading{"+90 Intelligence", 4, 1, 37},
                                 Reading{"+90 Intelligence", 3, 20, 59}, Reading{"+90 Intelligence", 3, 40, 90},
                                 Reading{"+90 Intelligence", 2, 12, 41}, Reading{"+90 Intelligence", 2, 30, 70},
                                 Reading{"+90 Intelligence", 1, 1, 17}, Reading{"+90 Intelligence", 1, 20, 50},
                                 Reading{"+90 Intelligence", 0, 5, 19}, Reading{"+90 Intelligence", 0, 10, 30},
                                 Reading{"+330 Max Life", 4, 50, 403}, Reading{"+525 Max Energy Shield", 4, 50, 642},
                                 Reading{"+180 Max Mana", 4, 50, 220}, Reading{"+4320 Armor", 4, 50, 5280},
                                 Reading{"+36% Cast Speed", 4, 50, 44}, Reading{"+30% Movement Speed", 4, 50, 30},
                                 Reading{"+30% Movement Speed", 3, 40, 25}, Reading{"+90% damage", 4, 50, 132},
                                 Reading{"+90% damage", 3, 40, 108}, Reading{"+90% Minion Damage", 4, 50, 132}}) {
            const double v = HeroEditor::baseStatValue(r.stat, r.rarity, r.level);
            check(v == r.value, std::string(r.stat) + " rarity " + std::to_string(r.rarity) + " level " +
                                    std::to_string(r.level) + " = " + std::to_string(static_cast<int>(v)) + from);
        }
    }
    HeroEditor::setBaseStatTable(table);
    // The curve reads 371 here; tli-dps-calc's table has 370.
    check(HeroEditor::baseStatValue("+330 Max Life", 4, 44) == 370, "Ultimate Max Life at level 44 = 370 (table)");
}

// The game pictures (data/icons) are the game's art and kept out of git, so a git worktree has none: TOB_ICON_DIR
// names the folder to read them from instead (tools\check.ps1 -Full passes the main checkout's; owner, 2026-11-09).
// The picture checks run where the scraper's "images" are (icons/talents) and are skipped with a note elsewhere.
bool havePictures = false;

QString loadPictures(const QString& dataDir) {
    const QString given = qEnvironmentVariable("TOB_ICON_DIR");
    const QString dir = given.isEmpty() ? QDir(dataDir).filePath("icons") : given;
    loadGameImages(dataDir, dir);
    havePictures = QDir(dir).exists("talents");
    if (!havePictures)
        std::cout << "  note: no game pictures in " << QDir::toNativeSeparators(dir).toStdString() << ", so the picture checks are skipped"
                  << std::endl;
    return dir;
}

void checkPicture(bool ok, const std::string& what) {
    if (havePictures) check(ok, what);
    else std::cout << "  skip " << what << std::endl;
}

nlohmann::json craft(const CraftData& data, const char* slot, const nlohmann::json& craftBlock) {
    CraftDialog dialog(data, slot, {{"slot", slot}, {"name", "x"}, {"lines", nlohmann::json::array()}, {"craft", craftBlock}});
    nlohmann::json item = dialog.item();
    std::cout << slot << ": " << item.value("name", "") << "\n";
    for (const auto& l : item["lines"]) std::cout << "    " << l.get<std::string>() << "\n";
    return item;
}

bool shareCodeChecksLength();

// A valid code holding no build field (another tool's own payload) is refused; a new build's fields are enough.
bool shareCodeNeedsBuildFields() {
    return !sharecode::decode(sharecode::encode({{"name", "x"}})) &&
           sharecode::decode(sharecode::encode({{"skills", nlohmann::json::object()}})).has_value() && shareCodeChecksLength();
}

// A code whose 4-byte declared length is wrong (too short, too long, over 16 MB) is refused; so is one over 256K
// characters. TLI Companion's reader refuses these too (2026-12-03).
// A shared code carries the app's DPS and a stat summary for each loadout ("reported", for sites that show it);
// opening it drops them.
bool shareCodeReports(const tob::GameData& game, const nlohmann::json& build) {
    const QString code = sharecode::encode(sharecode::withReport(game, build, "check"));
    const auto kept = sharecode::decode(code, true);
    const auto opened = sharecode::decode(code);
    if (!kept || !opened || *opened != build) return false;
    const nlohmann::json& r = (*kept)["reported"];
    const auto& list = r.value("loadouts", nlohmann::json::array());
    const double dps = tob::buildDps(game, build);
    std::printf("    share code report: %s\n", r.dump().c_str());
    return r.value("app", "") == "check" && r.value("active", -1) == tob::activeLoadout(build) &&
           list.size() == tob::loadoutNames(build).size() && !list.empty() &&
           std::abs(list[static_cast<std::size_t>(r.value("active", 0))].value("dps", 0.0) - dps) <= 1.0 && dps > 0.0 &&
           list[0]["summary"]["defence"].value("life", 0.0) > 0.0 && !list[0]["summary"]["skills"].empty() &&
           list[0]["summary"]["character"].value("intelligence", 0.0) > 0.0;
}

bool shareCodeChecksLength() {
    const QString good = sharecode::encode({{"skills", nlohmann::json::object()}});
    const auto withLength = [&](quint32 n) {
        QByteArray raw = QByteArray::fromBase64(good.mid(5).toLatin1(), QByteArray::Base64UrlEncoding);
        for (int i = 0; i < 4; ++i) raw[i] = static_cast<char>((n >> (24 - 8 * i)) & 0xFF);
        return "TOB1:" + QString::fromLatin1(raw.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    };
    return sharecode::decode(good) && !sharecode::decode(withLength(5)) && !sharecode::decode(withLength(1000)) &&
           !sharecode::decode(withLength(17u * 1024 * 1024)) && !sharecode::decode(withLength(0x7FFFFFFF)) &&
           !sharecode::decode(good + QString(256 * 1024, 'A'));
}

bool hasLine(const nlohmann::json& item, const std::string& text) {
    for (const auto& l : item["lines"])
        if (l.get<std::string>() == text) return true;
    return false;
}

} // namespace

// An imported item keeps the affix tiers its own item level allows (owner, 2026-11-25): rings at Lv. 88 and 90 are 86+
// items, with T1 affixes; they came in as 82 and lost them to T2. Below 86 there is no T1.
void checkItemLevelBrackets(const CraftData& data) {
    auto lines = [&](int level) {
        const nlohmann::json ring = {{"kind", "crafted"}, {"type", "Ring"}, {"base", "Eternal Gloom Darkness Ring"}, {"ilvl", level},
                                     {"corrosion", "none"}, {"base_affixes", nlohmann::json::array()}, {"suffixes", nlohmann::json::array()},
                                     {"prefixes", {{{"family", 1402103}, {"tier", "1"}, {"upgrade", 0}, {"values", {71.0}}}}}};
        CraftDialog dialog(data, "Ring 1", {{"slot", "Ring 1"}, {"name", "x"}, {"lines", nlohmann::json::array()}, {"craft", ring}});
        return dialog.item();
    };
    bool kept = true;
    for (const int level : {86, 88, 90, 99, 100, 105}) kept = kept && hasLine(lines(level), "+71% damage");
    check(kept && !hasLine(lines(85), "+71% damage"), "an imported item keeps the T1 affixes its item level allows (86 to 99, and Priceless)");
}

// The game's affix tiers tlidb lacks (affix_tiers.json): a Scepter's Intelligence T8-T12 and Max Mana T7-T12, offered on
// a low-level item and saved with their rolls.
void checkAffixTiers(const CraftData& data) {
    const nlohmann::json& rows = data.gearTypes["Scepter"]["prefixes"];
    auto row = [&](long long family, const char* tier) {
        const auto it = std::find_if(rows.begin(), rows.end(), [&](const nlohmann::json& r) {
            return r.value("family", 0LL) == family && r.value("tier", "") == tier;
        });
        return it == rows.end() ? std::string() : it->value("text", "");
    };
    check(row(1093400, "12") == "+(5–8) Intelligence" && row(1043400, "7") == "+(28–36) Max Mana",
          "the Scepter has the game's Intelligence T12 and Max Mana T7, which tlidb lacks");
    const nlohmann::json scepter = {{"kind", "crafted"}, {"type", "Scepter"}, {"base", "Withering Scepter"}, {"ilvl", 10},
                                    {"corrosion", "none"}, {"base_affixes", nlohmann::json::array()}, {"suffixes", nlohmann::json::array()},
                                    {"prefixes", {{{"family", 1093400}, {"tier", "12"}, {"upgrade", 0}, {"values", {6.0}}}}}};
    CraftDialog dialog(data, "Main Hand", {{"slot", "Main Hand"}, {"name", "x"}, {"lines", nlohmann::json::array()}, {"craft", scepter}});
    const nlohmann::json item = dialog.item();
    check(hasLine(item, "+6 Intelligence") && item["craft"]["prefixes"].size() == 1 &&
              item["craft"]["prefixes"][0].value("tier", "") == "12",
          "a Lv. 10 Scepter keeps a T12 Intelligence (+6) and saves its tier");
    // The crafting board stops at T7, as the game's does: its Intelligence range starts at T7's 15, not T12's 5.
    const auto board = dialog.possibleAffixes(0);
    check(std::any_of(board.begin(), board.end(), [](const CraftDialog::Possible& p) {
              return p.text.startsWith("+(15-") && p.text.endsWith(") Intelligence");
          }),
          "the crafting board leaves affix_tiers.json's tiers past T7 out of its ranges");
}

// tlidb lacks the owner's ring's T7 Critical Strike Rating; affix_tiers.json's (+(9–13)%) holds its 11.
void checkOwnerRingTier(const nlohmann::json& ring, const std::vector<std::string>& notes) {
    check(ring.is_object() && ring["suffixes"].size() == 1 && ring["suffixes"][0].value("tier", "") == "7" &&
              ring["suffixes"][0].value("values", nlohmann::json()) == nlohmann::json::array({11.0}) &&
              std::none_of(notes.begin(), notes.end(), [](const std::string& n) { return n.find("isn't in tlidb") != std::string::npos; }),
          "an affix tier tlidb lacks is read at affix_tiers.json's tier (the owner's ring T7, +11% Critical Strike Rating)");
}

// A log line without its roll is set to the top of its tier, with a note to check the item.
void checkRolllessImport(const CraftData& data, const nlohmann::json& ids) {
    checkItemLevelBrackets(data);
    checkAffixTiers(data);
    const std::string rollless =
        "|   +equip+1+PageId [-1]\n"
        "|   |     | +Item+Level [100]\n"
        "|   |     | |    +BaseId [999]\n"
        "|   |     | |    +Prefix+1+Id [104700001]\n"
        "|   |     | |    +Suffix+1+Id [104700101]\n"
        "|   |     | |    |      | +DynArgs+1 [300.0]\n"
        "|   |     | +Index [1]\n";
    const auto topped = gamelog::importGear(gamelog::wornItems(rollless), data, ids);
    for (const auto& n : topped.empty() ? std::vector<std::string>() : topped[0].notes) std::cout << "    rollless note: " << n << "\n";
    check(topped.size() == 1 && topped[0].notes.size() == 1 &&
              topped[0].notes[0].find("no rolls for 1 value, set to the top of the tier") != std::string::npos,
          "a log line without its roll is set to the top of its tier, with a note to check the item");
}

// Issue #9 (2026-12-03): a legendary whose card repeats one random line (False God's Skin's four "<Random stat buff
// affix>", tlidb) has that many lines in the Crafter, each with its list, no two alike.
void checkRepeatedRandomLines(const CraftData& data) {
    const nlohmann::json skin = {{"slot", "Amulet"}, {"name", "False God's Skin"},
                                 {"craft", {{"kind", "legendary"}, {"legendary", {{"name", "False God's Skin"}}}}}};
    CraftDialog dialog(data, "Amulet", skin);
    const auto lists = dialog.findChildren<QListWidget*>("legendaryChoiceList");
    QSet<QString> picked;
    for (QListWidget* l : lists)
        if (l->currentItem()) picked.insert(l->currentItem()->text());
    const std::size_t lines = dialog.item()["lines"].size();   // +8 Strength, All Stats and the four random lines
    check(lists.size() == 4 && picked.size() == 4 && lines == 6,
          "False God's Skin has its four random stat buff lines in the Crafter, no two alike (" + std::to_string(lists.size()) +
              " lists, " + std::to_string(lines) + " lines)");
}

// Phantom (owner's report, 2026-12-04): tlidb's page also shows Despised Shadow and Frantic Shadow (a Shadow Strike
// dagger) in cards with no header, and their lines were read as Phantom's. In game: +3 Intelligence, Max Mana, the Life
// Sealed level, the random aura, % Max Mana; nothing else.
void checkPhantom(const CraftData& data) {
    const nlohmann::json phantom = {{"slot", "Amulet"}, {"name", "Phantom"},
                                    {"craft", {{"kind", "legendary"}, {"legendary", {{"name", "Phantom"}}}}}};
    CraftDialog dialog(data, "Amulet", phantom);
    const QStringList board = dialog.legendaryBoardLines();
    const std::string lines = dialog.item()["lines"].dump();
    std::cout << "    Phantom: " << board.join(" / ").toStdString() << "\n";
    check(board.size() == 5 && board[0].contains("Intelligence") && board[1].contains("Max Mana") &&
              board[2].contains("Life Sealed") && board[3].contains("when at Full Mana") && board[4].contains("% Max Mana") &&
              lines.find("Shadow") == std::string::npos && lines.find("gear") == std::string::npos,
          "Phantom has its own four lines and +3 Intelligence, none of Despised or Frantic Shadow's");
    // The board is built more than once while the Crafter opens; only the last "Legendary affix" heading shows (the
    // owner's screenshot had an old one over the lines).
    dialog.resize(1000, 900);
    dialog.show();
    for (int k = 0; k < 3; ++k) QApplication::processEvents();
    int headings = 0;
    for (const QLabel* l : dialog.findChildren<QLabel*>())
        if (l->text() == "Legendary affix" && l->isVisible()) ++headings;
    check(headings == 1, "the Crafter shows one Legendary affix heading (" + std::to_string(headings) + ")");
    if (const char* shot = env("TOB_PHANTOM_SHOT")) dialog.grab().save(shot);   // dev: the Crafter on Phantom
    dialog.hide();
}

// Omniscient Prototype (SS14) on Divine Body (base 3299), an INT Chest Armor no type page lists (owner's
// report, 2026-12-03): it imports, and its gear type is found for the Crafter.
void checkOmniscientPrototypeImport(const CraftData& data) {
    const std::string protoLog =
        "|   +wearItems+1+PageId [-1]\n"
        "|   |         | +Item+BaseId [3299]\n"
        "|   |         | |    +UniqueItmId [112145]\n"
        "|   |         | |    +Prefix+1+Id [51414511]\n"
        "|   |         | |    |      | +DynArgs+1 [7.0]\n"
        "|   |         | |    |      +2+Id [51414521]\n"
        "|   |         | |    |      +3+Id [51414531]\n"
        "|   |         | |    |      +4+Id [51414541]\n"
        "|   |         | +Index [4]\n";
    const auto proto = gamelog::importGear(gamelog::wornItems(protoLog), data, data.itemIds);
    for (const auto& n : proto.empty() ? std::vector<std::string>() : proto[0].notes) std::cout << "    prototype note: " << n << "\n";
    check(proto.size() == 1 && proto[0].slot == "Chest" && proto[0].craft.is_object() && proto[0].notes.empty() &&
              proto[0].craft["legendary"].value("name", "") == "Omniscient Prototype",
          "Omniscient Prototype imports from the game log into the Chest slot");
    if (proto.size() == 1 && proto[0].craft.is_object()) {
        nlohmann::json protoBuild = nlohmann::json::object();
        GearEditor protoTab(data);
        protoTab.setBuild(&protoBuild);
        protoTab.importItems({{proto[0].slot, proto[0].craft}}, {0});
        std::cout << "    prototype item: " << protoBuild["items"].dump() << "\n";
        const nlohmann::json protoLines = protoBuild["items"].empty() ? nlohmann::json::array() : protoBuild["items"][0]["lines"];
        check(std::find(protoLines.begin(), protoLines.end(), "+7 Gear Armor") != protoLines.end() &&
                  std::find(protoLines.begin(), protoLines.end(), "Almighty") != protoLines.end(),
              "an imported Omniscient Prototype keeps its rolled Gear Armor and Almighty");
        CraftDialog protoDialog(data, "Chest", protoBuild["items"].empty() ? nlohmann::json::object() : protoBuild["items"][0]);
        const nlohmann::json reopened = protoDialog.item();
        check(protoDialog.gearTypeName() == "INT Chest Armor" && reopened.value("name", "") == "Omniscient Prototype",
              "the Crafter opens an imported Omniscient Prototype as an INT Chest Armor");
    }
}

// Unholy Prayer rolls one Blessing's pair with its own resistance (owner, 2026-11-09): its Focus lines' ids name the
// legendary and pick the Focus pair, once.
// Pantheon's Elegy (owner, 2026-11-11): one Six Gods Dirge and two Six Gods and Lesser Deities Dirges, each
// picked from a list beside its line; a Dirge on one line is greyed on the others. A Corroded Dirge shows its
// extra line (the Corroded list pairs them).
void checkPantheonsElegy(const CraftData& data) {
    const nlohmann::json elegy = {{"slot", "Belt"}, {"name", "Pantheon's Elegy"},
                                  {"craft", {{"kind", "legendary"}, {"legendary", {{"name", "Pantheon's Elegy"}}}}}};
    CraftDialog dialog(data, "Belt", elegy);
    // The six Gods' list, then the two lists with the Lesser Deities too.
    QListWidget* gods = nullptr;
    std::vector<QListWidget*> lesser;
    for (QListWidget* l : dialog.findChildren<QListWidget*>("legendaryChoiceList"))
        if (l->count() == 6) gods = l;
        else if (l->count() == 24) lesser.push_back(l);
    const nlohmann::json made = dialog.item();
    QStringList dirges;
    for (const auto& l : made["lines"])
        if (QString::fromStdString(l.get<std::string>()).endsWith("'s Dirge")) dirges << QString::fromStdString(l.get<std::string>());
    const bool three = gods && lesser.size() == 2 && dirges.size() == 3 &&
                       QSet<QString>(dirges.begin(), dirges.end()).size() == 3;
    // The game's order: the Six Gods Dirge first, then the two Lesser Deities ones (owner, 2026-11-11).
    const QStringList board = dialog.legendaryBoardLines();
    check(gods && gods->currentItem() && board.size() == 7 && board[4] == gods->currentItem()->text() &&
              dirges.size() == 3 && dirges[0] == board[4],
          "Pantheon's Elegy's lines in the game's order: the Six Gods Dirge, then the two Lesser Deities Dirges");
    bool greyed = false, picked = false;
    if (gods && lesser.size() == 2) {
        const QString held = gods->currentItem() ? gods->currentItem()->text() : QString();
        const auto same = lesser[0]->findItems(held, Qt::MatchExactly);
        greyed = !same.isEmpty() && !(same[0]->flags() & Qt::ItemIsEnabled);
        lesser[0]->setCurrentRow(lesser[0]->count() - 1);   // Alchemist's Dirge
        QApplication::processEvents();
        picked = dialog.item()["lines"].dump().find("Alchemist's Dirge") != std::string::npos &&
                 !(lesser[1]->item(lesser[1]->count() - 1)->flags() & Qt::ItemIsEnabled);
    }
    check(three && greyed && picked,
          "Pantheon's Elegy shows three Dirge lines, each with its list; a Dirge on one line is greyed on the others");
    nlohmann::json corroded = elegy;
    corroded["craft"]["corrosion"] = "arrogance";
    corroded["craft"]["legendary"]["choices"] = {
        {{"group", "<Random Dirge of the Six Gods>"}, {"index", 3}, {"corroded", true}, {"values", {20}}}};
    CraftDialog war(data, "Belt", corroded);
    const std::string lines = war.item()["lines"].dump();
    check(lines.find("God of War's Dirge") != std::string::npos &&
              lines.find("+20% additional damage on Critical Strike") != std::string::npos,
          "a Corroded Dirge comes with its extra line (God of War's: +20% additional damage on Critical Strike)");
    if (const char* shot = env("TOB_ELEGY_SHOT")) {   // dev: the Crafter on the second Dirge line
        dialog.selectLegendaryLine(5);
        dialog.resize(1000, 900);
        dialog.show();
        for (int k = 0; k < 3; ++k) QApplication::processEvents();
        dialog.grab().save(shot);
    }
}

// Lower tiers of legendary lines (legendary_tiers.json): Iris's Lv. 35 Interlocking Soul rolled +82% Minion Damage,
// inside tier 2's 60-90 (owner, 2026-11-07), and a tier 2 Cry of Divinity gives 4 Command (owner, 2026-11-04).
void checkLegendaryTiers(const CraftData& data, const nlohmann::json& ids) {
    const nlohmann::json* soul = data.legendaries.contains("Interlocking Soul") ? &data.legendaries["Interlocking Soul"] : nullptr;
    check(soul && (*soul)["lines"][1].value("lower", nlohmann::json::array()) == nlohmann::json::array({"+(60–90)% Minion Damage"}),
          "Interlocking Soul's Minion Damage line has its tier 2, +(60–90)%");
    // The game log's tier digit 2 picks it, with its roll.
    const std::string log =
        "|   +equip+2+PageId [-1]\n"
        "|   |     | +Item+UniqueItmId [110607]\n"
        "|   |     | |    +Prefix+1+DynArgs+1 [82.0]\n"
        "|   |     | |    |      | +Id [51260722]\n"
        "|   |     | +Index [2]\n";
    const auto imported = gamelog::importGear(gamelog::wornItems(log), data, ids);
    const nlohmann::json legendary = imported.size() == 1 ? imported[0].craft.value("legendary", nlohmann::json::object()) : nlohmann::json::object();
    const nlohmann::json line = legendary.value("lines", nlohmann::json::array()).size() > 1 ? legendary["lines"][1] : nlohmann::json();
    check(line.is_object() && line.value("tier", 1) == 2 && line.value("values", nlohmann::json()) == nlohmann::json::array({82.0}),
          "a game-log tier 2 Interlocking Soul line is tier 2 with its +82%");
    CraftDialog soulDialog(data, "Main Hand", {{"slot", "Main Hand"}, {"name", "Interlocking Soul"},
                                               {"craft", {{"kind", "legendary"}, {"legendary", legendary}}}});
    const nlohmann::json soulItem = soulDialog.item();
    check(hasLine(soulItem, "+82% Minion Damage") &&
              soulItem["craft"]["legendary"]["lines"][1].value("tier", 1) == 2,
          "the Crafter shows the tier 2 line (+82% Minion Damage) and saves its tier");
    // Cry of Divinity's tier 2 (its third line); a corroded line is the corroded one whatever tier was saved.
    nlohmann::json cry = {{"kind", "legendary"}, {"corrosion", "arrogance"},
                          {"legendary", {{"name", "Cry of Divinity"},
                                         {"lines", {{{"corroded", false}, {"values", nlohmann::json::array()}},
                                                    {{"corroded", false}, {"values", nlohmann::json::array()}},
                                                    {{"corroded", false}, {"tier", 2}, {"values", nlohmann::json::array()}}}}}}};
    check(hasLine(craft(data, "Belt", cry), "Gains 4 Command every second for 2 s when Minions land a Critical Strike"),
          "a tier 2 Cry of Divinity gains 4 Command for 2 s");
    cry["legendary"]["lines"][2]["corroded"] = true;
    check(hasLine(craft(data, "Belt", cry), "Gains 12 Command every second for 4 s when Minions land a Critical Strike"),
          "a corroded line is the corroded one, whatever tier was saved");
}

void checkPrayerImport(const CraftData& data, const nlohmann::json& ids) {
    const std::string prayer =
        "|   +equip+2+PageId [-1]\n"
        "|   |     | +Item+UniqueItmId [777]\n"
        "|   |     | |    +Prefix+1+Id [54526581]\n"
        "|   |     | |    +Prefix+2+Id [54526591]\n"
        "|   |     | +Index [2]\n";
    const auto prayed = gamelog::importGear(gamelog::wornItems(prayer), data, ids);
    for (const auto& n : prayed.empty() ? std::vector<std::string>() : prayed[0].notes) std::cout << "    prayer note: " << n << "\n";
    const nlohmann::json prayerChoices =
        prayed.size() == 1 ? prayed[0].craft.value("legendary", nlohmann::json::object()).value("choices", nlohmann::json::array())
                           : nlohmann::json::array();
    check(prayed.size() == 1 && prayed[0].notes.empty() && prayerChoices.size() == 1 &&
              prayerChoices[0].value("group", "") == "<Random Blessing>" && prayerChoices[0].value("index", -1) == 1,
          "a game-log Unholy Prayer is its one Blessing pair (Focus)");
    // Oathkeeper rolls one element's line (owner, 2026-11-24): the log's Lightning one, with its rolls, and no other element.
    const std::string sword =
        "|   +equip+2+PageId [-1]\n"
        "|   |     | +Item+UniqueItmId [110409]\n"
        "|   |     | |    +Prefix+1+DynArgs+1 [4.0]\n"
        "|   |     | |    |      | |       +2 [57.0]\n"
        "|   |     | |    |      | +Id [51240931]\n"
        "|   |     | |    |      +2+DynArgs+1 [11.0]\n"
        "|   |     | |    |      | +Id [51240941]\n"
        "|   |     | +Index [2]\n";
    const auto oath = gamelog::importGear(gamelog::wornItems(sword), data, ids);
    const nlohmann::json kept = oath.size() == 1 ? oath[0].craft.value("legendary", nlohmann::json::object()) : nlohmann::json::object();
    check(kept.value("choices", nlohmann::json::array()).size() == 1 && kept["choices"][0].value("index", -1) == 2 &&
              kept["choices"][0]["values"] == nlohmann::json::array({4.0, 57.0}) &&
              kept.value("lines", nlohmann::json::array()).size() == 4,
          "a game-log Oathkeeper has its one element's line (Lightning, 4 - 57)");
    CraftDialog oathDialog(data, "Main Hand", {{"slot", "Main Hand"}, {"name", "Oathkeeper"},
                                               {"craft", {{"kind", "legendary"}, {"legendary", kept}}}});
    const std::string oathLines = oathDialog.item()["lines"].dump();
    check(oathLines.find("Adds 4 - 57 Lightning Damage to the gear") != std::string::npos &&
              oathLines.find("Fire Damage to the gear") == std::string::npos && oathLines.find("Cold Damage to the gear") == std::string::npos,
          "the Crafter's Oathkeeper has one element's line");
    // One saved with all three elements (before 2026-11-24): its other lines keep their rolls.
    nlohmann::json older = {{"name", "Oathkeeper"}, {"lines", nlohmann::json::array()}};
    for (const auto& v : {std::vector<double>{26, 36}, {28, 34}, {4, 57}, {12}, {}, {}, {}})
        older["lines"].push_back({{"corroded", false}, {"values", v}});
    CraftDialog olderDialog(data, "Main Hand", {{"slot", "Main Hand"}, {"name", "Oathkeeper"},
                                                {"craft", {{"kind", "legendary"}, {"legendary", older}}}});
    check(olderDialog.item()["lines"].dump().find("+12% gear Attack Speed") != std::string::npos,
          "an Oathkeeper saved with all three elements keeps its other rolls");
    checkPantheonsElegy(data);   // another legendary's random lines: three Dirges in the Crafter
    checkRepeatedRandomLines(data);
    checkPhantom(data);
    checkOmniscientPrototypeImport(data);   // a legendary on a base no type page lists
    checkLegendaryTiers(data, ids);
}

// "[+1 Max Youga Count in the Universe]" (owner, 2026-11-10): with the three picks made, a fourth trait reachable
// from them, at level 5 (tied to no memory). `youga` has its three picks; `picked` is its node count.
// A canvas support's tier whose cell joins two lines with " | " (Forking Thunder: Swift Bolt): picking T0 replaces the
// card's T1 lines, and the damage line is there once (Killer_Sage_forking, 2026-11-11, had both T1's and T0's).
void checkCanvasTierLines(const nlohmann::json& skillJson) {
    const std::vector<std::string> lines = canvasLines(skillJson["Forking Thunder: Swift Bolt (Magnificent)"], "0");
    const auto count = [&](const std::string& part) {
        return std::count_if(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
    };
    check(count("additional damage for the supported skill for each time") == 1 && count("(4.0") == 1 &&
              count("additional Projectile Speed") == 1,
          "a canvas support's tier of two joined lines replaces the card's lines, each once");
}

// A game-log Inverse Image: its slot, tempered effects and reflected talents; its affixes by family, whatever the tier
// digit (Killer_Sage_forking, 2026-11-11: its Medium 63% came in under another id than the owner's).
// A gem's level comes from its detail record, joined on the full instance id. A record under another instance id (the
// TLI Toolkit dev's synthetic log, 2026-12-04) leaves the level unknown, as a log that cut it off does: the import sets
// 20, notes it and marks it "level_guessed", which the engine reports in BuildState::filled. The matching id reads it.
void checkCutOffLevels(const std::function<gamelog::Character(const std::string&)>& import) {
    auto log = [](const std::string& detailId) {
        return "ItemChange@ Add Id=7065_main BagNum=1 in PageId=-6 SlotId=1\n"
               "ItemChange@ Add Id=7469_support BagNum=1 in PageId=-6 SlotId=101\n"
               "+Item+BaseId [7065]\n     +Id [" + detailId + "]\n     +Level [2]\n"
               "+Item+BaseId [7469]\n     +Id [7469_support]\n     +Level [1]\n";
    };
    const gamelog::Character other = import(log("7065_other")), matched = import(log("7065_main"));
    const nlohmann::json lances = other.skills["active"][0], support = lances["supports"][0];
    bool noted = false;
    for (const auto& n : other.skillNotes) noted = noted || n.find("set to 20: Ice Lances") != std::string::npos;
    check(lances.value("name", "") == "Ice Lances" && !lances.contains("level") && lances.value("level_guessed", false) && noted &&
              support.value("name", "") == "Wind Projectiles" && support.value("level", 0) == 1 && !support.contains("level_guessed"),
          "a gem whose level record is under another instance id is set to 20, noted and marked level_guessed");
    const nlohmann::json read = matched.skills["active"][0];
    check(read.value("level", 0) == 2 && !read.contains("level_guessed"), "the same log with the matching instance id reads level 2, unmarked");
}

// Still Attack has no Cooldown or Duration bonus: the import sets, flags and notes none (owner, 2026-12-04).
void checkMediumWithoutBonus(const std::function<gamelog::Character(const std::string&)>& import) {
    const gamelog::Character still = import(
        "ItemChange@ Add Id=7143_aa BagNum=1 in PageId=-6 SlotId=1\n"
        "ItemChange@ Add Id=8019_dd BagNum=1 in PageId=-6 SlotId=101\n"
        "+dressSkillItems+1+Item+Level [20]\n"
        "|               | |    +BaseId [8019]\n"
        "|               | |    +Id [8019_dd]\n"
        "|               | |    +Prefix+1+Id [771019000]\n"
        "|               | |    |      | +DynArgs+1 [25.0]\n"
        "|               | |    |      +2+Id [771019010]\n");
    const nlohmann::json entry = still.skills.is_object() ? still.skills["active"][0]["supports"][0] : nlohmann::json();
    bool asked = false;
    for (const auto& n : still.skillNotes) asked = asked || (n.find("Still Attack") != std::string::npos && n.find("Duration") != std::string::npos);
    check(entry.value("name", "") == "Activation Medium: Still Attack" && !entry.contains("_keep") && !entry.contains("bonus") &&
              !entry.contains("_bonus") && !entry.contains("_cooldown_assumed") && !asked,
          "a medium with no Cooldown/Duration bonus (Still Attack) gets no bonus question on import");
}

// The owner's 2026-12-04 Inverse Image (Bladerunner page, slot column 6, row 2): its effects come as 1224626001 (+3%
// micro), 1224626011 (+71% medium) and 1224626021 (+50% legendary); before, only the 21/31/41 ids were known and the
// first two were dropped. An unknown id of the family goes by its place (micro, medium, legendary).
void checkInverseEffectIds(const std::function<gamelog::Character(const std::string&)>& import) {
    auto page = [&](const std::string& second) {
        const gamelog::Character c = import(
            "+geniusInfos+info+1+geniusCareerId [33]\n"
            "|           |    | +prismInfo+geniusId [33060200]\n"
            "|           |    | |         +item+FixedBaseAffix+1+Id [1224626001]\n"
            "|           |    | |         |    |              | +DynArgs+1 [3.0]\n"
            "|           |    | |         |    |              +2+Id [" + second + "]\n"
            "|           |    | |         |    |              | +DynArgs+1 [71.0]\n"
            "|           |    | |         |    |              +3+Id [1224626021]\n"
            "|           |    | |         |    |              | +DynArgs+1 [50.0]\n"
            "|           |    | |         |    +BaseId [360701]\n"
            "|           |    | +geniusList+1+geniusId [33010100]\n"
            "|           |    | |          | +position+x [1]\n"
            "|           |    | |          | |        +y [1]\n"
            "|           |    | |          | +point [2]\n"
            "+playerData+HeroPurchaseId [8003]\n"
            "|          +Level [99]\n"
            "|          +HeroId [1300]\n");
        return c.talents.is_array() && c.talents.size() == 1 ? c.talents[0].value("inverse", nlohmann::json()) : nlohmann::json();
    };
    const nlohmann::json want = {{"slot", {5, 1}}, {"micro", 3.0}, {"medium", 71.0}, {"legendary", 50.0}};
    const nlohmann::json known = page("1224626011"), unknown = page("1224626091");
    if (known != want) std::printf("    imported: %s\n", known.dump().c_str());
    check(known == want, "a game-log Inverse Image reads its 1224626001/11/21 effects (micro, medium, legendary)");
    check(unknown == want, "an Inverse Image effect id not known yet goes by its place in the list");
}

void checkInverseImport(std::string log, const std::function<gamelog::Character(const std::string&)>& import) {
    checkCutOffLevels(import);
    checkInverseEffectIds(import);
    checkMediumWithoutBonus(import);
    const gamelog::Character inverseChar = import(log);
    const nlohmann::json inversePage =
        inverseChar.talents.is_array() && inverseChar.talents.size() == 1 ? inverseChar.talents[0] : nlohmann::json();
    check(inversePage.is_object() && !inversePage.contains("prism") &&
              inversePage["inverse"] == nlohmann::json({{"slot", {5, 0}}, {"micro", -100.0}, {"medium", -100.0}, {"legendary", 50.0}}) &&
              inversePage["nodes"] == nlohmann::json::array({nlohmann::json::array({0, 0, 2}), nlohmann::json::array({0, 4, 1})}),
          "a game-log Inverse Image reads its slot and tempered effects, and its reflected talents stay on their cells");
    log.replace(log.find("1224626041"), 10, "1224626043");
    log.replace(log.find("[-100.0]", log.find("1224626043")), 8, "[63.0]");
    const gamelog::Character c = import(log);
    check(c.talents.is_array() && c.talents.size() == 1 && c.talents[0]["inverse"].value("medium", 0.0) == 63.0 &&
              c.talents[0]["inverse"].value("legendary", 0.0) == 50.0,
          "a game-log Inverse Image reads its affixes whatever their tier digit");
}

// Full DPS: the main skill's box is ticked and locked; ticking Biting Cold's adds its DPS, unticking takes it out. The
// rotation boxes show only on Full DPS skills cast by hand, and only when there are two (owner, 2026-12-04).
void checkSkillsTabFullDps(const tob::GameData& game, SkillsEditor& skillTab, nlohmann::json& skillBuild) {
    auto* mainFull = skillTab.findChild<QCheckBox*>("fullDps_0");
    auto* curseFull = skillTab.findChild<QCheckBox*>("fullDps_4");
    const double alone = tob::buildDps(game, skillBuild);
    const bool mainLocked = mainFull && mainFull->isChecked() && !mainFull->isEnabled();
    if (curseFull) curseFull->setChecked(true);
    const bool flagged = skillBuild["skills"]["active"][4].value("full_dps", false);
    const tob::FullDpsResult fullDps = tob::calculateFullDps(game, skillBuild);
    if (curseFull) curseFull->setChecked(false);
    std::printf("    full DPS: %.4g alone, %.4g with Biting Cold (%zu parts)\n", alone, fullDps.dps, fullDps.parts.size());
    check(mainLocked && flagged && fullDps.parts.size() == 2 && fullDps.parts[1].skill == "Biting Cold" &&
              std::abs(fullDps.dps - (alone + fullDps.parts[1].dps)) <= fullDps.dps * 1e-9 &&
              !skillBuild["skills"]["active"][4].contains("full_dps") &&
              std::abs(tob::buildDps(game, skillBuild) - alone) <= alone * 1e-9,
          "Skills tab: Full DPS ticks add a skill's DPS, the main skill always counted");
    QSpinBox* rotation[5] = {};
    for (int i = 0; i < 5; ++i) rotation[i] = skillTab.findChild<QSpinBox*>(QString("rotationCasts_%1").arg(i));
    auto* curseHand = skillTab.findChild<QCheckBox*>("handCast_4");
    if (!rotation[0] || !rotation[1] || !rotation[4] || !curseFull || !curseHand) {
        check(false, "Skills tab: the rotation boxes are there");
        return;
    }
    const bool aloneHidden = rotation[0]->isHidden() && rotation[4]->isHidden();
    curseFull->setChecked(true);
    const bool pairShown = !rotation[0]->isHidden() && !rotation[4]->isHidden() && rotation[1]->isHidden();
    curseHand->setChecked(false);
    const bool notByHand = rotation[0]->isHidden() && rotation[4]->isHidden();
    curseHand->setChecked(true);
    curseFull->setChecked(false);
    std::printf("    rotation boxes: alone hidden %d, pair shown %d, not by hand hidden %d\n", aloneHidden, pairShown, notByHand);
    check(aloneHidden && pairShown && notByHand && rotation[0]->isHidden(),
          "Skills tab: the rotation boxes show only with two Full DPS skills cast by hand");
}

void checkFourthTrait(const tob::GameData& game, const CraftData& data, const nlohmann::json& youga, std::size_t picked) {
    nlohmann::json four = youga;
    HeroEditor fourth(game.traits, data.crafting);
    fourth.setSkills(game.skills);
    fourth.setBuild(&four);
    auto levelOf = [&](const std::string& name) {
        for (const auto& n : four["traits"]["nodes"])
            if (n.value("name", "") == name) return n.value("level", 0);
        return 0;
    };
    check(!fourth.clickTrait("I Hold All in My Grasp") && levelOf("I Hold All in My Grasp") == 0,
          "no fourth trait without the revival line");
    auto* revival = fourth.findChild<QComboBox*>("revival1");
    const int at = revival ? revival->findText("[+1 Max Youga Count in the Universe]", Qt::MatchStartsWith) : -1;
    check(at > 0, "the fourth-trait revival line is listed for The Ultimate One");
    if (at > 0) revival->setCurrentIndex(at);
    check(!fourth.clickTrait("I Will Hunt You Down") && levelOf("I Will Hunt You Down") == 0,
          "a node not reachable from the picks cannot be the fourth trait");
    check(fourth.clickTrait("I Hold All in My Grasp") && levelOf("I Hold All in My Grasp") == 5 &&
              four["traits"]["nodes"].size() == picked + 1,
          "the fourth trait is added at level 5");
    if (auto* board = fourth.findChild<TraitBoard*>()) {   // with the revival's half moon by it, as in game
        bool moon = false, others = false;
        for (const BoardNode& n : board->nodes())
            if (n.kind == BoardNode::Trait) (n.name == "I Hold All in My Grasp" ? moon : others) |= n.revived;
        check(moon && !others, "the fourth trait carries the Memory Revival half moon");
    }
    check(!fourth.clickTrait("I Will Hunt You Down"), "only one fourth trait");
    fourth.clickTrait("I Need Not Lift a Finger");
    check(levelOf("I Hold All in My Grasp") == 0, "the fourth trait goes when the three picks are no longer made");
}

// The Ultimate One's tree as the game lays it out (owner's screenshot, 2026-11-10; hero_tree_layouts_owner.json): I Meet
// the Selves left of the base with its two traits above and below it on curves, I Arrive Alongside Destiny up right, I
// Hold All in My Grasp down right, and I Will Hunt You Down's two traits on the far corners.
void checkTopAndBottomLayouts(HeroEditor& page, nlohmann::json& youga);
void checkUltimateOneLayout(HeroEditor& page, nlohmann::json& youga) {
    if (auto* board = page.findChild<TraitBoard*>()) {
        std::map<QString, QPointF> at;
        for (const BoardNode& n : board->nodes()) at[n.name] = n.at;
        const QPointF base = at["I Am the Ultimate One"];
        int bent = 0;
        for (const BoardLink& l : board->links()) bent += l.bent ? 1 : 0;
        check(at["I Meet the Selves"].x() < base.x() - 150 && at["I Am the Measure of All Time"].y() < base.y() - 150 &&
                  at["I Need Not Lift a Finger"].y() > base.y() + 50 && at["I Arrive Alongside Destiny"].x() > base.x() &&
                  at["I Arrive Alongside Destiny"].y() < base.y() && at["I Hold All in My Grasp"].y() > base.y() &&
                  at["I Come to Claim My Due"].x() > base.x() + 150 && at["I See No Doomsday Today"].x() < base.x() - 150 &&
                  bent == 4,
              "The Ultimate One's tree is laid out as in game, with its four curved links");
    }
    checkTopAndBottomLayouts(page, youga);
}

// Dance of the Deep (base at the top) and Wisdom of The Gods (base at the bottom, a smaller shot) as the game lays them
// out (owner's screenshots, 2026-11-11): every trait inside the board above the memories, the base where the game has it.
void checkTopAndBottomLayouts(HeroEditor& page, nlohmann::json& youga) {
    nlohmann::json build = youga;
    struct Tree { const char* slug; const char* hero; const char* base; const char* below; bool baseOnTop; int bent; };
    for (const Tree& t : {Tree{"Dance_of_the_Deep", "Tide Whisper|Selena", "Dance of the Deep", "Lonely Ensemble", true, 0},
                          Tree{"Wisdom_of_The_Gods", "Oracle | Thea", "Wisdom of The Gods", "Prophecy of Purity", false, 7}}) {
        build["hero"] = t.hero;
        build["traits"] = {{"tree", t.slug}, {"nodes", nlohmann::json::array()}};
        page.setBuild(&build);
        auto* board = page.findChild<TraitBoard*>();
        if (!board) continue;
        std::map<QString, QPointF> at;
        bool inside = true;
        for (const BoardNode& n : board->nodes()) {
            if (n.kind != BoardNode::Trait) continue;
            at[n.name] = n.at;
            inside = inside && n.at.x() > 40 && n.at.x() < 960 && n.at.y() > 30 && n.at.y() < 450;
        }
        int bent = 0;
        for (const BoardLink& l : board->links()) bent += l.bent ? 1 : 0;
        const bool baseRight = t.baseOnTop ? at[t.base].y() < at[t.below].y() : at[t.base].y() > at[t.below].y();
        check(at.size() == 9 && inside && baseRight && bent == t.bent,
              std::string(t.slug) + ": laid out as in game, inside the board");
        if (const char* shots = std::getenv("TOB_HERO_PAGE_SHOT")) {   // as main's Hero page shots
            page.show();
            QApplication::processEvents();
            page.grab().save(QDir(shots).filePath(QString("hero_%1.png").arg(t.slug)));
        }
    }
    page.setBuild(&youga);   // back to the build the checks after this one read
}

// Inverse Image links. `ib` has an Inverse Image on page 2's (5, 1), Prophet: reflected talents need no linked
// prerequisites, only their column's points. A link out of a reflected cell whose source is empty asks for nothing
// (player report, 2026-12-04: "cannot select medium talent in TOB, can in game"): on Shadowdancer with the Inverse
// Image on (5, 1), column 3, row 3 reflects the empty column 5, row 3, and the Medium talent it led to (column 4,
// row 3) takes points.
// An Inverse Image goes on any talent but the middle 3x3 (columns 3-5, rows 2-4 counted from 1), where its reflection
// would overlap it (owner's game, 2026-12-04: only the other talents are highlighted; column 5, row 3 was refused).
void checkInverseSlots(const tob::GameData& game, const CraftData& data, const nlohmann::json& ib) {
    int placed = 0, refused = 0;
    bool right = true;
    for (int c = 0; c < 7; ++c)
        for (int r = 0; r < 5; ++r) {
            nlohmann::json b = ib;
            b["talents"][1] = {{"board", "Shadowdancer"}, {"nodes", nlohmann::json::array()}};
            b["inverse_inventory"] = {{{"name", "Inverse Image"}, {"micro", 49.0}, {"medium", -100.0}, {"legendary", 50.0}}};
            TalentEditor page(game.boards, data.prisms);
            page.setBuild(&b);
            const bool middle = c >= 2 && c <= 4 && r >= 1 && r <= 3;
            const bool ok = page.installInverse(1, 0, c, r);
            if (ok) ++placed;
            else if (middle) ++refused;
            if (ok && middle) {
                std::printf("    installed in the middle: column %d, row %d\n", c + 1, r + 1);
                right = false;
            }
        }
    check(right && placed >= 20 && refused >= 5, "an Inverse Image is refused in the middle 3x3 and installs elsewhere (" +
                                                     std::to_string(placed) + " placed, " + std::to_string(refused) + " refused)");
    nlohmann::json saved = ib;
    saved["talents"][1] = {{"board", "Shadowdancer"}, {"inverse", {{"slot", {4, 2}}}}, {"nodes", nlohmann::json::array()}};
    const QStringList issues = TalentEditor::problems(saved, game.boards);
    check(std::any_of(issues.begin(), issues.end(), [](const QString& s) { return s.contains("cannot go in column 5, row 3"); }),
          "a saved Inverse Image in the middle is reported");
}

void checkInverseLinks(const tob::GameData& game, const CraftData& data, nlohmann::json ib) {
    // (1, 3) is linked from (0, 3) on the page, but reflected it needs only 3 points in column 1.
    ib["talents"][1]["nodes"].push_back({1, 3, 1});
    const QStringList imageIssues = TalentEditor::problems(ib, game.boards);
    check(std::none_of(imageIssues.begin(), imageIssues.end(), [](const QString& s) { return s.contains("row 4") && s.contains("needs"); }),
          "reflected talents need no linked prerequisites");
    ib["talents"][1] = {{"board", "Shadowdancer"}, {"inverse", {{"slot", {5, 1}}}}, {"nodes", nlohmann::json::array({nlohmann::json::array({3, 2, 1})})}};
    const QStringList issues = TalentEditor::problems(ib, game.boards);
    const bool linked = std::any_of(issues.begin(), issues.end(), [](const QString& s) { return s.contains("needs column 3, row 3"); });
    if (linked) std::printf("    %s\n", qPrintable(issues.join("\n    ")));
    check(!linked, "a link out of an empty reflected cell asks for nothing");
    TalentEditor page(game.boards, data.prisms);
    page.setBuild(&ib);
    QToolButton* medium = nullptr;
    for (QToolButton* b : page.findChildren<QToolButton*>())
        if (b->property("page").toInt() == 1 && b->property("col").toInt() == 3 && b->property("row").toInt() == 2) medium = b;
    check(medium && !medium->toolTip().contains("Needs column 3, row 3"), "and the talent it led to shows no prerequisite");
    checkInverseSlots(game, data, ib);
    // The owner's Bladerunner (2026-12-04 log): column 4, row 3 holds 3 points, linked from the reflected column 3, row 3
    // (a Micro talent, at 0): a link out of any reflected cell asks for nothing.
    ib["talents"][1] = {{"board", "Bladerunner"},
                        {"inverse", {{"slot", {5, 1}}, {"micro", 3.0}, {"medium", 71.0}, {"legendary", 50.0}}},
                        {"nodes", {{0, 0, 3}, {0, 2, 1}, {0, 4, 1}, {1, 2, 1}, {1, 3, 1}, {1, 4, 1}, {3, 2, 3}, {4, 0, 3},
                                   {4, 2, 3}, {5, 2, 1}, {5, 4, 3}, {6, 1, 1}, {6, 2, 1}, {6, 4, 1}, {0, 3, 1}}}};
    const QStringList blade = TalentEditor::problems(ib, game.boards);
    const bool needs = std::any_of(blade.begin(), blade.end(), [](const QString& s) { return s.contains("Bladerunner"); });
    if (needs) std::printf("    %s\n", qPrintable(blade.join("\n    ")));
    check(!needs, "a link out of a reflected talent with no points asks for nothing (the owner's Bladerunner)");
}

// A new build opens the Talents tab on "Select a Base Talent Panel" (owner, 2026-11-09); picking one shows its page.
// Hovering a talent never waits for its DPS what-ifs (owner, 2026-11-11: hovering stuttered): with a slow DPS function
// the card shows at once, and its DPS lines come once worked out in the background.
void checkTalentHoverWaits(const tob::GameData& game, const CraftData& data, const nlohmann::json& talentBuild) {
    nlohmann::json b = talentBuild;
    TalentEditor page(game.boards, data.prisms);
    page.setDpsFunction([&game](const nlohmann::json& build) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return tob::buildDps(game, build);
    });
    page.setBuild(&b);
    page.resize(1600, 900);
    page.show();
    for (int k = 0; k < 3; ++k) QApplication::processEvents();
    const auto& first = b["talents"][0]["nodes"][0];
    QAbstractButton* node = nullptr;
    for (QAbstractButton* button : page.findChildren<QAbstractButton*>())
        if (button->property("page").isValid() && button->property("page").toInt() == 0 &&
            button->property("col").toInt() == first[0].get<int>() && button->property("row").toInt() == first[1].get<int>())
            node = button;
    QWidget* card = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (w->objectName() == "talentCard") card = w;
    auto cardText = [&card] {
        QStringList t;
        if (card)
            for (QLabel* l : card->findChildren<QLabel*>()) t << l->text();
        return t.join(" / ");
    };
    qint64 enterMs = -1, waitedMs = -1;
    QString atOnce, later;
    if (node) {
        node->setAttribute(Qt::WA_UnderMouse);   // as a real pointer over it
        QElapsedTimer clock;
        clock.start();
        QEvent enter(QEvent::Enter);
        QApplication::sendEvent(node, &enter);
        enterMs = clock.elapsed();
        if (!card)
            for (QWidget* w : QApplication::topLevelWidgets())
                if (w->objectName() == "talentCard") card = w;
        atOnce = cardText();
        while (!cardText().contains("point:") && clock.elapsed() < 30000) QApplication::processEvents(QEventLoop::AllEvents, 20);
        waitedMs = clock.elapsed();
        later = cardText();
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(node, &leave);
        node->setAttribute(Qt::WA_UnderMouse, false);
    }
    std::printf("    talent hover: card in %lld ms, DPS lines after %lld ms: %s\n", static_cast<long long>(enterMs),
                static_cast<long long>(waitedMs), qPrintable(later.right(120)));
    check(node && enterMs >= 0 && enterMs < 250 && card && !atOnce.isEmpty() && !atOnce.contains("point:") &&
              later.contains("point:"),
          "hovering a talent shows its card at once; its DPS lines come once worked out in the background");
    page.hide();
}

// The Pactspirit page's hover DPS (owner, 2026-11-22: as the Talent page's), on Youga Ultimate One with Witch of the
// Night at level 4 and a Critical Strike Damage Micro Fate in her first node: each pick's lines worked out here.
nlohmann::json pactHoverBuild(const nlohmann::json& youga) {
    nlohmann::json b = youga;
    nlohmann::json& witch = b["pactspirits"][1];
    witch["level"] = 4;
    witch["fates"]["0"] = {{"name", "Micro Fate: Critical Strike Damage"}, {"values", {13, 13}}};
    return b;
}

void checkPactDpsLines(const tob::GameData& game, const CraftData& data, const nlohmann::json& youga) {
    nlohmann::json b = pactHoverBuild(youga);
    PactEditor page(data.pactspirits, data.fates);
    page.setDpsFunction([&game](const nlohmann::json& build) { return tob::buildDps(game, build); });
    page.setBuild(&b);
    using Part = PactEditor::Part;
    const QString portrait = page.placeDpsText({1, Part::Portrait, 0}), node = page.placeDpsText({1, Part::Node, 0}),
                  later = page.placeDpsText({1, Part::Node, 5}), major = page.placeDpsText({1, Part::Major, 0}),
                  noUndetermined = page.placeDpsText({1, Part::Undetermined, 0});
    page.select({1, Part::Portrait, 0});
    const QString level = page.levelDpsText(6), sameLevel = page.levelDpsText(4), pact = page.pactDpsText("Dreamweaver"),
                  samePact = page.pactDpsText("Witch of the Night");
    page.select({1, Part::Node, 0});
    const QString sameFate = page.fateDpsText("Micro Fate: Critical Strike Damage"), restore = page.fateDpsText(""),
                  fate = page.fateDpsText("Micro Fate: Block Ratio");
    page.select({1, Part::Undetermined, 0});
    const QString variant = page.variantDpsText("1 Micro"), noVariant = page.variantDpsText("");
    // An Undetermined Fate chosen as its dropdown does: removing it gives the +6% back; its empty extra slot takes a Fate.
    QComboBox* box = page.findChild<QComboBox*>("undetermined");
    box->setCurrentIndex(box->findData("1 Micro"));
    const QString removeUndetermined = page.placeDpsText({1, Part::Undetermined, 0}),
                  emptyExtra = page.placeDpsText({1, Part::Extra, 0});
    page.select({1, Part::Extra, 0});
    const QString extraFate = page.fateDpsText("Micro Fate: Critical Strike Damage");
    std::printf("    pact hovers: portrait %s | node %s | major %s | level 6 %s | Dreamweaver %s | restore %s | Block Ratio %s"
                " | 1 Micro %s | remove it %s | extra slot %s\n",
                qPrintable(portrait), qPrintable(QString(node).replace('\n', " / ")), qPrintable(major), qPrintable(level),
                qPrintable(pact), qPrintable(restore), qPrintable(fate), qPrintable(variant), qPrintable(removeUndetermined),
                qPrintable(extraFate));
    const QStringList nodeLines = node.split('\n');
    check(portrait.startsWith("Removing this Pactspirit: -") && nodeLines.size() == 2 &&
              nodeLines[0].startsWith("Deactivating this node alone: -") && !portrait.endsWith(nodeLines[0].section(':', 1)) &&
              nodeLines[1].startsWith("Restoring the original node: ") && nodeLines[1] == restore &&
              later.startsWith("Deactivating this node alone: ") && !later.contains('\n') &&
              major.startsWith("Deactivating this node alone: ") && noUndetermined.startsWith("Deactivating this node alone: -") &&
              !noUndetermined.contains(QChar(0x0a)),
          "Pactspirit hovers: removing a Pactspirit, deactivating a node, the major node or the empty Undetermined slot, "
          "restoring a node's own effect");
    check(level.startsWith("Setting it to level 6: ") && sameLevel.isEmpty() && pact.startsWith("Putting it on this portrait: ") &&
              samePact.isEmpty() && sameFate.isEmpty() && fate.startsWith("Putting it in this slot: ") &&
              variant.startsWith("Choosing it: -") && noVariant.isEmpty() &&
              removeUndetermined.startsWith("Removing the Undetermined Fate: +") && emptyExtra.isEmpty() &&
              extraFate.startsWith("Putting it in this slot: +"),
          "Pactspirit hovers: a level, a Pactspirit, a Fate and an Undetermined Fate offered show their DPS change; what "
          "is already there shows none");
}

// The cards show at once with a slow DPS function, and their DPS lines come from the background: the board, a level
// button and a Pactspirit inventory tile.
void checkPactHoverCards(const tob::GameData& game, const CraftData& data, const nlohmann::json& youga) {
    nlohmann::json b = pactHoverBuild(youga);
    PactEditor page(data.pactspirits, data.fates);
    page.setDpsFunction([&game](const nlohmann::json& build) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return tob::buildDps(game, build);
    });
    page.setBuild(&b);
    page.resize(1600, 900);
    page.show();
    for (int k = 0; k < 3; ++k) QApplication::processEvents();
    using Part = PactEditor::Part;
    QElapsedTimer clock;
    clock.start();
    const bool notYet = !page.askPlaceDps({1, Part::Node, 0}).has_value();
    const qint64 askMs = clock.elapsed();
    std::optional<QString> came;
    while (!(came = page.askPlaceDps({1, Part::Node, 0})) && clock.elapsed() < 30000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    check(notYet && askMs < 250 && came && *came == page.placeDpsText({1, Part::Node, 0}),
          "a Pactspirit hover's DPS is worked out in the background, then kept for the build");
    QWidget* card = nullptr;
    auto cardDps = [&card] { return card ? card->property("dps").toString() : QString(); };
    // Hovers a widget as a real pointer would and waits for the card's DPS lines.
    auto hover = [&](QWidget* w, const std::function<void()>& send, const char* expect) {
        w->setAttribute(Qt::WA_UnderMouse);
        QElapsedTimer t;
        t.start();
        send();
        const qint64 shownMs = t.elapsed();
        for (QWidget* top : QApplication::topLevelWidgets())
            if (top->objectName() == "pactCard") card = top;
        const QString atOnce = cardDps(), title = card ? card->property("title").toString() : QString();
        while (!cardDps().contains(expect) && t.elapsed() < 30000) QApplication::processEvents(QEventLoop::AllEvents, 20);
        std::printf("    pact card %s: shown in %lld ms, DPS after %lld ms: %s\n", qPrintable(title),
                    static_cast<long long>(shownMs), static_cast<long long>(t.elapsed()), qPrintable(cardDps()));
        w->setAttribute(Qt::WA_UnderMouse, false);
        return card && card->isVisible() && shownMs < 250 && !title.isEmpty() && atOnce.isEmpty() && cardDps().contains(expect);
    };
    QWidget* board = page.findChild<QWidget*>("pactBoard");
    const QPoint at = page.boardPoint({1, Part::Major, 0});
    const bool boardOk = board && hover(board, [&] {
        QMouseEvent move(QEvent::MouseMove, at, board->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(board, &move);
    }, "Deactivating this node alone: ");
    page.select({1, Part::Portrait, 0});
    QApplication::processEvents();
    QWidget* six = page.findChild<QPushButton*>("level6");
    const bool levelOk = six && hover(six, [&] {
        QEvent enter(QEvent::Enter);
        QApplication::sendEvent(six, &enter);
    }, "Setting it to level 6: ");
    auto* list = page.findChild<QListWidget*>("pactInventory");
    QListWidgetItem* dream = nullptr;
    for (int i = 0; list && i < list->count(); ++i)
        if (list->item(i)->data(Qt::UserRole).toString() == "Dreamweaver") dream = list->item(i);
    if (dream) list->scrollToItem(dream);
    QApplication::processEvents();
    const QPoint tile = dream ? list->visualItemRect(dream).center() : QPoint();
    const bool tileOk = dream && hover(list->viewport(), [&] {
        QMouseEvent move(QEvent::MouseMove, tile, list->viewport()->mapToGlobal(tile), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(list->viewport(), &move);
    }, "Putting it on this portrait: ");
    check(boardOk && levelOk && tileOk,
          "Pactspirit hover cards (board, level, inventory) show at once; their DPS lines come once worked out");
    if (card) card->hide();
    page.hide();
}

// A chain node's hover shows what that node alone gives (owner, 2026-12-02), never the nodes after or before it: with
// the chain cut right after a node, deactivating it alone is what cutting the chain one step earlier does, and
// activating the next one alone is what lengthening the chain by one does.
void checkPactNodeAlone(const tob::GameData& game, const CraftData& data, const nlohmann::json& youga) {
    using Part = PactEditor::Part;
    nlohmann::json b = pactHoverBuild(youga);
    PactEditor page(data.pactspirits, data.fates);
    page.setDpsFunction([&game](const nlohmann::json& build) { return tob::buildDps(game, build); });
    page.setBuild(&b);
    auto chainOf = [&](int active) {
        nlohmann::json v = b;
        v["pactspirits"][1]["active"] = active;
        PactEditor::writeLines(v, data.pactspirits, data.fates);
        return tob::buildDps(game, v);
    };
    // The chain's order is nodes 0, 1, 6, 2, 3, 7, 4, 5, 8: right-clicking node 4 (step 6) leaves 6 steps, node 7 last.
    page.toggleActive({1, Part::Node, 4});
    const double now = tob::buildDps(game, b), shorter = chainOf(5), longer = chainOf(7);
    const QString last = page.placeDpsText({1, Part::Node, 7}), next = page.placeDpsText({1, Part::Node, 4}),
                  beyond = page.placeDpsText({1, Part::Node, 5});
    std::printf("    pact node alone: last active %s | next %s | further %s (chain one shorter %s, one longer %s, active %d)\n",
                qPrintable(last), qPrintable(next), qPrintable(beyond), qPrintable(dpsPercent(shorter / now - 1.0)),
                qPrintable(dpsPercent(longer / now - 1.0)), b["pactspirits"][1].value("active", 0));
    check(b["pactspirits"][1].value("active", 0) == 6 && last == "Deactivating this node alone: " + dpsPercent(shorter / now - 1.0) + " DPS" &&
              next == "Activating this node alone: " + dpsPercent(longer / now - 1.0) + " DPS" &&
              beyond.startsWith("Activating this node alone: ") && !b["pactspirits"][1].contains("alone_step"),
          "a Pactspirit node's hover shows what that node alone gives, on or off");
    page.waitForDps();
}

// Changing the Pactspirit on a portrait keeps the slot's Fates (owner, 2026-11-22): its branch nodes' Fates and its
// Undetermined Fate with the Fates in its slots; the new one starts at level 6 with its chain whole.
void checkPactKeepsFates(const CraftData& data, const nlohmann::json& youga) {
    nlohmann::json b = pactHoverBuild(youga);
    nlohmann::json& witch = b["pactspirits"][1];
    witch["active"] = 5;
    witch["undetermined"] = {{"variant", "1 Micro"},
                             {"slots", {{{"name", "Micro Fate: Critical Strike Damage"}, {"values", {13, 13}}}}}};
    const nlohmann::json fates = witch["fates"], undetermined = witch["undetermined"];
    PactEditor page(data.pactspirits, data.fates);
    page.setBuild(&b);
    page.select({1, PactEditor::Part::Portrait, 0});
    auto* list = page.findChild<QListWidget*>("pactInventory");
    QListWidgetItem* other = nullptr;
    std::set<QString> worn;
    for (const auto& p : b["pactspirits"]) worn.insert(QString::fromStdString(p.value("name", "")));
    for (int i = 0; list && i < list->count() && !other; ++i)
        if (!worn.count(list->item(i)->data(Qt::UserRole).toString())) other = list->item(i);
    if (other) emit list->itemClicked(other);
    const nlohmann::json& now = b["pactspirits"][1];
    bool fateLine = false;
    for (const auto& l : now.value("lines", nlohmann::json::array()))
        fateLine = fateLine || l.get<std::string>().find("Critical Strike Damage") != std::string::npos;
    std::printf("    Pactspirit changed to %s: %s\n", other ? qPrintable(other->data(Qt::UserRole).toString()) : "(none)",
                now.dump().substr(0, 240).c_str());
    check(other && now.value("name", "") == other->data(Qt::UserRole).toString().toStdString() && now["fates"] == fates &&
              now["undetermined"] == undetermined && now.value("level", 0) == 6 && !now.contains("active") && fateLine,
          "changing a portrait's Pactspirit keeps its Fates and Undetermined Fate (level 6, chain whole)");
}

// The Undetermined Fate's nodes switch off and on by themselves while the major node stays on (owner, 2026-12-02): a
// right-click on an extra Fate slot drops only that slot's lines, its hover says what that changes, and the empty
// slot's own +6% damage switches the same way.
void checkPactUndeterminedSwitch(const tob::GameData& game, const CraftData& data, const nlohmann::json& youga) {
    using Part = PactEditor::Part;
    nlohmann::json b = pactHoverBuild(youga);
    b["pactspirits"][1]["undetermined"] = {{"variant", "2 Micro"},
                                           {"slots", {{{"name", "Micro Fate: Critical Strike Damage"}, {"values", {13, 13}}},
                                                      {{"name", "Micro Fate: Critical Strike Damage"}, {"values", {13, 13}}}}}};
    PactEditor::writeLines(b, data.pactspirits, data.fates);
    PactEditor page(data.pactspirits, data.fates);
    page.setDpsFunction([&game](const nlohmann::json& build) { return tob::buildDps(game, build); });
    page.setBuild(&b);
    const nlohmann::json& witch = b["pactspirits"][1];
    auto critLines = [&witch] {
        int n = 0;
        for (const auto& l : witch.value("lines", nlohmann::json::array()))
            n += l.get<std::string>().find("Critical Strike Damage") != std::string::npos;
        return n;
    };
    const nlohmann::json linesOn = witch["lines"];
    const int on = critLines();
    const double dpsOn = tob::buildDps(game, b);
    const QString hoverOn = page.placeDpsText({1, Part::Extra, 0});
    page.toggleActive({1, Part::Extra, 0});
    const int oneOff = critLines();
    const double dpsOff = tob::buildDps(game, b);
    const QString hoverOff = page.placeDpsText({1, Part::Extra, 0});
    std::printf("    Undetermined extra slot: on %s | off %s\n", qPrintable(hoverOn), qPrintable(hoverOff));
    check(witch.value("undetermined_off", nlohmann::json()) == nlohmann::json::array({0}) && !witch.contains("active") &&
              oneOff > 0 && oneOff < on && dpsOff < dpsOn,
          "right-clicking an Undetermined Fate's slot switches it off alone; the major node stays on");
    check(hoverOn.contains("Deactivating this node alone: " + dpsPercent(dpsOff / dpsOn - 1.0)) &&
              hoverOff.contains("Activating this node alone: " + dpsPercent(dpsOn / dpsOff - 1.0)),
          "an Undetermined Fate slot's hover shows the DPS change for switching it off or on");
    page.toggleActive({1, Part::Extra, 1});
    page.toggleActive({1, Part::Undetermined, 0});   // holds an Undetermined Fate: nothing of its own to switch
    check(critLines() == on - 2 * (on - oneOff) && witch.contains("undetermined") &&
              witch["undetermined_off"] == nlohmann::json::array({0, 1}),
          "each Undetermined Fate slot switches by itself; the Undetermined Fate stays");
    page.toggleActive({1, Part::Extra, 0});
    page.toggleActive({1, Part::Extra, 1});
    check(!witch.contains("undetermined_off") && witch["lines"] == linesOn, "switched back on, the slots give their lines again");

    // The empty slot's own +6% damage.
    nlohmann::json plain = pactHoverBuild(youga);
    PactEditor::writeLines(plain, data.pactspirits, data.fates);
    page.setBuild(&plain);
    auto damageLine = [&plain] {
        const auto& l = plain["pactspirits"][1]["lines"];
        return std::find(l.begin(), l.end(), "+6% damage") != l.end();
    };
    const bool before = damageLine();
    page.toggleActive({1, Part::Undetermined, 0});
    check(before && !damageLine() && plain["pactspirits"][1]["undetermined_off"] == nlohmann::json::array({-1}) &&
              !plain["pactspirits"][1].contains("active"),
          "the empty Undetermined slot's +6% damage switches off by itself");
    page.waitForDps();
}

void checkNewBuildPicker(const tob::GameData& game, const CraftData& data, const nlohmann::json& talentBuild) {
    checkPactKeepsFates(data, talentBuild);
    checkPactNodeAlone(game, data, talentBuild);
    checkPactUndeterminedSwitch(game, data, talentBuild);
    checkTalentHoverWaits(game, data, talentBuild);
    checkPactDpsLines(game, data, talentBuild);   // the Pactspirit page's hovers, as the Talent page's
    checkPactHoverCards(game, data, talentBuild);
    nlohmann::json freshBuild = nlohmann::json::object();
    TalentEditor fresh(game.boards, data.prisms);
    fresh.setBuild(&freshBuild);
    fresh.resize(1600, 900);
    fresh.show();
    for (int k = 0; k < 3; ++k) QApplication::processEvents();
    auto* might = fresh.findChild<QToolButton*>("pick_God_of_Might");
    const bool offered = might && might->isVisible();
    if (might) might->click();
    for (int k = 0; k < 3; ++k) QApplication::processEvents();
    check(offered && freshBuild["talents"][0].value("board", "") == "God_of_Might" && !might->isVisible(),
          "a new build opens on the base panel selection, and picking one shows its page");
    fresh.hide();
}

// Youga's nodes put their skills in Active slots (tlidb hovers): Spacetime Dictator Stasis Vault in the second, Spacetime
// Conqueror Supreme Descent in the third, Spacetime Overlord Selves of All Realms in the fourth; locked while picked,
// gone when not. A slot that already held the skill keeps its supports.
void checkYougaSlotSkills(const tob::GameData& game, const nlohmann::json& youga) {
    nlohmann::json b = youga;
    const nlohmann::json selvesBefore = b["skills"]["active"][3];
    SkillsEditor::applyTraitSupports(b, game.skills, game.traits);
    const auto& active = b["skills"]["active"];
    check(active[3].value("name", "") == "Selves of All Realms" && active[3].value("trait", false) &&
              active[3]["supports"] == selvesBefore.value("supports", nlohmann::json()),
          "Spacetime Overlord: Selves of All Realms in the fourth slot, its supports kept");
    b["traits"]["nodes"].push_back({{"name", "I Hold All in My Grasp"}, {"level", 5}});
    b["traits"]["nodes"].push_back({{"name", "I Arrive Alongside Destiny"}, {"level", 5}});
    check(SkillsEditor::applyTraitSupports(b, game.skills, game.traits) && b["skills"]["active"][1].value("name", "") == "Stasis Vault" &&
              b["skills"]["active"][2].value("name", "") == "Supreme Descent" && b["skills"]["active"][1].value("trait", false),
          "Spacetime Dictator and Conqueror place Stasis Vault and Supreme Descent");
    b["traits"]["nodes"].erase(b["traits"]["nodes"].size() - 1);
    SkillsEditor::applyTraitSupports(b, game.skills, game.traits);
    check(b["skills"]["active"][2].is_null() && b["skills"]["active"][1].value("name", "") == "Stasis Vault",
          "unpicking I Arrive Alongside Destiny takes Supreme Descent out");
}

// One memory slot open at a time (owner, 2026-11-11): clicking another slot closes the open slot's inventory and its
// Enhancing window.
void checkOneMemorySlotOpen(HeroEditor& page) {
    auto* board = page.findChild<TraitBoard*>();
    std::vector<int> memorySlots;
    for (int k = 0; board && k < static_cast<int>(board->nodes().size()); ++k)
        if (board->nodes()[k].kind == BoardNode::Memory) memorySlots.push_back(k);
    bool one = false;
    if (memorySlots.size() >= 2) {
        const int first = board->nodes()[memorySlots[0]].tier, second = board->nodes()[memorySlots[1]].tier;
        emit board->clicked(memorySlots[0]);
        QDialog* enhance = page.enhancingDialog(first);
        enhance->show();
        const bool opened = page.memoryInventoryDialog(first)->isVisible();
        emit board->clicked(memorySlots[1]);
        QApplication::processEvents();
        one = opened && !page.memoryInventoryDialog(first)->isVisible() && !enhance->isVisible() &&
              page.memoryInventoryDialog(second)->isVisible();
        page.memoryInventoryDialog(second)->close();
    }
    check(one, "opening a memory slot closes the other slot's inventory and Enhancing window");
}

// Each trait tree's shorthand (hero_shorthand_owner.json, owner 2026-12-04) on the Hero page: every tree has one, the
// owner's table as given (Gemma's runs against the game's ids, Bing not tlidb's Pin, Sage SA1), and Change Hero's tiles
// and the page's tree name show it before the name.
void checkHeroShorthand(HeroEditor& page, const nlohmann::json& traits, const nlohmann::json& crafting) {
    const nlohmann::json table = crafting.value("hero_shorthand_owner", nlohmann::json::object()).value("traits", nlohmann::json::object());
    std::vector<std::string> missing;
    for (const auto& t : traits)
        if (table.value(t.value("slug", ""), "").empty()) missing.push_back(t.value("slug", ""));
    check(!traits.empty() && missing.empty(), "every hero trait tree has a shorthand" +
                                                  (missing.empty() ? std::string() : ": " + missing.front() + " has none"));
    const std::map<std::string, std::string> owner = {
        {"Anger", "R1"}, {"Unsullied_Blade", "RO2"}, {"High_Court_Chariot", "RO1"}, {"Ice-Fire_Fusion", "G1"}, {"Frostbitten_Heart", "G2"},
        {"Flame_of_Pleasure", "G3"}, {"Blast_Nova", "B1"}, {"Creative_Genius", "B2"}, {"The_Ultimate_One", "Y3"},
        {"Vigilant_Breeze", "I2"}, {"Dance_of_the_Deep", "S2"}, {"Licorice_Note", "SA1"}, {"Zealot_of_War", "C3"}};
    bool same = true;
    for (const auto& [slug, shorthand] : owner) same = same && table.value(slug, "") == shorthand;
    check(same, "hero trait shorthands match the owner's table (Y3, G1 Ice-Fire Fusion, B1, SA1)");
    const QString youga = QString("Y3 ") + QChar(0x00B7) + " The Ultimate One";
    QDialog* change = page.changeHeroDialog();
    bool tile = false;
    for (ItemTile* t : change->findChildren<ItemTile*>()) tile = tile || (t->toolTip().endsWith(": " + youga) && t->caption() == "Y3");
    QStringList gemma;
    for (ItemTile* t : change->findChildren<ItemTile*>())
        if (t->caption().startsWith('G')) gemma << t->caption();
    check(gemma == QStringList({"G1", "G2", "G3"}), "Change Hero lists Gemma's trees G1, G2, G3");
    std::set<QRgb> tints;
    for (ItemTile* t : change->findChildren<ItemTile*>()) tints.insert(t->tint().isValid() ? t->tint().rgb() : 0);
    check(!tints.contains(0) && tints.size() > 5, "Change Hero's portraits take their trees' page colours");
    if (const char* shots = std::getenv("TOB_HERO_PAGE_SHOT")) {
        change->show();
        QApplication::processEvents();
        change->grab().save(QDir(shots).filePath("hero_change_hero.png"));
        change->hide();
    }
    change->deleteLater();
    const QLabel* name = nullptr;
    for (QLabel* l : page.findChildren<QLabel*>()) name = l->text() == youga ? l : name;
    check(page.treeTitle("The_Ultimate_One") == youga && page.treeTitle("No_Such_Tree") == "No Such Tree" && tile && name,
          "the Hero page shows a tree's shorthand (alone under Change Hero's portraits, before the page's tree name)");
}

// The Ultimate One's tree on the Hero page: unpicking a trait takes off the ones that hang on it and picking them again
// gives the same build; then the revival's fourth trait, and the trees' shorthands.
void checkTraitBranches(HeroEditor& page, nlohmann::json& youga, const tob::GameData& game, const CraftData& data) {
    const nlohmann::json nodes = youga["traits"]["nodes"];
    page.clickTrait("I Meet the Selves");
    bool hanging = false;
    for (const auto& n : youga["traits"]["nodes"]) hanging = hanging || n.value("name", "") == "I Need Not Lift a Finger";
    const bool locked = page.boardTraits().contains("I Need Not Lift a Finger|locked");
    page.clickTrait("I Meet the Selves");
    page.clickTrait("I Am the Measure of All Time");
    page.clickTrait("I Need Not Lift a Finger");
    check(!hanging && locked && youga["traits"]["nodes"] == nodes, "a tree trait's branch comes off with it and goes back on");
    checkFourthTrait(game, data, youga, nodes.size());
    checkYougaSlotSkills(game, youga);
    checkOneMemorySlotOpen(page);
    checkHeroShorthand(page, game.traits, data.crafting);
}

// Two wands of the same name tell themselves apart, and one item is never worn in both hands.
void checkSameNamedItems(const CraftData& data, const nlohmann::json& myth) {
    {
        nlohmann::json twins = myth;
        GearEditor twinTab(data);
        twinTab.setBuild(&twins);
        long long mainId = 0;
        for (const auto& [slot, id] : twins["equipped"].items())
            if (slot == "Main Hand") mainId = id.get<long long>();
        nlohmann::json copy;
        for (const auto& it : twins["inventory"])
            if (it.value("id", 0LL) == mainId) copy = it;
        copy["id"] = 900;
        copy.erase("craft");
        copy["lines"].back() = "+31% Minion Cast Speed";   // differs only in its last line
        twins["inventory"].push_back(copy);
        twins["equipped"]["Off Hand"] = mainId;            // a build file wearing one wand in both hands
        twinTab.setBuild(&twins);
        int wornTimes = 0;
        for (const auto& [slot, id] : twins["equipped"].items()) wornTimes += id.get<long long>() == mainId;
        const QStringList off = twinTab.slotChoices("Off Hand"), inv = twinTab.inventoryLabels();
        std::printf("    Off Hand choices: %s\n    inventory: %s\n", qPrintable(off.join(" / ")), qPrintable(inv.join(" / ")));
        // Myth owns two of these wands already (#1 main hand, #2 off hand); the copy is #3.
        const bool numbered = inv.join("\n").contains("Headless Cleric Wand #1 (") && inv.join("\n").contains("Headless Cleric Wand #2 (") &&
                              inv.join("\n").contains("Headless Cleric Wand #3 (+31% Minion Cast Speed)");
        const bool mainOffered = std::any_of(off.begin(), off.end(), [](const QString& c) { return c.startsWith("Headless Cleric Wand #1"); });
        check(wornTimes == 1 && numbered && !mainOffered && off.join("\n").contains("Headless Cleric Wand #3"),
              "same-named items are numbered with a line of their own, and an item is worn in one slot only");
    }
}

// The Crafter's DPS strip (owner, 2026-11-21): editing a worn item shows the build's DPS with it as edited against the
// build as it is; emptying a damage affix lowers it. A Crafter opened with no build shows no strip.
void checkCrafterDps(const tob::GameData& game, const CraftData& data, nlohmann::json mia) {
    GearEditor gearTab(data);
    gearTab.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
    gearTab.setBuild(&mia);
    const nlohmann::json* wand = nullptr;
    for (const auto& it : mia["inventory"])
        if (it.value("id", 0LL) == 12) wand = &it;   // Headless Cleric Wand, worn in the main hand
    CraftDialog alone(data, "Main Hand", *wand);
    CraftDialog dialog(data, "Main Hand", *wand);
    gearTab.previewDps(dialog, 12, *wand);
    const auto settle = [&dialog] {
        QElapsedTimer t;
        t.start();
        do {
            QApplication::processEvents(QEventLoop::AllEvents, 20);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        } while (dialog.dpsShown().pending && t.elapsed() < 30000);
        return dialog.dpsShown();
    };
    const CraftDialog::DpsShown before = settle();
    const double dps = tob::buildDps(game, mia);
    int elemental = -1;
    for (int s = 0; s < 6; ++s)
        if (dialog.slotText(s).contains("Elemental Damage")) elemental = s;
    if (elemental >= 0) dialog.setAffix(elemental, 0);
    const CraftDialog::DpsShown after = settle();
    std::printf("    Crafter DPS: %s\n      after emptying slot %d: %s\n", qPrintable(before.text), elemental, qPrintable(after.text));
    check(!alone.dpsShown().visible && before.visible && !before.pending && std::abs(before.base - dps) <= dps * 1e-9 &&
              std::abs(before.now - dps) <= dps * 1e-9 && before.text.contains("no change") &&
              before.text.contains("Main Hand") && before.text.contains("Before these changes"),
          "the Crafter shows the build's DPS with the item as worn (none without a build)");
    check(elemental >= 0 && !after.pending && after.now < after.base * 0.999 && std::abs(after.base - dps) <= dps * 1e-9 &&
              after.text.contains(QString::fromUtf8("−")),
          "emptying a damage affix in the Crafter lowers the DPS it shows");
    if (const char* shot = env("TOB_CRAFT_DPS_SHOT")) {
        dialog.resize(1280, 860);
        dialog.show();
        for (int k = 0; k < 5; ++k) QApplication::processEvents();
        dialog.grab().save(shot);
    }
}

// Waits (at most 30 s) until the strip has worked out its figures.
DpsStrip::Shown settleStrip(const std::function<DpsStrip::Shown()>& shown) {
    QElapsedTimer t;
    t.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (shown().pending && t.elapsed() < 30000);
    return shown();
}

// Memory Enhancing's DPS strip (owner, 2026-11-22): the window weighs the memory as edited against the build as it was
// when the window opened; swapping one of Mia's Progress memory's random affixes changes it.
void checkHeroMemoryDps(const tob::GameData& game, const CraftData& data, nlohmann::json mia) {
    HeroEditor page(game.traits, data.crafting);
    page.setBuild(&mia);
    check(page.enhancingDps(2)->shown().visible == false, "Memory Enhancing shows no DPS strip without a DPS function");
    page.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
    const double dps = tob::buildDps(game, mia);
    QDialog* enhance = page.enhancingDialog(2);   // Progress
    enhance->show();
    DpsStrip* strip = page.enhancingDps(2);
    const DpsStrip::Shown before = settleStrip([strip] { return strip->shown(); });
    page.selectAffix(2, 2);   // the first random affix: +104% Spell Critical Strike Rating
    QString other;
    for (const QString& a : page.possibleAffixes(2))
        if (other.isEmpty() && a.contains("Max Life")) other = QString(a).replace("X", "#");
    page.reconstruct(2, other);
    const DpsStrip::Shown after = settleStrip([strip] { return strip->shown(); });
    std::printf("    Memory Enhancing DPS: %s\n      with %s: %s\n", qPrintable(before.text), qPrintable(other), qPrintable(after.text));
    check(before.visible && !before.pending && std::abs(before.base - dps) <= dps * 1e-9 &&
              std::abs(before.now - dps) <= dps * 1e-9 && before.text.contains("no change") &&
              before.text.contains("Before these changes"),
          "Memory Enhancing shows the build's DPS with the memory as worn");
    check(!other.isEmpty() && !after.pending && after.now < after.base * 0.999 && std::abs(after.base - dps) <= dps * 1e-9 &&
              std::abs(after.now - tob::buildDps(game, mia)) <= after.now * 1e-9,
          "swapping a memory's crit affix for Max Life lowers the DPS Memory Enhancing shows");
    if (const char* shot = env("TOB_HERO_DPS_SHOT")) {
        QApplication::processEvents();
        enhance->grab().save(shot);
    }
    enhance->hide();
}

// Slate crafting's DPS strip (owner, 2026-11-22): clearing a Goddess of Knowledge slate's +1 Spell Skill Level node
// lowers the DPS it shows, against the board as it was when the window opened.
void checkSlateDps(const tob::GameData& game, const CraftData& data, nlohmann::json mia) {
    SlateEditor editor(data.slates);
    editor.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
    editor.setBuild(&mia);
    const double dps = tob::buildDps(game, mia);
    editor.selectSlateForTest(4);   // Goddess of Knowledge's Divinity (L), on the board
    editor.openCrafter();
    DpsStrip* strip = editor.crafterDpsForTest();
    const DpsStrip::Shown before = settleStrip([strip] { return strip->shown(); });
    int level = -1;
    const QStringList nodes = editor.craftSlotsForTest();
    for (int k = 0; k < nodes.size(); ++k)
        if (level < 0 && nodes[k].endsWith("+1 Spell Skill Level")) level = k;
    if (level >= 0) {
        editor.craftSelectForTest(level);
        editor.craftRemoveForTest();
    }
    const DpsStrip::Shown after = settleStrip([strip] { return strip->shown(); });
    std::printf("    Slate crafting DPS: %s\n      without its +1 Spell Skill Level: %s\n", qPrintable(before.text),
                qPrintable(after.text));
    check(before.visible && !before.pending && std::abs(before.base - dps) <= dps * 1e-9 &&
              std::abs(before.now - dps) <= dps * 1e-9 && before.text.contains("no change"),
          "slate crafting shows the build's DPS with the slate as placed");
    check(level >= 0 && !after.pending && after.now < after.base * 0.999 && std::abs(after.base - dps) <= dps * 1e-9 &&
              after.text.contains(QString::fromUtf8("−")),
          "clearing a slate's +1 Spell Skill Level lowers the DPS slate crafting shows");
    if (const char* shot = env("TOB_SLATE_DPS_SHOT")) {
        QApplication::processEvents();
        editor.crafterForTest()->grab().save(shot);
    }
    editor.crafterForTest()->hide();
}

// The editors' DPS strips: the Crafter, Memory Enhancing and slate crafting.
void checkDpsStrips(const tob::GameData& game, const CraftData& data, const nlohmann::json& mia) {
    checkCrafterDps(game, data, mia);
    checkHeroMemoryDps(game, data, mia);
    checkSlateDps(game, data, mia);
}

// Batch delete in the Gear tab's inventory (owner, 2026-11-22): a plain click selects, Ctrl-click adds (with the item
// already selected), Shift-click adds a run; worn items are never picked; one Delete is one change.
void checkGearBatchDelete(const CraftData& data, nlohmann::json mia) {
    GearEditor tab(data);
    tab.setBuild(&mia);
    int changes = 0;
    QObject::connect(&tab, &GearEditor::changed, [&changes] { ++changes; });
    std::vector<long long> bag, worn;   // the grid's order is the inventory's, worn items left out
    for (const auto& it : mia["inventory"]) {
        const long long id = it.value("id", 0LL);
        bool isWorn = false;
        for (const auto& [slot, wornId] : mia["equipped"].items()) isWorn = isWorn || wornId.get<long long>() == id;
        (isWorn ? worn : bag).push_back(id);
    }
    InventoryPicker* picker = tab.pickerForTest();
    if (bag.size() < 6 || worn.empty()) {
        check(false, "Mia_Sage_2 has 6 items in its inventory and some worn (batch delete fixture)");
        return;
    }
    tab.clickTileForTest(bag[0], Qt::NoModifier);
    check(picker->picked().empty(), "a plain click in the inventory picks nothing");
    tab.clickTileForTest(bag[2], Qt::ControlModifier);
    check(picker->picked() == std::vector<long long>{bag[0], bag[2]}, "Ctrl-click picks an item along with the selected one");
    tab.clickTileForTest(bag[5], Qt::ShiftModifier);
    check(picker->picked() == std::vector<long long>{bag[0], bag[2], bag[3], bag[4], bag[5]},
          "Shift-click picks the run from the last Ctrl-clicked item");
    tab.clickTileForTest(bag[3], Qt::ControlModifier);
    tab.clickTileForTest(worn[0], Qt::ControlModifier);
    check(picker->picked() == std::vector<long long>{bag[0], bag[2], bag[4], bag[5]},
          "Ctrl-click unpicks a picked item; worn items cannot be picked");
    if (const char* shot = env("TOB_BATCH_GEAR_SHOT")) {
        tab.resize(1280, 820);
        tab.show();
        QApplication::processEvents();
        tab.grab().save(shot);
        tab.hide();
    }
    const nlohmann::json equipped = mia["equipped"], items = mia["items"];
    const std::size_t before = mia["inventory"].size();
    check(tab.deletePicked(false) == 4 && changes == 1 && mia["inventory"].size() == before - 4 && picker->picked().empty(),
          "Delete takes the 4 picked items out of the inventory in one change");
    bool gone = true;
    for (const auto& it : mia["inventory"])
        for (long long id : {bag[0], bag[2], bag[4], bag[5]}) gone = gone && it.value("id", 0LL) != id;
    check(gone && mia["equipped"] == equipped && mia["items"] == items && tab.inventoryShown() == static_cast<int>(bag.size()) - 4,
          "batch delete leaves the worn items, their slots and the engine's items as they were");

    // Select mode: a plain click ticks; Select all ticks what the search shows; Clear unticks.
    picker->setSelectMode(true);
    tab.clickTileForTest(bag[1], Qt::NoModifier);
    check(picker->picked() == std::vector<long long>{bag[1]}, "in select mode a plain click picks");
    picker->selectAll();
    check(static_cast<int>(picker->picked().size()) == tab.inventoryShown(), "Select all picks every item the inventory shows");
    tab.searchInventory("no item is called this");
    check(picker->picked().empty() && tab.deletePicked(false) == 0 && changes == 1,
          "items the search hides are unpicked, so Delete never removes an item not shown");
    tab.searchInventory({});
    picker->selectAll();
    picker->clear();
    check(picker->picked().empty(), "Clear unpicks every item");
}

// Batch delete in the Slate Inventory: slates on the board are not in it, so never picked or deleted.
// Prairie copying a Nether King's per-slate Brand: the copy counts the slates touching the Nether King, not the
// Prairie's (owner, tested in game 2026-12-04, Banishment; reported by a player: +1% Max Elemental Resistance per
// adjacent Divinity Slate gave +6%, +3 its own and +3 the copy), and the card shows it as one red node, not two.
void checkSparksCopiesNetherKing(const CraftData& data) {
    const std::string perSlate = "When Banishment is active, for every 1 adjacent Divinity Slate, gains: | +1% Max Elemental Resistance";
    // Banishment's cells (3,5), (4,4), (5,3); Offspring 2 holds the Brand.
    const nlohmann::json king = {{"name", "Nether King"}, {"kind", "netherking"}, {"slate", "Nether King's Divinity"},
                                 {"shape", "Nether King"}, {"divinity", "Banishment"}, {"rotation", 0}, {"cell", {3, 5}},
                                 {"fixed", nlohmann::json::array()}, {"branded", {"+9% damage", "+9% damage", perSlate}}};
    auto one = [](int col, int row) {
        return nlohmann::json{{"name", "Neighbour"}, {"kind", "custom"}, {"shape", "1x1"}, {"rotation", 0},
                              {"cell", {col, row}}, {"lines", {"+1% damage"}}};
    };
    nlohmann::json build = {{"slates", {king, one(3, 4), one(2, 5)}}};
    build["slates"].push_back({{"name", "Prairie"}, {"kind", "sparks"}, {"slate", "When Sparks Set the Prairie Ablaze"},
                               {"side", "All"}, {"shape", "1x1"}, {"rotation", 0}, {"cell", {5, 2}}});   // above (5,3)
    SlateEditor editor(data.slates);
    editor.setBuild(&build);
    const auto& slates = build["slates"];
    const nlohmann::json expanded = {"When Banishment is active, for every 1 adjacent Divinity Slate, gains:",
                                     "+3% Max Elemental Resistance"};
    const auto own = slates[0].value("lines", nlohmann::json::array());
    check(std::find(own.begin(), own.end(), "+3% Max Elemental Resistance") != own.end(),
          "Banishment: +1% Max Elemental Resistance for each of its 3 touching slates");
    check(slates[3].value("lines", nlohmann::json()) == expanded,
          "Prairie's copy of a per-slate Brand counts the Nether King's touching slates (+3%, not +1%)");
    const ItemCard card = editor.slateCard(3);
    int rows = 0;
    bool red = false;
    for (const ItemCard::Row& r : card.rows)
        if (r.text.contains("Max Elemental Resistance")) {
            ++rows;
            red = r.marker == QColor("#e8443a") && r.text.contains("adjacent Divinity Slate, gains:");
        }
    check(rows == 1 && red, "Prairie's card shows the copied Nether King Brand as one red node");

    // A Brand for another Divinity is off on the Nether King, and so is its copy.
    build["slates"][0]["branded"][2] = "When Judgment is active, for every 1 Divinity Slate along the connecting line, gain: | +3% Aura Effect";
    editor.setBuild(&build);
    check(slates[3].value("lines", nlohmann::json::array()).empty() &&
              slates[3].value("inactive_lines", nlohmann::json::array()).size() == 2,
          "a copied \"When Judgment is active\" Brand is off on a Banishment board");
}

// A per-slate Nether King Brand on the cards: its own value with the count in brackets, "+1% Max Elemental
// Resistance (3)", never the total "+3%" (owner, 2026-12-05), on the Nether King's card, its Offspring's and the
// Prairie copying it; the lines the engine reads keep the total.
void checkPerSlateCount(const CraftData& data) {
    const nlohmann::json king = {{"name", "Nether King"}, {"kind", "netherking"}, {"slate", "Nether King's Divinity"},
                                 {"shape", "Nether King"}, {"divinity", "Banishment"}, {"rotation", 0}, {"cell", {3, 5}},
                                 {"fixed", nlohmann::json::array()},
                                 {"branded", {"+9% damage", "+9% damage",
                                              "When Banishment is active, for every 1 adjacent Divinity Slate, gains: | "
                                              "+1% Max Elemental Resistance"}}};
    auto one = [](int col, int row) {
        return nlohmann::json{{"name", "Neighbour"}, {"kind", "custom"}, {"shape", "1x1"}, {"rotation", 0},
                              {"cell", {col, row}}, {"lines", {"+1% damage"}}};
    };
    nlohmann::json build = {{"slates", {king, one(3, 4), one(2, 5)}}};
    build["slates"].push_back({{"name", "Prairie"}, {"kind", "sparks"}, {"slate", "When Sparks Set the Prairie Ablaze"},
                               {"side", "All"}, {"shape", "1x1"}, {"rotation", 0}, {"cell", {5, 2}}});
    SlateEditor editor(data.slates);
    editor.setBuild(&build);
    auto reads = [](const ItemCard& card) {
        bool counted = false, total = false;
        for (const ItemCard::Row& r : card.rows) {
            counted = counted || r.text.contains("gains:\n+1% Max Elemental Resistance (3)");
            total = total || r.text.contains("+3% Max Elemental Resistance");
        }
        return counted && !total;
    };
    const auto lines = build["slates"][3].value("lines", nlohmann::json::array());
    check(std::find(lines.begin(), lines.end(), "+3% Max Elemental Resistance") != lines.end(),
          "the engine still reads a per-slate Brand's total (+3%)");
    check(reads(editor.slateCard(3)), "Prairie's card: a copied per-slate Brand reads \"+1% ... (3)\", not +3%");
    check(reads(editor.slateCard(0)), "the Nether King's card: its per-slate Brand reads \"+1% ... (3)\"");
    check(reads(editor.slateCard(0, {5, 3})), "the Offspring's card: its per-slate Brand reads \"+1% ... (3)\"");
}

void checkSlateBatchDelete(const CraftData& data) {
    nlohmann::json build = {{"slates", nlohmann::json::array()}};
    SlateEditor tab(data.slates);
    tab.setBuild(&build);
    for (const char* god : {"Goddess of Knowledge", "God of War", "God of Might", "Goddess of Hunting", "Goddess of Deception"})
        tab.addSlate(tab.newSlate("god", god, "L"));
    tab.placeSlate(0, {2, 2}, std::pair{0, 0});
    int changes = 0;
    QObject::connect(&tab, &SlateEditor::changed, [&changes] { ++changes; });
    InventoryPicker* picker = tab.pickerForTest();
    tab.clickTileForTest(1, Qt::NoModifier);
    tab.clickTileForTest(3, Qt::ShiftModifier);
    tab.clickTileForTest(0, Qt::ControlModifier);   // on the board: not in the inventory
    check(picker->picked() == std::vector<long long>{2, 3, 4}, "Shift-click picks a run of slates in the Slate Inventory");
    if (const char* shot = env("TOB_BATCH_SLATE_SHOT")) {
        tab.resize(1280, 820);
        tab.show();
        QApplication::processEvents();
        tab.grab().save(shot);
        tab.hide();
    }
    const std::string placed = build["slates"][0].value("name", ""), last = build["slates"][4].value("name", "");
    check(tab.deletePicked(false) == 3 && changes == 1 && build["slates"].size() == 2 &&
              build["slates"][0].value("name", "") == placed && build["slates"][0].contains("cell") &&
              build["slates"][1].value("name", "") == last && tab.inventoryForTest() == QStringList{QString::fromStdString(last)},
          "Delete takes the 3 picked slates out in one change; the slate on the board stays");
    picker->setSelectMode(true);
    picker->selectAll();
    check(picker->picked() == std::vector<long long>{2} && tab.deletePicked(false) == 1 && build["slates"].size() == 1 &&
              build["slates"][0].contains("cell"),
          "Select all in select mode picks the inventory's slates only");
}

// Build Loadouts (owner, 2026-11-22): the bar's drop-down and Edit Loadouts, with the build going through the editors
// as the window's does after each switch (they must keep the slates' and prisms' uids), and the DPS off the UI thread.
void checkLoadoutBar(const tob::GameData& game, const CraftData& data, const nlohmann::json& mia) {
    nlohmann::json build = mia;
    GearEditor gear(data);
    SlateEditor slates(data.slates);
    TalentEditor talents(game.boards, data.prisms);
    HeroEditor hero(game.traits, data.crafting);
    PactEditor pacts(data.pactspirits, data.fates);
    auto load = [&] {
        hero.setBuild(&build);
        talents.setBuild(&build);
        slates.setBuild(&build);
        pacts.setBuild(&build);
        gear.setBuild(&build);
    };
    load();
    const nlohmann::json loaded = build;   // as the editors leave it
    const double dps = tob::buildDps(game, loaded);
    LoadoutBar bar;
    bar.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
    int steps = 0;
    QObject::connect(&bar, &LoadoutBar::wantsBuild, [&] { bar.setBuild(build); });
    QObject::connect(&bar, &LoadoutBar::changeRequested, [&](const nlohmann::json& b) {
        build = b;
        load();
        bar.setBuild(build);
        ++steps;
    });
    bar.setBuild(build);
    bar.waitForDps();
    QComboBox* picker = bar.picker();
    check(picker->count() == 3 && picker->itemText(0).startsWith("Default  -  ") && picker->itemText(2) == "Edit Loadouts..." &&
              bar.dps()[0] && std::abs(*bar.dps()[0] - dps) <= dps * 1e-9,
          "a build without loadouts shows Default with its Full DPS, then Edit Loadouts...");

    bar.addNew(false);   // an empty one: nothing worn, the slates in the inventory
    int onBoard = 0;
    for (const auto& s : build["slates"]) onBoard += s.contains("cell");
    check(steps == 1 && bar.count() == 2 && bar.active() == 1 && build["equipped"].empty() && onBoard == 0 &&
              build["inventory"].size() == loaded["inventory"].size() && build["slates"].size() == loaded["slates"].size(),
          "New Empty wears nothing and keeps every item and slate in the inventories");
    bar.switchTo(0);
    bool placed = true;
    for (std::size_t i = 0; i < loaded["slates"].size(); ++i)
        for (const char* key : {"cell", "rotation", "flip"})
            placed = placed && loaded["slates"][i].value(key, nlohmann::json()) == build["slates"][i].value(key, nlohmann::json());
    nlohmann::json pages = build["talents"];   // the prism and Inverse Image are back, with the uid they were given
    for (auto& page : pages)
        for (const char* key : {"prism", "inverse"})
            if (page.contains(key)) page[key].erase("uid");
    check(build["equipped"] == loaded["equipped"] && build["items"] == loaded["items"] && placed &&
              build["pactspirits"] == loaded["pactspirits"] && pages == loaded["talents"],
          "switching back through the editors wears and places everything as before");
    bar.addNew(true);   // Default, Loadout, Default copy*
    bar.waitForDps();
    const auto all = bar.dps();
    check(bar.count() == 3 && all.size() == 3 && all[0] && all[1] && all[2] && std::abs(*all[0] - dps) <= dps * 1e-9 &&
              *all[1] == 0.0 && std::abs(*all[2] - dps) <= dps * 1e-9,
          "each loadout's Full DPS is worked out (a copy's is the build's, an empty one's 0)");
    check(std::abs(tob::buildDps(game, build) - dps) <= dps * 1e-9, "the copy's DPS as the window works it out");

    LoadoutDialog* dialog = nullptr;
    emit picker->activated(picker->count() - 1);   // Edit Loadouts...
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* d = qobject_cast<LoadoutDialog*>(w); d && d->isVisible()) dialog = d;
    QTableWidget* table = dialog ? dialog->table() : nullptr;
    check(dialog && table->rowCount() == 3 && bar.active() == 2 && picker->currentIndex() == 2,
          "Edit Loadouts... opens the loadouts window and leaves the drop-down on the active one");
    if (table) {
        std::printf("    Edit Loadouts:\n");
        for (int r = 0; r < table->rowCount(); ++r)
            std::printf("      %s | %s | %s | %s\n", qPrintable(table->item(r, 0)->text()), qPrintable(table->item(r, 1)->text()),
                        qPrintable(table->item(r, 2)->text()), qPrintable(table->item(r, 3)->text()));
        check(table->item(2, 2)->text() == "active" && table->item(0, 3)->text() == "the same" &&
                  table->item(1, 2)->text().startsWith("-100.00%") && table->item(1, 3)->text().contains("gear") &&
                  table->item(1, 3)->text().contains("slates"),
              "Edit Loadouts shows each one's DPS change against the active one and what differs");
        table->item(1, 0)->setText("Bare");   // renamed in its cell
        check(tob::loadoutNames(build)[1] == "Bare" && table->item(1, 0)->text() == "Bare", "renaming a loadout in its cell");
        if (const char* shot = env("TOB_LOADOUT_SHOT")) {
            QApplication::processEvents();
            dialog->grab().save(shot);
        }
    }
    bar.move(2, 0);   // Default copy*, Default, Bare
    check(tob::loadoutNames(build) == std::vector<std::string>{"Default copy", "Default", "Bare"} && bar.active() == 0,
          "moving a loadout keeps the active one active");
    bar.cycle(-1);
    check(bar.active() == 2, "the previous loadout from the first is the last");
    bar.remove(2);   // the active one: the one before it becomes active
    check(bar.count() == 2 && bar.active() == 1 && build["inventory"].size() == loaded["inventory"].size() &&
              build["slates"].size() == loaded["slates"].size() && build["equipped"] == loaded["equipped"],
          "deleting a loadout keeps every item and slate");
    if (dialog) dialog->hide();
}

// The Slate Inventory's hover DPS (owner, 2026-11-22): an inventory slate's own lines added to the build as it is,
// worked out off the window's thread and shown in its card; where it may go on the board is not counted, so a
// copying slate has none. Mia_Sage_2's last Fallen Starlight, alone in an otherwise empty board's inventory, must
// read as it does placed alone on the board (nothing there to copy or boost it).
void checkSlateInventoryDps(const tob::GameData& game, const CraftData& data, const nlohmann::json& mia) {
    nlohmann::json build = mia, starlight = mia["slates"][7];
    for (const char* key : {"cell", "unsettled", "effective_lines", "core_talent_effect", "status", "inactive_lines"})
        starlight.erase(key);
    build["slates"] = nlohmann::json::array({starlight});
    SlateEditor tab(data.slates);
    tab.setDpsFunction([&game](const nlohmann::json& b) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return tob::buildDps(game, b);
    });
    tab.setBuild(&build);
    tab.addSlate(tab.newSlate("Sparks of Moth Fire"));
    nlohmann::json placed = build;
    SlateEditor placer(data.slates);
    placer.setBuild(&placed);
    bool counts = false;
    for (int r = 0; r < 6 && !counts; ++r)
        for (int c = 0; c < 6 && !counts; ++c) counts = placer.placeSlate(0, {c, r});
    const double expected = tob::buildDps(game, placed) / tob::buildDps(game, build) - 1.0;

    QElapsedTimer clock;
    clock.start();
    const std::optional<QString> first = tab.inventoryDpsNote(0);
    const qint64 askMs = clock.elapsed();
    std::optional<QString> note = first;
    while (note && note->contains("Working out") && clock.elapsed() < 30000) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        note = tab.inventoryDpsNote(0);
    }
    std::printf("    Inventory slate hover: %s\n", note ? qPrintable(*note) : "(none)");
    check(first && first->contains("Working out") && askMs < 250, "an inventory slate's hover DPS is worked out in the background");
    check(counts && note && note->contains("Adding its lines to the build") && note->contains(dpsPercent(expected)) &&
              std::abs(expected) > 1e-6,
          "an inventory slate's hover shows what its own lines add, as placed alone on the board");
    const std::optional<QString> sparks = tab.inventoryDpsNote(1);
    check(sparks && sparks->contains("No lines of its own") && !sparks->contains("Adding"),
          "a copying slate in the inventory has no lines of its own to count");

    // The card: hovering the tile shows the line in it once worked out.
    tab.resize(1280, 820);
    tab.show();
    QApplication::processEvents();
    std::vector<ItemTile*> tiles;
    for (ItemTile* t : tab.findChildren<ItemTile*>())
        if (t->isVisible()) tiles.push_back(t);
    if (!tiles.empty()) emit tiles.front()->hovered();
    auto cardText = [&tab] {
        QString text;
        if (auto* popup = tab.findChild<ItemCardPopup*>(); popup && popup->isVisible())
            for (QLabel* l : popup->findChildren<QLabel*>()) text += l->text() + QChar(0x0a);
        return text;
    };
    check(cardText().contains("Adding its lines to the build"), "the inventory slate's card shows its hover DPS");
    // Batch delete still picks after a hover.
    tab.clickTileForTest(0, Qt::NoModifier);
    tab.clickTileForTest(1, Qt::ShiftModifier);
    check(tab.pickerForTest()->picked() == std::vector<long long>{1, 2}, "Shift-click still picks slates after a hover");
    tab.hide();
    tab.waitForDps();
}

// --- Undo / Redo in the crafting windows (owner, 2026-11-23) ---------------------------------------------------------

// An edit becomes its step once control is back in the event loop.
void settleUndo() {
    for (int k = 0; k < 3; ++k) QApplication::processEvents();
}

// The window's Ctrl+Z, and its Ctrl+Y and Ctrl+Shift+Z, as pressing them (their shortcuts' activated signal).
bool pressUndoKey(QWidget* window, bool redo) {
    for (QShortcut* key : window->findChildren<QShortcut*>()) {
        const QList<QKeySequence> keys = key->keys();
        const bool isUndo = keys.contains(QKeySequence(Qt::CTRL | Qt::Key_Z));
        const bool isRedo = keys.contains(QKeySequence(Qt::CTRL | Qt::Key_Y)) && keys.contains(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z));
        if (key->context() == Qt::WindowShortcut && (redo ? isRedo : isUndo)) {
            emit key->activated();
            return true;
        }
    }
    return false;
}

// The window's Undo and Redo buttons, enabled as its history allows.
bool undoButtonsShow(QWidget* window, bool undo, bool redo) {
    QPushButton *u = nullptr, *r = nullptr;
    for (QPushButton* b : window->findChildren<QPushButton*>()) {
        if (b->text() == "Undo") u = b;
        if (b->text() == "Redo") r = b;
    }
    return u && r && u->isEnabled() == undo && r->isEnabled() == redo;
}

// The Crafter: emptying two affixes is two steps, a slider dragged in one go one more; Ctrl+Z / the button go back
// step by step to the item as opened (the DPS strip back at "no change"), Redo forward again; a new edit after an Undo
// drops the steps undone.
void checkCrafterUndo(const tob::GameData& game, const CraftData& data, nlohmann::json mia) {
    GearEditor gearTab(data);
    gearTab.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
    gearTab.setBuild(&mia);
    const nlohmann::json* wand = nullptr;
    for (const auto& it : mia["inventory"])
        if (it.value("id", 0LL) == 12) wand = &it;   // Headless Cleric Wand, worn in the main hand
    CraftDialog dialog(data, "Main Hand", *wand);
    gearTab.previewDps(dialog, 12, *wand);
    CraftUndo* undo = dialog.undoHistory();
    const nlohmann::json opened = dialog.item();
    const auto slotTexts = [&dialog] {
        QStringList out;
        for (int s = 0; s < 6; ++s) out << dialog.slotText(s);
        return out;
    };
    const QStringList openedSlots = slotTexts();
    std::vector<int> filled;
    for (int s = 0; s < 6; ++s)
        if (dialog.slotText(s) != "Empty affix") filled.push_back(s);
    check(undo && undo->steps() == 0 && !undo->canUndo() && undoButtonsShow(&dialog, false, false),
          "the Crafter opens with nothing to undo");
    if (!undo || filled.size() < 2) {
        check(false, "the Crafter's wand has two affixes to empty");
        return;
    }
    dialog.setAffix(filled[0], 0);
    settleUndo();
    const nlohmann::json one = dialog.item();
    dialog.setAffix(filled[1], 0);
    settleUndo();
    const nlohmann::json two = dialog.item();
    check(undo->steps() == 2 && one != opened && two != one && undoButtonsShow(&dialog, true, false),
          "each emptied affix in the Crafter is one Undo step");
    // A slider moved through several values before the window gets control back: one step.
    QSlider* slider = nullptr;
    for (RollEditor* roll : dialog.findChildren<RollEditor*>())
        if (!roll->text().isEmpty())
            for (QSlider* sl : roll->findChildren<QSlider*>())
                if (!slider && !sl->isHidden() && sl->maximum() >= 3) slider = sl;
    if (slider) {
        const int start = slider->value();
        for (int k = 1; k <= 3; ++k) slider->setValue((start + k) % (slider->maximum() + 1));
        settleUndo();
    }
    const nlohmann::json rolled = dialog.item();
    check(slider && undo->steps() == 3 && rolled != two, "a roll's slider moved in one go is one Undo step in the Crafter");
    check(pressUndoKey(&dialog, false) && dialog.item() == two, "Ctrl+Z in the Crafter undoes the roll");
    check(undo->undo() && dialog.item() == one && undo->undo() && dialog.item() == opened && slotTexts() == openedSlots &&
              !undo->canUndo() && undoButtonsShow(&dialog, false, true),
          "Undo in the Crafter goes back step by step to the item as opened, each affix in its slot");
    const DpsStrip::Shown back = settleStrip([&dialog] {
        const auto d = dialog.dpsShown();
        return DpsStrip::Shown{d.visible, d.pending, d.base, d.now, d.text};
    });
    check(!back.pending && back.text.contains("no change"), "the Crafter's DPS strip follows Undo back to no change");
    check(pressUndoKey(&dialog, true) && dialog.item() == one && undo->redo() && dialog.item() == two &&
              undoButtonsShow(&dialog, true, true),
          "Ctrl+Y and Redo in the Crafter put the steps back");
    const DpsStrip::Shown redone = settleStrip([&dialog] {
        const auto d = dialog.dpsShown();
        return DpsStrip::Shown{d.visible, d.pending, d.base, d.now, d.text};
    });
    check(!redone.pending && redone.now < redone.base * 0.999, "the Crafter's DPS strip follows Redo");
    undo->undo();
    dialog.setAffix(filled[1], 0);
    settleUndo();
    check(dialog.item() == two && !undo->canRedo() && undo->steps() == 2, "an edit after an Undo in the Crafter drops the steps undone");
}

// Memory Enhancing: swapping an affix is one step; Undo puts the memory back as worn (and its DPS strip at no change),
// Redo the swap; opening the window again starts a new history.
void checkHeroMemoryUndo(const tob::GameData& game, const CraftData& data, nlohmann::json mia) {
    HeroEditor page(game.traits, data.crafting);
    page.setBuild(&mia);
    page.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
    QDialog* enhance = page.enhancingDialog(2);   // Progress
    enhance->show();
    CraftUndo* undo = page.enhancingUndo(2);
    DpsStrip* strip = page.enhancingDps(2);
    settleStrip([strip] { return strip->shown(); });
    const nlohmann::json worn = mia["hero_memories"][2];
    page.selectAffix(2, 2);
    QString other;
    for (const QString& a : page.possibleAffixes(2))
        if (other.isEmpty() && a.contains("Max Life")) other = QString(a).replace("X", "#");
    page.reconstruct(2, other);
    settleUndo();
    const nlohmann::json swapped = mia["hero_memories"][2];
    check(undo && undo->steps() == 1 && swapped != worn && undoButtonsShow(enhance, true, false),
          "a reconstructed affix is one Undo step in Memory Enhancing");
    check(pressUndoKey(enhance, false) && mia["hero_memories"][2] == worn && !undo->canUndo(),
          "Ctrl+Z in Memory Enhancing puts the memory back as worn");
    const DpsStrip::Shown back = settleStrip([strip] { return strip->shown(); });
    check(!back.pending && back.text.contains("no change"), "Memory Enhancing's DPS strip follows Undo back to no change");
    check(pressUndoKey(enhance, true) && mia["hero_memories"][2] == swapped && undoButtonsShow(enhance, true, false),
          "Ctrl+Y in Memory Enhancing redoes the swap");
    const DpsStrip::Shown redone = settleStrip([strip] { return strip->shown(); });
    check(!redone.pending && redone.now < redone.base * 0.999, "Memory Enhancing's DPS strip follows Redo");
    enhance->hide();
    page.enhancingDialog(2)->show();
    check(undo->steps() == 0 && !undo->canUndo(), "Memory Enhancing opened again starts a new history");
    enhance->hide();
}

// Slate crafting: clearing a node is one step; Undo inscribes it again (the board's lines and the DPS strip follow),
// Redo clears it; another slate selected starts a new history.
void checkSlateUndo(const tob::GameData& game, const CraftData& data, nlohmann::json mia) {
    SlateEditor editor(data.slates);
    editor.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
    editor.setBuild(&mia);
    editor.selectSlateForTest(4);   // Goddess of Knowledge's Divinity (L), on the board
    editor.openCrafter();
    QDialog* crafter = editor.crafterForTest();
    CraftUndo* undo = editor.crafterUndoForTest();
    DpsStrip* strip = editor.crafterDpsForTest();
    settleStrip([strip] { return strip->shown(); });
    const QStringList before = editor.craftSlotsForTest();
    const nlohmann::json lines = mia["slates"][4]["lines"];
    int level = -1;
    for (int k = 0; k < before.size(); ++k)
        if (level < 0 && before[k].endsWith("+1 Spell Skill Level")) level = k;
    editor.craftSelectForTest(std::max(0, level));
    settleUndo();
    check(undo && undo->steps() == 0, "selecting a slate's node is no Undo step in slate crafting");
    editor.craftRemoveForTest();
    settleUndo();
    const QStringList cleared = editor.craftSlotsForTest();
    check(level >= 0 && undo && undo->steps() == 1 && cleared != before && undoButtonsShow(crafter, true, false),
          "clearing a slate's node is one Undo step in slate crafting");
    check(pressUndoKey(crafter, false) && editor.craftSlotsForTest() == before && mia["slates"][4]["lines"] == lines,
          "Ctrl+Z in slate crafting inscribes the node again");
    const DpsStrip::Shown back = settleStrip([strip] { return strip->shown(); });
    check(!back.pending && back.text.contains("no change"), "slate crafting's DPS strip follows Undo back to no change");
    check(pressUndoKey(crafter, true) && editor.craftSlotsForTest() == cleared, "Ctrl+Shift+Z in slate crafting clears it again");
    const DpsStrip::Shown redone = settleStrip([strip] { return strip->shown(); });
    check(!redone.pending && redone.now < redone.base * 0.999, "slate crafting's DPS strip follows Redo");
    editor.selectSlateForTest(3);
    check(!undo->canUndo() && !undo->canRedo(), "another slate selected starts slate crafting's history again");
    crafter->hide();
}

void checkCraftUndo(const tob::GameData& game, const CraftData& data, const nlohmann::json& mia) {
    checkCrafterUndo(game, data, mia);
    checkHeroMemoryUndo(game, data, mia);
    checkSlateUndo(game, data, mia);
}

// The editors' checks on Mia_Sage_2: the DPS strips and batch delete.
void checkMiaEditors(const tob::GameData& game, const CraftData& data, const nlohmann::json& mia) {
    checkDpsStrips(game, data, mia);
    checkCraftUndo(game, data, mia);
    checkGearBatchDelete(data, mia);
    checkSlateBatchDelete(data);
    checkSparksCopiesNetherKing(data);
    checkPerSlateCount(data);
    checkSlateInventoryDps(game, data, mia);
    checkLoadoutBar(game, data, mia);
}

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // Headless runs: debug asserts and abort() report on stderr instead of opening a dialog that never closes.
    for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    QApplication app(argc, argv);
    const std::filesystem::path json = std::filesystem::path(argc > 1 ? argv[1] : "data") / "json";
    CraftData data{readJson(json / "gear_types.json"), readJson(json / "vorax.json"), readJson(json / "crafting.json"),
                   readJson(json / "legendaries.json"), readJson(json / "prisms.json"), readJson(json / "slates.json"),
                   readJson(json / "pactspirits.json"), readJson(json / "fates.json"),
                   {{"letters", readJson(json / "followers.json")}, {"mods", readJson(json / "follower_mods.json")}},
                   std::filesystem::exists(json / "item_ids.json") ? readJson(json / "item_ids.json") : nlohmann::json()};
    addExtraTables(data, json);
    if (data.itemIds.is_object()) data.itemIds["heroes"] = readJson(json / "hero_ids_owner.json").value("heroes", nlohmann::json::object());

    // Game pictures (scraper "images", not in git): checked only where they were downloaded (loadPictures).
    const QString dataRoot = QString::fromStdString(json.parent_path().string());
    const QString iconDir = loadPictures(dataRoot);
    checkPicture(!slateImage("", "Goddess of Knowledge", "S", false).isNull() && !slateImage("Pedigree of Gods", "", "", false).isNull(),
                 "god and named slates have their pictures");
    checkPicture(!boardImage("God_of_Might").isNull() && !coreTalentImage("God_of_Might", "Elimination").isNull() &&
                     !talentImage("God_of_Might", 2, 0).isNull(),
                 "talent pages, core talents and talents have their pictures");

    // tob_craft_selftest <data> --resolve <build.json>: writes the lines the editors derive from a build's choices
    // (crafted items, Pactspirit Fates) back into it, for build files written by hand or converted from custom lines.
    if (argc > 3 && std::string(argv[2]) == "--resolve") {
        nlohmann::json build = readJson(argv[3]);
        for (auto& it : build["items"])
            if (it.contains("craft")) {
                CraftDialog dialog(data, QString::fromStdString(it.value("slot", "")), it);
                const nlohmann::json resolved = dialog.item();
                for (const char* key : {"lines", "name", "craft"}) it[key] = resolved[key];
            }
        PactEditor::writeLines(build, data.pactspirits, data.fates);
        FollowerEditor::writeLines(build, data.followers, readJson(json / "skills.json"));
        std::ofstream(argv[3]) << build.dump(1) << '\n';
        std::printf("resolved %s\n", argv[3]);
        return 0;
    }

    // The Youga reference build's editor-made parts (crafted items, Pactspirits with Fates) are exactly what the
    // editors make of their saved choices.
    {
        const nlohmann::json youga = readJson(std::filesystem::path(argc > 1 ? argv[1] : "data") / "builds" / "youga_ultimate_one.json");
        nlohmann::json again = youga;
        bool same = true;
        for (auto& it : again["items"])
            if (it.contains("craft")) {
                CraftDialog dialog(data, QString::fromStdString(it.value("slot", "")), it);
                if (dialog.item()["lines"] != it["lines"]) {
                    same = false;
                    std::printf("    %s differs\n", it.value("slot", "").c_str());
                }
            }
        PactEditor::writeLines(again, data.pactspirits, data.fates);
        FollowerEditor::writeLines(again, data.followers, readJson(json / "skills.json"));
        check(same && again["pactspirits"] == youga["pactspirits"] && again["follower"] == youga["follower"],
              "the Youga build's crafted parts match their editors");
        // Its slate board as the slate editor has it: legal, and loading it changes no slate.
        nlohmann::json board = youga;
        SlateEditor slateTab(data.slates);
        slateTab.setBuild(&board);
        const QStringList slateIssues = SlateEditor::problems(board);
        for (const QString& p : slateIssues) std::printf("    %s\n", qPrintable(p));
        check(slateIssues.isEmpty() && board["slates"] == youga["slates"], "the Youga slate board is legal and unchanged by the editor");
        {   // Settings > Slate animations: on, the board moves between frames; off, it is one still frame
            const bool was = effects::state().slate;   // set here only, not saved: the owner's settings stay as they are
            slateTab.resize(1400, 900);
            auto twoFrames = [&slateTab] {
                const QImage a = slateTab.grab().toImage();
                QThread::msleep(250);
                return a == slateTab.grab().toImage();
            };
            effects::state().slate = true;
            const bool stillOn = twoFrames();
            if (const char* shot = env("TOB_TALENT_SHOT")) slateTab.grab().save(QString(shot).replace(".png", "_slates.png"));
            effects::state().slate = false;
            const bool stillOff = twoFrames();
            effects::state().slate = was;
            check(!stillOn && stillOff, "the slate board animates with Slate animations on and is a still frame with it off");
        }
        // Fallen Starlight (Myth, 2026-11-03): 4 mods, at most 2 of them Legendary Medium or Medium; Micro anywhere.
        {
            nlohmann::json starlit = youga;
            nlohmann::json* fallen = nullptr;
            for (auto& s : starlit["slates"])
                if (s.value("name", "").rfind("Fallen Starlight", 0) == 0) fallen = &s;
            auto starlightIssues = [&starlit] {
                QStringList out;
                for (const QString& p : SlateEditor::problems(starlit))
                    if (p.contains("Fallen Starlight")) out << p;
                return out;
            };
            QStringList tooMany, allMicro;
            if (fallen) {
                nlohmann::json& mods = (*fallen)["mods"];
                const nlohmann::json kept = mods;
                mods.push_back({{"text", "+10% Spell Damage"}, {"kind", "medium"}});
                tooMany = starlightIssues();
                mods = kept;
                for (auto& m : mods)
                    if (m.value("kind", "") == "medium") m["kind"] = "micro";
                allMicro = starlightIssues();
            }
            check(fallen && tooMany.size() == 2 && allMicro.isEmpty(),
                  "Fallen Starlight holds 4 mods, at most 2 Legendary Medium or Medium, the rest Micro");
        }
        if (const char* shot = env("TOB_YOUGA_SLATES")) {
            slateTab.resize(1400, 900);
            slateTab.show();
            for (int k = 0; k < 3; ++k) QApplication::processEvents();
            slateTab.grab().save(shot);
        }
        // Editing a legendary shows only its own lines (Malign Embrace: 4 rolled lines, so 4 Corroded boxes), one at a
        // time on its board.
        for (const auto& it : youga["items"])
            if (it.value("slot", "") == "Helmet") {
                CraftDialog dialog(data, "Helmet", it);
                dialog.show();
                QApplication::processEvents();
                int boxes = 0, shown = 0;
                for (QCheckBox* b : dialog.findChildren<QCheckBox*>()) {
                    boxes += b->text() == "Corroded";
                    shown += b->text() == "Corroded" && b->isVisible();
                }
                std::printf("    Corroded boxes: %d, shown %d\n", boxes, shown);
                check(boxes == 4 && shown == 1, "editing Malign Embrace shows only its own lines");
            }
    }

    // The Myth friend's Youga, mapped to editor choices: its items rebuild to the same lines and its board is legal.
    {
        const nlohmann::json myth = readJson(std::filesystem::path(argc > 1 ? argv[1] : "data") / "builds" / "youga_myth_test.json");
        bool same = true;
        for (const auto& it : myth["items"]) {
            if (!it.contains("craft")) {
                same = false;
                std::printf("    %s has no craft\n", it.value("slot", "").c_str());
                continue;
            }
            CraftDialog dialog(data, QString::fromStdString(it.value("slot", "")), it);
            if (dialog.item()["lines"] != it["lines"]) {
                same = false;
                std::printf("    %s differs\n", it.value("slot", "").c_str());
            }
        }
        check(same, "the Myth build's items are all crafted and match the Crafter");
        // Mia's too, her First Aember gloves included.
        const nlohmann::json mia = readJson(std::filesystem::path(argc > 1 ? argv[1] : "data") / "builds" / "Mia_Sage.json");
        bool miaSame = true;
        for (const auto& it : mia["items"]) {
            if (!it.contains("craft")) continue;
            CraftDialog dialog(data, QString::fromStdString(it.value("slot", "")), it);
            if (dialog.item()["lines"] != it["lines"]) {
                miaSame = false;
                std::printf("    Mia %s differs\n", it.value("slot", "").c_str());
            }
        }
        check(miaSame, "Mia's crafted items, her First Aember gloves included, match the Crafter");
        // Dev: TOB_CRAFT_SHOT=<png> saves the Crafter with her gloves.
        if (const char* shot = env("TOB_CRAFT_SHOT"))
            for (const auto& it : mia["items"])
                if (it.value("slot", "") == "Gloves") {
                    CraftDialog dialog(data, "Gloves", it);
                    dialog.resize(760, 980);
                    dialog.show();
                    for (int k = 0; k < 3; ++k) QApplication::processEvents();
                    dialog.grab().save(shot);
                }
        nlohmann::json board = myth;
        SlateEditor slateTab(data.slates);
        slateTab.setBuild(&board);
        const QStringList slateIssues = SlateEditor::problems(board);
        for (const QString& p : slateIssues) std::printf("    %s\n", qPrintable(p));
        check(slateIssues.isEmpty() && board["slates"] == myth["slates"], "the Myth slate board is legal and unchanged by the editor");
    }

    // Crafted helmet: Max Life prefix at T1 with a chosen roll, upgraded once by Arrogance (T1 -> T0).
    const auto& helmet = data.gearTypes["STR Helmet"];
    long long lifeFamily = 0;
    for (const auto& r : helmet["prefixes"])
        if (r["text"].get<std::string>().find("Max Life") != std::string::npos && r["library"] == "Basic") {
            lifeFamily = r["family"].get<long long>();
            break;
        }
    nlohmann::json crafted = {{"kind", "crafted"}, {"type", "STR Helmet"}, {"base", "Ranger's Broken Mask"}, {"ilvl", 100},
                              {"corrosion", "arrogance"},
                              {"base_affixes", nlohmann::json::array()},
                              {"prefixes", {{{"family", lifeFamily}, {"tier", "1"}, {"upgrade", 1}, {"values", {250}}}}},
                              {"suffixes", nlohmann::json::array()}};
    nlohmann::json item = craft(data, "Helmet", crafted);
    check(hasLine(item, "+1920 Gear Armor"), "base implicit line kept");
    check(hasLine(item, "+250 Max Life"), "Arrogance-upgraded Max Life (T0 range) with the chosen roll");
    check(item["craft"]["prefixes"][0]["upgrade"] == 1, "upgrade saved");

    // Vorax chest with a Ghost Slaughter organ line corroded by Hyperplastic.
    nlohmann::json vorax = {{"kind", "vorax"}, {"type", "Vorax Limb: Chest"}, {"ilvl", 100}, {"corrosion", "hyperplastic"},
                            {"organ", {{"legendary", "Ghost Slaughter"},
                                       {"lines", {{{"text", "Loses Fervor at Low Life"}, {"corroded", true}, {"values", nlohmann::json::array()}}}}}}};
    item = craft(data, "Chest", vorax);
    check(hasLine(item, "Consumes all Fervor Rating when at Low Life. Restores 0.5% Life for every Fervor Rating consumed. Interval: 4s."),
          "corroded organ line uses its counterpart");

    // Ghost Slaughter with Desecration: two lines corroded, implicit kept.
    nlohmann::json legendary = {{"kind", "legendary"}, {"corrosion", "desecration"},
                                {"legendary", {{"name", "Ghost Slaughter"},
                                               {"lines", {{{"corroded", true}, {"values", {400}}},
                                                          {{"corroded", true}, {"values", {40}}},
                                                          {{"corroded", false}, {"values", nlohmann::json::array()}},
                                                          {{"corroded", false}, {"values", {11}}},
                                                          {{"corroded", false}, {"values", nlohmann::json::array()}}}}}}};
    item = craft(data, "Gloves", legendary);
    check(hasLine(item, "+1777 Gear Armor"), "legendary implicit kept");
    check(hasLine(item, "+400 Max Life"), "corroded Max Life with roll");
    check(hasLine(item, "+40% Skill Area"), "corroded line's added stat is its own line");
    check(hasLine(item, "Consumes 11% of current Life and Energy Shield per second while Fervor is active"), "uncorroded roll");

    // Made from First Aember (Mia's Israfel's Laws): two Aember Bases, three lines upgraded, and no implicit (owner:
    // lost only when a Mutation added Aember Bases).
    auto israfel = [](const nlohmann::json& aember) {
        return nlohmann::json{{"kind", "legendary"}, {"corrosion", "aember"},
                              {"legendary", {{"name", "Israfel's Laws"}, {"aember", aember},
                                             {"lines", {{{"corroded", true}, {"values", {492}}},
                                                        {{"corroded", false}, {"values", {20}}},
                                                        {{"corroded", true}, {"values", {18}}},
                                                        {{"corroded", true}, {"values", nlohmann::json::array()}}}}}}};
    };
    item = craft(data, "Gloves", israfel({{{"text", "+(15–20)% chance to Mark the target on hit"}, {"values", {20}}},
                                          {{"text", "+1 to Max Tenacity Blessing Stacks"}, {"values", nlohmann::json::array()}}}));
    std::vector<std::string> mia = {"+492 gear Energy Shield", "+20% Blessing Duration",
                                    "+18% additional Cold Damage for every stack of Focus Blessing",
                                    "+4% Critical Strike Damage per stack of Focus Blessing owned",
                                    "+20% chance to Mark the target on hit", "+1 to Max Tenacity Blessing Stacks"};
    check(item["lines"] == nlohmann::json(mia) && item["craft"].value("corrosion", "") == "aember" &&
              item["craft"]["legendary"]["aember"].size() == 2,
          "First Aember: Mia's gloves, two Aember Bases and three upgraded lines, no implicit");
    item = craft(data, "Gloves", israfel(nlohmann::json::array()));
    check(hasLine(item, "+120 gear Energy Shield"), "First Aember without Aember Bases keeps the implicit");
    nlohmann::json grasp = israfel(nlohmann::json::array());
    grasp["legendary"] = {{"name", "Grasp of Truth"}, {"lines", nlohmann::json::array()}};
    item = craft(data, "Gloves", grasp);
    check(item["craft"].value("corrosion", "") == "none", "only a Matchless Legendary Glove can be made from First Aember");

    // An old build file moves its items into the inventory, still worn, with the same DPS.
    const std::filesystem::path dataDir = std::filesystem::path(argc > 1 ? argv[1] : "data");
    const tob::GameData game = tob::GameData::load(dataDir.string());
    nlohmann::json build = readJson(dataDir / "builds" / "youga_ultimate_one.json");
    const double before = tob::calculateMainSkillDps(tob::loadBuild(game, build)).dps;
    GearEditor gear(data);
    gear.setBuild(&build);
    const double after = tob::calculateMainSkillDps(tob::loadBuild(game, build)).dps;
    std::cout << "Youga DPS before " << before << ", after inventory migration " << after << "\n";
    check(build["inventory"].size() == build["items"].size(), "every item is in the inventory and worn");

    // Upgrades tab on the Myth build: stat weights and part worth fill in, best first.
    {
        const nlohmann::json myth = readJson(dataDir / "builds" / "youga_myth_test.json");
        UpgradesPage page(game);
        page.setBuild(&myth);
        page.calculate();
        if (const char* shot = env("TOB_UPGRADES_SHOT")) {
            page.resize(520, 900);
            page.show();
            for (int k = 0; k < 3; ++k) QApplication::processEvents();
            page.grab().save(shot);
        }
        const QStringList weights = page.weightRows(), parts = page.partRows();
        std::printf("    top weight: %s\n    top part: %s\n", qPrintable(weights.value(0)), qPrintable(parts.value(0)));
        bool witch = false;
        for (const QString& p : parts) witch = witch || (p.startsWith("Witch of the Night | Pactspirit") && p.endsWith("x1.635"));
        check(!weights.isEmpty() && weights.size() == static_cast<qsizetype>(tob::defaultUpgradeLines().size()) && witch,
              "the Upgrades tab weighs the default lines and each part (Witch of the Night x1.635)");

        // Gear tooltips: a worn item shows the DPS without it; a spare copy shows the change in each slot it fits.
        nlohmann::json gearBuild = myth;
        GearEditor gearTab(data);
        gearTab.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
        gearTab.setBuild(&gearBuild);
        long long ringId = 0;
        for (const auto& it : gearBuild["inventory"])
            if (it.value("slot", "") == "Ring 1") ringId = it.value("id", 0LL);
        const QString worn = gearTab.dpsTooltip(ringId);
        nlohmann::json spare;
        for (const auto& it : gearBuild["inventory"])
            if (it.value("id", 0LL) == ringId) spare = it;
        spare["id"] = 999;
        gearBuild["inventory"].push_back(spare);
        const QString swap = gearTab.dpsTooltip(999);
        const QString empty = gearTab.slotTooltip("Ring 2", 0);
        std::printf("    worn ring: %s\n    spare ring: %s\n    empty Ring 2: %s\n", qPrintable(worn), qPrintable(swap),
                    qPrintable(empty));
        checkSameNamedItems(data, myth);
        checkMiaEditors(game, data, readJson(dataDir / "builds" / "Mia_Sage_2.json"));
        check(worn.contains("Worn in Ring 1. Without it:") && worn.contains("-") && swap.contains("In Ring 1") &&
                  swap.contains("In Ring 2") && swap.contains("+0.00%") && empty.contains("Empty</b> in Ring 2"),
              "gear tooltips show the DPS change of wearing or removing an item");

        // The Gear tab's item cards, as the game's (owner's screenshots, 2026-10-31): the base's own line plain, a
        // base affix purple, T0 lines red and T1 orange; a Vorax limb's base affix red, its T2 line purple, its graft
        // named after the legendary. Wearing moves an item between slots and back to the inventory.
        {
            nlohmann::json mia2 = readJson(dataDir / "builds" / "Mia_Sage_2.json");
            GearEditor cardTab(data);
            cardTab.setBuild(&mia2);
            auto marker = [](const ItemCard& card, const QString& start) -> QColor {
                for (const ItemCard::Row& r : card.rows)
                    if (r.text.startsWith(start)) return r.marker.isValid() ? r.marker : QColor(Qt::transparent);
                return {};
            };
            const ItemCard neck = cardTab.cardFor(2);    // Sacrificer's Necklace, in the inventory
            const ItemCard chest = cardTab.cardFor(10);  // Vorax Limb: Chest, in the inventory
            const ItemCard helm = cardTab.cardFor(1);   // Malign Embrace, in the inventory
            std::printf("    necklace: %s, %s, %d rows\n    chest: %s, %s\n", qPrintable(neck.name), qPrintable(neck.typeLine),
                        int(neck.rows.size()), qPrintable(chest.name), qPrintable(chest.typeLine));
            // Crafted gear's colour by its affixes (owner, 2026-10-31): 6 pink ("crafted"), 3-5 purple, 0-2 teal.
            const ItemCard bare = cardTab.cardForItem(
                {{"slot", "Helmet"}, {"craft", {{"kind", "crafted"}, {"type", "INT Helmet"}, {"ilvl", 100}}}});
            check(bare.rarity == "base", "a crafted item with no affixes is grey, as in the New item wizard");
            check(neck.rarity == "crafted" && neck.typeLine == "Necklace(Neck)" && neck.requiredLevel == 86 &&
                      marker(neck, "+24 Intelligence") == QColor(Qt::transparent) &&
                      marker(neck, "+88 Max Energy Shield") == tierColor(2) && marker(neck, "+433 Max") == tierColor(0) &&
                      marker(neck, "+19% Aura Effect") == tierColor(1) && marker(neck, "Gains Spell Aggression") == tierColor(1) &&
                      std::any_of(neck.rows.begin(), neck.rows.end(),
                                  [](const ItemCard::Row& r) { return r.text.contains('\n'); }) &&
                      chest.rarity == "vorax" && chest.wornIn.isEmpty() && chest.typeLine == "Vorax Gear(Chest)" &&
                      marker(chest, "+20% Block Ratio") == tierColor(0) && marker(chest, "+13% Aura Effect") == tierColor(2) &&
                      marker(chest, "Silent Avowal:Absolve My Sin").isValid() &&
                      cardTab.cardFor(20).rarity == "ultimate" &&   // Lone Walker's Boots
                      helm.rarity == "legendary" && helm.typeLine == "INT Helmet(Helmet)" && helm.wornIn.isEmpty() &&
                      marker(helm, "+2 Max Tangle Quantity") == tierColor(1) && cardTab.cardFor(16).wornIn == "L",
                  "item cards show the base line plain and each modifier with its tier's colour");
            // The game's sections (owner's screenshots): the defence total first ("392 Max Energy Shield" for 120 + 272,
            // the implicit not shown on its own); a Mutation and the base affixes, then the TOWER Sequence, then the
            // Blending Ritual by name, each before the rest. Corroded legendary lines are red with purple text.
            auto at = [](const ItemCard& card, const QString& start) {
                for (std::size_t i = 0; i < card.rows.size(); ++i)
                    if (card.rows[i].text.startsWith(start)) return static_cast<int>(i);
                return -1;
            };
            const ItemCard laws = cardTab.cardFor(9), boots = cardTab.cardFor(8), notes = cardTab.cardFor(18),
                           wand = cardTab.cardFor(12);
            const auto purple = [&](const ItemCard& card, const QString& start) {
                const int i = at(card, start);
                return i >= 0 && card.rows[i].textColor.isValid();
            };
            check(helm.rows.at(0).text == "392 Max Energy Shield" && at(helm, "+120 gear") < 0 &&
                      laws.rows.at(0).text == "470 Max Energy Shield" && marker(laws, "+33% Blessing Duration") == tierColor(0) &&
                      purple(laws, "+33% Blessing Duration") && purple(laws, "+4% Critical Strike Damage") &&
                      !purple(laws, "+350 gear Energy Shield") && marker(laws, "+350 gear") == tierColor(1) &&
                      boots.typeLine == "DEX Boots(Feet)" && boots.rows.at(0).text == "1615 Evasion" &&
                      at(boots, "Has Hasten") >= 0 && at(boots, "Has Hasten") < at(boots, "You have a Lv. 20") &&
                      marker(boots, "Has Hasten") == tierColor(0) && purple(boots, "Has Hasten") &&
                      notes.typeLine == "Belt(Waist)" && at(notes, "Affliction") >= 0 && notes.rows[at(notes, "Affliction")].ritual &&
                      at(notes, "Affliction") < at(notes, "+27% Max Life") && at(notes, "[Affliction]") < 0 &&
                      wand.typeLine == "Wand(One-Handed)" && marker(wand, "+1 to Max Tenacity") == tierColor(0) &&
                      marker(wand, "+5% Armor DMG") == tierColor(1) &&
                      at(wand, "+5% Armor DMG") < at(wand, "The Main Skill is supported") &&
                      at(wand, "The Main Skill is supported") < at(wand, "+22% Armor DMG"),
                  "item cards follow the game's sections: defence total, base affixes, Sequence, Blending, then the rest");
            // Changing a worn belt's Blending Ritual in the Crafter changes its lines (owner, 2026-10-31: the DPS did
            // not move).
            {
                const nlohmann::json* belt = nullptr;
                for (const auto& it : mia2["inventory"])
                    if (it.value("id", 0LL) == mia2["equipped"]["Belt"].get<long long>()) belt = &it;
                CraftDialog reblend(data, "Belt", *belt);
                QComboBox* blend = nullptr;
                for (QComboBox* c : reblend.findChildren<QComboBox*>())
                    if (c->findText("[Bunch]", Qt::MatchStartsWith) >= 0) blend = c;
                if (blend) blend->setCurrentIndex(blend->findText("[Bunch]", Qt::MatchStartsWith));
                const nlohmann::json reblended = reblend.item();
                std::printf("    reblended belt: %s\n", reblended["lines"].dump().c_str());
                const std::string lines = reblended["lines"].dump();
                check(blend && lines.find("[Bunch]") != std::string::npos && lines.find("[Affliction]") == std::string::npos &&
                          reblended["craft"]["blending"].value("text", "").starts_with("[Bunch]"),
                      "a legendary belt's Blending Ritual can be changed in the Crafter");
            }
            // A legendary's board (owner, 2026-10-31: the same style as crafting): its lines in the game's order, the base
            // line plain, the rest T1 (T0 corroded); picking a line shows its editor alone.
            for (const auto& it : mia2["inventory"])
                if (it.value("id", 0LL) == 15) {   // Immolating World
                    CraftDialog world(data, "Amulet", it);
                    const QStringList lines = world.legendaryBoardLines();
                    world.selectLegendaryLine(static_cast<int>(lines.size()) - 1);
                    QListWidget* pick = nullptr;   // the random line's choices: shown with its line
                    for (QListWidget* c : world.findChildren<QListWidget*>("legendaryChoiceList"))
                        if (!c->findItems("+(6", Qt::MatchStartsWith).isEmpty()) pick = c;
                    const bool pickShown = pick && pick->isVisibleTo(&world);
                    world.selectLegendaryLine(1);
                    const bool pickHidden = pick && !pick->isVisibleTo(&world);
                    std::printf("    legendary board: %s\n", qPrintable(lines.join(" / ").left(200)));
                    check(lines.size() == 5 && lines[0] == "+24 Intelligence" && lines[1].startsWith("Replaces the Main Skill") &&
                              lines[4].startsWith("+7% additional Cold Damage") && pickShown && pickHidden,
                          "a legendary's board: lines in the game's order, one line's editor at a time");
                }
            // A legendary's random line sits where the game shows it (tlidb's card, legendaries.json random_at): last
            // on Immolating World, first on Lone Walker's Boots (owner, 2026-10-31: the order was wrong).
            {
                const ItemCard world = cardTab.cardFor(15);
                check(at(world, "+7% additional Cold Damage") > at(world, "Bonuses to Max Stacks") &&
                          at(world, "Replaces the Main Skill") < at(world, "Triggers a Main Skill") &&
                          at(boots, "You have a Lv. 20") < at(boots, "+50% Movement Speed"),
                      "a legendary's random line sits among its lines where the game shows it");
            }
            // The Details view (owner, 2026-10-31, from the game's): tier boxes, sections with their counts and limits,
            // and each roll's range after its value. A Vorax limb's grafts head its Pre-fix section and count in it.
            {
                const auto row = [&](const ItemCard& card, const QString& start) -> const ItemCard::Row* {
                    const int i = at(card, start);
                    return i >= 0 ? &card.rows[i] : nullptr;
                };
                const ItemCard::Row* armorPen = row(wand, "+22% Armor DMG");
                const ItemCard::Row* graft = row(chest, "Silent Avowal:Absolve My Sin");
                const ItemCard::Row* block = row(chest, "+20% Block Ratio");
                const ItemCard::Row* baseAffix = row(wand, "+5% Armor DMG");
                std::printf("    details: %s | %s | %s\n", armorPen ? qPrintable(armorPen->detailText) : "-",
                            graft ? qPrintable(graft->tierLabel) : "-", qPrintable(chest.headings.at(5)));
                check(armorPen && armorPen->detailText.contains(QRegularExpression("^\\+22\\(\\d+-\\d+\\)% Armor DMG")) &&
                          armorPen->tierLabel.startsWith("T") && baseAffix && baseAffix->tierLabel.isEmpty() && graft &&
                          graft->tierLabel == "T1" && block && block->tierLabel.isEmpty() &&
                          at(chest, "Silent Avowal:Absolve My Sin") < at(chest, "+2 Active Skill Level") &&
                          graft->section == chest.rows[at(chest, "+2 Active Skill Level")].section &&
                          chest.headings.at(5) == "Pre-fix (3/3)" && chest.headings.at(6) == "Suffix (3/3)" &&
                          notes.headings.at(4) == "Blending Affix (1/1)" && laws.headings.at(7) == "Legendary affix" &&
                          chest.headings.at(2) == "Base Affix" &&
                          row(laws, "+33% Blessing Duration")->tierLabel == "T0",
                      "Details: tier boxes, section counts, roll ranges; Vorax grafts lead the Pre-fix section");
                // A graft sits in the slot it rolled on (owner, 2026-10-31): Wield My Sword moved to the second suffix.
                for (auto& it : mia2["inventory"])
                    if (it.value("id", 0LL) == 10) {
                        const nlohmann::json saved = it;
                        it["craft"]["organ"]["lines"][1]["side"] = "suffix";
                        it["craft"]["organ"]["lines"][1]["at"] = 1;
                        const ItemCard moved = cardTab.cardFor(10);
                        const int sword = at(moved, "Silent Avowal:Wield My Sword");
                        check(sword > 0 && moved.rows[sword].section == 6 && moved.rows[sword - 1].section == 6 &&
                                  moved.rows[sword + 1].section == 6 && moved.headings.at(5) == "Pre-fix (2/3)" &&
                                  moved.headings.at(6) == "Suffix (4/3)",
                              "a Vorax graft sits in the affix slot it rolled on");
                        CraftDialog reread(data, "Chest", it);
                        check(reread.item()["craft"]["organ"]["lines"][1].value("side", "") == "suffix" &&
                                  reread.item()["craft"]["organ"]["lines"][1].value("at", -1) == 1,
                              "the Crafter keeps a graft's slot");
                        // The Organ Grafts tab (owner, 2026-10-31): the limb's graftable legendaries, searchable; a
                        // chosen one's lines; once one line is grafted, other slots offer only that legendary's lines.
                        CraftDialog fresh(data, "Chest", {{"slot", "Chest"}, {"craft", {{"kind", "vorax"}, {"type", "Vorax Limb: Chest"},
                                                                                        {"ilvl", 100}}}});
                        fresh.selectSlot(0);
                        fresh.setPickerTab(3);
                        const QStringList allOrgans = fresh.organNames();
                        fresh.searchOrgans("silent");
                        QCoreApplication::processEvents();
                        const QStringList found = fresh.organNames();
                        fresh.chooseOrgan("Silent Avowal");
                        const QStringList organLines = fresh.pickerLines();
                        if (!organLines.isEmpty()) fresh.pickLine(organLines.first().left(16));
                        const QString grafted = fresh.slotText(0);
                        fresh.selectSlot(1);
                        fresh.setPickerTab(3);
                        const QStringList lockedNames = fresh.organNames();
                        const QStringList secondLines = fresh.pickerLines();
                        if (organLines.size() > 1) fresh.pickLine(organLines.at(1).left(16));
                        const auto organJson = fresh.item()["craft"].value("organ", nlohmann::json::object());
                        std::printf("    organ grafts: %d legendaries, 'silent' %s | %s | lines %d/%d\n", int(allOrgans.size()),
                                    qPrintable(found.join(", ")), qPrintable(grafted), int(organLines.size()),
                                    int(secondLines.size()));
                        check(allOrgans.size() > 3 && found.contains("Silent Avowal") && found.size() < allOrgans.size() &&
                                  grafted.startsWith("Silent Avowal: ") && lockedNames.isEmpty() && secondLines == organLines &&
                                  fresh.slotText(1).startsWith("Silent Avowal: ") && organJson.value("lines", nlohmann::json::array()).size() == 2 &&
                                  organJson["lines"][1].value("at", -1) == 1,
                              "the Organ Grafts tab: legendaries, search, lines; one legendary per limb");
                        it = saved;
                    }
                // A Vorax graft is inactive while its legendary is worn (owner, 2026-11-01): Girth's Vorax ring (id 7)
                // with Dawn Break grafts, and Dawn Break worn as his other ring. The card greys them with "(Inactive)",
                // as the game's does; the Crafter saves each graft's lines ("resolved") for the engine.
                {
                    nlohmann::json girth = readJson(dataDir / "builds" / "Girth_Rosa.json");
                    GearEditor girthGear(data);
                    girthGear.setBuild(&girth);
                    auto grafted = [](const ItemCard& card) {
                        QStringList out;
                        for (const ItemCard::Row& r : card.rows)
                            if (r.text.startsWith("Dawn Break:")) out << r.text;
                        return out;
                    };
                    const QStringList before = grafted(girthGear.cardFor(7));
                    girth["inventory"].push_back({{"id", 99},
                                                  {"slot", "Ring 1"},
                                                  {"name", "Dawn Break"},
                                                  {"craft", {{"kind", "legendary"}, {"legendary", {{"name", "Dawn Break"}}}}},
                                                  {"lines", {"+35 Max Life", "Have Fervor", "+1% additional damage per 2 Fervor Rating"}}});
                    girthGear.wear("Ring 1", 99);
                    const QStringList after = grafted(girthGear.cardFor(7));
                    check(before.size() == 2 && !before.join("").contains("Inactive") && after.size() == 2 &&
                              after.filter("(Inactive)").size() == 2,
                          "a Vorax graft's card row reads (Inactive) while its legendary is worn");
                    nlohmann::json limb;
                    for (const auto& it : girth["inventory"])
                        if (it.value("id", 0LL) == 7) limb = it;
                    const auto organ = CraftDialog(data, "Ring", limb).item()["craft"]["organ"]["lines"];
                    check(organ.size() == 2 && organ[0].value("resolved", nlohmann::json::array()) == nlohmann::json{"Have Fervor"} &&
                              organ[1].value("resolved", nlohmann::json::array()) ==
                                  nlohmann::json{"+1% additional damage per 2 Fervor Rating"},
                          "the Crafter saves a graft's lines");
                    // Only 1 Vorax Gear can be worn (tlidb's limb pages; alpha feedback 2026-11-01): wearing a Vorax
                    // chest takes the Vorax ring off, and the menus' DPS preview says so.
                    girth["inventory"].push_back({{"id", 98},
                                                  {"slot", "Chest"},
                                                  {"name", "Vorax Limb: Chest"},
                                                  {"craft", {{"kind", "vorax"}, {"type", "Vorax Limb: Chest"}}},
                                                  {"lines", {"+100 Max Life"}}});
                    girthGear.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
                    const QString preview = girthGear.dpsTooltip(98);
                    const bool worn = girthGear.wear("Chest", 98);
                    const auto& eq = girth["equipped"];
                    int voraxWorn = 0;
                    for (const auto& it : girth["items"])
                        if (it.value("craft", nlohmann::json::object()).value("kind", "") == "vorax") ++voraxWorn;
                    check(preview.contains("takes off the Vorax Gear in Ring 2") && worn && eq.value("Chest", 0LL) == 98 &&
                              !eq.contains("Ring 2") && voraxWorn == 1,
                          "wearing a Vorax item takes off the other worn Vorax item");
                }
                // Every tier box is one size, T0+ too (owner, 2026-10-31: a wider T0+ box looked silly).
                check(tierBox("T0+", tierColor(0)).size() == tierBox("T0", tierColor(0)).size() &&
                          tierBox("T1", tierColor(1)).size() == tierBox("T0", tierColor(0)).size(),
                      "tier boxes are all one size");
                // The New item wizard (owner, 2026-10-31): ten slots, Helmet to Weapon (Shield and Spirit Ring too, no
                // hands); base types by slot (STR/DEX/INT and a Vorax Limb; weapons one- or two-handed, no Vorax);
                // Rare shows the type's bases, Legendary its legendaries; the chosen item opens in the Crafter.
                {
                    NewItemWizard wizard(data, [&](const nlohmann::json& item) { return cardTab.cardForItem(item); });
                    const QStringList slotList = wizard.slotNames();
                    wizard.chooseSlot("Helmet");
                    const QStringList helmets = wizard.typeNames();
                    wizard.chooseType("INT Helmet");
                    wizard.chooseRarity("Legendary");
                    const bool malign = wizard.itemNames().contains("Malign Embrace");
                    // The search box keeps items whose name or lines hold every word (Malign Embrace: Tangle lines).
                    wizard.searchItems("malign");
                    const QStringList byName = wizard.itemNames();
                    wizard.searchItems("tangle quantity");
                    const bool byLine = wizard.itemNames().contains("Malign Embrace");
                    wizard.searchItems("");
                    // The Aberrant Digits limb is a minion ring: under Spirit Ring, not Ring (owner, 2026-10-31).
                    wizard.chooseSlot("Ring");
                    wizard.chooseType("Vorax Limb");
                    const QStringList rings = wizard.itemNames();
                    wizard.chooseSlot("Spirit Ring");
                    wizard.chooseType("Vorax Limb");
                    const QStringList spiritRings = wizard.itemNames();
                    std::printf("    wizard search: %s; rings %s; spirit rings %s\n", qPrintable(byName.join(", ")),
                                qPrintable(rings.join(", ")), qPrintable(spiritRings.join(", ")));
                    check(byName == QStringList{"Malign Embrace"} && byLine && rings == QStringList{"Vorax Limb: Digits"} &&
                              spiritRings == QStringList{"Vorax Aberrant Limb: Digits"},
                          "the wizard's item search, and the Aberrant Digits limb under Spirit Ring");
                    // The Gear tab's inventory has a search box too: name or line words.
                    const int all = cardTab.inventoryShown();
                    cardTab.searchInventory("vorax");
                    const int voraxShown = cardTab.inventoryShown();
                    cardTab.searchInventory("block ratio");
                    const int blockShown = cardTab.inventoryShown();
                    cardTab.searchInventory("");
                    std::printf("    inventory search: %d shown, vorax %d, block ratio %d\n", all, voraxShown, blockShown);
                    check(voraxShown > 0 && voraxShown < all && blockShown > 0 && blockShown < all && cardTab.inventoryShown() == all,
                          "the inventory's search box filters by name or affix");
                    wizard.chooseSlot("Boots");
                    wizard.chooseType("Vorax Limb");
                    const QStringList legs = wizard.itemNames();
                    wizard.chooseSlot("Shield");
                    const bool shieldVorax = wizard.typeNames().contains("Vorax Limb");
                    wizard.chooseSlot("Weapon");
                    wizard.chooseHand("Two-Handed");
                    const QStringList twoHanded = wizard.typeNames();
                    wizard.chooseHand("One-Handed");
                    wizard.chooseType("Wand");
                    wizard.chooseRarity("Rare");
                    const bool picked = wizard.chooseItem("Headless Cleric Wand");
                    const nlohmann::json chosen = wizard.item();
                    CraftDialog craft(data, wizard.craftSlot(), chosen);
                    const std::string craftedLines = craft.item()["lines"].dump();
                    const ItemCard hover = cardTab.cardForItem(chosen);
                    // The crafting board, as the game's (owner's screenshots, 2026-10-31): a slot's possible affixes with
                    // their range up to T1 ("+(28-180) Max Mana"), greyed with the game's reasons; at most 2 Advanced;
                    // Ultimate affixes only on Priceless gear. T0 is a tier option on Priceless bases (no upgrade arrow).
                    {
                        CraftDialog board(data, "Main Hand", chosen);
                        auto find = [](const std::vector<CraftDialog::Possible>& list, const QString& start) {
                            for (const auto& p : list)
                                if (p.text.startsWith(start)) return p;
                            return CraftDialog::Possible{};
                        };
                        const auto prefixes = board.possibleAffixes(0);
                        const auto mana = find(prefixes, "+(28-180) Max Mana");
                        const auto pen = find(prefixes, "+(5-25)% Armor DMG");
                        const bool set = board.setAffix(0, mana.family);
                        const QString slot0 = board.slotText(0);
                        const auto again = find(board.possibleAffixes(1), "+(28-180) Max Mana");
                        bool t0 = false;
                        for (QComboBox* c : board.findChildren<QComboBox*>())
                            if (c->findData("0") >= 0 && c->findData("1") >= 0 && c->currentData().toString() == "1") t0 = true;
                        // Two Advanced affixes leave none for a third slot.
                        std::vector<long long> advanced;
                        for (const auto& p : board.possibleAffixes(3))
                            if (p.library == "Advanced" && p.enabled) advanced.push_back(p.family);
                        const bool two = advanced.size() >= 2 && board.setAffix(3, advanced[0]) && board.setAffix(4, advanced[1]);
                        int greyed = 0, open = 0;
                        for (const auto& p : board.possibleAffixes(5))
                            if (p.library == "Advanced") (p.enabled ? open : greyed)++;
                        nlohmann::json lower = chosen;
                        lower["craft"]["ilvl"] = 86;
                        CraftDialog notPriceless(data, "Main Hand", lower);
                        const auto locked = find(notPriceless.possibleAffixes(0), "+(5-25)% Armor DMG");
                        std::printf("    board: %s %s %s | %s | %s | advanced greyed %d open %d | %s\n", qPrintable(mana.text),
                                    qPrintable(mana.highest), qPrintable(mana.library), qPrintable(pen.library), qPrintable(slot0),
                                    greyed, open, qPrintable(locked.why));
                        check(mana.family != 0 && mana.highest == "T1" && mana.library == "Basic" && mana.enabled &&
                                  pen.library == "Ultimate" && pen.enabled && set && slot0 == "+180 Max Mana" &&
                                  !again.enabled && again.why == "The same type of affix already exists" && t0 && two &&
                                  greyed > 0 && open == 0 && !locked.enabled && locked.why == "Unlocks at Item Lv. 100",
                              "the crafting board: possible affixes, ranges, the game's limits; T0 a tier option");
                        // "Tier:" lists each affix at the tier picked (owner, 2026-10-31); picking takes that tier.
                        const auto t3 = find(board.possibleAffixes(1, "3"), "+(73-90) Max Mana");
                        const auto armorPen3 = find(board.possibleAffixes(1, "3"), "+(7-11)% Armor DMG");
                        const bool atT3 = board.setAffix(1, armorPen3.family, "3");
                        const QString slot1 = board.slotText(1);
                        // The Sequence slot opens the weapon type's Sequences; the Blending slot (belts) the talents.
                        board.selectSlot(6);
                        board.setPickerTab(1);
                        const QStringList advancedSequences = board.pickerLines();
                        board.setPickerTab(0);
                        const QStringList intermediate = board.pickerLines();
                        if (!intermediate.isEmpty()) board.pickLine(intermediate.first().left(20));
                        const QString sequence = board.slotText(6);
                        int sequenceTier = -1;
                        for (const auto& r : board.cardRows())
                            if (r.kind == "tower") sequenceTier = r.tier;
                        // Base affixes are slots too (owner, 2026-10-31): two on Priceless gear, picked from the list.
                        board.selectSlot(9);   // the second while the first is empty: fills the first
                        const QStringList bases = board.pickerLines();
                        if (bases.size() > 1) board.pickLine(bases.at(1).left(20));
                        const QString base1 = board.slotText(8), base2 = board.slotText(9);
                        board.selectSlot(8);
                        if (!bases.isEmpty()) board.pickLine(bases.at(0).left(20));
                        const QString base1b = board.slotText(8);
                        std::printf("    sequence tier %d | bases %d: %s / %s -> %s\n", sequenceTier, int(bases.size()),
                                    qPrintable(base1), qPrintable(base2), qPrintable(base1b));
                        check(sequenceTier == 1 && bases.size() > 1 && base1 != "Empty affix" && base2 == "Empty affix" &&
                                  base1b != base1 && board.slotText(9) == "Empty affix",
                              "base affix slots; an Intermediate Sequence takes T1's colour");
                        CraftDialog belt(data, "Belt", {{"slot", "Belt"}, {"craft", {{"kind", "crafted"}, {"type", "Belt"},
                                                                                     {"base", "Elder Sage Girdle"}, {"ilvl", 100}}}});
                        belt.selectSlot(7);
                        belt.setPickerTab(1);
                        const QStringList core = belt.pickerLines();
                        belt.pickLine("Bunch");
                        const QString blend = belt.slotText(7);
                        belt.selectSlot(7);
                        belt.setPickerTab(2);
                        const QStringList aromatic = belt.pickerLines();
                        belt.setPickerTab(0);
                        const QStringList medium = belt.pickerLines();
                        std::printf("    tier 3: %s %s | %s | sequences %d+%d -> %s | blends %d/%d/%d -> %s\n", qPrintable(t3.text),
                                    qPrintable(t3.highest), qPrintable(slot1), int(intermediate.size()), int(advancedSequences.size()),
                                    qPrintable(sequence.left(40)), int(medium.size()), int(core.size()), int(aromatic.size()),
                                    qPrintable(blend));
                        // Max Mana is greyed at T3 here: slot 0 already holds it.
                        check(t3.highest == "T3" && !t3.enabled && atT3 && slot1.contains("Armor DMG") && !slot1.startsWith("+25") &&
                                  !intermediate.isEmpty() && !advancedSequences.isEmpty() && sequence != "Empty affix" &&
                                  blend == "Bunch" && !aromatic.isEmpty() && aromatic.join(" ").contains("Thrice Lucky") &&
                                  !medium.isEmpty() && !medium.join(" ").contains("Bunch") && core.join(" ").contains("Bunch"),
                              "the board's Tier:, and its Sequence and Blending pickers");
                    }
                    std::printf("    wizard: %d slots, helmets %s, legs %s, two-handed %d types, %s\n", int(slotList.size()),
                                qPrintable(helmets.join(", ")), qPrintable(legs.join(", ")), int(twoHanded.size()),
                                qPrintable(hover.typeLine));
                    check(slotList == QStringList{"Helmet", "Chest", "Gloves", "Boots", "Belt", "Necklace", "Ring", "Spirit Ring",
                                               "Shield", "Weapon"} &&
                              helmets == QStringList{"STR Helmet", "DEX Helmet", "INT Helmet", "Vorax Limb"} && malign &&
                              legs == QStringList{"Vorax Limb: Legs", "Vorax Aberrant Limb: Legs"} && !shieldVorax &&
                              twoHanded.contains("Two-Handed Sword") && !twoHanded.contains("Wand") &&
                              !twoHanded.contains("Vorax Limb") && picked && wizard.craftSlot() == "Main Hand" &&
                              chosen["craft"].value("base", "") == "Headless Cleric Wand" &&
                              craftedLines.find("+40% Spell Damage") != std::string::npos && hover.typeLine == "Wand(One-Handed)",
                          "the New item wizard: slots, base types, rarity, items and their Crafter");
                }
                // A legendary takes 1 base affix, its Mutation's Corrosion Base; only gloves made from First Aember take
                // up to 4 (owner, 2026-10-31).
                for (auto& it : mia2["inventory"])
                    if (it.value("id", 0LL) == 9) {   // Israfel's Laws, not made from First Aember
                        const nlohmann::json saved = it;
                        it["craft"]["corrosion"] = "mutation";
                        it["craft"]["legendary"]["mutation"] = {{"text", ""}, {"values", nlohmann::json::array()}};
                        CraftDialog mutate(data, "Gloves", it);
                        QComboBox* pick = nullptr;
                        for (QComboBox* c : mutate.findChildren<QComboBox*>())
                            if (c->itemText(0) == "(none)" && c->count() > 1 && c->isVisibleTo(&mutate)) pick = c;
                        if (pick) pick->setCurrentIndex(1);
                        it = mutate.item();
                        const ItemCard mutated = cardTab.cardFor(9);
                        std::printf("    mutated laws: %s\n", mutated.headings.count(2) ? qPrintable(mutated.headings.at(2)) : "-");
                        check(pick && mutated.headings.at(2) == "Base Affix (1/1)", "a legendary's Mutation is 1 of 1 base affix");
                        it = saved;
                    }
                // With no slot saved, grafts fill the free prefix slots, then the suffixes: Mia's Digits (2 prefixes,
                // 2 suffixes, 2 grafts) is 3/3 and 3/3.
                const ItemCard digits = cardTab.cardFor(17);
                check(digits.headings.at(5) == "Pre-fix (3/3)" && digits.headings.at(6) == "Suffix (3/3)",
                      "a graft with no saved slot takes a free one");
            }
            // Every blend shows the pot, a plain one with no ritual name too (owner, 2026-10-31: Frail had a diamond).
            for (auto& it : mia2["inventory"])
                if (it.value("id", 0LL) == 18) {
                    const nlohmann::json saved = it;
                    it["craft"]["blending"]["text"] = "Inflicts Frail when dealing Spell Damage";
                    const ItemCard frail = cardTab.cardFor(18);
                    const int row = at(frail, "Inflicts Frail");
                    check(row >= 0 && frail.rows[row].ritual && !frail.rows[row].ultimate && at(frail, "Inflicts Frail") < at(frail, "+27% Max Life"),
                          "a blend with no ritual name shows its line with the gold pot");
                    it = saved;
                }
            const long long ring1 = mia2["equipped"]["Ring 1"].get<long long>(), ring2 = mia2["equipped"]["Ring 2"].get<long long>();
            // A worn item dragged onto the inventory is taken off; an inventory item dropped there stays where it is.
            {
                TileGrid* bag = nullptr;
                for (QWidget* w : cardTab.findChildren<QWidget*>())
                    if (auto* g = dynamic_cast<TileGrid*>(w)) bag = g;
                auto dropOnBag = [&](long long id) {
                    QMimeData mime;
                    mime.setData("application/x-tob-item", QByteArray::number(id));
                    QDragEnterEvent enter(QPoint(5, 5), Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(bag, &enter);
                    if (!enter.isAccepted()) return false;
                    QDropEvent drop(QPointF(5, 5), Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(bag, &drop);
                    return true;
                };
                long long loose = 0;
                for (const auto& it : mia2["inventory"]) {
                    const long long id = it.value("id", 0LL);
                    bool isWorn = false;
                    for (const auto& [slot, wornId] : mia2["equipped"].items()) isWorn = isWorn || wornId.get<long long>() == id;
                    if (!isWorn) loose = id;
                }
                const bool tookOff = bag && dropOnBag(ring1) && !mia2["equipped"].contains("Ring 1");
                const bool looseRefused = bag && loose && !dropOnBag(loose);
                cardTab.wear("Ring 1", ring1);
                check(tookOff && looseRefused && mia2["equipped"].value("Ring 1", 0LL) == ring1,
                      "dragging a worn item to the inventory takes it off");
            }
            const bool moved = cardTab.wear("Ring 2", ring1);   // a drop from one ring slot onto the other
            const bool helmetOnRing = cardTab.wear("Ring 1", 1);
            const bool off = cardTab.wear("Ring 2", 0);
            check(moved && !helmetOnRing && off && !mia2["equipped"].contains("Ring 1") && !mia2["equipped"].contains("Ring 2") &&
                      std::none_of(mia2["items"].begin(), mia2["items"].end(),
                                   [&](const nlohmann::json& i) { return i.value("id", 0LL) == ring2; }),
                  "wearing an item moves it out of its old slot; a helmet does not go on a finger");
            // The game's pictures (scraper `images`) are not in git; with them, a Vorax limb has its own (tlidb's hover).
            if (!gearImage("Malign Embrace").isNull())
                check(!chest.picture.isNull() && !helm.picture.isNull() && !neck.picture.isNull() &&
                          !notes.rows[at(notes, "Affliction")].ultimate && isUltimateRitual("Thrice Lucky"),
                      "Vorax limbs, legendaries and crafted bases have their pictures; Thrice Lucky is an Ultimate "
                      "ritual (red pot), Affliction not");
        }

        // Talent tooltips: Lich's "+10% additional damage when having both Sealed Mana and Life" (page 4, 6,3) is
        // worth x1.10, so emptying it costs 1 - 1/1.1 = 9.09%; an empty +9% damage micro talent offers Fill.
        nlohmann::json talentBuild = myth;
        TalentEditor talentTab(game.boards, data.prisms);
        talentTab.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
        talentTab.setBuild(&talentBuild);
        const QString sealed = talentTab.nodeDpsText(3, 6, 3), micro = talentTab.nodeDpsText(3, 0, 0),
                      full = talentTab.nodeDpsText(3, 5, 0);
        std::printf("    Lich sealed node: %s\n    Lich micro node: %s\n    Lich 3/3 node: %s\n", qPrintable(sealed),
                    qPrintable(micro), qPrintable(full));
        check(sealed.startsWith("Unallocating <b>one</b> point:") && sealed.contains("-9.09%") && !sealed.contains("<b>all</b>") &&
                  micro.startsWith("Allocating <b>one</b> point:") && micro.contains("<br>Allocating <b>all</b> points:") &&
                  full.startsWith("Unallocating <b>one</b> point:") && full.contains("<br>Unallocating <b>all</b> points:"),
              "talent tooltips show the DPS change per point and for the whole talent");
        {   // The core picker's DPS line (owner, 2026-11-08): removing the chosen core talent, selecting another one.
            QString other;
            for (const auto& board : game.boards)
                if (board.value("slug", "") == "Goddess_of_Knowledge")
                    for (const auto& c : board["core_talents"])
                        if (c.value("required_points", 0) == 12 && c.value("name", "") != "Insight" && other.isEmpty())
                            other = QString::fromStdString(c.value("name", ""));
            const QString removing = talentTab.coreDpsText(0, 0, "Insight"), selecting = talentTab.coreDpsText(0, 0, other);
            std::printf("    core picker: %s | %s: %s\n", qPrintable(removing), qPrintable(other), qPrintable(selecting));
            check(removing.startsWith("Removing this core talent: ") && removing.contains("DPS") &&
                      selecting.startsWith("Selecting this core talent: ") && selecting.contains("DPS"),
                  "the core picker shows the DPS change of selecting or removing a core talent");
        }

        // Support tooltips on Homing Frost Bolt (slot 4 holds Ailment Termination): a support its card rules out is
        // refused without a number, another one shows the change against what it replaces.
        nlohmann::json skillBuild = myth;
        SkillsEditor skillTab(game.skills, game.traits);
        skillTab.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
        skillTab.setBuild(&skillBuild);
        skillTab.selectSkillForTest("active", 0);
        const QString now = skillTab.supportTooltip(3, "Ailment Termination"), mass = skillTab.supportTooltip(3, "Mass Effect"),
                      control = skillTab.supportTooltip(3, "Control Spell");
        std::printf("    support now: %s\n    Mass Effect: %s\n    Control Spell: %s\n", qPrintable(now), qPrintable(mass),
                    qPrintable(control));
        checkSkillsTabFullDps(game, skillTab, skillBuild);
        check(now.startsWith("In this slot now") && mass.contains("cannot support Homing Frost Bolt") && !mass.contains("%") &&
                  control.contains("(replacing Ailment Termination)") && control.contains(" DPS (<span"),
              "support tooltips show the DPS change, or that the card rules the skill out");
        QComboBox* slot4 = nullptr;
        for (QComboBox* c : skillTab.findChildren<QComboBox*>())
            if (c->view()->viewport()->property("tobSupportSlot").toInt() == 3 && c->view()->viewport()->property("tobSupportSlot").isValid())
                slot4 = c;
        check(slot4 && slot4->findText("Mass Effect") < 0 && slot4->findText("Control Spell") >= 0 &&
                  slot4->findText("Ailment Termination") >= 0,
              "support dropdowns leave out supports that cannot support the skill");
        check(slot4 && slot4->findText("Multiple Projectiles") < 0 && skillTab.removeSupport(0) &&
                  slot4->findText("Multiple Projectiles") >= 0,
              "a support the skill has in another slot is not offered again until that slot is emptied");

        // Slates: each slate's search includes where it is now, at exactly the build's DPS (the copies and Nether
        // King worked out on a copy agree with the board), and the tooltip has its worth and best spot.
        nlohmann::json slateBuild = myth;
        SlateEditor slateDps(data.slates);
        slateDps.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
        slateDps.setBuild(&slateBuild);
        const double slateBase = tob::buildDps(game, slateBuild);
        bool nowMatches = true;
        int total = 0;
        QElapsedTimer slateClock;
        slateClock.start();
        for (int i = 0; i < static_cast<int>(slateBuild["slates"].size()); ++i) {
            int checked = 0;
            const auto spots = slateDps.placements(i, &checked);
            total += checked;
            const auto here = std::find_if(spots.begin(), spots.end(), [](const auto& p) { return p.text == "Where it is now"; });
            nowMatches = nowMatches && here != spots.end() && std::abs(here->dps / slateBase - 1.0) < 1e-9;
            std::printf("    slate %d: %d placements, best \"%s\" %.4gT (now %.4gT)\n", i + 1, checked,
                        qPrintable(spots.empty() ? QString() : spots.front().text), spots.empty() ? 0.0 : spots.front().dps / 1e12,
                        here != spots.end() ? here->dps / 1e12 : 0.0);
        }
        const QString slateTip = slateDps.slateTooltip(0);
        std::printf("    %d placements in %lld ms\n    slate 1 tooltip: %s\n", total, static_cast<long long>(slateClock.elapsed()),
                    qPrintable(slateTip));
        check(nowMatches && total > static_cast<int>(slateBuild["slates"].size()) && slateTip.contains("Without it:") &&
                  !slateTip.contains("Best spot:"),
              "slate tooltips: DPS without it; the placement search agrees with the board where it is now");
        // Optimize board (owner, 2026-11-02): moves only while they raise the DPS, and the board it leaves reads that DPS.
        {
            nlohmann::json optimized = slateBuild;
            SlateEditor optimizer(data.slates);
            optimizer.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
            optimizer.setBuild(&optimized);
            QElapsedTimer clock;
            clock.start();
            const auto r = optimizer.optimizeBoard(false);
            std::printf("    optimize board: %d moves, %d tried, %.4gT -> %.4gT in %lld ms\n", r.moves, r.tried, r.from / 1e12, r.to / 1e12,
                        static_cast<long long>(clock.elapsed()));
            for (const QString& step : r.steps) std::printf("      %s\n", qPrintable(step));
            check(r.tried > 0 && r.to >= r.from && std::abs(tob::buildDps(game, optimized) / r.to - 1.0) < 1e-9 &&
                      SlateEditor::problems(optimized).isEmpty() && (r.moves > 0 || optimized["slates"] == slateBuild["slates"]),
                  "Optimize board only makes moves that raise the DPS, and leaves a legal board at that DPS");
        }
        // Slate hover cards as the game's (owner, 2026-11-02), on Girth's board (a god slate on Judgment's line, Fallen
        // Starlight, Pedigree of Gods, Judgment) and Mia's (Prairie).
        {
            nlohmann::json rosa = readJson(dataDir / "builds" / "Girth_Rosa.json");
            SlateEditor cards(data.slates);
            cards.setBuild(&rosa);
            auto find = [&](const nlohmann::json& b, const std::string& kind, const std::string& slate) {
                for (int i = 0; i < static_cast<int>(b["slates"].size()); ++i)
                    if (b["slates"][i].value("kind", "") == kind && (slate.empty() || b["slates"][i].value("slate", "") == slate)) return i;
                return -1;
            };
            auto texts = [](const ItemCard& c) {
                QStringList out;
                for (const auto& r : c.rows) out << r.text;
                return out.join(" / ");
            };
            auto heads = [](const ItemCard& c) {
                QStringList out;
                for (const auto& [k, h] : c.headings) out << h;
                return out;
            };
            const int god = find(rosa, "god", ""), nk = find(rosa, "netherking", ""), pedigree = find(rosa, "legendary", "Pedigree of Gods");
            const ItemCard godCard = cards.slateCard(god);
            const ItemCard nkCard = cards.slateCard(nk);
            const auto nkCells = rosa["slates"][nk];
            const std::vector<int> anchor = nkCells.value("cell", std::vector<int>{});
            // An Offspring: any of its cells other than the Source.
            ItemCard offCard;
            for (int c = 0; c < 6 && offCard.name.isEmpty(); ++c)
                for (int r = 0; r < 6 && offCard.name.isEmpty(); ++r)
                    if (std::vector<int>{c, r} != anchor) {
                        ItemCard probe = cards.slateCard(nk, {c, r});
                        if (probe.name.endsWith("Offspring")) offCard = probe;
                    }
            const ItemCard sourceCard = cards.slateCard(nk, {anchor[0], anchor[1]}, false, true);
            check(sourceCard.name.endsWith("'s Source") &&
                      std::count_if(sourceCard.rows.begin(), sourceCard.rows.end(), [](const auto& r) { return r.brand; }) == 1 &&
                      std::count_if(nkCard.rows.begin(), nkCard.rows.end(), [](const auto& r) { return r.brand; }) == 3,
                  "with Alt, a Nether King's Source cell shows its Brand only");
            const ItemCard pedigreeCard = cards.slateCard(pedigree);
            std::printf("    god card: %s | %s\n    judgment card: %s | %s\n    offspring card: %s\n    pedigree card: %s\n",
                        qPrintable(godCard.name), qPrintable(texts(godCard)), qPrintable(nkCard.name), qPrintable(texts(nkCard)),
                        qPrintable(texts(offCard)), qPrintable(texts(pedigreeCard)));
            check(godCard.bands && heads(godCard).contains("Fixed Talent Nodes") && heads(godCard).contains("Brand Talent Nodes (3/3)") &&
                      texts(godCard).contains("+21% Critical Strike Damage") && texts(godCard).contains("On Judgment's line"),
                  "a god slate's card: Fixed and Brand Talent Nodes with the board's values and what it does to it");
            check(nkCard.rarity == "netherking" && nkCard.name == "Nether King's Divinity: Judgment" &&
                      texts(nkCard).contains("Proliferation Direction: Clockwise") && texts(nkCard).contains("Judgment  Activated") &&
                      texts(nkCard).contains("+5.6% additional Physical Damage while having Fervor") &&
                      std::count_if(nkCard.rows.begin(), nkCard.rows.end(), [](const auto& r) { return r.brand; }) == 3,
                  "a Nether King card: direction, Authority activated, Fixed and three Brand nodes");
            check(offCard.name == "Nether King's Divinity: Judgment's Offspring" && offCard.rows.size() == 2 &&
                      offCard.rows.back().text == "Effect: (-30%)",
                  "an Offspring cell's card shows its own Brand with Judgment's -30%");
            check(texts(pedigreeCard).contains("Last Stand") && texts(pedigreeCard).contains("(Max Active Divinity Slate: 1)"),
                  "Pedigree of Gods' card lists its core talent and its cap");
            nlohmann::json mia = readJson(dataDir / "builds" / "Mia_Sage_2.json");
            SlateEditor miaCards(data.slates);
            miaCards.setBuild(&mia);
            const ItemCard prairie = miaCards.slateCard(find(mia, "sparks", "When Sparks Set the Prairie Ablaze"));
            check(heads(prairie).contains("Talents Affected") && texts(prairie).contains("Copies the last Talent on all adjacent slates") &&
                      texts(prairie).contains("+1 Spell Skill Level"),
                  "a copying slate's card says what it copies and lists the talents it took");
            // The slate crafting window (owner, 2026-11-02): slots on the left, what the selected one can hold on the
            // right, searchable and filtered by talent class; a pick goes through the panel's checks.
            cards.selectSlateForTest(god);
            cards.openCrafter();
            const QStringList godSlots = cards.craftSlotsForTest();
            cards.craftSelectForTest(4);   // Brand 3
            const QStringList allOptions = cards.craftOptionsForTest();
            cards.craftFilterForTest("Legendary", true);
            const QStringList legendary = cards.craftOptionsForTest();
            cards.craftFilterForTest("Legendary", false);
            cards.craftSearchForTest("Critical Strike");
            const QStringList searched = cards.craftOptionsForTest();
            cards.craftSearchForTest("");
            std::printf("    crafting a god slate: %d slots, %d options, %d legendary, %d for \"Critical Strike\"\n",
                        int(godSlots.size()), int(allOptions.size()), int(legendary.size()), int(searched.size()));
            QString other;
            for (const QString& o : allOptions)
                if (o != QString::fromStdString(rosa["slates"][god]["branded"][2].get<std::string>()) && other.isEmpty()) other = o;
            cards.craftPickForTest(other);
            const bool picked = rosa["slates"][god]["branded"][2].get<std::string>() == other.toStdString();
            check(godSlots.size() == 5 && godSlots[0].startsWith("Fixed Talent Nodes|0.5% Critical Strike Damage") &&
                      godSlots[2].startsWith("Brand Talent Nodes (3/3)|") && !allOptions.isEmpty() &&
                      !legendary.isEmpty() && legendary.size() < allOptions.size() && !searched.isEmpty() &&
                      searched.size() < allOptions.size() && picked,
                  "the slate crafting window: a god slate's Fixed and Brand slots, its pool searchable and filtered, a pick inscribed");
            cards.selectSlateForTest(nk);
            cards.openCrafter();
            const QStringList nkSlots = cards.craftSlotsForTest();
            cards.craftSelectForTest(2);   // Brand 1
            const QStringList nkOptions = cards.craftOptionsForTest();
            cards.craftFilterForTest("Ultimate", true);
            const QStringList ultimate = cards.craftOptionsForTest();
            cards.craftFilterForTest("Ultimate", false);
            check(nkSlots.size() == 5 && nkSlots[0] == "Fixed Talent Nodes|+30% chance to inflict Damaging Ailments" && !nkOptions.isEmpty() &&
                      !ultimate.isEmpty() && ultimate.size() < nkOptions.size() &&
                      std::none_of(nkOptions.begin(), nkOptions.end(), [](const QString& o) { return o.startsWith("When Contamination is active"); }),
                  "a Nether King slate's crafting lists the Nether King pool for its Brands, its Divinity's lines only");
            if (const char* shot = env("TOB_SLATECARD_SHOT")) {
                const QString base = QString(shot).chopped(4);
                cards.crafterForTest()->resize(1180, 760);
                QApplication::processEvents();
                cards.crafterForTest()->grab().save(base + "_crafter_nk.png");
                cards.selectSlateForTest(god);
                cards.openCrafter();
                cards.craftSelectForTest(4);
                QApplication::processEvents();
                cards.crafterForTest()->grab().save(base + "_crafter_god.png");
            }
            cards.crafterForTest()->hide();
            {
                // Hover cards have rounded corners and still paint their own background (owner, 2026-11-08).
                ItemCardPopup popup;
                popup.showCard(godCard, QRect(100, 100, 10, 10));
                QApplication::processEvents();
                const QImage img = popup.grab().toImage();
                check(qAlpha(img.pixel(img.width() / 2, img.height() / 2)) == 255, "a hover card paints its background");
                check(qAlpha(img.pixel(0, 0)) < 255, "a hover card has rounded corners");
                popup.hide();
            }
            if (const char* shot = env("TOB_SLATECARD_SHOT")) {
                const QString base = QString(shot).chopped(4);
                ItemCardPopup popup;
                int n = 0;
                for (const ItemCard* c : std::vector<const ItemCard*>{&godCard, &nkCard, &offCard, &pedigreeCard, &prairie}) {
                    popup.showCard(*c, QRect(100, 100, 10, 10));
                    QApplication::processEvents();
                    popup.grab().save(base + QString("_%1.png").arg(++n));
                }
                popup.hide();
                cards.resize(1400, 900);
                cards.show();
                for (int k = 0; k < 3; ++k) QApplication::processEvents();
                cards.grab().save(base + "_board.png");
                cards.hide();
                miaCards.resize(1400, 900);
                miaCards.show();
                for (int k = 0; k < 3; ++k) QApplication::processEvents();
                miaCards.grab().save(base + "_board2.png");
                miaCards.hide();
            }
        }
        // The owner's Youga board has copying slates: where it is now still matches, and the spots differ.
        nlohmann::json ownBuild = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        SlateEditor ownSlates(data.slates);
        ownSlates.setDpsFunction([&game](const nlohmann::json& b) { return tob::buildDps(game, b); });
        ownSlates.setBuild(&ownBuild);
        const double ownBase = tob::buildDps(game, ownBuild);
        bool ownMatches = true;
        for (int i = 0; i < static_cast<int>(ownBuild["slates"].size()); ++i) {
            int checked = 0;
            const auto spots = ownSlates.placements(i, &checked);
            const auto here = std::find_if(spots.begin(), spots.end(), [](const auto& p) { return p.text == "Where it is now"; });
            ownMatches = ownMatches && (here == spots.end() || std::abs(here->dps / ownBase - 1.0) < 1e-9);
            std::printf("    own slate %d (%s): %d placements, best \"%s\" %.4gT, worst %.4gT, now %.4gT\n", i + 1,
                        ownBuild["slates"][i].value("name", "").c_str(), checked,
                        qPrintable(spots.empty() ? QString() : spots.front().text), spots.empty() ? 0.0 : spots.front().dps / 1e12,
                        spots.empty() ? 0.0 : spots.back().dps / 1e12, here != spots.end() ? here->dps / 1e12 : 0.0);
        }
        check(ownMatches, "the owner's slate board: where each slate is now matches the build's DPS");
        {
            // The Slate Inventory search reads names and talents, not the file's field names (bug review, 2026-11-03).
            nlohmann::json bagBuild = ownBuild;
            for (auto& s : bagBuild["slates"]) s.erase("cell");
            SlateEditor bagTab(data.slates);
            bagTab.setBuild(&bagBuild);
            QLineEdit* search = nullptr;
            for (QLineEdit* e : bagTab.findChildren<QLineEdit*>())
                if (e->placeholderText() == "Search the inventory by name or talent") search = e;
            auto shown = [&bagTab] {
                int n = 0;
                for (ItemTile* t : bagTab.findChildren<ItemTile*>()) n += t->isHidden() ? 0 : 1;
                return n;
            };
            const int all = shown();
            int byField = -1, byName = -1;
            const QString name = QString::fromStdString(bagBuild["slates"][0].value("name", ""));
            if (search) {
                search->setText("rotation");
                byField = shown();
                search->setText(name);
                byName = shown();
            }
            std::printf("    slate inventory: %d shown, \"rotation\" %d, \"%s\" %d\n", all, byField, qPrintable(name), byName);
            check(search && all == static_cast<int>(bagBuild["slates"].size()) && byField == 0 && byName >= 1,
                  "the Slate Inventory search finds a slate by its name, not by the file's field names");
        }
        // A real hover: entering a board cell under a slate shows its card, and resting there (the tooltip event) adds
        // the DPS part.
        {
            ownSlates.resize(1200, 800);
            ownSlates.show();
            for (int k = 0; k < 3; ++k) QApplication::processEvents();
            QString entered, shown;
            for (QToolButton* cell : ownSlates.findChildren<QToolButton*>()) {
                if (!cell->property("col").isValid() || !cell->isVisible()) continue;
                QEvent enter(QEvent::Enter);
                QApplication::sendEvent(cell, &enter);
                auto* card = ownSlates.findChild<ItemCardPopup*>();
                if (!card || !card->isVisible()) continue;
                auto cardText = [card] {
                    QStringList t;
                    for (QLabel* l : card->findChildren<QLabel*>()) t << l->text();
                    return t.join(" / ");
                };
                entered = cardText();
                QHelpEvent hover(QEvent::ToolTip, cell->rect().center(), cell->mapToGlobal(cell->rect().center()));
                QApplication::sendEvent(cell, &hover);
                const QString waiting = cardText();
                QElapsedTimer wait;   // the DPS is worked out on other threads, and the card filled in when it comes
                wait.start();
                while (!cardText().contains("Without it:") && wait.elapsed() < 60000) QApplication::processEvents(QEventLoop::AllEvents, 50);
                std::printf("    while working: %s (%lld ms)\n", qPrintable(waiting.right(80)), static_cast<long long>(wait.elapsed()));
                shown = cardText();
                QEvent leave(QEvent::Leave);
                QApplication::sendEvent(cell, &leave);
                break;
            }
            std::printf("    hovered cell card: %s\n", qPrintable(shown.left(400)));
            check(entered.contains("Talent Nodes") && !entered.contains("Without it:") && shown.contains("Without it:"),
                  "hovering a slate on the board shows its card, with the DPS worked out in the background once the pointer rests");
        }

        // Share codes: a build survives the round trip, line breaks in a pasted code are ignored, junk is refused.
        const QString code = sharecode::encode(myth);
        QString wrapped = code;
        for (qsizetype i = 80; i < wrapped.size(); i += 81) wrapped.insert(i, '\n');
        const auto back = sharecode::decode("  " + wrapped + "\n");
        std::printf("    share code: %lld characters (build file %zu)\n", static_cast<long long>(code.size()), myth.dump(1).size());
        check(code.startsWith("TOB1:") && back && *back == myth && !sharecode::decode("TOB1:not-a-build") &&
                  !sharecode::decode("hello") && shareCodeNeedsBuildFields() && shareCodeReports(game, myth),
              "share codes round-trip a build and refuse anything else (no build field, a wrong declared length, too long)");
    }
    {
        // An older build's "Custom" gear item becomes Extra modifiers; the DPS is the same.
        nlohmann::json custom = build;
        custom["inventory"].push_back({{"id", 99}, {"slot", "Custom"}, {"name", "Custom modifiers"}, {"lines", {"+10% damage"}}});
        custom["equipped"]["Custom"] = 99;
        custom["items"].push_back({{"slot", "Custom"}, {"name", "Custom modifiers"}, {"lines", {"+10% damage"}}});
        const double withItem = tob::calculateMainSkillDps(tob::loadBuild(game, custom)).dps;
        GearEditor moved(data);
        moved.setBuild(&custom);
        check(custom["extra_lines"] == nlohmann::json{"+10% damage"} && !custom["equipped"].contains("Custom") &&
                  custom["inventory"].size() == build["inventory"].size(),
              "a Custom gear item moves to Extra modifiers");
        check(std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, custom)).dps - withItem) <= withItem * 1e-9,
              "same DPS after moving Custom lines");
    }
    check(std::abs(after - before) <= before * 1e-9, "same DPS after migration");

    // Active slots list active skills only, passive slots passive skills only (alpha bug: auras in active slots).
    {
        SkillsEditor slotsEditor(game.skills, game.traits);
        auto combos = slotsEditor.findChildren<QComboBox*>();
        // Vigilant's "Merged with" and a Module's variant
        combos.removeIf([](const QComboBox* c) { return c->objectName() == "mergedMagus" || c->objectName() == "moduleVariant"; });
        check(combos.size() >= 9 && combos[0]->findText("Precise: Frigid Domain") < 0 && combos[0]->findText("Homing Frost Bolt") > 0 &&
                  combos[5]->findText("Homing Frost Bolt") < 0 && combos[5]->findText("Precise: Frigid Domain") > 0,
              "active and passive slots list their own skills");
    }
    // The support dropdowns rank their options by DPS, best first, each with its change (the current one ±0%).
    {
        nlohmann::json ranked = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        SkillsEditor rankTab(game.skills, game.traits);
        rankTab.setDpsFunction([&](const nlohmann::json& b) { return tob::buildDps(game, b); });
        rankTab.setBuild(&ranked);
        QElapsedTimer timer;
        timer.start();
        QComboBox* slot2 = nullptr;
        int rankedSlot = 0;
        for (int k = 1; k < 5 && !slot2; ++k)   // a slot a hero trait does not lock
            if (QComboBox* c = rankTab.rankSupportsForTest(k); c->count() > 0 && c->itemData(0, Qt::UserRole + 7).isValid()) {
                slot2 = c;
                rankedSlot = k;
            }
        const qint64 ms = timer.elapsed();
        if (!slot2) slot2 = rankTab.rankSupportsForTest(1);
        bool sorted = slot2->count() > 10, currentZero = false;
        const int first = slot2->itemText(0) == "(empty)" ? 1 : 0;   // "(empty)" stays pinned at the top
        for (int i = 0; i < slot2->count(); ++i) {
            const QVariant v = slot2->itemData(i, Qt::UserRole + 7);
            if (i < first) continue;
            sorted = sorted && v.isValid() && (i == first || v.toDouble() <= slot2->itemData(i - 1, Qt::UserRole + 7).toDouble());
            if (i == slot2->currentIndex()) currentZero = std::abs(v.toDouble()) < 1e-12;
        }
        std::printf("    ranked %d supports in %lld ms\n", slot2->count(), static_cast<long long>(ms));
        check(sorted && currentZero, "a support dropdown lists its options by DPS, best first, the current one at 0%");
        if (const char* shot = env("TOB_RANK_SHOT")) {   // optional picture of the open list, for a visual check
            rankTab.resize(1200, 800);
            rankTab.show();
            slot2->showPopup();
            QApplication::processEvents();
            slot2->view()->window()->grab().save(shot);
            slot2->hidePopup();
        }
        // Dev: TOB_RANK_BUILD=<build.json> times the ranking of each support slot of that build's first skill.
        if (const char* path = env("TOB_RANK_BUILD")) {
            nlohmann::json timed = readJson(path);
            SkillsEditor timedTab(game.skills, game.traits);
            timedTab.setModuleAffixes(game.moduleAffixes);
            timedTab.setDpsFunction([&](const nlohmann::json& b) { return tob::buildDps(game, b); });
            timedTab.setBuild(&timed);
            for (int k = 0; k < 5; ++k) {
                QElapsedTimer t;
                t.start();
                const QComboBox* c = timedTab.rankSupportsForTest(k);
                std::printf("    %s slot %d: %d options in %lld ms\n", path, k + 1, c->count(), static_cast<long long>(t.elapsed()));
            }
        }
        const qint64 again = [&] { QElapsedTimer t; t.start(); rankTab.rankSupportsForTest(rankedSlot); return t.elapsed(); }();
        check(again < 200, "opening it again on the same build reuses the ranking");
        // A support whose build cannot be worked out (the DPS function throws on a worker) goes last, unlabelled.
        nlohmann::json failing = ranked;
        SkillsEditor failTab(game.skills, game.traits);
        QString bad;   // a support the build does not use anywhere yet
        for (int i = 0; i < slot2->count() && bad.isEmpty(); ++i)
            if (slot2->itemText(i) != "(empty)" &&
                failing.dump().find("\"" + slot2->itemText(i).toStdString() + "\"") == std::string::npos)
                bad = slot2->itemText(i);
        failTab.setDpsFunction([&](const nlohmann::json& b) {
            if (b.dump().find("\"" + bad.toStdString() + "\"") != std::string::npos) throw std::runtime_error("test");
            return tob::buildDps(game, b);
        });
        failTab.setBuild(&failing);
        QComboBox* failed = failTab.rankSupportsForTest(rankedSlot);
        const int last = failed->count() - 1;
        check(!bad.isEmpty() && last > 0 && failed->itemText(last) == bad && !failed->itemData(last, Qt::UserRole + 7).isValid(),
              "a support whose DPS cannot be worked out is listed last, with no change shown");
    }
    // A roll slider whose own change re-sets its editor (the Pact page's Fate rolls) must survive: the same text moves
    // the slider in place, other text replaces it only after the signal returns. Before, the slider was deleted inside
    // its valueChanged and its timer later fired at freed memory.
    {
        RollEditor roll;
        const QString line = "+(10-20)% Slow Effect Mitigation";
        roll.setText(line);
        int resets = 0;
        QObject::connect(&roll, &RollEditor::changed, &roll, [&] {
            ++resets;
            roll.setText(line, roll.values());
            if (resets == 2) roll.setText("+(1-5)% Movement Speed");
        });
        QSlider* slider = roll.findChild<QSlider*>();
        slider->setValue(7);
        check(resets == 1 && roll.findChild<QSlider*>() == slider && roll.resolved() == "+17% Slow Effect Mitigation",
              "a Fate roll set from its own slider keeps the slider and its value");
        slider->setValue(3);
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        const auto sliders = roll.findChildren<QSlider*>();
        check(resets == 2 && sliders.size() == 1 && roll.resolved().contains("Movement Speed"),
              "a roll replaced from its own slider swaps the slider after the signal");
    }
    // Gem levels: below 20 is saved and lowers DPS; back at 20 the key goes and DPS returns.
    {
        nlohmann::json leveled = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        SkillsEditor levels(game.skills, game.traits);
        levels.setBuild(&leveled);
        const double at20 = tob::calculateMainSkillDps(tob::loadBuild(game, leveled)).dps;
        QSpinBox* mainLevel = nullptr;
        int levelBoxes = 0;
        for (QSpinBox* box : levels.findChildren<QSpinBox*>())
            if (box->prefix() == "Lv ") {
                if (!mainLevel) mainLevel = box;
                ++levelBoxes;
            }
        // 5 active + 4 passive + 5 support slots, and the 3 Special Ammo slots (hidden without Ranger of Glory).
        check(mainLevel && levelBoxes == 17 && mainLevel->isEnabled() && mainLevel->value() == 20,
              "every skill and support slot has a gem level box");
        if (const char* shot = env("TOB_SKILLS_SHOT")) {   // optional screenshot for a visual check
            setSkillIconDir(iconDir);
            levels.setBuild(&leveled);
            levels.setEnergy(188, 175);
            levels.resize(1300, 720);
            levels.show();
            QApplication::processEvents();
            levels.grab().save(shot);
        }
        if (mainLevel) {
            mainLevel->setValue(15);
            const double at15 = tob::calculateMainSkillDps(tob::loadBuild(game, leveled)).dps;
            check(leveled["skills"]["active"][0].value("level", 0) == 15 && at15 < at20, "a level-15 main skill deals less");
            mainLevel->setValue(20);
            check(!leveled["skills"]["active"][0].contains("level") &&
                      std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, leveled)).dps - at20) <= at20 * 1e-9,
                  "back at level 20 the build is unchanged");
        }
        // Item Energy: saved on the inventory item, mirrored to worn gear, and counted by the engine.
        GearEditor gearEnergy(data);
        gearEnergy.setBuild(&leveled);
        QSpinBox* energy = nullptr;
        for (QSpinBox* box : gearEnergy.findChildren<QSpinBox*>())
            if (box->toolTip().contains("Energy")) energy = box;
        const double energyBefore = tob::loadBuild(game, leveled).config.var("energy").value_or(-1);
        const auto& first = leveled["inventory"][0];
        bool worn = false;
        for (const auto& [slot, id] : leveled["equipped"].items()) worn = worn || id == first["id"];
        if (energy) energy->setValue(40);
        const double energyAfter = tob::loadBuild(game, leveled).config.var("energy").value_or(-1);
        check(energy && (energy->maximum() == 61 || energy->maximum() == 122) &&
                  leveled["inventory"][0].value("energy", 0) == 40 && energyAfter - energyBefore == (worn ? 40 : 0),
              "item Energy is saved and counted when worn");
    }
    // Hover cards (owner, 2026-11-02): hovering a skill or support, on a hexagon or in a dropdown, shows its card with a
    // Tags section of coloured bubbles, at the level the DPS uses. TOB_SKILLCARD_SHOT=<png> saves examples.
    {
        nlohmann::json gemma = readJson(dataDir / "builds" / "Min_Maxed_Gemma2_Chromeshot.json");
        SkillsEditor::normalize(gemma, game.skills);
        setSkillIconDir(iconDir);
        SkillsEditor cards(game.skills, game.traits);
        cards.setBuild(&gemma);
        cards.setSkillLevels(tob::loadBuild(game, gemma).skillLevels);
        cards.setDpsFunction([&](const nlohmann::json& b) { return tob::calculateMainSkillDps(tob::loadBuild(game, b)).dps; });
        cards.selectSkillForTest("active", 0);
        cards.resize(1300, 760);
        cards.show();
        QApplication::processEvents();
        const auto [mainName, mainLevel] = cards.cardForTest("active:0");
        check(mainName == "Chromatic Shot" && mainLevel == 33, "the main skill's card shows it at its DPS level (33)");
        const auto [supName, supLevel] = cards.cardForTest("support:0");
        check(supName == "Spell Tangle" && supLevel == 28, "a support's card shows it at its level on this skill (28)");
        check(cards.cardForTest("active:7").first.isEmpty(), "an empty slot has no card");
        // A real hover: the tooltip event on the centre hexagon brings the card up; leaving hides it.
        HexButton* centre = nullptr;
        for (HexButton* hex : cards.findChildren<HexButton*>())
            if (hex->property("tobCard").toString() == "centre") centre = hex;
        bool shown = false;
        if (centre) {
            QHelpEvent hover(QEvent::ToolTip, QPoint(10, 10), centre->mapToGlobal(QPoint(10, 10)));
            QApplication::sendEvent(centre, &hover);
            QApplication::processEvents();
            shown = SkillCard::instance()->isVisible();
        }
        check(shown, "hovering the selected skill's hexagon shows its card");
        const QStringList chromatic = SkillCard::linesAt(game.skills["Chromatic Shot"], 33);
        check(!chromatic.isEmpty() && chromatic.join(" ").contains("Projectile"), "the card's lines come from its level table");
        check(tagColor("Fire") != tagColor("Cold") && tagColor("Some New Tag") == tagColor("Some New Tag"),
              "tags have their own colours, a new tag a steady one");
        const char* shot = env("TOB_SKILLCARD_SHOT");
        const QString base = shot ? QString(shot).chopped(4) : QString();
        // The tab with the card where the hover puts it, for the centre skill and a support hexagon.
        auto hoverShot = [&](const QString& where, const QString& file) {
            for (HexButton* hex : cards.findChildren<HexButton*>())
                if (hex->property("tobCard").toString() == where) {
                    QHelpEvent hover(QEvent::ToolTip, QPoint(10, 10), hex->mapToGlobal(QPoint(10, 10)));
                    QApplication::sendEvent(hex, &hover);
                    QApplication::processEvents();
                    QPixmap tab = cards.grab();
                    QPainter paint(&tab);
                    paint.drawPixmap(SkillCard::instance()->pos() - cards.mapToGlobal(QPoint(0, 0)), SkillCard::instance()->grab());
                    paint.end();
                    tab.save(base + "_" + file + ".png");
                    SkillCard::instance()->grab().save(base + "_" + file + "_card.png");
                }
        };
        if (shot && shown) {
            SkillCard::instance()->grab().save(base + "_main.png");
            hoverShot("centre", "hover_centre");
            hoverShot("support:0", "hover_support");
            hoverShot("passive:3", "hover_passive");
        }
        // Each kind once: an Aura (passive), a canvas support, a support slot with its DPS note, a Module.
        const std::vector<std::tuple<QString, int, QString, QString>> examples = {
            {"Precise: Frigid Domain", 20, QString(), "aura"},
            {"Chromatic Shot: Condensed Cold (Noble)", 27, QString(), "noble"},
            {"Multiple Projectiles", 24, cards.supportTooltip(3, "Multiple Projectiles"), "support"},
            {"Module: Dwarven Automaton", 20, QString(), "module"},
            {"Arcane Circle", 20, QString(), "empower"}};
        for (const auto& [name, level, note, file] : examples) {
            SkillCard::showFor(&game.skills[name.toStdString()], name, level, note, QRect(100, 100, 40, 40));
            QApplication::processEvents();
            check(SkillCard::instance()->isVisible(), (name + "'s card shows").toStdString());
            if (shot) SkillCard::instance()->grab().save(base + "_" + file + ".png");
        }
        // Noble and Magnificent supports show their stars and rolled lines with the roll's tier; Activation Mediums
        // each rolled line with its own tier (as the gear section's boxes).
        const SkillCard::Roll noble = cards.supportRollForTest(4);
        check(noble.stars == 5 && noble.starBonus == 20.0 && noble.rolled.size() == 1 && noble.rolled[0].second == 0 &&
                  noble.rolled[0].first.contains("+30% additional Hit Damage") && !noble.fixed.join(" ").contains("+20%"),
              "a 5-star T0 Noble support's card: 5 stars (+20%), its +30% roll at T0, the star line not repeated");
        const SkillCard::Roll magnificent = cards.supportRollForTest(2);
        check(magnificent.stars == 5 && !magnificent.rolled.empty() && magnificent.rolled[0].second == 0,
              "a Magnificent support's card shows its stars and T0 roll");
        if (shot) {
            hoverShot("support:4", "hover_noble");
            hoverShot("support:2", "hover_magnificent");
        }
        cards.selectSkillForTest("active", 1);   // Ice Bond: Activation Medium: Elite at T2 and T1
        QApplication::processEvents();
        const SkillCard::Roll medium = cards.supportRollForTest(0);
        check(medium.stars == 0 && medium.rolled.size() == 2 && medium.rolled[0].second == 2 && medium.rolled[1].second == 1 &&
                  medium.rolled[0].first.contains("10"),
              "an Activation Medium's card shows each rolled line with its tier (T2 10%, T1)");
        if (shot) hoverShot("support:0", "hover_medium");
        check(cards.supportRollForTest(1).rolled.empty(), "a levelled support has no roll");
        // Near the screen's right edge the card opens to the left, and always stays wholly on the screen.
        if (const QScreen* screen = QGuiApplication::primaryScreen()) {
            const QRect area = screen->availableGeometry();
            bool inside = true;
            for (const QRect& anchor : {QRect(area.right() - 60, 80, 50, 50), QRect(area.right() - 300, area.bottom() - 20, 50, 50),
                                        QRect(area.left() + 5, area.top(), 50, 50)}) {
                SkillCard::showFor(&game.skills["Spell Tangle"], "Spell Tangle", 28, cards.supportTooltip(0, "Spell Tangle"), anchor);
                QApplication::processEvents();
                inside = inside && area.contains(SkillCard::instance()->frameGeometry());
            }
            check(inside, "the card stays on the screen beside hexagons at its edges");
        }
        // The pickers that replace the dropdowns (owner, 2026-11-02): a skill slot lists its kind's skills with a search
        // and a tag filter ("All" at the start, picked tags narrow the list); a support picker lists the supports that
        // fit the skill and are not on it, shows the skill's five slots, fills the free ones in order or changes the one
        // clicked, with each change's Energy.
        {
            std::unique_ptr<SkillPicker> skills = cards.skillPicker("active", 0);
            const QStringList all = skills->shownForTest();
            check(all.contains("Chromatic Shot") && !all.contains("Precise: Frigid Domain") && !all.contains("Spell Tangle"),
                  "an active slot's picker lists active skills only");
            skills->searchForTest("chromatic");
            const QStringList found = skills->shownForTest();
            skills->searchForTest("");
            check(found.contains("Chromatic Shot") && found.size() < all.size(), "the skill picker's search narrows the list");
            skills->setTagPickedForTest("Spell", true);
            const QStringList spells = skills->shownForTest();
            skills->setTagPickedForTest("Area", true);
            const QStringList spellArea = skills->shownForTest();
            skills->allTagsForTest();
            check(spells.contains("Chromatic Shot") && !spells.isEmpty() && spells.size() < all.size() &&
                      spellArea.size() <= spells.size() && spellArea.size() < all.size() && skills->shownForTest() == all,
                  "a picked tag shows only its skills, a second narrows them, All shows every skill");
            if (shot) {
                skills->setTagPickedForTest("Spell", true);
                skills->resize(1200, 780);
                skills->show();
                QApplication::processEvents();
                skills->grab().save(base + "_picker_skill.png");
                skills->hide();
            }

            // Myth, 2026-11-03: a skill's name on the left only selects its slot; the board's skill hexagon opens the
            // picker for it.
            {
                QString opened;
                auto watchModal = [&opened] {
                    QTimer::singleShot(0, [&opened] {
                        if (QWidget* modal = QApplication::activeModalWidget()) {
                            opened = modal->metaObject()->className();
                            static_cast<QDialog*>(modal)->reject();
                        }
                    });
                };
                auto* name = cards.findChild<QPushButton*>("pickActive_2");
                auto* skillHex = cards.findChild<HexButton*>("skillCentre");
                watchModal();
                if (name) name->click();
                QApplication::processEvents();
                const bool selectOnly = name && opened.isEmpty() && cards.selectedSkillForTest() == std::make_pair(std::string("active"), 2);
                watchModal();
                if (skillHex) skillHex->click();
                QApplication::processEvents();
                check(selectOnly && opened == "SkillPicker" && cards.selectedSkillForTest().second == 2,
                      "a skill name on the left selects its slot; the board's skill hexagon opens the skill picker");
            }
            cards.selectSkillForTest("active", 1);   // Ice Bond: Medium, Mass Effect, Well-Fought Battle, 2 empty slots
            QApplication::processEvents();
            std::unique_ptr<SkillPicker> supports = cards.supportPicker(3);
            const QStringList offered = supports ? supports->shownForTest() : QStringList();
            std::string why;
            const bool spellTangleOut = tob::supportFits(game.skills, "Ice Bond", "Spell Tangle", &why) == tob::SupportFit::DoesNotFit;
            check(supports && !offered.isEmpty() && !offered.contains("Mass Effect") && !offered.contains("Well-Fought Battle") &&
                      (!spellTangleOut || !offered.contains("Spell Tangle")) &&
                      std::none_of(offered.begin(), offered.end(), [](const QString& n) { return n.contains("(Noble)") && !n.startsWith("Ice Bond:"); }),
                  "the support picker leaves out supports on the skill and those that cannot support it");
            const QStringList strip = supports ? supports->stripForTest() : QStringList();
            check(strip.size() == 5 && strip[1] == "Mass Effect" && strip[2] == "Well-Fought Battle" && strip[3] == "-" && strip[4] == "-",
                  "the support picker shows the skill's five slots with their supports");
            auto ownSlot = [](const QString& n) {
                return n.startsWith("Activation Medium") || n.contains("(Noble)") || n.contains("(Magnificent)");
            };
            check(std::none_of(offered.begin(), offered.end(), ownSlot),
                  "with slot 4 next, no Activation Medium, Magnificent or Noble support is listed");
            QStringList three;
            for (const QString& n : offered)
                if (three.size() < 3 && !ownSlot(n)) three << n;
            if (supports) {
                supports->clickSlotForTest(0);   // slot 1 clicked: Activation Mediums show
                const QStringList atOne = supports->shownForTest();
                supports->clickSlotForTest(0);
                const QStringList afterOne = supports->shownForTest();
                check(std::any_of(atOne.begin(), atOne.end(), [](const QString& n) { return n.startsWith("Activation Medium"); }) &&
                          std::none_of(atOne.begin(), atOne.end(), [](const QString& n) { return n.contains("(Noble)") || n.contains("(Magnificent)"); }) &&
                          std::none_of(afterOne.begin(), afterOne.end(), ownSlot),
                      "Activation Mediums show only with slot 1 clicked");
                supports->clickSlotForTest(4);   // slot 5 clicked: Noble supports (when any fit) and no Mediums
                const QStringList atFive = supports->shownForTest();
                QString noble;
                for (const QString& n : atFive)
                    if (noble.isEmpty() && n.contains("(Noble)")) noble = n;
                check(std::none_of(atFive.begin(), atFive.end(), [](const QString& n) { return n.startsWith("Activation Medium"); }),
                      "with slot 5 clicked, no Activation Medium is listed");
                if (!noble.isEmpty()) {   // with slot 4 empty, a Noble support in slot 5 waits
                    supports->clickForTest(noble);
                    check(supports->stripForTest()[4] == noble && !supports->canEquipForTest(),
                          "a Noble support goes in slot 5, and with slot 4 empty it cannot be equipped");
                    supports->clickForTest(noble);
                }
                supports->clickSlotForTest(4);
            }
            if (supports && three.size() == 3) {
                const double openedChange = supports->changeForTest(three[2]);
                supports->clickForTest(three[0]);
                supports->waitRanksForTest();   // worked out again for slot 5, with the picked one in slot 4
                const double picked = supports->changeForTest(three[0]), next = supports->changeForTest(three[2]);
                std::cout << "    live picker changes: " << three[2].toStdString() << " " << openedChange << " -> " << next << ", "
                          << three[0].toStdString() << " adds " << picked << "\n";
                check(!std::isnan(picked) && !std::isnan(next) && !std::isnan(openedChange),
                      "the support picker's DPS changes are worked out again with a picked support in place");
                supports->clickForTest(three[1]);
                auto places = supports->placements();
                check(places.size() == 2 && places[0].slot == 3 && places[0].energy == 50.0 && places[1].slot == 4 &&
                          places[1].energy == 100.0 && supports->canEquipForTest(),
                      "two picked supports fill the free slots 4 and 5, +50 and +100 Energy");
                supports->clickSlotForTest(1);   // Mass Effect: change only that one
                supports->clickForTest(three[2]);
                places = supports->placements();
                check(supports->stripForTest()[1] == three[2] + "<-Mass Effect" && places.size() == 3 && places[0].slot == 1 &&
                          places[0].energy == 0.0,
                      "a clicked slot takes the next pick in place of its support, for no Energy");
                if (shot) {
                    supports->resize(1200, 900);
                    supports->show();
                    QApplication::processEvents();
                    supports->grab().save(base + "_picker_support.png");
                    supports->hide();
                }
                supports->clickForTest(three[2]);   // a second click undoes it
                places = supports->placements();
                check(supports->stripForTest()[1] == "Mass Effect" && places.size() == 2, "clicking a picked support again undoes it");
                check(cards.applySupports(places) == 2 && gemma["skills"]["active"][1]["supports"][3].value("name", "") == three[0].toStdString() &&
                          gemma["skills"]["active"][1]["supports"][4].value("name", "") == three[1].toStdString(),
                      "Equip puts the picked supports on the skill");
            }
            if (shot) {   // the board at a large window: its slots keep their spacing
                cards.resize(1700, 1000);
                QApplication::processEvents();
                cards.grab().save(base + "_board_large.png");
                cards.resize(1300, 760);
            }
            cards.selectSkillForTest("active", 0);
        }
        // A support dropdown's DPS note: the same text from the ranked list's figures as from a new calculation.
        cards.selectSkillForTest("active", 0);
        const QString uncached = cards.supportTooltip(3, "Projectile Penetration");
        cards.rankSupportsForTest(3);
        check(!uncached.isEmpty() && cards.supportTooltip(3, "Projectile Penetration") == uncached,
              "a ranked dropdown's DPS note matches a new calculation's");
        // A card of its own: opening a picker above closes any card.
        SkillCard::showFor(&game.skills["Spell Tangle"], "Spell Tangle", 28, QString(), QRect(100, 100, 40, 40));
        QApplication::processEvents();
        SkillCard::hideCard();
        check(SkillCard::instance()->isVisible(), "leaving keeps the card a moment, for the next hover");
        {
            QElapsedTimer waited;
            waited.start();
            while (SkillCard::instance()->isVisible() && waited.elapsed() < 1000) QApplication::processEvents();
        }
        check(!SkillCard::instance()->isVisible(), "the card hides after that moment");
        SkillCard::hideNow();
    }
    // Drag and drop: slot rules for supports, trait slots fixed, skills swapping with the main slot.
    {
        nlohmann::json moved = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        SkillsEditor drag(game.skills, game.traits);
        drag.setBuild(&moved);
        const double start = tob::calculateMainSkillDps(tob::loadBuild(game, moved)).dps;
        // Main skill: Activation Medium in 1, Clockwork Core (trait) in 2, Magnificent in 3, Noble in 5.
        check(!drag.canMoveSupport(3, 1) && !drag.canMoveSupport(1, 3), "the trait's Clockwork Core slot is fixed");
        check(!drag.moveSupport(2, 0) && !drag.moveSupport(4, 0) && !drag.moveSupport(0, 2) && !drag.moveSupport(2, 3),
              "Mediums, Magnificent and Noble supports stay in their slots");
        const auto& active = moved["skills"]["active"];
        const std::string main = active[0].value("name", ""), second = active[1].value("name", "");
        check(drag.moveSkill("active", 0, 1) && moved["skills"]["main"] == second && active[1].value("name", "") == main &&
                  !active[1]["supports"][1].is_object(),
              "a skill dragged out of slot 1 leaves the trait's support behind");
        check(drag.moveSkill("active", 1, 0) && moved["skills"]["main"] == main &&
                  active[0]["supports"][1].value("name", "") == "Clockwork Core" &&
                  std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, moved)).dps - start) <= start * 1e-9,
              "dragged back, the trait places Clockwork Core again and DPS is unchanged");
        // Slot 4 holds Selves of All Realms, placed by Spacetime Overlord: a skill cannot be dragged there, so slot 5.
        moved["skills"]["active"][2]["supports"] = {{{"name", "Multiple Projectiles"}}, nullptr, nullptr, nullptr, nullptr};
        moved["skills"]["active"][2]["supports"][1] = {{"name", "Multistrike"}};
        check(drag.moveSkill("active", 2, 4) && !drag.canMoveSupport(0, 3) && !drag.canMoveSupport(1, 3) &&
                  !drag.canMoveSupport(0, 2) && drag.moveSupport(0, 1) &&
                  moved["skills"]["active"][4]["supports"][1].value("name", "") == "Multiple Projectiles",
              "plain supports swap, but cannot leave a gap before a used slot");
        nlohmann::json& three = moved["skills"]["active"][4]["supports"];
        three = {{{"name", "Multiple Projectiles"}}, {{"name", "Multistrike"}}, {{"name", "Recuperation"}}, nullptr, nullptr};
        check(!drag.canRemoveSupport(3) && drag.removeSupport(0) && !three[0].is_object() &&
                  three[1].value("name", "") == "Multistrike" && three[2].value("name", "") == "Recuperation" &&
                  drag.removeSupport(2) && three[1].value("name", "") == "Multistrike" && !three[2].is_object(),
              "removing a support empties only its slot");
        nlohmann::json gap = moved;
        SkillsEditor::normalize(gap, game.skills);
        check(!gap["skills"]["active"][4]["supports"][0].is_object() &&
                  gap["skills"]["active"][4]["supports"][1].value("name", "") == "Multistrike",
              "an emptied slot stays empty when the build loads again");
        drag.selectSkillForTest("active", 0);
        auto& mainSupports = moved["skills"]["active"][0]["supports"];
        check(drag.removeSupport(3) && !mainSupports[3].is_object() &&
                  mainSupports[4].value("name", "").ends_with("(Noble)"),
              "a support before a Noble can be removed; the Noble stays in its slot");
        // A build listing supports without slots fills slots 1, 2, 3 in order.
        nlohmann::json loose = moved;
        loose["skills"]["active"][3]["supports"] = nlohmann::json::array(
            {{{"name", "Multiple Projectiles"}}, {{"name", "Multistrike"}}, {{"name", "Recuperation"}}});
        SkillsEditor::normalize(loose, game.skills);
        const auto& packed = loose["skills"]["active"][3]["supports"];
        check(packed.size() == 5 && packed[0].is_object() && packed[1].is_object() && packed[2].is_object() &&
                  !packed[3].is_object() && !packed[4].is_object(),
              "supports fill slots in order with no gaps");
        check(!drag.moveSkill("passive", 0, 0), "dropping a skill on its own slot does nothing");
    }

    // Immolating World puts True Flame Immolation in slot 1 (owner, 2026-10-28), keeping the slot's supports, and only
    // the item does: no picker lists it.
    {
        nlohmann::json granted = {
            {"skills", {{"main", "Homing Frost Bolt"},
                        {"active", {{{"name", "Homing Frost Bolt"}, {"supports", {{{"name", "Overload"}}}}}}}}},
            {"items", {{{"slot", "Amulet"}, {"name", "Immolating World"},
                        {"lines", {"Replaces the Main Skill with Lv. 23 True Flame Immolation"}}}}}};
        SkillsEditor::normalize(granted, game.skills);
        const auto& first = granted["skills"]["active"][0];
        check(first.value("name", "") == "True Flame Immolation" && first.value("level", 0) == 23 &&
                  first.value("granted_by", "") == "Immolating World" && granted["skills"]["main"] == "True Flame Immolation" &&
                  first["supports"][0].value("name", "") == "Overload",
              "an item that replaces the main skill puts its skill in slot 1, with the slot's supports");
        {   // what an item or a trait gives stays put (owner, 2026-11-02)
            nlohmann::json locked = granted;
            locked["skills"]["active"][1] = {{"name", "Chromatic Shot"},
                                             {"supports", {{{"name", "Overload"}}, {{"name", "Mass Effect"}, {"trait", true}}}}};
            SkillsEditor given(game.skills, game.traits);
            given.setBuild(&locked);
            const bool skillHeld = given.skillLocked("active", 0) && !given.skillLocked("active", 1) &&
                                   !given.setSkillAt("active", 0, "Chromatic Shot") && !given.moveSkill("active", 0, 1) &&
                                   locked["skills"]["active"][0].value("name", "") == "True Flame Immolation";
            given.selectSkillForTest("active", 1);
            std::unique_ptr<SkillPicker> picker = given.supportPicker(1);
            const QStringList strip = picker ? picker->stripForTest() : QStringList();
            if (picker) picker->clickSlotForTest(1);   // a trait's slot takes no click
            const bool supportHeld = !given.canRemoveSupport(1) && !given.removeSupport(1) && given.canRemoveSupport(0) &&
                                     picker && strip[1] == "Mass Effect" && picker->stripForTest() == strip &&
                                     given.applySupports({{1, 0.0, "Overload"}}) == 0 &&
                                     locked["skills"]["active"][1]["supports"][1].value("name", "") == "Mass Effect";
            check(skillHeld && supportHeld,
                  "a skill an item gives and a support a trait places are not replaced, removed or moved");
        }
        granted["items"] = nlohmann::json::array();
        check(SkillsEditor::applyGrantedMain(granted, game.skills) &&
                  granted["skills"]["active"][0].value("name", "x").empty() && granted["skills"]["main"] == "",
              "taking the item off empties slot 1");
        const auto* card = game.skills.contains("True Flame Immolation") ? &game.skills["True Flame Immolation"] : nullptr;
        check(card && card->contains("granted_by") && card->value("id", 0) == 7352,
              "True Flame Immolation is in the skill data (game id 7352), marked as granted by an item");
    }
    // The Scent Bottles' Ingredients (Sage), on the Hero page's Scent Bottle tab (owner, 2026-10-31): two from Licorice
    // Note and one from Pungent Stimulant Salt on the Basic Scent Bottle (the second active slot's Elixir); the engine
    // reads their effects at the trait levels.
    {
        nlohmann::json sage = {{"traits", {{"tree", "Licorice_Note"},
                                           {"nodes", {{{"name", "Licorice Note"}, {"level", 1}},
                                                      {{"name", "Pungent Stimulant Salt"}, {"level", 3}}}}}},
                               {"hero_memories", {{{"slot", "Origin"}, {"name", "Memory of Origin"}, {"lines", nlohmann::json::array()},
                                                   {"trait_level_bonus", 3}}}},
                               {"skills", {{"main", "Homing Frost Bolt"},
                                           {"active", {{{"name", "Homing Frost Bolt"}}, {{"name", "Scorpion Stinger Distillate"}}}}}}};
        HeroEditor sageHero(game.traits, data.crafting);
        sageHero.setSkills(game.skills);
        sageHero.setBuild(&sage);
        const auto bottleSlots = sageHero.ingredientSlots("basic");
        // Three options a slot, one kind each (owner, 2026-10-31): Licorice Note's Damage and Defense Ingredients, then
        // Pungent Stimulant Salt's Functional ones.
        check(bottleSlots.size() == 3 && bottleSlots[0] == QStringList({"Razor Leaf", "Twinspine Flower", "Scattered Spore"}) &&
                  bottleSlots[1] == QStringList({"Resilient Moss", "Spectral Stamen", "Prismatic Vine"}) &&
                  bottleSlots[2] == QStringList({"Husk", "Sword Lily Leaf", "Tumbleweed Seed"}) &&
                  sageHero.ingredientSlots("special").empty(),
              "the Basic Scent Bottle's slots: Damage, Defense, then Functional Ingredients, three each");
        sageHero.pickIngredient("basic", 0, "Scattered Spore");
        sageHero.pickIngredient("basic", 2, "Husk");
        const nlohmann::json ingredients = sage["skills"]["active"][1].value("ingredients", nlohmann::json::array());
        check(ingredients == nlohmann::json::array({"Scattered Spore", "", "Husk"}), "picked Ingredients are saved on the Elixir");
        const tob::BuildState state = tob::loadBuild(game, sage);
        check(state.elixirs.size() == 1 && state.elixirs[0].scentBottle && state.elixirs[0].sporeValue == 5.0 &&
                  state.elixirs[0].huskProgress == 5.0,
              "the engine reads Scattered Spore (+5%) and Husk (5 progress) at the trait levels");
        // Licorice Tincture Blend's Special Scent Bottle: its own Ingredient and Pungent Stimulant Salt's ("any Scent
        // Bottle"); the Basic one keeps its three.
        sage["traits"]["nodes"].push_back({{"name", "Licorice Tincture Blend"}, {"level", 3}});
        const auto special = sageHero.ingredientSlots("special");
        check(special.size() == 2 && special[0].contains("Husk") && special[1].contains("Pixie Tear") &&
                  sageHero.ingredientSlots("basic").size() == 3,
              "the Special Scent Bottle has its own Ingredient slot and Pungent Stimulant Salt's");
    }
    // A Synthetic Troop Module's affixes: two pickers (three on an Ultimate Module); a game import's ids are named.
    {
        nlohmann::json troop = {{"skills", {{"main", "Homing Frost Bolt"},
                                            {"active", {{{"name", "Homing Frost Bolt"}},
                                                        {{"name", "Module: Ratlin Stormer Captain"},
                                                         {"module_affix_ids", {772000021, 772000018}}}}}}}};
        SkillsEditor troopTab(game.skills, game.traits);
        troopTab.setModuleAffixes(game.moduleAffixes);
        troopTab.setBuild(&troop);
        check(troop["skills"]["active"][1].value("module_affixes", nlohmann::json::array()) ==
                  nlohmann::json::array({"Resistance Protocol", "Haste Protocol"}),
              "the log's Module affix ids 772000021 and 772000018 are Resistance Protocol and Haste Protocol");
        troopTab.selectSkillForTest("active", 1);
        auto* box = troopTab.findChild<QGroupBox*>("moduleAffixes");
        auto picks = box ? box->findChildren<QComboBox*>() : QList<QComboBox*>();
        picks.removeIf([](const QComboBox* c) { return c->objectName() == "moduleVariant"; });
        check(box && !box->isHidden() && picks.size() == 2 && picks[0]->currentText() == "Resistance Protocol" &&
                  picks[1]->findText("Aura Overwrite: Charged Flames") < 0,
              "a Module shows its two affixes; Aura Overwrites only on an Ultimate Module");
        const tob::BuildState state = tob::loadBuild(game, troop);
        bool resist = false;
        for (const auto& l : state.lines)
            resist = resist || (l.source == "Module: Resistance Protocol" && l.ok && !l.inert);
        check(resist, "Resistance Protocol's +10% Elemental Resistance reaches you");

        // Module variants (alpha tester, 2026-11-07): the game ids of Punisher's normal (7249), Ultimate (7315) and
        // Single-affix (7337) Modules all import, with their variant; the Skills tab shows 2, 3 and 1 affix pickers.
        const std::string variantLog = "ItemChange@ Add Id=7249_a BagNum=0 in PageId=-6 SlotId=1\n"
                                       "ItemChange@ Add Id=7315_b BagNum=0 in PageId=-6 SlotId=2\n"
                                       "ItemChange@ Add Id=7337_c BagNum=0 in PageId=-6 SlotId=3\n";
        const auto variants = gamelog::importCharacter(variantLog, game.skills, nlohmann::json::array(), game.traits, nlohmann::json::object());
        const nlohmann::json& got = variants.skills["active"];
        bool allNamed = true;
        for (int i = 0; i < 3; ++i) allNamed = allNamed && got[i].is_object() && got[i].value("name", "") == "Module: Punisher";
        check(allNamed && !got[0].contains("module_ultimate") && !got[0].contains("module_single") && got[1].value("module_ultimate", false) &&
                  got[2].value("module_single", false),
              "a Module's normal, Ultimate and Single-affix ids (7249, 7315, 7337) import as Punisher with its variant");
        nlohmann::json variantBuild = {{"skills", {{"main", "Module: Punisher"}, {"active", got}}}};
        SkillsEditor variantTab(game.skills, game.traits);
        variantTab.setModuleAffixes(game.moduleAffixes);
        variantTab.setBuild(&variantBuild);
        // Each slot's pickers as its own variant has them (the tab may put the main skill's copy first).
        std::vector<int> pickers, wanted;
        for (int i = 0; i < 3; ++i) {
            variantTab.selectSkillForTest("active", i);
            auto* moduleBox = variantTab.findChild<QGroupBox*>("moduleAffixes");
            auto boxes = moduleBox ? moduleBox->findChildren<QComboBox*>() : QList<QComboBox*>();
            boxes.removeIf([](const QComboBox* c) { return c->objectName() == "moduleVariant"; });
            pickers.push_back(moduleBox ? static_cast<int>(boxes.size()) : -1);
            const nlohmann::json& m = variantBuild["skills"]["active"][i];
            wanted.push_back(m.value("module_ultimate", false) ? 3 : m.value("module_single", false) ? 1 : 2);
        }
        std::vector<int> sorted = pickers;
        std::sort(sorted.begin(), sorted.end());
        check(pickers == wanted && sorted == std::vector<int>{1, 2, 3},
              "the Skills tab shows 2, 3 and 1 affix pickers on a normal, Ultimate and Single-affix Module");
        bool everyModule = true;
        for (const auto& [name, card] : game.skills.items())
            if (name.starts_with("Module:")) {
                const nlohmann::json ids = card.value("variant_ids", nlohmann::json::object());
                everyModule = everyModule && ids.value("ultimate", 0LL) == card.value("id", 0LL) + 66 && ids.value("single", 0LL) == card.value("id", 0LL) + 88;
            }
        check(everyModule, "every Module has its Ultimate (id + 66) and Single-affix (id + 88) ids");
    }

    // Skills move into the game's slots without changing DPS; canvas supports go to their slots.
    SkillsEditor::normalize(build, game.skills);
    const nlohmann::json mainSupports = build["skills"]["active"][0]["supports"];
    // Youga's "I Am the Ultimate One" puts Clockwork Core in the main skill's second support slot.
    build["skills"]["active"][0]["supports"][1] = {{"name", "Multiple Projectiles"}};
    check(SkillsEditor::applyTraitSupports(build, game.skills, game.traits), "trait restores Clockwork Core");
    check(build["skills"]["active"][0]["supports"][1].value("name", "") == "Clockwork Core", "Clockwork Core in slot 2");
    {   // Vendetta's Sting puts Vendetta, fixed at level 20, in the third active slot; another tree takes it out (owner,
        // 2026-11-08).
        nlohmann::json erika = {{"skills", {{"main", "Frost Spike"}, {"active", {{{"name", "Frost Spike"}}, nullptr, {{"name", "Frost Terra"}}}}}},
                                {"traits", {{"tree", "Vendettas_Sting"}, {"nodes", nlohmann::json::array()}}}};
        const bool placed = SkillsEditor::applyTraitSupports(erika, game.skills, game.traits);
        const auto& third = erika["skills"]["active"][2];
        const bool vendetta = third.value("name", "") == "Vendetta" && third.value("level", 0) == 20 && third.value("fixed_level", false) &&
                              third.value("trait", false);
        const bool again = !SkillsEditor::applyTraitSupports(erika, game.skills, game.traits);
        // Swift Stalk: Endless Vendetta in its place.
        erika["traits"]["nodes"] = {{{"name", "Swift Stalk"}, {"level", 1}}};
        const bool swapped = SkillsEditor::applyTraitSupports(erika, game.skills, game.traits) &&
                             erika["skills"]["active"][2].value("name", "") == "Endless Vendetta";
        erika["traits"]["nodes"] = nlohmann::json::array();
        SkillsEditor::applyTraitSupports(erika, game.skills, game.traits);
        check(swapped && erika["skills"]["active"][2].value("name", "") == "Vendetta", "Swift Stalk swaps Vendetta for Endless Vendetta");
        erika["traits"]["tree"] = "Lightning_Shadow";
        SkillsEditor::applyTraitSupports(erika, game.skills, game.traits);
        check(placed && vendetta && again && erika["skills"]["active"][2].is_null(),
              "Vendetta's Sting places Vendetta in the third active slot, and another tree takes it out");
    }
    {   // Tangles go on spells, not channelled, sentry, Terra, defensive or buff ones (owner).
        nlohmann::json other = build;
        other["skills"]["active"][0]["name"] = "Frost Terra";
        SkillsEditor::applyTraitSupports(other, game.skills, game.traits);
        const bool removed = !other["skills"]["active"][0]["supports"][1].is_object();
        other["skills"]["active"][0]["name"] = "Lightning Beam";   // a beam that is not channelled
        SkillsEditor::applyTraitSupports(other, game.skills, game.traits);
        check(removed && other["skills"]["active"][0]["supports"][1].value("name", "") == "Clockwork Core",
              "a Terra spell cannot be tangled, a non-channelled beam can");
    }
    build["skills"]["active"][0]["supports"] = mainSupports;
    const double slotted = tob::calculateMainSkillDps(tob::loadBuild(game, build)).dps;
    const auto& hfb = build["skills"]["active"][0];
    std::cout << "Homing Frost Bolt support slots:";
    for (const auto& s : hfb["supports"]) std::cout << " [" << (s.is_object() ? s.value("name", "") : "-") << "]";
    std::cout << "\n";
    check(hfb.value("name", "") == "Homing Frost Bolt", "main skill in slot 1");
    check(hfb["supports"].size() == 5, "5 support slots");
    check(hfb["supports"][2].value("name", "") == "Homing Frost Bolt: Frost Barb (Magnificent)", "Magnificent in slot 3");
    check(hfb["supports"][4].value("name", "") == "Homing Frost Bolt: Deep Chill (Noble)", "Noble in slot 5");
    check(build["skills"]["active"][1]["supports"][0].value("name", "") == "Activation Medium: Preparation",
          "Activation Medium in slot 1");
    check(std::abs(slotted - before) <= before * 1e-9, "same DPS after slotting skills");

    {   // Each medium line has its own tier box (owner); changing one keeps the other line's roll.
        nlohmann::json mediumBuild = build;
        SkillsEditor mediumTab(game.skills, game.traits);
        mediumTab.setBuild(&mediumBuild);
        mediumTab.selectSkillForTest("active", 1);
        mediumTab.selectSupportForTest(0);
        auto tierBoxes = [&] {
            std::vector<QComboBox*> out;
            for (QGroupBox* g : mediumTab.findChildren<QGroupBox*>())
                if (g->title() == "Activation Medium: Preparation")
                    for (QComboBox* c : g->findChildren<QComboBox*>())
                        if (c->findData("cooldown") < 0 && !c->isHidden()) out.push_back(c);
            return out;
        };
        const nlohmann::json& prep = mediumBuild["skills"]["active"][1]["supports"][0];
        auto boxes = tierBoxes();
        check(boxes.size() == 2, "Preparation shows a tier box for its trigger line and one for its bonus");
        if (boxes.size() == 2) {
            boxes[0]->setCurrentIndex(boxes[0]->findData("2"));
            QApplication::processEvents();   // the old boxes go with deleteLater
            const nlohmann::json first = prep;
            boxes = tierBoxes();
            if (boxes.size() == 2) boxes[1]->setCurrentIndex(boxes[1]->findData("1"));
            QApplication::processEvents();
            std::cout << "    medium after trigger T2: " << first.dump() << "\n    then bonus T1: " << prep.dump() << "\n";
            check(first.value("line_tiers", nlohmann::json()) == nlohmann::json::array({"2", "0"}) &&
                      first.value("values", nlohmann::json()) == nlohmann::json::array({7.0, 25.0}) &&
                      prep.value("line_tiers", nlohmann::json()) == nlohmann::json::array({"2", "1"}) &&
                      prep.value("values", nlohmann::json()) == nlohmann::json::array({7.0, 19.0}),
                  "a medium line's tier changes on its own; the other line keeps its roll");
        }
    }

    checkBaseStats(data.crafting["memory_base_stats"]);

    // The Hero tab keeps an older build's traits and memories (custom lines, trait level 3).
    nlohmann::json heroBuild = readJson(dataDir / "builds" / "youga_ultimate_one.json");
    const nlohmann::json nodesBefore = heroBuild["traits"]["nodes"];
    HeroEditor hero(game.traits, data.crafting);
    hero.setBuild(&heroBuild);
    check(heroBuild["traits"]["nodes"] == nodesBefore, "trait nodes and levels unchanged");
    // Base stats are listed by name only; their value comes from rarity and level.
    QStringList baseNames;
    for (QComboBox* box : hero.findChildren<QComboBox*>())
        for (int i = 0; i < box->count(); ++i)
            if (box->itemData(i).toString() == "+330 Max Life") baseNames << box->itemText(i);
    check(!baseNames.isEmpty() && baseNames.front() == "Max Life", "base stat listed as \"Max Life\"");
    check(std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, heroBuild)).dps - before) <= before * 1e-9,
          "same DPS after the Hero tab loads the build");

    // Memory Revival (owner): one revived memory per build; a Base Trait slot line opens a 4th memory of the
    // line's type and rarity limit, with base stat and random affixes reduced by its %.
    {
        const auto rare = HeroEditor::baseSlotOf("Base Traits now have Base Trait slots that can be installed with a Rare or "
                                                 "lower Discipline Memory. Base Stats and the value of Random Affixes of the "
                                                 "Memory installed in this slot: -32%");
        check(rare.open && rare.type == 1 && rare.maxRarity == 2 && std::abs(rare.factor - 0.68) < 1e-9,
              "Rare Discipline base slot at 68%");
        checkMemoryScaling();
        check(!HeroEditor::baseSlotOf("+(144–150) Critical Strike Rating against Frostbitten enemies").open,
              "an ordinary revival line opens no slot");
        check(HeroEditor::revivalModLines("[Telepathy Expert] When Spacetime Illusion consumes Spell Burst, it also attempts to "
                                          "consume Spell Burst for Youga | -20% additional Spell Burst Hit Damage | Hero Trait "
                                          "Exclusive: Spacetime Witness Youga | Spacetime Illusion") ==
                  QStringList({"When Spacetime Illusion consumes Spell Burst, it also attempts to consume Spell Burst for Youga",
                               "-20% additional Spell Burst Hit Damage"}),
              "special revival line: name and exclusivity dropped, both halves kept");

        std::vector<QComboBox*> revivals;
        for (int i = 0; i < 3; ++i)
            if (auto* box = hero.findChild<QComboBox*>(QString("revival%1").arg(i));
                box && box->findText("Artificial Moon: Origin", Qt::MatchStartsWith) >= 0)
                revivals.push_back(box);
        check(revivals.size() == 3, "a revival choice on each of the three memories");
        if (!revivals.empty()) {
            // One entry per affix, its tiers in a second box; base slot lines read as such.
            QComboBox* box = revivals[0];
            check(box->findText("Base trait slot: Rare or lower Discipline Memory, base stat and random affixes reduced 30-35%") > 0,
                  "base slot revival listed by what it opens");
            check(box->findText("+X Critical Strike Rating against Frostbitten enemies") > 0 &&
                      box->findText("+(144–150) Critical Strike Rating against Frostbitten enemies") < 0,
                  "an affix's tiers share one entry");
            check(box->isEditable(), "the revival list is searchable");
            box->setCurrentIndex(box->findText("+X Critical Strike Rating against Frostbitten enemies"));
            auto* tier = hero.findChild<QComboBox*>("revivalTier0");
            check(tier && tier->count() == 3 && tier->itemText(0) == "144–150", "three tiers, best first, by value");
            check(heroBuild["hero_memories"][0]["revival"].value("text", "") ==
                      "+(144–150) Critical Strike Rating against Frostbitten enemies",
                  "choosing an affix takes its best tier");
            if (tier) tier->setCurrentIndex(2);
            check(heroBuild["hero_memories"][0]["revival"].value("text", "") ==
                      "+(68–75) Critical Strike Rating against Frostbitten enemies",
                  "the tier box changes the line");
            box->setCurrentIndex(0);
            check(!heroBuild["hero_memories"][0].contains("revival"), "(none) clears the revival");
            check(box->findText("[Approaching Nightfall] -X% additional Ailment Duration. Additionally settles X% of the "
                                "remaining total Damage Over Time when Reaping, then removes all Damage Over Time acting on "
                                "the target") > 0,
                  "a full stop is not taken for a number");

            // A memory affix saved under the old family key (sign swallowed) still loads.
            nlohmann::json legacy = heroBuild;
            legacy["hero_memories"][1]["memory"] = {
                {"rarity", 4}, {"level", 50}, {"base", 0},
                {"fixed", {{{"family", "Immune to Ignite Damage | #% Ignite Effect received"}, {"tier", "1"}, {"values", nlohmann::json::array()}}}},
                {"random", nlohmann::json::array()}};
            HeroEditor legacyHero(game.traits, data.crafting);
            legacyHero.setBuild(&legacy);
            bool found = false;
            for (QComboBox* b : legacyHero.findChildren<QComboBox*>())
                if (b->currentData().toString() == "Immune to Ignite Damage | -#% Ignite Effect received") found = true;
            check(found, "an affix saved under the old family key still loads");
            if (const char* shot = env("TOB_HERO_SHOT")) {   // optional screenshot for a visual check
                box->setCurrentIndex(box->findText("[Approaching Nightfall]", Qt::MatchStartsWith));
                hero.resize(1300, 900);
                hero.show();
                QApplication::processEvents();
                hero.grab().save(shot);
                hero.hide();
                box->setCurrentIndex(0);
            }
        }
        bool othersHidden = true, ownShown = true;
        for (QComboBox* box : revivals) {
            if (box->findText("[Hero's Resourcefulness]", Qt::MatchStartsWith) >= 0) othersHidden = false;
            if (box->findText("[Telepathy Expert]", Qt::MatchStartsWith) >= 0) ownShown = false;   // Spacetime Illusion only
        }
        check(othersHidden && ownShown, "exclusive revival lines only for their own trait tree");
        if (revivals.size() == 3) {
            QComboBox* originRevival = revivals[0];
            originRevival->setCurrentIndex(originRevival->findText("Artificial Moon: Origin", Qt::MatchStartsWith));
            const auto& memories = heroBuild["hero_memories"];
            check(memories.size() == 4 && memories[3].value("slot", "") == "Base" &&
                      memories[3].value("name", "") == "Memory of Origin",
                  "Artificial Moon: Origin opens an Origin base trait memory");
            check(memories[3]["lines"].size() >= 1 && memories[3]["lines"][0] == "+15 Strength",
                  "base stat at 40%, rounded (Ultimate level 1: 37 Strength -> 14.8 -> 15)");
            check(std::find(memories[0]["lines"].begin(), memories[0]["lines"].end(),
                            "Base Traits gain additional affixes upon reaching max level") != memories[0]["lines"].end(),
                  "the revival line is part of the revived memory's lines");
            // Another memory can be revived too (owner, 2026-10-31: kept in the inventory); wearing two is what is blocked.
            check(revivals[1]->isEnabled() && revivals[2]->isEnabled(), "other memories can be revived as well");
            check(heroBuild["traits"]["nodes"][0].value("level", 0) == 1, "level 1 memory: base trait level 1");

            // An Ultimate level 50 memory with +2 Hero Trait Level takes the base trait to level 5, which
            // brings its Artificial Moon affixes.
            heroBuild["hero_memories"][3]["memory"]["level"] = 50;
            heroBuild["hero_memories"][3]["lines"].push_back("+2 to Hero Trait Level");
            hero.setBuild(&heroBuild);
            check(heroBuild["traits"]["nodes"][0].value("level", 0) == 5, "base trait level 5");
            bool moon = false;
            for (const auto& l : tob::loadBuild(game, heroBuild).lines)
                if (l.line == "+20% additional Clockwork Core Damage for every +1 to Max Sentry Quantity") moon = true;
            check(moon, "Artificial Moon affixes apply at base trait level 5");
            // A random affix there shows its reduced value under the slider, as its saved line has it (Mia's 44 -> 18).
            heroBuild["hero_memories"][3]["memory"]["random"] =
                nlohmann::json::array({{{"family", "+#% Spell Critical Strike Damage"}, {"tier", "1"}, {"values", {44.0}}}});
            hero.setBuild(&heroBuild);
            // The roll box that shows the reduced line shows no unreduced one.
            bool reducedShown = false, rolledShown = false;
            for (RollEditor* roll : hero.findChildren<RollEditor*>()) {
                bool reduced = false, rolled = false;
                for (QLabel* label : roll->findChildren<QLabel*>()) {
                    reduced = reduced || label->text() == "+18% Spell Critical Strike Damage";
                    rolled = rolled || label->text() == "+44% Spell Critical Strike Damage";
                }
                reducedShown = reducedShown || reduced;
                rolledShown = rolledShown || (reduced && rolled);
            }
            check(reducedShown && !rolledShown,
                  "a base slot memory's random affix shows its reduced value");

            originRevival->setCurrentIndex(0);
            check(heroBuild["hero_memories"].size() == 3 && heroBuild["traits"]["nodes"][0].value("level", 0) == 1 &&
                      revivals[1]->isEnabled(),
                  "removing the revival closes the base slot");
            check(heroBuild["traits"]["nodes"] == nodesBefore, "trait nodes back to the original");
        }
    }

    // The Hero page as the game's Hero Trait screen (owner, 2026-10-31): the board in both layouts, picking, the hover
    // cards, the memory inventory and the Memory Enhancing window. Screenshots: TOB_HERO_PAGE_SHOT=<folder>.
    {
        const char* shots = env("TOB_HERO_PAGE_SHOT");
        auto shot = [&](QWidget* w, const char* name) {
            if (!shots) return;
            w->show();
            QApplication::processEvents();
            w->grab().save(QDir(shots).filePath(name));
        };
        nlohmann::json youga = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        const double yougaDps = tob::calculateMainSkillDps(tob::loadBuild(game, youga)).dps;
        HeroEditor page(game.traits, data.crafting);
        page.setSkills(game.skills);
        page.resize(1500, 860);
        page.setBuild(&youga);
        auto dpsOf = [&](const nlohmann::json& b) { return tob::calculateMainSkillDps(tob::loadBuild(game, b)).dps; };
        check(std::abs(dpsOf(youga) - yougaDps) <= yougaDps * 1e-9, "same DPS after the Hero page loads Youga");
        const QStringList traits = page.boardTraits();
        check(traits.contains("I Meet the Selves|picked|3") && traits.contains("I Need Not Lift a Finger|picked|3") &&
                  traits.contains("I Hold All in My Grasp|open") && traits.contains("I Will Hunt You Down|locked"),
              "The Ultimate One's tree: picks lit at level 3, the base's other branches open, deeper ones locked");
        checkUltimateOneLayout(page, youga);
        const QStringList inventory = page.memoryInventoryLabels();
        check(inventory.size() == 3 && inventory[0].endsWith("(worn: Origin)") && inventory[2].endsWith("(worn: Progress)"),
              "an older build's worn memories go into the memory inventory");
        shot(&page, "hero_youga.png");
        {   // A small window: the portrait shrinks and the board keeps its room (owner, 2026-11-01).
            QWidget holder;
            holder.resize(620, 760);
            HeroEditor small(game.traits, data.crafting, &holder);
            small.setSkills(game.skills);
            small.setBuild(&youga);
            small.resize(620, 760);
            holder.show();
            QApplication::processEvents();
            const auto* portrait = small.findChild<QLabel*>("heroPortrait");
            check(portrait && portrait->width() >= 150 && portrait->width() <= 200, "in a small window the hero portrait shrinks");
            if (shots) holder.grab().save(QDir(shots).filePath("hero_youga_small.png"));
            holder.hide();
        }
        page.showTraitCard("I Need Not Lift a Finger");
        bool matched = false;
        for (QLabel* l : page.hoverCard()->findChildren<QLabel*>()) matched = matched || l->text() == "Memory of Progress Level50";
        check(page.hoverCard()->isVisible() && matched, "a trait's card names the memory that levels it");
        shot(page.hoverCard(), "hero_trait_card.png");
        page.showMemoryCard(0);
        bool slotLine = false;
        for (QLabel* l : page.hoverCard()->findChildren<QLabel*>()) slotLine = slotLine || l->text() == "Installable Slot No. 1";
        check(slotLine, "a memory's card shows its slot");
        shot(page.hoverCard(), "hero_memory_card.png");
        page.hoverCard()->hide();
        checkTraitBranches(page, youga, game, data);
        // A new memory is an Ultimate one at level 50, worn at once; the old one goes back on.
        const long long old = youga["memory_equipped"].value("Origin", 0LL);
        const long long made = page.newMemory(0);
        check(made && youga["memory_equipped"].value("Origin", 0LL) == made && youga["hero_memories"][0]["memory"].value("rarity", 0) == 4 &&
                  youga["hero_memories"][0]["memory"].value("level", 0) == 50 && page.memoryInventoryLabels().size() == 4,
              "New memory makes an Ultimate level 50 memory and wears it");
        page.selectAffix(0, 2);
        const QStringList possible = page.possibleAffixes(0);
        check(possible.size() > 3 && possible[0] == "(empty: no affix)", "Memory Reconstruction lists the affixes a random affix can be");
        if (possible.size() > 1) page.reconstruct(0, QString(possible[1]).replace("X", "#"));
        const auto& random = youga["hero_memories"][0]["memory"]["random"];
        check(random.size() == 1 && random[0].value("tier", "") == "0" &&
                  QString::fromStdString(random[0].value("family", "")) == QString(possible.value(1)).replace("X", "#"),
              "Reconstruct puts the affix on at its best tier (T0 on an Ultimate memory)");
        QDialog* inventoryWindow = page.memoryInventoryDialog(0);
        shot(inventoryWindow, "hero_inventory.png");
        inventoryWindow->hide();
        QDialog* enhance = page.enhancingDialog(0);
        shot(enhance, "hero_enhancing.png");
        enhance->hide();
        check(page.wearMemory(0, old) && youga["memory_equipped"].value("Origin", 0LL) == old &&
                  std::abs(dpsOf(youga) - yougaDps) <= yougaDps * 1e-9,
              "wearing the old memory again gives the same DPS");
        page.deleteMemory(made);
        check(page.memoryInventoryLabels().size() == 3, "Delete removes a memory from the inventory");
        page.resetTraits();
        check(youga["traits"]["nodes"].size() == 1 && page.boardTraits().filter("|picked").size() == 1, "Reset All leaves the base trait");

        // Columns: Mia's Sage, with her Special slot and her Scent Bottle; her DPS stays pinned.
        nlohmann::json mia2 = readJson(dataDir / "builds" / "Mia_Sage_2.json");
        const double miaDps = dpsOf(mia2);
        page.setBuild(&mia2);
        check(std::abs(dpsOf(mia2) - miaDps) <= miaDps * 1e-9 && page.memoryInventoryLabels().size() == 4 &&
                  page.memoryInventoryLabels()[3].endsWith("(worn: Special)"),
              "Mia's Sage keeps her DPS on the Hero page, her Special slot memory in the inventory");
        check(page.boardTraits().contains("Scent of Ambition|picked|3") && page.boardTraits().contains("Elixir of Immortality|open"),
              "Sage's columns: the picked trait lit, the other in its column open");
        // A memory slot's card never sits under the pointer, the Progress slot by the right edge too (owner, 2026-10-31:
        // the card covered it and flickered).
        if (auto* board = page.findChild<TraitBoard*>()) {
            page.show();
            QApplication::processEvents();
            bool clear = true;
            int cards = 0;
            for (int k = 0; k < static_cast<int>(board->nodes().size()); ++k) {
                if (board->nodes()[k].kind != BoardNode::Memory) continue;
                const QPoint at = board->nodeRect(k).center();
                QMouseEvent move(QEvent::MouseMove, QPointF(at), QPointF(board->mapToGlobal(at)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(board, &move);
                if (page.hoverCard()->isVisible()) {
                    ++cards;
                    clear = clear && !page.hoverCard()->frameGeometry().contains(board->mapToGlobal(at));
                }
                QMouseEvent away(QEvent::MouseMove, QPointF(0, 0), QPointF(board->mapToGlobal(QPoint(0, 0))), Qt::NoButton, Qt::NoButton,
                                 Qt::NoModifier);
                QApplication::sendEvent(board, &away);
            }
            check(cards == 4 && clear && page.hoverCard()->windowFlags().testFlag(Qt::WindowTransparentForInput),
                  "a memory slot's card opens beside the slot, never under the pointer");
            // The slots take their memory's rarity colour (Mia's three are Ultimate: red; her Special one is Epic: yellow);
            // her revived Origin has the half moon.
            bool red = true, moon = false, otherMoon = false;
            for (const BoardNode& n : board->nodes()) {
                if (n.kind != BoardNode::Memory) continue;
                red = red && n.fill.isValid() &&
                      (n.tier < 3 ? n.fill.red() > n.fill.green() * 2 : n.fill.green() > n.fill.blue() * 2);
                (n.tier == 0 ? moon : otherMoon) |= n.revived;
            }
            check(red && moon && !otherMoon, "memory slots in their rarity's colour, the revived one with its half moon");
            page.hide();
        }
        // A second revived memory can be kept, but not worn while her revived Origin is (owner, 2026-10-31).
        {
            nlohmann::json spare = mia2["hero_memories"][1];
            spare.erase("slot");
            spare["id"] = 900;
            spare["revival"] = mia2["hero_memories"][0]["revival"];
            mia2["memory_inventory"].push_back(spare);
            const nlohmann::json worn = mia2["hero_memories"][1];
            check(!page.wearMemory(1, 900) && mia2["hero_memories"][1] == worn, "a revived memory cannot be worn beside another revived one");
            page.deleteMemory(900);
        }
        page.clickTrait("Elixir of Immortality");
        check(mia2["traits"]["picks"][1] == "Elixir of Immortality", "picking a column's other trait swaps it");
        page.clickTrait("Scent of Ambition");
        check(std::abs(dpsOf(mia2) - miaDps) <= miaDps * 1e-9, "and swapping back gives the same DPS");
        shot(&page, "hero_sage.png");
        page.showScentPage(true);
        check(page.ingredientSlots("basic").size() == 3, "Mia's Basic Scent Bottle has three Ingredient slots");
        shot(&page, "hero_scent.png");
        // Picking an Ingredient from a slot's menu, as a click does (owner, 2026-10-31: the app crashed, the page was
        // rebuilt while the menu was still open).
        if (auto* first = page.scentPage()->findChild<QPushButton*>("ingredient_basic_0")) {
            QTimer::singleShot(200, [] {
                if (QWidget* popup = QApplication::activePopupWidget())
                    for (int key : {Qt::Key_Down, Qt::Key_Down, Qt::Key_Return}) {   // past "(none)" to the first Ingredient
                        QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
                        QApplication::sendEvent(popup, &press);
                    }
            });
            QTimer::singleShot(3000, [] {
                if (QWidget* popup = QApplication::activePopupWidget()) popup->close();
            });
            first->click();
            for (int k = 0; k < 5; ++k) QApplication::processEvents();
        }
        const QString firstOption = page.ingredientSlots("basic")[0].value(0);
        check(QString::fromStdString(mia2["skills"]["active"][1]["ingredients"][0].get<std::string>()) == firstOption &&
                  page.scentPage()->findChild<QPushButton*>("ingredient_basic_0") != nullptr,
              "an Ingredient picked from a slot's menu is saved and the page rebuilt");
        page.showScentPage(false);

        // Change Hero: every trait tree; Bing's Creative Genius has two trait groups per column.
        QDialog* change = page.changeHeroDialog();
        check(static_cast<int>(change->findChildren<ItemTile*>().size()) == static_cast<int>(game.traits.size()),
              "Change Hero offers every trait tree");
        change->show();
        QApplication::processEvents();
        const QScrollArea* heroScroll = change->findChild<QScrollArea*>();
        check(heroScroll && !heroScroll->verticalScrollBar()->isVisible(), "Change Hero shows every hero without a scrollbar");
        shot(change, "hero_change.png");
        delete change;
        nlohmann::json bing = mia2;
        page.setBuild(&bing);
        page.chooseTree("Creative_Genius");
        check(bing["traits"]["tree"] == "Creative_Genius" && page.boardTraits().filter("|group").size() >= 4,
              "Change Hero to Creative Genius: groups to choose from");
        check(page.clickTrait("Super Sonic Protocol") && bing["traits"]["picks_b"][0] == "Super Sonic Protocol" &&
                  page.clickTrait("Inspiration Overflow") && bing["traits"]["picks"][0] == "Inspiration Overflow",
              "a Creative Genius column takes one trait from each group");
        // On the board: the 60 column's lower hex opens its three orbs; the one clicked shows on the hex (owner,
        // 2026-10-31: picking an orb left the hex as it was).
        if (auto* board = page.findChild<TraitBoard*>()) {
            auto clickNode = [&](auto match) {
                for (int k = 0; k < static_cast<int>(board->nodes().size()); ++k)
                    if (match(board->nodes()[k])) {
                        const QPointF at = board->nodeRect(k).center();
                        QMouseEvent press(QEvent::MouseButtonPress, at, board->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                        QApplication::sendEvent(board, &press);
                        return true;
                    }
                return false;
            };
            const bool opened = clickNode([](const BoardNode& n) { return n.kind == BoardNode::Group && n.tier == 1 && n.group == 1; });
            int orbs = 0;
            for (const BoardNode& n : board->nodes()) orbs += n.kind == BoardNode::Option ? 1 : 0;
            const bool picked = clickNode([](const BoardNode& n) { return n.kind == BoardNode::Option && n.name == "Ingenious Chaos Principle"; });
            bool shown = false;
            for (const BoardNode& n : board->nodes())
                shown = shown || (n.kind == BoardNode::Group && n.tier == 1 && n.group == 1 && n.picked && n.name == "Ingenious Chaos Principle");
            const bool closed = std::none_of(board->nodes().begin(), board->nodes().end(),
                                             [](const BoardNode& n) { return n.kind == BoardNode::Option; });
            check(opened && orbs == 3 && picked && shown && closed && bing["traits"]["picks_b"][1] == "Ingenious Chaos Principle",
                  "an orb picked on the board shows on its hex, and the orbs close");
        }
        shot(&page, "hero_bing.png");
        // Ranger of Glory's Special Ammo (owner, 2026-11-08): Ammo Expert opens slots 1-2 and Well Prepared slot 3, shown
        // as hexes round the base trait; only slot 3 takes Projectile skills' Magnificent and Noble supports.
        {
            nlohmann::json carino = mia2;
            page.setBuild(&carino);
            page.chooseTree("Ranger_of_Glory");
            const bool none = page.ammoSlots().empty();
            page.clickTrait("Ammo Expert");
            const bool two = page.ammoSlots() == std::vector<int>{0, 1};
            page.clickTrait("Well Prepared");
            const bool three = page.ammoSlots() == std::vector<int>{0, 1, 2};
            auto canvasIn = [](const QStringList& list) {
                return std::any_of(list.begin(), list.end(), [](const QString& n) { return n.endsWith("(Magnificent)") || n.endsWith("(Noble)"); });
            };
            const QStringList first = page.ammoOptions(0), third = page.ammoOptions(2);
            const bool canvas = !canvasIn(first) && canvasIn(third) && third.contains("Focused Shot: Aspire (Magnificent)") &&
                                std::none_of(first.begin(), first.end(), [](const QString& n) { return n.startsWith("Activation Medium"); });
            const QString pick = first.isEmpty() ? QString() : first.front();
            const bool put = !pick.isEmpty() && page.setSpecialAmmo(0, pick) && carino["traits"]["special_ammo"][0].value("name", "") == pick.toStdString() &&
                             !page.ammoOptions(1).contains(pick) && page.setSpecialAmmo(2, "Focused Shot: Aspire (Magnificent)") &&
                             carino["traits"]["special_ammo"][2].value("stars", 0) == 5 && !carino["traits"]["special_ammo"][2]["lines"].empty();
            int hexes = 0;
            if (auto* board = page.findChild<TraitBoard*>())
                for (const BoardNode& n : board->nodes()) {
                    hexes += n.kind == BoardNode::Ammo ? 1 : 0;
                }
            // Hovering the filled slot 3 shows the support's own card (owner, 2026-11-08).
            bool hoverCard = false;
            if (auto* board = page.findChild<TraitBoard*>()) {
                page.show();
                QApplication::processEvents();
                for (int k = 0; k < static_cast<int>(board->nodes().size()); ++k)
                    if (board->nodes()[k].kind == BoardNode::Ammo && board->nodes()[k].tier == 2) {
                        const QPointF at = board->nodeRect(k).center();
                        QMouseEvent move(QEvent::MouseMove, at, board->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                        QApplication::sendEvent(board, &move);
                        QApplication::processEvents();
                        hoverCard = SkillCard::instance()->isVisible();
                        SkillCard::hideNow();
                    }
            }
            check(hoverCard, "a filled Special Ammo slot shows its support's hover card");
            check(none && two && three && canvas && put && hexes == 3 && page.setSpecialAmmo(0, QString()) &&
                      carino["traits"]["special_ammo"][0].is_null(),
                  "Ranger of Glory: Special Ammo slots round the base trait, slot 3 with Magnificent/Noble supports");
            shot(&page, "hero_carino.png");
            // The Skills tab's Special Ammo section mirrors the slots (owner, 2026-11-08): a support picked there shows on
            // the Hero tab, its gem level is set there, and the level with modifiers comes from the engine.
            {
                SkillsEditor skillsTab(game.skills, game.traits);
                skillsTab.setBuild(&carino);
                const QStringList rows = skillsTab.ammoRowsForTest();
                const QStringList options = HeroEditor::ammoOptionsOf(carino, game.skills, 1);
                const QString second = options.isEmpty() ? QString() : options.front();
                const bool picked = !second.isEmpty() && skillsTab.setSpecialAmmo(1, second) && page.ammoOptions(0).indexOf(second) < 0 &&
                                    HeroEditor::specialAmmoEntry(carino, 1).value("name", "") == second.toStdString();
                carino["traits"]["special_ammo"][1]["level"] = 15;
                const tob::BuildState state = tob::loadBuild(game, carino);
                skillsTab.setSkillLevels(state.skillLevels);
                const QStringList after = skillsTab.ammoRowsForTest();
                const auto level = state.skillLevels.find("Special Ammo|" + second.toStdString());
                check(rows.size() == 3 && picked && after.size() == 3 && after[1].contains(second) && after[1].contains("Lv 15") &&
                          level != state.skillLevels.end() && (level->second == 15 || after[1].contains(QString("(%1)").arg(level->second))),
                      "Skills tab: the Special Ammo section shows the slots, takes a support and shows its levels");
                // Slot 3's Magnificent support: a single click opens its stars and roll pane, which edits the slot's entry.
                const bool magnificent = skillsTab.setSpecialAmmo(2, "Focused Shot: Aspire (Magnificent)");
                skillsTab.clickAmmoForTest(0);
                const bool plainHidden = skillsTab.canvasPaneForTest().isEmpty();
                skillsTab.clickAmmoForTest(2);
                const QString pane = skillsTab.canvasPaneForTest();
                skillsTab.setCanvasStarsForTest(3);
                check(magnificent && plainHidden && pane == "Focused Shot: Aspire (Magnificent)" &&
                          HeroEditor::specialAmmoEntry(carino, 2).value("stars", 0) == 3,
                      "Skills tab: a click on Special Ammo slot 3 opens its Magnificent support's stars and roll");
                skillsTab.selectSkillForTest("active", 0);
                check(skillsTab.canvasPaneForTest().isEmpty() || skillsTab.canvasPaneForTest() != pane,
                      "Skills tab: selecting a skill leaves the Special Ammo slot");
                carino["traits"]["nodes"] = nlohmann::json::array();
                skillsTab.setSkillLevels(state.skillLevels);
                check(skillsTab.ammoRowsForTest().isEmpty(), "Skills tab: the Special Ammo section hides without its traits");
            }
            page.setBuild(&bing);   // carino goes out of scope
        }
        page.chooseTree("Dance_of_the_Deep");
        shot(&page, "hero_selena.png");
        page.hide();
    }

    // Talent panels: the Youga talents follow every rule and keep their DPS in the Talents tab.
    {
        nlohmann::json talentBuild = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        const QStringList issues = TalentEditor::problems(talentBuild, game.boards);
        for (const QString& p : issues) std::cout << "    talent problem: " << p.toStdString() << "\n";
        check(issues.isEmpty(), "Youga talents follow the panel rules");
        checkNewBuildPicker(game, data, talentBuild);
        TalentEditor talents(game.boards, data.prisms);
        talents.setBuild(&talentBuild);
        {
            // The board scales with the window (owner): small windows keep 40 px talents (the game's proportions, owner
            // 2026-11-08), a 4K window fills up.
            TalentEditor sized(game.boards, data.prisms);
            sized.setBuild(&talentBuild);
            auto nodeAt = [&](int w, int h) {
                sized.resize(w, h);
                sized.show();
                for (int k = 0; k < 3; ++k) QApplication::processEvents();
                for (QToolButton* b : sized.findChildren<QToolButton*>())
                    if (b->property("page").toInt() == 0) return b->width();
                return 0;
            };
            const int small = nodeAt(900, 600), large = nodeAt(3600, 2000);
            std::printf("    talent size: %d px at 900x600, %d px at 3600x2000\n", small, large);
            check(small >= 40 && small < 70 && large > 130, "the talent board scales with the window");
            // On a 1080p screen the page fits without scroll bars, whatever page is shown.
            bool scrolls = false;
            for (const QSize size : {QSize(1700, 900), QSize(1900, 980), QSize(1400, 800), QSize(1280, 700)}) {
                for (int page = 0; page < 4; ++page) {
                    sized.showPage(page);
                    const int n = nodeAt(size.width(), size.height());
                    for (QScrollArea* area : sized.findChildren<QScrollArea*>())
                        if (area->verticalScrollBar()->isVisible() || area->horizontalScrollBar()->isVisible()) {
                            scrolls = true;
                            std::printf("    scroll bar at %dx%d on page %d (talents %d px, viewport %dx%d, page %dx%d)\n",
                                        size.width(), size.height(), page + 1, n, area->viewport()->width(),
                                        area->viewport()->height(), area->widget()->minimumSizeHint().width(),
                                        area->widget()->minimumSizeHint().height());
                        }
                }
            }
            sized.showPage(0);
            check(!scrolls, "no scroll bars on 1080p-sized windows");
            if (const char* shot = env("TOB_TALENT_SHOT")) {
                sized.grab().save(QString(shot).replace(".png", "_4k.png"));
                nodeAt(1500, 1000);
                sized.grab().save(QString(shot).replace(".png", "_mid.png"));
            }
            sized.hide();
        }
        {   // Talents show the game's hover card (owner, 2026-11-08): kind, points, lines, "Next level".
            talents.resize(1500, 1000);
            talents.show();
            QApplication::processEvents();
            auto card = [] {
                for (QWidget* w : QApplication::topLevelWidgets())
                    if (w->objectName() == "talentCard" && w->isVisible()) return w;
                return static_cast<QWidget*>(nullptr);
            };
            auto texts = [](QWidget* w) {
                QStringList out;
                for (QLabel* l : w->findChildren<QLabel*>()) out << l->text();
                return out.join('\n');
            };
            std::map<std::string, QString> found;   // "full", "empty", "legendary": the card's text
            for (QToolButton* b : talents.findChildren<QToolButton*>()) {
                if (!b->isVisible() || !b->property("page").isValid() || b->toolTip().isEmpty()) continue;
                QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), b->mapToGlobal(QPointF(5, 5)));
                QApplication::sendEvent(b, &enter);
                QApplication::processEvents();
                QWidget* shown = card();
                if (!shown) continue;
                const QString text = texts(shown);
                const std::string kind = b->toolTip().startsWith("<b>Legendary Medium") ? "legendary"
                                         : b->toolTip().contains("Points: 0 /")       ? "empty"
                                         : text.contains("Next level")                 ? ""
                                                                                       : "full";
                if (!kind.empty() && !found.contains(kind)) {
                    found[kind] = text;
                    if (const char* shot = env("TOB_TALENT_SHOT")) shown->grab().save(QString(shot).replace(".png", "_card_" + QString::fromStdString(kind) + ".png"));
                }
                QEvent leave(QEvent::Leave);
                QApplication::sendEvent(b, &leave);
            }
            check(found.contains("full") && found["full"].contains("Talent") && !found["full"].contains("Next level") &&
                      found["full"].contains(QRegularExpression("\\b(\\d+)/\\1\\b")),
                  "a full talent's hover card shows its kind, points and lines");
            check(found.contains("empty") && found["empty"].contains("Next level") && found["empty"].contains(QRegularExpression("\\b0/\\d")),
                  "an empty talent's hover card shows its next level");
            check(!card(), "leaving a talent hides its card");
            talents.hide();
            // A click on the talent under the pointer shows its new points without hovering again (owner, 2026-11-08).
            nlohmann::json clickBuild = talentBuild;
            TalentEditor clicked(game.boards, data.prisms);
            clicked.setBuild(&clickBuild);
            clicked.resize(1500, 1000);
            clicked.show();
            QApplication::processEvents();
            bool refreshed = false;
            for (QToolButton* b : clicked.findChildren<QToolButton*>()) {
                if (!b->isVisible() || !b->property("page").isValid() || !b->toolTip().contains("Points: 0 /")) continue;
                const QPoint at = b->mapToGlobal(b->rect().center());
                QCursor::setPos(at);
                QEnterEvent enter(QPointF(b->rect().center()), QPointF(b->rect().center()), QPointF(at));
                QApplication::sendEvent(b, &enter);
                QApplication::processEvents();
                b->click();
                QApplication::processEvents();
                if (QWidget* shown = card(); shown && b->toolTip().contains("Points: 1 /")) {
                    refreshed = texts(shown).contains(QRegularExpression("\\b1/\\d"));
                    break;
                }
                QEvent leave(QEvent::Leave);
                QApplication::sendEvent(b, &leave);
            }
            check(refreshed, "a click on a talent refreshes its hover card");
            {   // A chosen core talent's card shows its picture (owner, 2026-11-08).
                bool pictured = false, anyChosen = false;
                for (QPushButton* b : clicked.findChildren<QPushButton*>()) {
                    if (!b->objectName().startsWith("core") || !b->isVisible() || b->property("cardPicture").value<QPixmap>().isNull())
                        continue;
                    anyChosen = true;
                    QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), b->mapToGlobal(QPointF(5, 5)));
                    QApplication::sendEvent(b, &enter);
                    QApplication::processEvents();
                    if (QWidget* shown = card()) {
                        for (QLabel* l : shown->findChildren<QLabel*>()) pictured |= !l->pixmap().isNull();
                        if (const char* shot = env("TOB_TALENT_SHOT")) shown->grab().save(QString(shot).replace(".png", "_card_core.png"));
                    }
                    QEvent leave(QEvent::Leave);
                    QApplication::sendEvent(b, &leave);
                    break;
                }
                checkPicture(anyChosen && pictured, "a core talent's hover card shows its picture");
            }
            {   // An installed prism's hover is the Gear tab's item card (owner, 2026-11-08).
                nlohmann::json mia = readJson(dataDir / "builds" / "Mia_Sage_2.json");
                TalentEditor prismPage(game.boards, data.prisms);
                prismPage.setBuild(&mia);
                prismPage.resize(1500, 1000);
                prismPage.show();
                QApplication::processEvents();
                QString text;
                for (int page = 0; page < 4 && text.isEmpty(); ++page) {
                    prismPage.showPage(page);
                    QApplication::processEvents();
                    for (QToolButton* b : prismPage.findChildren<QToolButton*>())
                        if (b->isVisible() && b->toolTip().startsWith("<b>Ethereal Prism")) {
                            QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), b->mapToGlobal(QPointF(5, 5)));
                            QApplication::sendEvent(b, &enter);
                            // Read at once: offscreen, the small screen puts the card over the pointer and the talent
                            // is left (on Windows the mouse goes through the card).
                            if (auto* card = prismPage.findChild<QWidget*>("prismCard"); card && card->isVisible()) {
                                for (QLabel* l : card->findChildren<QLabel*>()) text += l->text() + "\n";
                                if (const char* shot = env("TOB_TALENT_SHOT")) card->grab().save(QString(shot).replace(".png", "_prism.png"));
                            }
                            break;
                        }
                }
                std::printf("    prism card: %s\n", qPrintable(QString(text).replace('\n', " / ").left(300)));
                check(text.contains("Ethereal Prism") && text.contains("Effect Area: 3x4 Rectangle") && text.contains("Base Affix") &&
                          text.contains("Random Affix (3/3)"),
                      "an installed prism's hover is a Gear-style card with its area and affixes");
                {   // the prism whose base amplifies its Random Affixes is Phantasmagoria (tlidb), with its picture
                    const nlohmann::json old = {{"name", "Ethereal Prism"}, {"base_text", "+75% to the effects of Random Affixes on this Prism"}};
                    checkPicture(prismName(old) == "Ethereal Prism: Phantasmagoria" && !prismImage(prismName(old).toStdString()).isNull(),
                                 "a prism with the Random Affix amplifying base is Phantasmagoria, with its picture");
                }
                prismPage.hide();
            }
            {   // Reselect, Reset and the warnings box (owner, 2026-11-08).
                clicked.showPage(3);
                QApplication::processEvents();
                auto nodeAt = [&] {
                    for (QToolButton* b : clicked.findChildren<QToolButton*>())
                        if (b->property("page").toInt() == 3 && b->isVisible()) return b->mapTo(&clicked, QPoint(0, 0));
                    return QPoint(-1, -1);
                };
                const QPoint before = nodeAt();
                if (auto* level = clicked.findChild<QSpinBox*>()) level->setValue(60);   // too low for the points: a warning
                for (int k = 0; k < 3; ++k) QApplication::processEvents();
                QWidget* box = clicked.findChild<QWidget*>("talentMessages");
                check(box && box->isVisible() && nodeAt() == before, "warnings show in a box over the page without moving the board");
                if (const char* shot = env("TOB_TALENT_SHOT")) clicked.grab().save(QString(shot).replace(".png", "_warning.png"));
                if (QWidget* sparks = clicked.findChild<QWidget*>("talentSparks")) {   // Settings > Talent page effects
                    auto frames = [] {
                        QElapsedTimer t;
                        t.start();
                        while (t.elapsed() < 400) QApplication::processEvents(QEventLoop::AllEvents, 20);
                    };
                    const bool was = effects::state().talent;
                    effects::state().talent = true;   // not saved: the owner's settings stay as they are
                    frames();
                    sparks->repaint();
                    const int on = sparks->property("sparks").toInt();
                    if (const char* shot = env("TOB_TALENT_SHOT")) {
                        for (int k = 0; k < 6; ++k) frames();   // let them fill in and fade up
                        clicked.grab().save(QString(shot).replace(".png", "_sparks.png"));
                    }
                    effects::state().talent = false;
                    frames();
                    const int off = sparks->property("sparks").toInt();
                    effects::state().talent = was;
                    check(on > 0 && off == 0, "the Talents tab's sparks drift while Talent page effects is on, and stop when it is off");
                }
                if (auto* level = clicked.findChild<QSpinBox*>()) level->setValue(100);
                QApplication::processEvents();
                auto* reselect = clicked.findChild<QPushButton*>("reselect3");
                if (reselect) reselect->click();
                for (int k = 0; k < 3; ++k) QApplication::processEvents();
                int offered = 0;
                for (QToolButton* b : clicked.findChildren<QToolButton*>())
                    if (b->objectName().startsWith("pick_") && b->isVisible() && b->isEnabled()) ++offered;
                auto* lich = clicked.findChild<QToolButton*>("pick_Lich");
                check(reselect && offered > 4 && lich && lich->isVisible(), "Reselect opens the panel selection page with the page's own panel");
                if (const char* shot = env("TOB_TALENT_SHOT")) clicked.grab().save(QString(shot).replace(".png", "_picker.png"));
                if (lich) {   // the base panel's banners (one emblem each) are as long as the others
                    const int longer = lich->parentWidget()->height();
                    if (auto* cancel = clicked.findChild<QPushButton*>("pickCancel")) cancel->click();
                    if (auto* first = clicked.findChild<QPushButton*>("reselect0")) first->click();
                    for (int k = 0; k < 3; ++k) QApplication::processEvents();
                    auto* might = clicked.findChild<QToolButton*>("pick_God_of_Might");
                    check(might && might->isVisible() && might->parentWidget()->height() == longer,
                          "the base panel selection's banners are as long as the others");
                    if (const char* shot = env("TOB_TALENT_SHOT")) clicked.grab().save(QString(shot).replace(".png", "_picker_base.png"));
                    if (auto* cancel = clicked.findChild<QPushButton*>("pickCancel")) cancel->click();
                    if (reselect) reselect->click();
                    for (int k = 0; k < 3; ++k) QApplication::processEvents();
                    lich = clicked.findChild<QToolButton*>("pick_Lich");
                }
                if (lich) {   // an emblem's hover: the panel's name, its emblem and its core talents
                    QEvent enter(QEvent::Enter);
                    QApplication::sendEvent(lich, &enter);
                    QWidget* card = nullptr;
                    for (QWidget* w : QApplication::topLevelWidgets())
                        if (w->objectName() == "talentCard" && w->isVisible()) card = w;
                    QString text;
                    if (card)
                        for (QLabel* l : card->findChildren<QLabel*>()) text += l->text() + "\n";
                    check(card && text.contains("Lich") && text.contains("Core Talents"), "a panel's emblem has a hover with its name and core talents");
                    if (const char* shot = env("TOB_TALENT_SHOT"); shot && card) card->grab().save(QString(shot).replace(".png", "_picker_card.png"));
                    QEvent leave(QEvent::Leave);
                    QApplication::sendEvent(lich, &leave);
                }
                if (auto* cancel = clicked.findChild<QPushButton*>("pickCancel")) cancel->click();
                QApplication::processEvents();
                check(clickBuild["talents"][3].value("board", "") == "Lich" && nodeAt() != QPoint(-1, -1), "Cancel goes back to the page as it was");
                if (auto* reset = clicked.findChild<QPushButton*>("reset3")) reset->click();
                check(clickBuild["talents"][3]["nodes"].empty() && clickBuild["talents"][3]["core"].empty(),
                      "Reset takes every point and core talent off the page");
            }
            QEvent leaveAll(QEvent::Leave);
            for (QToolButton* b : clicked.findChildren<QToolButton*>()) QApplication::sendEvent(b, &leaveAll);
            clicked.hide();
        }
        if (const char* shot = env("TOB_TALENT_SHOT")) {   // optional screenshots for a visual check
            talents.resize(1500, 1000);
            talents.show();
            QApplication::processEvents();
            talents.grab().save(shot);
            talents.showPage(3);
            QApplication::processEvents();
            talents.grab().save(QString(shot).replace(".png", "_lich.png"));
            talents.showPage(0);
            // The core talent cards: grab the dialog once it is up, then close it.
            QTimer::singleShot(300, [&] {
                if (QWidget* d = QApplication::activeModalWidget()) {
                    d->grab().save(QString(shot).replace(".png", "_core.png"));
                    d->close();
                }
            });
            for (QPushButton* b : talents.findChildren<QPushButton*>())
                if (b->isVisible() && b->text().endsWith("\n24")) {
                    b->click();
                    break;
                }
        }
        {   // A core talent needs its points on the page: refused on an empty page.
            nlohmann::json empty = {{"talents", {{{"board", "Goddess_of_Knowledge"}, {"slot", "main"}, {"core", nlohmann::json::array()},
                                                  {"nodes", nlohmann::json::array()}}}}};
            TalentEditor picker(game.boards, data.prisms);
            picker.setBuild(&empty);
            std::string core;
            for (const auto& b : game.boards)
                if (b["slug"] == "Goddess_of_Knowledge")
                    for (const auto& c : b["core_talents"])
                        if (core.empty() && c.value("required_points", 24) < 24) core = c.value("name", "");
            check(!core.empty() && !picker.setCore(0, 0, core) && empty["talents"][0]["core"].empty(),
                  "a core talent is refused before the page has its points");
        }
        if (const char* dir = env("TOB_DARK_TALENT_SHOTS")) {
            // Optional dark-mode screenshots of every talent page, for showing the look: Myth's pages (her Haze
            // prism) with an Inverse Image added to the first profession page without a prism.
            QApplication::setStyle("Fusion");
            QPalette p;
            const QColor window(37, 37, 38), base(30, 30, 30), alternate(45, 45, 48), text(220, 220, 220);
            p.setColor(QPalette::Window, window);
            p.setColor(QPalette::WindowText, text);
            p.setColor(QPalette::Base, base);
            p.setColor(QPalette::AlternateBase, alternate);
            p.setColor(QPalette::Text, text);
            p.setColor(QPalette::Button, alternate);
            p.setColor(QPalette::ButtonText, text);
            p.setColor(QPalette::Highlight, QColor(42, 130, 218));
            QApplication::setPalette(p);
            const QFont oldFont = QApplication::font();
            QApplication::setFont(QFont("Segoe UI", 9));
            nlohmann::json shown = readJson(dataDir / "builds" / "youga_myth_test.json");
            for (std::size_t i = 1; i < shown["talents"].size(); ++i)   // page 1 is the god page; the rest are professions
                if (auto& page = shown["talents"][i]; !page.contains("prism")) {
                    page["inverse"] = {{"slot", {5, 2}}, {"micro", 50.0}, {"medium", 50.0}, {"legendary", 50.0}};
                    break;
                }
            TalentEditor dark(game.boards, data.prisms);
            dark.setBuild(&shown);
            dark.resize(1600, 900);
            dark.show();
            for (int page = 0; page < static_cast<int>(shown["talents"].size()); ++page) {
                dark.showPage(page);
                QApplication::processEvents();
                dark.grab().save(QString("%1/talents_page%2.png").arg(dir).arg(page + 1));
            }
            dark.hide();
            PactEditor pact(data.pactspirits, data.fates);   // her three Pactspirits, Fates and plain nodes
            pact.setBuild(&shown);
            pact.resize(1600, 900);
            pact.show();
            QApplication::processEvents();
            pact.grab().save(QString("%1/pactspirits.png").arg(dir));
            pact.hide();
            {   // The app's hover feedback: a button, a dropdown and a tab drawn plain, hovered and pressed.
                HoverStyle hover;
                QPushButton button("Select");
                QComboBox combo;
                combo.addItem("Youga (Myth)");
                QTabBar tabs;
                tabs.addTab("Talents");
                tabs.addTab("Pactspirits");
                for (QWidget* w : std::initializer_list<QWidget*>{&button, &combo, &tabs}) {
                    w->setStyle(&hover);
                    w->resize(150, 30);
                }
                QImage sheet(3 * 170 + 10, 3 * 44 + 10, QImage::Format_ARGB32);
                sheet.fill(QColor(37, 37, 38));
                QPainter painter(&sheet);
                const QStyle::State plain = QStyle::State_Enabled, hovered = plain | QStyle::State_MouseOver,
                                    pressed = hovered | QStyle::State_Sunken;
                const QStyle::State states[] = {plain, hovered, pressed};
                for (int c = 0; c < 3; ++c) {
                    painter.save();
                    painter.translate(10 + c * 170, 10);
                    QStyleOptionButton b;
                    b.initFrom(&button);
                    b.rect = QRect(0, 0, 150, 30);
                    b.text = button.text();
                    b.state = states[c] | (c == 2 ? QStyle::State_Sunken : QStyle::State_Raised);
                    hover.drawControl(QStyle::CE_PushButton, &b, &painter, &button);
                    painter.translate(0, 44);
                    QStyleOptionComboBox cb;
                    cb.initFrom(&combo);
                    cb.rect = QRect(0, 0, 150, 30);
                    cb.currentText = combo.currentText();
                    cb.state = states[c];
                    hover.drawComplexControl(QStyle::CC_ComboBox, &cb, &painter, &combo);
                    hover.drawControl(QStyle::CE_ComboBoxLabel, &cb, &painter, &combo);
                    painter.translate(0, 44);
                    QStyleOptionTab t;
                    t.initFrom(&tabs);
                    t.rect = QRect(0, 0, 110, 30);
                    t.text = "Pactspirits";
                    t.shape = QTabBar::RoundedNorth;
                    t.state = states[c] & ~QStyle::State_Sunken;
                    hover.drawControl(QStyle::CE_TabBarTab, &t, &painter, &tabs);
                    painter.restore();
                }
                painter.end();
                sheet.save(QString("%1/hover.png").arg(dir));
            }
            QApplication::setPalette(QApplication::style()->standardPalette());
            QApplication::setFont(oldFont);
        }
        {   // As in game, taking a page below a core talent's points removes that core talent (owner): the Youga
            // god page has 24 points; taking back its last-column point drops the 24-point core, keeps the 12.
            nlohmann::json specced = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            TalentEditor editor(game.boards, data.prisms);
            editor.setBuild(&specced);
            const auto coresBefore = specced["talents"][0]["core"];
            for (QToolButton* b : editor.findChildren<QToolButton*>())
                if (b->isVisibleTo(&editor) && b->text() == "+1 Spell Skill Level") {
                    emit b->customContextMenuRequested(QPoint());
                    break;
                }
            const auto coresAfter = specced["talents"][0]["core"];
            check(coresBefore.size() == 2 && coresAfter.size() == 1 && coresAfter[0] == coresBefore[0],
                  "dropping below 24 points removes the 24-point core talent");
            // Pages open by character level, not by the page before (owner): nothing is broken.
            const QStringList left = TalentEditor::problems(specced, game.boards);
            for (const QString& p : left) std::cout << "    after dropping the core: " << p.toStdString() << "\n";
            check(left.isEmpty(), "and leaves no rule broken, the later pages included");
        }
        {   // Talent Pages open at character level 1, 26, 50 and 70 (owner); a build without a level is level 100.
            nlohmann::json leveled = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            check(leveled.value("character_level", 0) == 97 && TalentEditor::problems(leveled, game.boards).isEmpty(),
                  "the level 97 Youga build has all four pages");
            leveled["character_level"] = 40;
            const QStringList closed = TalentEditor::problems(leveled, game.boards).filter("opens at character level");
            check(closed == QStringList({"Talent Page 3 opens at character level 50 (level 40)",
                                         "Talent Page 4 opens at character level 70 (level 40)"}),
                  "at level 40 pages 3 and 4 are closed");
            nlohmann::json low = {{"character_level", 40},
                                  {"talents", {{{"board", "Goddess_of_Knowledge"}, {"slot", "main"}, {"core", nlohmann::json::array()},
                                                {"nodes", nlohmann::json::array()}}}}};
            TalentEditor gated(game.boards, data.prisms);
            gated.setBuild(&low);
            gated.showPage(2);
            auto* panelBox = gated.findChild<QComboBox*>("panel2");   // the page's panel list (picked from the selection page)
            if (panelBox && panelBox->findData("Warlock") < 0) panelBox = nullptr;
            if (panelBox) panelBox->setCurrentIndex(panelBox->findData("Warlock"));
            check(panelBox && low["talents"][2].value("board", "").empty(), "a panel on a closed page is refused");
            low.erase("character_level");
            check(TalentEditor::problems(low, game.boards).isEmpty(), "no level means level 100");
        }
        {   // Talent points: one per level from level 2 plus 16 (owner). The level 97 Youga build has 96 + 16 = 112 and
            // spends 112; at level 50 the same talents need level 97, a reminder that does not block editing.
            nlohmann::json pts = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            pts["character_level"] = 75;
            check(TalentEditor::problems(pts, game.boards) ==
                      QStringList{"Level required: 112 talent points need character level 97 (level 75 gives 90)"},
                  "spending past the level's points asks for a higher level");
            nlohmann::json first = {{"character_level", 1},
                                    {"talents", {{{"board", "Goddess_of_Knowledge"}, {"slot", "main"}, {"core", nlohmann::json::array()},
                                                  {"nodes", nlohmann::json::array()}}}}};
            TalentEditor levelOne(game.boards, data.prisms);
            levelOne.setBuild(&first);
            levelOne.show();
            QApplication::processEvents();
            for (int pass = 0; pass < 15; ++pass)   // click everything until later columns open too
                for (QToolButton* b : levelOne.findChildren<QToolButton*>())
                    if (b->isVisible() && !b->text().isEmpty()) b->click();
            int spentAtOne = 0;
            for (const auto& n : first["talents"][0]["nodes"]) spentAtOne += n[2].get<int>();
            check(spentAtOne > 16, "a level 1 character can still spend past its 16 points");
            nlohmann::json over = pts;
            over["character_level"] = 100;
            over["talents"][3]["nodes"].push_back({6, 4, 1});   // pretend 4 more points elsewhere: 116 in all
            over["talents"][3]["nodes"].push_back({6, 4, 3});
            const QStringList capped = TalentEditor::problems(over, game.boards);
            check(std::any_of(capped.begin(), capped.end(), [](const QString& s) { return s.startsWith("Too many points: 116"); }),
                  "more than 115 points is a rule break");
        }
        check(std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, talentBuild)).dps - before) <= before * 1e-9,
              "same DPS after the Talents tab loads the build");
        {
            // Rules are enforced: clicking every talent of a fresh god page once leaves no rule broken, and the
            // talents whose column or prerequisite is not met stay empty.
            nlohmann::json fresh = {{"talents", {{{"board", "Goddess_of_Knowledge"}, {"slot", "god"}, {"core", nlohmann::json::array()},
                                                  {"nodes", nlohmann::json::array()}}}}};
            TalentEditor clicker(game.boards, data.prisms);
            clicker.setBuild(&fresh);
            clicker.show();
            QApplication::processEvents();
            int clicked = 0;
            for (QToolButton* b : clicker.findChildren<QToolButton*>())
                if (b->isVisible() && !b->text().isEmpty()) {
                    b->click();
                    ++clicked;
                }
            const auto nodes = fresh["talents"][0]["nodes"];
            check(TalentEditor::problems(fresh, game.boards).isEmpty() && !nodes.empty() && static_cast<int>(nodes.size()) < clicked,
                  "talent points that break a rule are refused");
        }
        // A crafted prism on the Lich page: slot 3 lets Micro talents in its area take 2 more points.
        {
            nlohmann::json prismBuild = talentBuild;
            nlohmann::json& lich = prismBuild["talents"][3];
            lich["prism"] = {{"name", "Ethereal Prism"}, {"slot", {5, 2}}, {"rarity", "legendary"}, {"area", "3x3"},
                             {"slot2", "All Micro Talent within the area also gain: +6% damage"},
                             {"slot3", "Points can be allocated to all Micro Talent within the area 2 additional time(s)"}};
            lich["inverse"] = {{"slot", {0, 2}}, {"micro", 100.0}};
            lich["nodes"].erase(std::remove_if(lich["nodes"].begin(), lich["nodes"].end(),
                                               [](const nlohmann::json& n) { return n[0] == 5 && n[1] == 2; }),
                                lich["nodes"].end());
            // Find a Micro talent in the area and give it 5 points.
            int microCol = -1, microRow = -1;
            for (const auto& node : (*std::find_if(game.boards.begin(), game.boards.end(),
                                                   [](const nlohmann::json& b) { return b["slug"] == "Lich"; }))["nodes"])
                if (node.value("type", 1) == 1 && std::abs(node["col"].get<int>() - 5) <= 1 &&
                    std::abs(node["row"].get<int>() - 2) <= 1 && !(node["col"] == 5 && node["row"] == 2)) {
                    microCol = node["col"];
                    microRow = node["row"];
                }
            check(microCol >= 0, "Lich has a Micro talent next to (6, 3)");
            auto& nodes = lich["nodes"];
            nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                                       [&](const nlohmann::json& n) { return n[0] == microCol && n[1] == microRow; }),
                        nodes.end());
            nodes.push_back({microCol, microRow, 5});
            const QStringList prismIssues = TalentEditor::problems(prismBuild, game.boards);
            check(std::none_of(prismIssues.begin(), prismIssues.end(), [](const QString& s) { return s.contains("too many points"); }),
                  "slot 3 extra allocation allows 5 points");
            prismBuild["talents"][1]["prism"] = {{"name", "Second"}, {"slot", {0, 2}}};
            const QStringList two = TalentEditor::problems(prismBuild, game.boards);
            // Warlock already holds the Haze prism, so this build now has three.
            check(std::any_of(two.begin(), two.end(), [](const QString& s) { return s.contains("3 Ethereal Prisms installed"); }),
                  "more than one prism is reported");
            prismBuild["talents"][1].erase("prism");
            if (const char* shot = env("TOB_PRISM_SHOT")) {
                TalentEditor view(game.boards, data.prisms);
                view.setBuild(&prismBuild);
                view.resize(1000, 2400);
                view.show();
                QApplication::processEvents();
                view.grab().save(shot);
            }
        }

        // Prisms as in game (owner): crafted prisms wait in the inventory; one is installed by clicking a talent and
        // stays there; taking it off is refused while a talent it unlocked would lose its prerequisite.
        {
            nlohmann::json pb = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            const nlohmann::json haze = pb["talents"][2]["prism"];
            pb["prism_inventory"] = {{{"name", "Ethereal Prism"}, {"rarity", "legendary"}, {"area", "2x4"},
                                      {"slot2", "All Medium Talent within the area also gain: +2% Sealed Mana Compensation"}}};
            TalentEditor prismEditor(game.boards, data.prisms);
            prismEditor.setBuild(&pb);
            check(!prismEditor.installPrism(3, 0, 6, 1), "a second prism is refused while Warlock holds Haze");
            // Haze sits on Warlock (5, 3), which leads to (6, 3) with 1 point: it cannot come off yet.
            check(!prismEditor.removePrism(2) && pb["talents"][2].contains("prism"), "Haze is refused while (6, 3) needs its slot");
            pb["talents"][2].erase("prism");   // as if (6, 3) had been emptied and Haze taken off
            pb["prism_inventory"].push_back(haze);
            prismEditor.setBuild(&pb);
            // Lich (5, 1) has 3 points and leads to (6, 1), which has 1.
            check(prismEditor.installPrism(3, 0, 5, 1) && pb["talents"][3]["prism"]["slot"] == nlohmann::json({5, 1}) &&
                      pb["prism_inventory"].size() == 1,
                  "a prism installs on the clicked talent");
            check(std::none_of(pb["talents"][3]["nodes"].begin(), pb["talents"][3]["nodes"].end(),
                               [](const nlohmann::json& n) { return n[0] == 5 && n[1] == 1; }),
                  "the replaced talent's points come back");
            // Its "All Medium Talent within the area also gain" line shows on the Medium talents in its area.
            bool shown = false;
            for (QToolButton* b : prismEditor.findChildren<QToolButton*>())
                shown |= b->property("page").toInt() == 3 && b->toolTip().contains("also gains:<br>+2% Sealed Mana Compensation") &&
                         b->text().contains("◆ +2% Sealed Mana Compensation");
            check(shown, "a prism's area gain shows on the talents it reaches");
            check(!prismEditor.removePrism(3) && pb["talents"][3].contains("prism"),
                  "taking it off is refused while (6, 1) would lose its prerequisite");
            if (const char* shot = env("TOB_PRISM_SHOT")) {
                prismEditor.resize(1500, 1000);
                prismEditor.showPage(3);
                prismEditor.show();
                QApplication::processEvents();
                prismEditor.grab().save(QString(shot).replace(".png", "_installed.png"));
                // The inventory, and a placement preview while hovering a talent.
                QTimer::singleShot(300, [&] {
                    if (QWidget* d = QApplication::activeModalWidget()) {
                        d->grab().save(QString(shot).replace(".png", "_inventory.png"));
                        d->close();
                    }
                });
                for (QPushButton* b : prismEditor.findChildren<QPushButton*>())
                    if (b->isVisible() && b->text() == "Install Prism") {
                        b->click();
                        break;
                    }
            }
        }

        // Inverse Image (owner): on Prophet's +8% Frostbite Effect (5, 1) it reflects the 3x3 round it half a turn
        // about the centre onto columns 1-3, rows 3-5, replacing what the page has there; an empty source leaves the
        // cell empty. Reflected talents need no linked prerequisites, only their column's points.
        {
            nlohmann::json ib = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            ib["inverse_inventory"] = {{{"name", "Inverse Image"}, {"micro", 49.0}, {"medium", -100.0}, {"legendary", 50.0}}};
            TalentEditor inverseEditor(game.boards, data.prisms);
            inverseEditor.setBuild(&ib);
            check(!inverseEditor.installInverse(2, 0, 5, 3), "an Inverse Image is refused on the prism's slot");
            // Installing resets the page, as in game (owner): Youga's Prophet loses all its points and its core talent.
            check(inverseEditor.installInverse(1, 0, 5, 1) && ib["talents"][1]["inverse"]["slot"] == nlohmann::json({5, 1}) &&
                      ib["inverse_inventory"].empty(),
                  "an Inverse Image installs on the clicked talent");
            check(ib["talents"][1]["nodes"].empty() && ib["talents"][1].value("core", nlohmann::json::array()).empty(),
                  "installing an Inverse Image resets its page");
            auto cell = [&](int c, int r) -> QToolButton* {
                for (QToolButton* b : inverseEditor.findChildren<QToolButton*>())
                    if (b->property("page").toInt() == 1 && b->property("col").toInt() == c && b->property("row").toInt() == r) return b;
                return nullptr;
            };
            // Shown at the Inverse Image's effect (owner): Legendary +50% (10% -> 15%), Micro +49% (+2 -> +3, 4% -> 6%,
            // +8 -> +12), untempered Medium -100% (0).
            const std::vector<std::tuple<int, int, QString>> reflected = {
                {0, 4, "+15% additional damage against Frozen enemies"}, {1, 4, "+0 to Max Frostbite Rating"},
                {2, 4, "+3 to Max Frostbite Rating"}, {0, 3, "+30% Frostbite Effect"}, {1, 3, "+0% Frostbite Effect"},
                {2, 3, "+6% Frostbite Effect"}, {1, 2, "+0% Intelligence"}, {2, 2, "+12 Intelligence"}};
            bool all = true;
            for (const auto& [c, r, text] : reflected) {
                QToolButton* b = cell(c, r);
                if (!b || b->isHidden() || !b->toolTip().contains(text)) {
                    all = false;
                    std::printf("    (%d, %d): %s\n", c, r, b ? qPrintable(b->toolTip()) : "no button");
                }
            }
            check(all, "the Prophet reflection lands in game order");
            check(cell(0, 2) && cell(0, 2)->isHidden(), "an empty source leaves its reflected cell empty");
            checkInverseLinks(game, data, ib);
            check(inverseEditor.removeInverse(1) && !ib["talents"][1].contains("inverse") && ib["inverse_inventory"].size() == 1,
                  "the Inverse Image goes back to its inventory");
            check(inverseEditor.installInverse(1, 0, 5, 1), "and installs again");
            // Install Prism with no prism installed opens the inventory (it once aborted naming the installed one).
            ib["talents"][2].erase("prism");
            inverseEditor.setBuild(&ib);
            bool opened = false;
            QTimer::singleShot(200, [&] {
                if (QWidget* d = QApplication::activeModalWidget()) {
                    opened = true;
                    d->close();
                }
            });
            for (QPushButton* b : inverseEditor.findChildren<QPushButton*>())
                if (b->text() == "Install Prism" && b->property("page").isNull()) {
                    b->click();
                    break;
                }
            check(opened, "Install Prism opens with no prism installed");

            // A replacement core talent without a mutation (owner): it becomes the page's only core option and
            // takes the chosen core talent's place; with a mutation the page keeps its options, each gaining the line.
            nlohmann::json rb = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            rb["talents"][2].erase("prism");
            rb["prism_inventory"] = {{{"name", "Ethereal Prism: Spell Ripple"}, {"rarity", "legendary"}, {"core", "Spell Ripple"},
                                      {"core_replace", data.prisms["replacements"].value("Spell Ripple", nlohmann::json::array())}}};
            TalentEditor rippleEditor(game.boards, data.prisms);
            rippleEditor.setBuild(&rb);
            check(rippleEditor.installPrism(3, 0, 5, 1) && rb["talents"][3]["core"] == nlohmann::json{"Spell Ripple"},
                  "Spell Ripple takes the place of Lich's core talent");
            auto cardsShown = [&] {   // the cards Lich's core picker shows
                int cards = -1;
                QTimer::singleShot(200, [&] {
                    if (QWidget* d = QApplication::activeModalWidget()) {
                        cards = 0;
                        for (QFrame* f : d->findChildren<QFrame*>()) cards += f->objectName() == "card";
                        d->close();
                    }
                });
                if (auto* b = rippleEditor.findChild<QPushButton*>("core3_0")) b->click();
                return cards;
            };
            check(cardsShown() == 1, "the core picker offers only Spell Ripple");
            nlohmann::json& lichPrism = rb["talents"][3]["prism"];
            lichPrism.erase("core_replace");
            lichPrism.erase("core");
            lichPrism["core_add"] = {"+10% Spell Damage"};
            rb["talents"][3]["core"] = {"Off The Beaten Track"};
            rippleEditor.setBuild(&rb);
            check(cardsShown() > 1, "with a mutation the page keeps its core options");

            // Crafting (owner): a legendary prism never rolls a Haze-type base (one that adds to the core talent),
            // a rare one may; slot 3 offers only the mutation of the base's core talent.
            {
                PrismDialog craft(data.prisms, {{"rarity", "legendary"}, {"base_text", "Replaces the Core Talent on the God of Might/Goddess of Hunting/Goddess of Knowledge/God of War/Goddess of Deception/God of Machines Advanced Talent Panel with Spell Ripple"}});
                const auto boxes = craft.findChildren<QComboBox*>();
                auto items = [](QComboBox* box) {
                    QStringList out;
                    for (int i = 0; i < box->count(); ++i) out << box->itemData(i).toString() + " " + box->itemText(i);
                    return out;
                };
                QComboBox *rarity = nullptr, *base = nullptr, *slot3 = nullptr;
                for (QComboBox* box : boxes) {
                    const QString shown = items(box).join("\n");
                    if (shown.contains("Rare (purple)")) rarity = box;
                    else if (shown.contains("Replace core talent with")) base = box;
                    else if (shown.contains("Mutated Core Talents")) slot3 = box;
                }
                check(rarity && base && slot3 && base->currentText().contains("Spell Ripple"), "the crafter restores a Spell Ripple base");
                if (const char* shot = env("TOB_PRISM_SHOT")) {   // tall, as when maximised: no gaps between rows
                    if (slot3) slot3->setCurrentIndex(slot3->count() - 1);
                    craft.resize(1000, 1400);
                    craft.show();
                    QApplication::processEvents();
                    craft.grab().save(QString(shot).replace(".png", "_craft.png"));
                }
                if (rarity && base && slot3) {
                    check(!items(base).join("\n").contains("Add to core talent"), "a legendary prism offers no Haze-type base");
                    const QStringList mutations = items(slot3).filter("Mutated Core Talents");
                    check(!mutations.isEmpty() && mutations.filter("[Spell Ripple]").size() == mutations.size(),
                          "slot 3 offers only Spell Ripple's mutations");
                    rarity->setCurrentIndex(rarity->findData("rare"));
                    check(items(base).join("\n").contains("Add to core talent") && base->currentText().contains("Spell Ripple"),
                          "a rare prism offers Haze-type bases and keeps Spell Ripple");
                }
            }
            if (const char* shot = env("TOB_PRISM_SHOT")) {
                inverseEditor.resize(1500, 1000);
                inverseEditor.showPage(1);
                inverseEditor.show();
                QApplication::processEvents();
                inverseEditor.grab().save(QString(shot).replace(".png", "_inverse.png"));
            }
        }

        // Emptying the first column of the main god breaks the columns that depend on it.
        nlohmann::json broken = talentBuild;
        auto& nodes = broken["talents"][0]["nodes"];
        nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [](const nlohmann::json& n) { return n[0] == 0; }), nodes.end());
        check(!TalentEditor::problems(broken, game.boards).isEmpty(), "column requirement is enforced");
    }

    // Every tab on one build, in the main window's order, as the app loads it: the DPS stays the same.
    {
        nlohmann::json shared = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        HeroEditor memoryHero(game.traits, data.crafting);
        TalentEditor talents(game.boards, data.prisms);
        SlateEditor slates(data.slates);
        PactEditor pacts(data.pactspirits, data.fates);
        FollowerEditor follower(data.followers, game.skills);
        SkillsEditor skills(game.skills, game.traits);
        GearEditor gearTab(data);
        auto dps = [&] { return tob::calculateMainSkillDps(tob::loadBuild(game, shared)).dps; };
        const std::pair<const char*, std::function<void()>> steps[] = {
            {"Hero", [&] { memoryHero.setBuild(&shared); }},       {"Talents", [&] { talents.setBuild(&shared); }},
            {"Slates", [&] { slates.setBuild(&shared); }},   {"Pactspirits", [&] { pacts.setBuild(&shared); }},
            {"Follower", [&] { follower.setBuild(&shared); }}, {"Skills", [&] { skills.setBuild(&shared); }},
            {"Gear", [&] { gearTab.setBuild(&shared); }}};
        for (const auto& [tab, load] : steps) {
            load();
            const double now = dps();
            if (std::abs(now - before) > before * 1e-9) std::cout << "    DPS after the " << tab << " tab loads: " << now << "\n";
        }
        check(std::abs(dps() - before) <= before * 1e-9, "same DPS once every tab has loaded the build");
    }

    // Divinity Slates: geometry, warnings, Sparks of Moth Fire, and the Youga slates unchanged.
    {
        const auto t = SlateEditor::shapeCells("T", 1, {2, 1});   // a T turned a quarter, top-left at (2, 1)
        check(t.size() == 4 && std::all_of(t.begin(), t.end(), [](auto c) { return c.first >= 2 && c.second >= 1; }),
              "rotated T stays anchored at its top-left");
        check(!SlateEditor::onBoard({0, 0}) && SlateEditor::onBoard({2, 0}) && SlateEditor::onBoard({0, 2}),
              "board corners are cut off");
        auto sorted = [](std::vector<std::pair<int, int>> v) {
            std::sort(v.begin(), v.end());
            return v;
        };
        check(sorted(SlateEditor::shapeCells("S", 0, {0, 0}, true)) ==
                  sorted({{0, 0}, {1, 0}, {1, 1}, {2, 1}}),
              "a flipped S is a Z");
        check(sorted(SlateEditor::shapeCells("L", 0, {0, 0}, true)) == sorted({{1, 0}, {1, 1}, {1, 2}, {0, 2}}),
              "an L can be flipped");
        check(SlateEditor::shapeCells("Pedigree of Gods", 2, {0, 0}).size() == 7 &&
                  SlateEditor::shapeCells("Residence of Stars", 1, {0, 0}).size() == 8,
              "named legendary slates keep their fixed shapes");
        nlohmann::json slateBuild = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        SlateEditor slates(data.slates);
        slates.setBuild(&slateBuild);
        check(std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, slateBuild)).dps - before) <= before * 1e-9,
              "same DPS after the Slates tab loads the build");
        check(slateBuild["slates"][2].value("shape", "") == "Fallen Starlight" && slateBuild["slates"][4].value("shape", "") == "S" &&
                  slateBuild["slates"][4].value("flip", false),
              "older slates get their shape from the title");
        nlohmann::json profession = {{"slates", {{{"name", "Old"}, {"kind", "god"}, {"god", "Artisan"}}}}};
        SlateEditor professionEditor(data.slates);
        professionEditor.setBuild(&profession);
        check(profession["slates"][0]["god"] == "God of Machines", "a profession slate becomes its god's slate");
        nlohmann::json board = {{"slates", nlohmann::json::array()}};
        board["slates"].push_back({{"name", "A"}, {"kind", "custom"}, {"shape", "Box"}, {"rotation", 0}, {"cell", {2, 2}},
                                   {"lines", {"+9% damage", "+1 Spell Skill Level(Max Active Divinity: 1)"}}});
        board["slates"].push_back({{"name", "B"}, {"kind", "custom"}, {"shape", "Box"}, {"rotation", 0}, {"cell", {3, 3}},
                                   {"lines", {"+1 Spell Skill Level(Max Active Divinity: 1)"}}});
        const QStringList issues = SlateEditor::problems(board);
        check(std::any_of(issues.begin(), issues.end(), [](const QString& s) { return s.contains("overlaps"); }),
              "overlapping slates are reported");
        check(std::any_of(issues.begin(), issues.end(), [](const QString& s) { return s.contains("applies once"); }),
              "a duplicate Max Active Divinity talent is reported");

        // The slate drag (owner, 2026-11-09): the slate's own shape follows the pointer, R turns it and F flips it on the
        // way, it lands turned so with the held cell under the pointer; dragged onto the inventory it is taken off; Esc
        // cancels.
        {
            nlohmann::json dragBuild = {{"slates", nlohmann::json::array()}};
            SlateEditor dragger(data.slates);
            dragger.setBuild(&dragBuild);
            dragger.addSlate(dragger.newSlate("god", "Goddess of Knowledge", "L"));
            dragger.resize(1300, 820);
            dragger.show();
            QApplication::processEvents();
            const nlohmann::json& slate = dragBuild["slates"][0];
            const int turn0 = slate.value("rotation", 0);
            const bool flip0 = slate.value("flip", false);
            const QPoint target = dragger.boardCellCentreForTest({2, 2});
            dragger.dragStartForTest(0, target + QPoint(0, 400));   // from the inventory, off the board first
            QWidget* ghost = dragger.dragGhostForTest();
            const QSize upright = ghost ? ghost->size() : QSize();
            auto press = [&](Qt::Key key) {
                QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier);
                QApplication::sendEvent(&dragger, &down);
            };
            press(Qt::Key_R);
            const QSize turned = ghost ? ghost->size() : QSize();
            press(Qt::Key_F);
            dragger.dragMoveForTest(target);
            if (const char* shot = env("TOB_TALENT_SHOT"); shot && ghost) ghost->grab().save(QString(shot).replace(".png", "_slate_drag.png"));
            const bool shown = ghost && ghost->isVisible() && upright.width() != upright.height() && turned == upright.transposed();
            dragger.dragEndForTest(true);
            QApplication::processEvents();
            const auto cells = SlateEditor::shapeCells("L", slate.value("rotation", 0),
                                                       {slate.value("cell", std::vector<int>{-9, -9})[0], slate.value("cell", std::vector<int>{-9, -9})[1]},
                                                       slate.value("flip", false));
            check(shown && !ghost->isVisible() && slate.value("rotation", 0) == (turn0 + 1) % 4 && slate.value("flip", false) != flip0 &&
                      std::find(cells.begin(), cells.end(), std::pair{2, 2}) != cells.end() && !slate.contains("unsettled"),
                  "a slate dragged from the inventory shows its shape, turns and flips on the way and lands so under the pointer");
            // Esc: nothing changes.
            const nlohmann::json before = slate;
            dragger.dragStartForTest(0, target, std::pair{2 - slate["cell"][0].get<int>(), 2 - slate["cell"][1].get<int>()});
            press(Qt::Key_R);
            press(Qt::Key_Escape);
            QApplication::processEvents();
            check(slate == before && !ghost->isVisible(), "Esc cancels a slate drag");
            // Onto the inventory: taken off.
            TileGrid* tiles = nullptr;
            for (QWidget* w : dragger.findChildren<QWidget*>())
                if (auto* g = dynamic_cast<TileGrid*>(w)) tiles = g;
            dragger.dragStartForTest(0, target, std::pair{2 - slate["cell"][0].get<int>(), 2 - slate["cell"][1].get<int>()});
            if (tiles) dragger.dragMoveForTest(tiles->parentWidget()->mapToGlobal(tiles->parentWidget()->rect().center()));
            dragger.dragEndForTest(true);
            QApplication::processEvents();
            check(tiles && !slate.contains("cell") && dragger.inventoryForTest().size() == 1, "a slate dragged onto the inventory is taken off");
        }

        // A slate's picture in the inventory, its card and Add Slate is drawn as the board draws it, in its own shape
        // (owner, 2026-11-09); Pedigree of Gods keeps its portrait.
        {
            nlohmann::json shelf = {{"slates", nlohmann::json::array()}};
            SlateEditor icons(data.slates);
            icons.setBuild(&shelf);
            const char* godShapes[] = {"L", "T", "Box", "S", "Z", "L"};
            int k = 0;
            for (const char* g : {"Goddess of Knowledge", "Goddess of Deception", "God of War", "God of Machines", "Goddess of Hunting", "God of Might"})
                icons.addSlate(icons.newSlate("god", g, godShapes[k++]));
            for (const char* n : {"When Sparks Set the Prairie Ablaze", "Sparks of Moth Fire", "Fallen Starlight", "A Corner of Divinity",
                                  "Residence of Stars", "Space Rift", "Pedigree of Gods", "Nether King's Divinity"})
                icons.addSlate(icons.newSlate(n));
            const ItemCard godCard = icons.slateCard(0), pedigreeCard = icons.slateCard(12), kingCard = icons.slateCard(13);
            checkPicture(!godCard.picture.isNull() && godCard.picture.devicePixelRatio() == 2.0 && !pedigreeCard.picture.isNull() &&
                             pedigreeCard.picture.devicePixelRatio() == 1.0 && !kingCard.picture.isNull() && kingCard.picture.devicePixelRatio() == 1.0,
                         "a slate's card shows it as the board draws it; Pedigree of Gods its portrait, a Nether King its skulls");
            if (const char* shot = env("TOB_TALENT_SHOT")) {
                icons.resize(1300, 820);
                icons.show();
                QApplication::processEvents();
                icons.grab().save(QString(shot).replace(".png", "_slate_icons.png"));
                if (QDialog* add = icons.addSlateDialog()) {
                    add->show();
                    QApplication::processEvents();
                    add->grab().save(QString(shot).replace(".png", "_slate_add.png"));
                    add->close();
                }
                icons.hide();
            }
        }

        // The Slate Inventory (owner, 2026-11-02): Add Slate crafts into it, a drop places a slate, one that does not
        // fit (or is over its kind's cap) lands but is not counted until moved to a free spot; right-click actions.
        {
            nlohmann::json bag = {{"slates", nlohmann::json::array()}};
            SlateEditor inventory(data.slates);
            inventory.setBuild(&bag);
            inventory.addSlate(inventory.newSlate("god", "Goddess of Knowledge", "Z"));
            const nlohmann::json& first = bag["slates"][0];
            check(first.value("name", "") == "Goddess of Knowledge's Divinity (Z)" && first.value("shape", "") == "S" &&
                      first.value("flip", false) && !first.contains("cell") && inventory.inventoryForTest() == QStringList{QString::fromStdString(first.value("name", ""))},
                  "Add Slate puts a god slate in the shape chosen into the inventory");
            check(inventory.placeSlate(0, {2, 2}, std::pair{0, 0}) && bag["slates"][0].contains("cell") && inventory.inventoryForTest().isEmpty(),
                  "a slate dropped on a free spot is placed and leaves the inventory");
            inventory.addSlate(inventory.newSlate("god", "God of War", "T"));
            check(!inventory.placeSlate(1, {2, 2}, std::pair{0, 0}) && bag["slates"][1].contains("cell") &&
                      bag["slates"][1].value("unsettled", "") == "it overlaps another slate",
                  "a slate dropped on another lands there but is not counted");
            const QStringList notCounted = SlateEditor::problems(bag);
            check(std::any_of(notCounted.begin(), notCounted.end(), [](const QString& w) { return w.contains("not counted"); }),
                  "a slate not counted is reported");
            check(inventory.placeSlate(1, {1, 4}, std::pair{0, 0}) && !bag["slates"][1].contains("unsettled"),
                  "moved to a free spot it counts again");
            inventory.addSlate(inventory.newSlate("When Sparks Set the Prairie Ablaze"));
            inventory.addSlate(inventory.newSlate("When Sparks Set the Prairie Ablaze"));
            check(inventory.placeSlate(2, {2, 0}) && !inventory.placeSlate(3, {3, 0}) &&
                      bag["slates"][3].value("unsettled", "").find("at most 1") != std::string::npos,
                  "a second Prairie on the board is over the cap and not counted");
            inventory.takeOffBoard(2);
            check(!bag["slates"][2].contains("cell") && !bag["slates"][3].contains("unsettled"),
                  "taking the first Prairie off lets the second count");
            check(inventory.slateAction(0, "Shape: Box") && bag["slates"][0].value("name", "") == "Goddess of Knowledge's Divinity (2x2)",
                  "a god slate reshaped from the right-click menu is renamed with its shape");
            {   // A Legendary talent rolls once on a god slate (owner, 2026-11-02).
                std::string legendary;
                for (const auto& e : data.slates["pools"]["Goddess of Knowledge"])
                    if (e.value("kind", "") == "legendary") {
                        legendary = e.value("text", "");
                        break;
                    }
                inventory.selectSlateForTest(0);
                inventory.openCrafter();
                inventory.craftSelectForTest(0);   // Fixed 1
                inventory.craftPickForTest(QString::fromStdString(legendary));
                inventory.craftSelectForTest(2);   // Brand 1
                inventory.craftPickForTest(QString::fromStdString(legendary));
                inventory.crafterForTest()->hide();
                const nlohmann::json& god = bag["slates"][0];
                check(!legendary.empty() && god.value("fixed", nlohmann::json::array()) == nlohmann::json{legendary} &&
                          god.value("branded", nlohmann::json::array()).empty(),
                      "a god slate takes a Legendary talent once");
            }
            inventory.addSlate(inventory.newSlate("Nether King's Divinity", {}, {}, "Banishment"));
            const QStringList kingActions = inventory.slateActionsForTest(4), godActions = inventory.slateActionsForTest(0);
            check(bag["slates"][4].value("divinity", "") == "Banishment" && !kingActions.contains("Rotate") && !kingActions.contains("Flip") &&
                      godActions.contains("Rotate") && godActions.contains("Shape: Z"),
                  "a Nether King slate never turns by hand; a god slate turns, flips and reshapes");
            {   // Keys for the selected slate: R turns, F flips, Delete takes it off the board.
                auto press = [&](Qt::Key k) {
                    for (QShortcut* shortcut : inventory.findChildren<QShortcut*>())
                        if (shortcut->key() == QKeySequence(k)) emit shortcut->activated();
                };
                inventory.slateAction(1, "Shape: L");   // a T looks the same flipped
                inventory.selectSlateForTest(1);
                const int turn = bag["slates"][1].value("rotation", 0);
                press(Qt::Key_R);
                const bool turned = bag["slates"][1].value("rotation", 0) == (turn + 1) % 4;
                const bool flipped = bag["slates"][1].value("flip", false);
                press(Qt::Key_F);
                const bool flips = bag["slates"][1].value("flip", false) != flipped;
                press(Qt::Key_Delete);
                check(turned && flips && !bag["slates"][1].contains("cell"), "R turns, F flips and Delete takes the selected slate off the board");
            }
            const std::size_t before = bag["slates"].size();
            check(inventory.slateAction(4, "Delete") && bag["slates"].size() == before - 1, "Delete removes a slate");
            QDialog* add = inventory.addSlateDialog();
            auto* kinds = add ? add->findChild<QListWidget*>("slateTypes") : nullptr;
            auto* craft = add ? add->findChild<QPushButton*>("craftSlate") : nullptr;
            check(kinds && craft && kinds->count() == 9, "Add Slate lists god slates and the named slates (no custom affixes)");
            if (kinds && craft) {
                for (int i = 0; i < kinds->count(); ++i)
                    if (kinds->item(i)->text() == "Fallen Starlight") kinds->setCurrentRow(i);
                craft->click();
                check(bag["slates"].back().value("slate", "") == "Fallen Starlight" && !bag["slates"].back().contains("cell"),
                      "Craft in Add Slate puts the chosen slate in the inventory");
                if (inventory.crafterForTest()) inventory.crafterForTest()->hide();
            }
            if (const QString shot = qEnvironmentVariable("TOB_SLATECARD_SHOT"); !shot.isEmpty()) {
                const QString base = shot.left(shot.lastIndexOf('.'));
                inventory.resize(1400, 900);
                inventory.show();
                QApplication::processEvents();
                inventory.grab().save(base + "_inventory.png");
                inventory.hide();
                if (QDialog* look = inventory.addSlateDialog()) {
                    look->show();
                    QApplication::processEvents();
                    look->grab().save(base + "_addslate.png");
                    look->close();
                }
            }
        }

        // Sparks (up) copies the bottom mod of the slate above; Prairie copies every neighbour; no core talents.
        auto legendaryAt = [](const char* name, int col, int row, nlohmann::json mods) {
            return nlohmann::json{{"name", name}, {"kind", "legendary"}, {"shape", "Box"}, {"rotation", 0},
                                  {"cell", {col, row}}, {"mods", mods}, {"lines", nlohmann::json::array()}};
        };
        nlohmann::json copies = {{"slates", nlohmann::json::array()}};
        copies["slates"].push_back(legendaryAt("Above", 2, 0, {{{"kind", "medium"}, {"text", "+18% damage"}},
                                                              {{"kind", "micro"}, {"text", "+9% damage"}}}));
        copies["slates"].push_back({{"name", "Sparks"}, {"kind", "sparks"}, {"side", "Up"}, {"shape", "Box"},
                                    {"rotation", 0}, {"cell", {2, 2}}});
        copies["slates"].push_back(legendaryAt("Below", 2, 4, {{{"kind", "micro"}, {"text", "+3% Cast Speed"}}}));
        SlateEditor copyEditor(data.slates);
        copyEditor.setBuild(&copies);
        check(copies["slates"][1]["lines"] == nlohmann::json{"+9% damage"}, "Sparks copies the bottom mod above it");
        copies["slates"][1]["side"] = "All";
        copyEditor.setBuild(&copies);
        check(copies["slates"][1]["lines"].size() == 2, "Prairie copies the slates on every side");
        copies["slates"][0]["mods"].push_back({{"kind", "core"}, {"text", "+2 Max Spell Burst"}, {"name", "Beacon"}});
        copyEditor.setBuild(&copies);
        check(copies["slates"][1]["lines"] == nlohmann::json{"+3% Cast Speed"}, "a core talent is not copied");

        // Space Rift (left variant) copies Medium, Legendary Medium and Ultimate Nether King talents from its left;
        // Residence of Stars only Medium talents.
        nlohmann::json rift = {{"slates", nlohmann::json::array()}};
        rift["slates"].push_back(legendaryAt("Left", 1, 2, {{{"kind", "medium"}, {"text", "+18% damage"}},
                                                          {{"kind", "micro"}, {"text", "+9% damage"}},
                                                          {{"kind", "legendary"}, {"text", "+30% damage"}},
                                                          {{"kind", "core"}, {"text", "+1 Max Spell Burst"},
                                                           {"name", "Ultimate Nether King Talent Node"}}}));
        rift["slates"].push_back({{"name", "Space Rift"}, {"kind", "sparks"}, {"side", "RiftLeft"}, {"shape", "Space Rift"},
                                  {"rotation", 0}, {"cell", {3, 0}}});
        SlateEditor riftEditor(data.slates);
        riftEditor.setBuild(&rift);
        check(rift["slates"][1]["lines"] == nlohmann::json({"+18% damage", "+30% damage", "+1 Max Spell Burst"}),
              "Space Rift copies Medium, Legendary Medium and Ultimate Nether King talents");
        {   // A Space Rift cannot be rotated (owner): R does nothing, and a turned one from an older file is upright.
            nlohmann::json turned = rift;
            turned["slates"][1]["rotation"] = 1;
            SlateEditor turnEditor(data.slates);
            turnEditor.setBuild(&turned);
            const bool turnBox = turnEditor.slateActionsForTest(1).contains("Rotate");
            check(!turnBox && turned["slates"][1].value("rotation", 0) == 0 &&
                      turned["slates"][1]["lines"] == nlohmann::json({"+18% damage", "+30% damage", "+1 Max Spell Burst"}),
                  "a Space Rift is never turned");
        }
        rift["slates"][1]["side"] = "RiftRight";
        riftEditor.setBuild(&rift);
        check(rift["slates"][1]["lines"].empty(), "the right-side Space Rift ignores a slate on its left");
        rift["slates"][1]["side"] = "Residence";
        rift["slates"][1]["shape"] = "1x1";
        rift["slates"][1]["cell"] = {3, 2};
        riftEditor.setBuild(&rift);
        check(rift["slates"][1]["lines"] == nlohmann::json({"+18% damage"}), "Residence of Stars copies only Medium talents");

        // Nether King's Divinity (owner). Judgment from its (1,4) anchor: Offspring at (1,1) and (4,1); its lines
        // cross (1,3), (1,2), (2,1), (3,1). +40% plus Effect Increase Multipliers (+5% fixed, +10% Brand at -30% =
        // 7%) = +52% on the slates there; % values keep one decimal, whole numbers round half up.
        auto oneByOne = [](const char* name, int col, int row, const char* line) {
            return nlohmann::json{{"name", name}, {"kind", "custom"}, {"shape", "1x1"}, {"rotation", 0}, {"cell", {col, row}},
                                  {"lines", {line}}};
        };
        auto netherKing = [](const char* divinity, int col, int row, int rotation, nlohmann::json fixed, nlohmann::json branded) {
            return nlohmann::json{{"name", "Nether King"}, {"kind", "netherking"}, {"slate", "Nether King's Divinity"},
                                  {"shape", "Nether King"}, {"divinity", divinity}, {"rotation", rotation}, {"cell", {col, row}},
                                  {"effect", "Indomitable"}, {"fixed", fixed}, {"branded", branded}};
        };
        nlohmann::json judgment = {{"slates", nlohmann::json::array()}};
        judgment["slates"].push_back(netherKing(
            "Judgment", 1, 4, 0, {"When Judgment is active, +5% Effect Increase Multiplier for Divinity Slate along the connecting line"},
            {"+18% damage", "+1 to All Skills' Levels",
             "When Judgment is active, +10% Effect Increase Multiplier for Non-Legendary Divinity Slate along the connecting line"}));
        judgment["slates"].push_back(oneByOne("On line 1", 1, 3, "+10% damage"));
        judgment["slates"].push_back(oneByOne("On line 2", 2, 1, "+1 Max Focus Blessing Stacks"));
        judgment["slates"].push_back({{"name", "Prairie"}, {"kind", "sparks"}, {"slate", "When Sparks Set the Prairie Ablaze"},
                                      {"side", "All"}, {"shape", "1x1"}, {"rotation", 0}, {"cell", {3, 1}}});
        judgment["slates"].push_back(oneByOne("Off the lines", 5, 2, "+10% damage"));
        SlateEditor judge(data.slates);
        judge.setBuild(&judgment);
        const auto& js = judgment["slates"];
        check(js[1].value("effective_lines", nlohmann::json()) == nlohmann::json{"+15.2% damage"}, "Judgment: +52% on a slate on its line");
        check(js[2].value("effective_lines", nlohmann::json()) == nlohmann::json{"+2 Max Focus Blessing Stacks"},
              "Judgment: a whole number rounds half up (1.52 -> 2)");
        checkJudgmentScaling(js);
        {   // A Space Rift beside the Source copies its Brand, never the Fixed nodes, which sit on no cell (owner).
            nlohmann::json withRift = judgment;
            withRift["slates"].erase(1);
            withRift["slates"][0]["fixed"] = {"+12% additional damage for you and your Minions"};   // Ultimate
            withRift["slates"][0]["branded"] = {"+18% damage", "+9% damage", "+9% damage"};          // Medium first
            withRift["slates"].push_back({{"name", "Space Rift"}, {"kind", "sparks"}, {"side", "RiftLeft"}, {"shape", "1x1"},
                                          {"rotation", 0}, {"cell", {2, 4}}});
            SlateEditor riftJudge(data.slates);
            riftJudge.setBuild(&withRift);
            const auto& copied = withRift["slates"].back()["lines"];
            check(copied == nlohmann::json{"+18% damage"}, "a copier takes the touched cell's Brand, never the Fixed nodes");
        }
        check(std::find(js[3]["lines"].begin(), js[3]["lines"].end(), "+1 Max Focus Blessing Stacks") != js[3]["lines"].end(),
              "Prairie copies a Judgment-boosted slate at its base value (owner)");
        check(!js[4].contains("effective_lines"), "a slate off Judgment's lines is unchanged");
        {   // Fixed and Brand nodes come from their own parts of the pool (owner): the +5% multiplier is Fixed
            // only, the +10% ones Brand only. Two Fixed and three Brand drop-downs.
            const QString fixedOnly = "When Judgment is active, +5% Effect Increase Multiplier for Divinity Slate along the connecting line";
            const QString brandOnly =
                "When Judgment is active, +10% Effect Increase Multiplier for Non-Legendary Divinity Slate along the connecting line";
            judge.selectSlateForTest(0);
            judge.openCrafter();
            judge.craftSelectForTest(0);   // Fixed 1
            const QStringList fixedSlot = judge.craftOptionsForTest();
            judge.craftSelectForTest(2);   // Brand 1
            const QStringList brandSlot = judge.craftOptionsForTest();
            judge.crafterForTest()->hide();
            check(fixedSlot.contains(fixedOnly) && !fixedSlot.contains(brandOnly) && brandSlot.contains(brandOnly) && !brandSlot.contains(fixedOnly),
                  "Nether King Fixed and Brand nodes are offered only in their own slots");
        }
        {   // A Fixed node can be chosen before any Brand is inscribed (owner).
            nlohmann::json empty = {{"slates", {netherKing("Judgment", 1, 4, 0, nlohmann::json::array(), nlohmann::json::array())}}};
            empty["slates"][0].erase("cell");   // not on the board yet
            SlateEditor editor(data.slates);
            editor.setBuild(&empty);
            editor.selectSlateForTest(0);
            editor.openCrafter();
            editor.craftSelectForTest(0);   // Fixed 1
            editor.craftPickForTest("+32% Deterioration Damage");
            editor.crafterForTest()->hide();
            check(empty["slates"][0].value("fixed", nlohmann::json()) == nlohmann::json{"+32% Deterioration Damage"},
                  "a Fixed node can be chosen before any Brand, on or off the board");
        }
        check(std::find(js[0]["lines"].begin(), js[0]["lines"].end(), "+12.6% damage") != js[0]["lines"].end(),
              "Judgment's own Brands at -30% (18% -> 12.6%)");
        if (const char* shot = env("TOB_NK_SHOT")) {
            judge.resize(1400, 900);
            judge.show();
            QApplication::processEvents();
            judge.grab().save(shot);
            judge.resize(900, 560);   // the board shrinks with the window
            QApplication::processEvents();
            judge.grab().save(QString(shot).replace(".png", "_small.png"));
            QPalette dark = judge.palette();   // the app's dark mode background and text
            dark.setColor(QPalette::Window, QColor(37, 37, 38));
            dark.setColor(QPalette::WindowText, QColor(220, 220, 220));
            judge.setPalette(dark);
            judge.setAutoFillBackground(true);
            QApplication::processEvents();
            judge.grab().save(QString(shot).replace(".png", "_dark.png"));
            judge.hide();
        }
        judgment["slates"][0]["branded"].erase(2);   // two Brands: one Offspring, Nether King's Authority inactive
        judge.setBuild(&judgment);
        check(!judgment["slates"][1].contains("effective_lines") && SlateEditor::shapeCells("1x1", 0, {0, 0}).size() == 1 &&
                  judgment["slates"][0].value("status", "").find("inactive") != std::string::npos,
              "Judgment is inactive until all three Brands are inscribed");

        // Contamination: a vertical strip around the Source; every touching slate gets its own copy of the Brands
        // at -88% (18% -> 2.2%, 9% -> 1.1%).
        nlohmann::json contamination = {{"slates", nlohmann::json::array()}};
        contamination["slates"].push_back(netherKing("Contamination", 2, 2, 0, nlohmann::json::array(),
                                                     {"+18% damage", "+9% damage", "+18% damage"}));
        contamination["slates"].push_back(oneByOne("Right of the Source", 3, 2, "+5% damage"));
        contamination["slates"].push_back(oneByOne("Right of Offspring 1", 3, 3, "+5% damage"));
        contamination["slates"].push_back(oneByOne("Not touching", 5, 2, "+5% damage"));
        SlateEditor contaminate(data.slates);
        contaminate.setBuild(&contamination);
        const nlohmann::json projected = {"+5% damage", "+2.2% damage", "+1.1% damage", "+2.2% damage"};
        check(contamination["slates"][1].value("effective_lines", nlohmann::json()) == projected &&
                  contamination["slates"][2].value("effective_lines", nlohmann::json()) == projected,
              "Contamination: each touching slate gets its own copy at -88%");
        check(!contamination["slates"][3].contains("effective_lines"), "Contamination skips slates that do not touch it");
        // A copying slate touching it gets the projection too (owner, in game: Prairie shows the Brands at -88%).
        contamination["slates"].push_back({{"name", "Prairie"}, {"kind", "sparks"}, {"slate", "When Sparks Set the Prairie Ablaze"},
                                           {"side", "All"}, {"shape", "1x1"}, {"rotation", 0}, {"cell", {1, 2}}});
        contaminate.setBuild(&contamination);
        {
            nlohmann::json prairie = contamination["slates"][4]["lines"];
            for (const char* l : {"+2.2% damage", "+1.1% damage", "+2.2% damage"}) prairie.push_back(l);
            check(contamination["slates"][4].value("effective_lines", nlohmann::json()) == prairie,
                  "Contamination projects onto a copying slate");
        }

        // Banishment: a Source dropped on an anchor takes its direction; elsewhere the direction stays. Its effect
        // needs 3 touching and 3 non-touching slates.
        nlohmann::json banish = {{"slates", nlohmann::json::array()}};
        banish["slates"].push_back(netherKing("Banishment", 3, 5, 0, nlohmann::json::array(),
                                              {"+18% damage", "+9% damage", "+18% damage"}));
        SlateEditor banisher(data.slates);
        banisher.setBuild(&banish);
        // Dropped by its Source (the cell grabbed).
        banisher.placeSlate(0, {0, 3}, std::pair{0, 0});   // an anchor: down-right
        check(banish["slates"][0].value("rotation", -1) == 1, "Banishment on the (0,3) anchor turns down-right");
        banisher.placeSlate(0, {1, 2}, std::pair{0, 0});   // not an anchor: keeps down-right, cells (1,2), (2,3), (3,4)
        check(banish["slates"][0].value("rotation", -1) == 1 &&
                  banish["slates"][0].value("cell", std::vector<int>{}) == std::vector<int>{1, 2},
              "Banishment off the anchors keeps its direction");
        banisher.placeSlate(0, {0, 3}, std::pair{0, 0});
        for (auto [col, row] : {std::pair{0, 2}, {1, 3}, {3, 5}, {2, 0}, {3, 0}, {5, 2}})
            banish["slates"].push_back(oneByOne("Neighbour", col, row, "+1% damage"));
        banisher.setBuild(&banish);
        const auto lines = banish["slates"][0]["lines"];
        check(std::find(lines.begin(), lines.end(), "+10% additional damage and Minion Damage while this effect is ready or triggered") !=
                  lines.end(),
              "Banishment: Indomitable applies with 3 touching and 3 non-touching slates");
        banish["slates"].erase(6);   // (5,2) gone: 2 non-touching
        banisher.setBuild(&banish);
        const auto fewer = banish["slates"][0]["lines"];
        check(std::find(fewer.begin(), fewer.end(), "+10% additional damage and Minion Damage while this effect is ready or triggered") ==
                  fewer.end(),
              "Banishment's effect is off with fewer than 3 non-touching slates");

        // One Nether King's Divinity per board (owner).
        nlohmann::json two = {{"slates", {netherKing("Judgment", 1, 4, 0, nlohmann::json::array(), nlohmann::json::array()),
                                          netherKing("Banishment", 3, 5, 0, nlohmann::json::array(), nlohmann::json::array())}}};
        const QStringList capIssues = SlateEditor::problems(two);
        check(std::any_of(capIssues.begin(), capIssues.end(), [](const QString& s) { return s.contains("at most 1"); }),
              "a board holds one Nether King's Divinity");

        // A click only selects; a drop places, and one on another slate lands but is not counted until moved clear.
        nlohmann::json place = {{"slates", nlohmann::json::array()}};
        place["slates"].push_back({{"name", "A"}, {"kind", "custom"}, {"shape", "Box"}, {"rotation", 0}, {"cell", {2, 2}},
                                   {"lines", nlohmann::json::array()}});
        place["slates"].push_back({{"name", "B"}, {"kind", "custom"}, {"shape", "Box"}, {"rotation", 0},
                                   {"lines", nlohmann::json::array()}});
        SlateEditor placer(data.slates);
        placer.setBuild(&place);
        placer.selectSlateForTest(1);
        for (QToolButton* b : placer.findChildren<QToolButton*>())
            if (b->property("col").isValid() && b->property("col").toInt() == 1 && b->property("row").toInt() == 2) {
                QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), b->mapToGlobal(QPointF(5, 5)), Qt::LeftButton,
                                  Qt::LeftButton, Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease, QPointF(5, 5), b->mapToGlobal(QPointF(5, 5)), Qt::LeftButton,
                                    Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(b, &press);
                QApplication::sendEvent(b, &release);
            }
        check(!place["slates"][1].contains("cell"), "a click on the board only selects");
        placer.placeSlate(1, {1, 2}, std::pair{0, 0});
        check(place["slates"][1].value("cell", std::vector<int>{}) == std::vector<int>{1, 2} && place["slates"][1].contains("unsettled") &&
                  !place["slates"][0].contains("unsettled"),
              "a slate dropped on another lands there; the one already counted keeps counting");
        placer.placeSlate(1, {4, 2}, std::pair{0, 0});
        check(place["slates"][1].value("cell", std::vector<int>{}) == std::vector<int>{4, 2} && !place["slates"][1].contains("unsettled"),
              "moved clear, it counts");
        if (const char* shot = env("TOB_SLATE_SHOT")) {
            copies["slates"].push_back({{"name", "L slate"}, {"kind", "custom"}, {"shape", "L"}, {"rotation", 1},
                                        {"cell", {0, 2}}, {"lines", {"+9% damage"}}});
            copyEditor.setBuild(&copies);
            copyEditor.resize(1200, 700);
            copyEditor.show();
            QApplication::processEvents();
            copyEditor.grab().save(shot);
        }
    }

    // Pactspirits: older entries keep their lines, levels change only the major node, fates replace nodes,
    // the empty Undetermined slot gives +6% damage, and a Dual Kismet needs a second copy on the page.
    {
        nlohmann::json pactBuild = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        PactEditor pacts(data.pactspirits, data.fates);
        pacts.setBuild(&pactBuild);
        check(std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, pactBuild)).dps - before) <= before * 1e-9,
              "same DPS after the Pactspirits tab loads the build");
        std::string dual, micro;
        for (const auto& f : data.fates) {
            if (dual.empty() && f.value("kind", "") == "Dual Kismet") dual = f.value("name", "");
            if (micro.empty() && f.value("kind", "") == "Micro Fate") micro = f.value("name", "");
        }
        nlohmann::json page = {{"pactspirits", nlohmann::json::array()}};
        page["pactspirits"].push_back({{"name", "Dreamweaver"}, {"kind", "pact"}, {"level", 1},
                                       {"fates", {{"0", {{"name", micro}, {"values", nlohmann::json::array()}}},
                                                  {"6", {{"name", dual}, {"values", nlohmann::json::array()}}}}}});
        PactEditor::writeLines(page, data.pactspirits, data.fates);
        const auto& lines = page["pactspirits"][0]["lines"];
        check(std::find(lines.begin(), lines.end(), "+6% damage") != lines.end() &&
                  std::find(lines.begin(), lines.end(), "+6% Minion Damage") != lines.end(),
              "empty Undetermined slot gives +6% damage and +6% Minion Damage");
        const auto& dw = data.pactspirits["Dreamweaver"];
        check(lines[0] == dw["levels"]["1"][0], "level 1 major node is used");
        const std::size_t single = lines.size();
        check(!PactEditor::problems(page, data.fates).isEmpty(), "a lone Dual Kismet is reported");
        page["pactspirits"].push_back({{"name", "Awooawoo - Violet"}, {"kind", "pact"}, {"level", 6},
                                       {"fates", {{"7", {{"name", dual}, {"values", nlohmann::json::array()}}}}}});
        nlohmann::json withoutDual = page;
        withoutDual["pactspirits"][1]["fates"] = nlohmann::json::object();
        PactEditor::writeLines(withoutDual, data.pactspirits, data.fates);
        PactEditor::writeLines(page, data.pactspirits, data.fates);
        // The pair's effect is written with its second copy (one replaced node, at least one effect line).
        check(page["pactspirits"][0]["lines"].size() == single &&
                  page["pactspirits"][1]["lines"].size() >= withoutDual["pactspirits"][1]["lines"].size(),
              "a paired Dual Kismet applies");
        const auto& paired = page["pactspirits"][1]["lines"];
        check(std::none_of(paired.begin(), paired.end(), [](const nlohmann::json& l) {
                  return l.get<std::string>().find("on the same pact page") != std::string::npos;
              }),
              "the Dual Kismet pairing header is not passed to the engine");
        check(PactEditor::problems(page, data.fates).isEmpty(), "a paired Dual Kismet is not reported");
        {   // A pair gives its effect once (owner): Mia's Preserver of Eternity has two Fish in a Cage.
            nlohmann::json miaFirst = readJson(dataDir / "builds" / "Mia_Sage.json");
            PactEditor::writeLines(miaFirst, data.pactspirits, data.fates);
            int immune = 0;
            for (const auto& p : miaFirst["pactspirits"])
                for (const auto& l : p["lines"]) immune += l == "Immune to Elemental Ailments";
            check(immune == 1, "a Dual Kismet pair gives its effect once");
        }
        {   // Kismet: Star Trail: +45% for the Micro Fates on its own branch only (Girth's page, 2026-11-01).
            nlohmann::json trail = {{"pactspirits", nlohmann::json::array()}};
            trail["pactspirits"].push_back({{"name", "Kitty Express"}, {"kind", "pact"}, {"level", 6},
                                            {"fates", {{"1", {{"name", "Micro Fate: Fire Resistance"}, {"values", {6.0}}}},
                                                       {"6", {{"name", "Kismet: Star Trail"}, {"values", nlohmann::json::array()}}}}}});
            trail["pactspirits"].push_back({{"name", "Red Umbrella"}, {"kind", "pact"}, {"level", 1},
                                            {"fates", {{"4", {{"name", "Micro Fate: Fire Resistance"}, {"values", {7.0}}}}}}});
            PactEditor::writeLines(trail, data.pactspirits, data.fates);
            auto has = [&](int i, const std::string& l) {
                const auto& ls = trail["pactspirits"][i]["lines"];
                return std::find(ls.begin(), ls.end(), l) != ls.end();
            };
            check(has(0, "+8.7% Fire Resistance") && has(1, "+7% Fire Resistance") && has(0, "+12% Attack Damage") &&
                      !has(0, "+45% for the effects of Micro Fates in the same Pact Branch"),
                  "Star Trail boosts the Micro Fates on its own branch");
        }
        {   // Several Star Trails on one branch add (owner, 2026-11-01): 3 are +135%, so +6% reads +14.1%.
            const nlohmann::json trailFate = {{"name", "Kismet: Star Trail"}, {"values", nlohmann::json::array()}};
            nlohmann::json trail = {{"pactspirits", nlohmann::json::array()}};
            trail["pactspirits"].push_back({{"name", "Kitty Express"}, {"kind", "pact"}, {"level", 6},
                                            {"fates", {{"1", {{"name", "Micro Fate: Fire Resistance"}, {"values", {6.0}}}},
                                                       {"6", trailFate}, {"7", trailFate}, {"8", trailFate}}}});
            PactEditor::writeLines(trail, data.pactspirits, data.fates);
            const auto& ls = trail["pactspirits"][0]["lines"];
            check(std::find(ls.begin(), ls.end(), "+14.1% Fire Resistance") != ls.end(),
                  "three Star Trails on one branch add (x2.35)");
        }
        {   // The Undetermined Fate's slots are part of the branch (owner, 2026-11-01): a Star Trail there boosts the
            // branch's Micro Fates, and a node's Star Trail boosts the slots' Micro Fates.
            const nlohmann::json trailFate = {{"name", "Kismet: Star Trail"}, {"values", nlohmann::json::array()}};
            const nlohmann::json fire6 = {{"name", "Micro Fate: Fire Resistance"}, {"values", {6.0}}};
            nlohmann::json trail = {{"pactspirits", nlohmann::json::array()}};
            trail["pactspirits"].push_back({{"name", "Kitty Express"}, {"kind", "pact"}, {"level", 6},
                                            {"fates", {{"1", fire6}}},
                                            {"undetermined", {{"variant", "1 Medium"}, {"slots", {trailFate}}}}});
            trail["pactspirits"].push_back({{"name", "Red Umbrella"}, {"kind", "pact"}, {"level", 6},
                                            {"fates", {{"6", trailFate}}},
                                            {"undetermined", {{"variant", "1 Micro"}, {"slots", {fire6}}}}});
            PactEditor::writeLines(trail, data.pactspirits, data.fates);
            auto has = [&](int i, const std::string& l) {
                const auto& ls = trail["pactspirits"][i]["lines"];
                return std::find(ls.begin(), ls.end(), l) != ls.end();
            };
            check(has(0, "+8.7% Fire Resistance") && has(1, "+8.7% Fire Resistance") &&
                      !has(0, "+45% for the effects of Micro Fates in the same Pact Branch"),
                  "the Undetermined slots are part of the Star Trail's branch");
        }
        std::cout << "Pact page lines: " << page["pactspirits"][0]["lines"].dump() << "\n";
        {   // The in-game style page: clicking a node edits it beside the board.
            PactEditor shown(data.pactspirits, data.fates);
            shown.setBuild(&page);
            auto box = [&](const char* name) { return shown.findChild<QComboBox*>(name); };
            using Part = PactEditor::Part;
            // The Fate inventory: a click on a tile puts that Fate in the slot.
            auto* inventory = shown.findChild<QListWidget*>("fateInventory");
            auto tile = [&](const std::string& name) -> QListWidgetItem* {
                for (int i = 0; i < inventory->count(); ++i)
                    if (inventory->item(i)->data(Qt::UserRole).toString() == QString::fromStdString(name)) return inventory->item(i);
                return nullptr;
            };
            auto shownTiles = [&] {
                int n = 0;
                for (int i = 0; i < inventory->count(); ++i) n += !inventory->item(i)->isHidden();
                return n;
            };
            auto label = [&](const char* name) { return shown.findChild<QLabel*>(name)->text(); };
            shown.select({0, Part::Node, 2});   // Dreamweaver's Micro node 3
            if (const char* shot = env("TOB_FATE_SHOT")) {   // optional: the inventory as the window shows it
                shown.show();
                for (const int width : {1400, 1650, 1900, 2300}) {   // the rows fill the width at each
                    shown.resize(width, 900);
                    QApplication::processEvents();
                    inventory->parentWidget()->grab().save(QString(shot).replace(".png", QString("_%1.png").arg(width)));
                }
                shown.hide();
            }
            check(label("nodeText").contains("Original node"), "an empty node shows its original node");
            check(tile(micro) && std::all_of(data.fates.begin(), data.fates.end(), [&](const nlohmann::json& f) {
                      return (f.value("slot", "") == "micro") == (tile(f.value("name", "")) != nullptr);
                  }), "a Micro node's inventory holds every Micro Fate and nothing else");
            const int allMicro = shownTiles();
            shown.findChild<QLineEdit*>("fateSearch")->setText("fire res");
            check(shownTiles() >= 1 && shownTiles() < allMicro && !tile("Micro Fate: Fire Resistance")->isHidden(),
                  "the inventory search filters the Fates");
            shown.findChild<QLineEdit*>("fateSearch")->clear();
            check(shownTiles() == allMicro, "clearing the search shows every Fate again");
            emit inventory->itemClicked(tile(micro));
            check(page["pactspirits"][0]["fates"].contains("2") && page["pactspirits"][0]["fates"]["2"]["name"] == micro,
                  "a Micro Fate put on a clicked Micro node");
            check(label("nodeText").contains(QString::fromStdString(micro)) && !label("nodeText").contains("Original node"),
                  "a node with a Fate shows the Fate");
            shown.findChild<QPushButton*>("fateRemove")->click();
            check(!page["pactspirits"][0]["fates"].contains("2"), "the original node comes back");
            shown.select({0, Part::Node, 6});   // a Medium node: the kind tabs filter
            auto* kinds = shown.findChild<QTabBar*>("fateKinds");
            kinds->setCurrentIndex(2);   // Kismet
            bool onlyKismets = shownTiles() > 0;
            for (int i = 0; i < inventory->count(); ++i)
                if (!inventory->item(i)->isHidden()) onlyKismets = onlyKismets && inventory->item(i)->data(Qt::UserRole + 1) == "Kismet";
            check(onlyKismets, "a Medium node's Kismet tab shows only Kismets");
            kinds->setCurrentIndex(0);
            shown.select({1, Part::Undetermined, 0});
            box("undetermined")->setCurrentIndex(box("undetermined")->findData("1 Medium + 2 Micro"));
            check(page["pactspirits"][1]["undetermined"]["variant"] == "1 Medium + 2 Micro", "an Undetermined Fate on the clicked slot");
            std::string medium;
            for (const auto& f : data.fates)
                if (medium.empty() && f.value("kind", "") == "Medium Fate") medium = f.value("name", "");
            shown.select({1, Part::Extra, 0});
            emit inventory->itemClicked(tile(medium));
            check(page["pactspirits"][1]["undetermined"]["slots"][0]["name"] == medium, "a Medium Fate in the extra Medium slot");
            const auto& awoo = page["pactspirits"][1]["lines"];
            check(std::any_of(awoo.begin(), awoo.end(), [&](const nlohmann::json& l) {
                      return l.get<std::string>().find("+6% damage") == std::string::npos;
                  }) && std::find(awoo.begin(), awoo.end(), "+6% damage") == awoo.end(),
                  "an Undetermined Fate replaces the +6% damage");
            shown.select({2, Part::Node, 3});   // nothing chosen there: falls back to the portrait
            // The Pactspirit inventory: a click on a tile puts that Pactspirit on the portrait.
            auto* pactInventory = shown.findChild<QListWidget*>("pactInventory");
            auto pactTile = [&](const QString& name) -> QListWidgetItem* {
                for (int i = 0; i < pactInventory->count(); ++i)
                    if (pactInventory->item(i)->data(Qt::UserRole).toString() == name) return pactInventory->item(i);
                return nullptr;
            };
            check(pactInventory && pactTile("Dreamweaver") && pactInventory->count() > 50, "the Pactspirit inventory lists them");
            shown.findChild<QLineEdit*>("pactSearch")->setText("dreamw");
            int visible = 0;
            for (int i = 0; i < pactInventory->count(); ++i) visible += !pactInventory->item(i)->isHidden();
            check(visible == 1 && !pactTile("Dreamweaver")->isHidden(), "the Pactspirit search finds one by name");
            shown.findChild<QLineEdit*>("pactSearch")->clear();
            emit pactInventory->itemClicked(pactTile("Dreamweaver"));
            check(page["pactspirits"][2]["name"] == "Dreamweaver" && page["pactspirits"][2]["kind"] == "pact" &&
                      page["pactspirits"][2]["level"] == 6,
                  "a Pactspirit chosen from an empty portrait, at level 6");
            check(!PactEditor::problems(page, data.fates).filter("equipped 2 times").isEmpty(), "the same Pactspirit twice is reported");
            shown.findChild<QPushButton*>("level3")->click();
            check(page["pactspirits"][2]["level"] == 3 && shown.findChild<QPushButton*>("level3")->isChecked(),
                  "the level 3 button sets level 3");
            shown.findChild<QPushButton*>("level6")->click();
            {   // Deactivating a node takes it and the ones after it on the chain; their lines go.
                const auto full = page["pactspirits"][2]["lines"];
                shown.toggleActive({2, Part::Node, 2});   // right-click Micro 3, the fourth on the chain (Micro 1, 2, Medium 1, Micro 3)
                const auto& cut = page["pactspirits"][2]["lines"];
                check(page["pactspirits"][2]["active"] == 3 && cut.size() < full.size() &&
                          std::find(cut.begin(), cut.end(), "+6% damage") == cut.end(),
                      "a deactivated node takes the rest of its chain, the Undetermined slot's +6% damage too");
                shown.toggleActive({2, Part::Node, 7});   // right-click Medium 2 (sixth on the chain), inactive
                check(page["pactspirits"][2]["active"] == 6, "right-clicking an inactive node activates the chain up to it");
                shown.toggleActive({2, Part::Major, 0});
                check(!page["pactspirits"][2].contains("active") && page["pactspirits"][2]["lines"] == full,
                      "activating the major node activates the whole chain again");
            }
            if (const char* shot = env("TOB_PACT_SHOT")) {
                emit pactInventory->itemClicked(pactTile("Kitty Express"));   // on the third portrait, still picked
                shown.toggleActive({0, Part::Node, 4});   // the first Pactspirit's chain off from Micro 5 on, for the picture
                shown.select({2, Part::Portrait, 0});
                shown.resize(1500, 900);
                shown.show();
                for (int k = 0; k < 3; ++k) QApplication::processEvents();
                shown.grab().save(QString(shot).replace(".png", "_portrait.png"));
                // Hover cards: the mouse over an inventory tile, then the card window that shows saved.
                auto hoverShot = [&](QListWidget* list, QListWidgetItem* item, const QString& suffix) {
                    if (!item) return;
                    list->scrollToItem(item);
                    QApplication::processEvents();
                    const QPointF at = list->visualItemRect(item).center();
                    QMouseEvent move(QEvent::MouseMove, at, list->viewport()->mapToGlobal(at), Qt::NoButton, Qt::NoButton,
                                     Qt::NoModifier);
                    QApplication::sendEvent(list->viewport(), &move);
                    for (int k = 0; k < 3; ++k) QApplication::processEvents();
                    for (QWidget* w : QApplication::topLevelWidgets())
                        if (w != &shown && w->isVisible() && (w->windowFlags() & Qt::ToolTip) == Qt::ToolTip)
                            w->grab().save(QString(shot).replace(".png", "_card_" + suffix + ".png"));
                };
                hoverShot(pactInventory, pactTile("Kitty Express"), "pactspirit");
                shown.select({1, Part::Extra, 0});
                for (int k = 0; k < 3; ++k) QApplication::processEvents();
                for (const auto& [kind, rarity] : {std::pair{"Kismet", "Legendary"}, {"Medium Fate", "Rare"}, {"Medium Fate", "Magic"},
                                                   {"Dual Kismet", "Legendary"}})
                    for (const auto& f : data.fates)
                        if (f.value("kind", "") == kind && f.value("rarity", "") == rarity) {
                            hoverShot(inventory, tile(f.value("name", "")), QString("%1_%2").arg(kind, rarity).replace(' ', '_'));
                            break;
                        }
                shown.resize(1500, 900);
                shown.show();
                for (int k = 0; k < 3; ++k) QApplication::processEvents();   // let the side panel settle
                shown.grab().save(shot);
                shown.resize(1000, 620);
                for (int k = 0; k < 3; ++k) QApplication::processEvents();
                shown.grab().save(QString(shot).replace(".png", "_small.png"));
            }
        }
    }

    // Follower: older files keep their player lines; a letter brings its own lines, the innate skill and Origin
    // skills; lines are ticked by the allies / enemy-debuff rule and can be overridden.
    {
        nlohmann::json followBuild = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        FollowerEditor follow(data.followers, game.skills);
        follow.setBuild(&followBuild);
        check(std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, followBuild)).dps - before) <= before * 1e-9,
              "same DPS after the Follower tab loads the build");
        // Youga's follower as older files wrote it, custom lines and no letter: kept as written, same DPS.
        nlohmann::json legacy = followBuild;
        legacy["follower"] = {{"name", "Witch Rat"}, {"player_lines", {"+40% Projectile Speed"}},
                              {"projectile_amplification_stacks", 40}, {"ailments", {"Trauma", "Ignite", "Wilt", "Numbed"}}};
        follow.setBuild(&legacy);
        check(legacy["follower"]["player_lines"] == nlohmann::json{"+40% Projectile Speed"}, "older follower lines kept");
        check(std::abs(tob::calculateMainSkillDps(tob::loadBuild(game, legacy)).dps - before) <= before * 1e-9,
              "an older file's follower gives the same DPS");
        follow.setBuild(&followBuild);
        {
            // Change Follower, as the owner does: the follower with its Initial Skill; its hexes show.
            const int last = static_cast<int>(data.followers["letters"].size()) - 1;
            const std::string initial = data.followers["letters"][last]["skills"][0].get<std::string>();
            follow.show();
            follow.chooseFollower(last, QString::fromStdString(initial));
            QApplication::processEvents();
            const QStringList hexes = follow.slotSkills();
            check(followBuild["follower"].contains("letter") && !hexes.isEmpty() && hexes.front().toStdString() == initial,
                  "Change Follower sets the follower and its Initial Skill");
            follow.hide();
        }
        nlohmann::json rat ={{"follower", {{"letter", {{"title", "Robin Hood Rampaging Rat"}, {"rarity", "ULT"}, {"slots", 2}}},
                                            {"innate", {{"name", "Tartarus: Swift Shadow Raid III"}, {"supports", {"Additional Ignite"}}}},
                                            {"skills", {{{"name", "Origin Tartarus: Ice Shot III"}, {"supports", {"Silence"}}, {"tempered", "Synergy Blessing"}, {"stacks", 40}}}}}}};
        FollowerEditor::writeLines(rat, data.followers, game.skills);
        const auto& lines = rat["follower"]["player_lines"];
        auto has = [&](const std::string& t) { return std::find(lines.begin(), lines.end(), t) != lines.end(); };
        check(has("+12% additional damage taken by enemies for 1s when a Projectile Skill lands a Critical Strike"),
              "an enemy debuff on the letter reaches the player");
        check(!has("+2 Projectile Quantity"), "the follower's own Projectile Quantity does not");
        check(has("+6% damage for each stack of any Blessing you have"), "a tempered mod comes from the tempering pool");
        check(rat["follower"]["ailments"] == nlohmann::json{"Ignite"}, "Additional Ignite makes the follower apply Ignite");
        check(rat["follower"].value("projectile_amplification_stacks", 0) == 40, "Projectile Amplification stacks come from the skill");
        check(data.followers["mods"]["Origin Tartarus: Ice Shot III"]["drop"].dump().find("Synergy Blessing") == std::string::npos,
              "tempering mods do not drop");
        check(has("+ 40% Projectile Speed for this unit and allies for 4s when casting this skill"), "an allies buff reaches the player");
        rat["follower"]["line_choices"]["Robin Hood Rampaging Rat|+2 Projectile Quantity"] = true;
        FollowerEditor::writeLines(rat, data.followers, game.skills);
        check(has("+2 Projectile Quantity"), "a ticked line is added");
        {   // A follower buff with a cooldown is up duration / cooldown of the time, used off cooldown (owner).
            const auto& warcry = game.skills["Tartarus: Fearless Warcry III"];
            check(std::abs(FollowerEditor::skillUptime(warcry, {}) - 0.75) < 1e-9 &&
                      FollowerEditor::skillUptime(warcry, {"+50% additional Duration for this skill"}) == 1.0 &&
                      std::abs(FollowerEditor::skillUptime(warcry, {"+1s Cooldown for this skill"}) - 0.6) < 1e-9 &&
                      std::abs(FollowerEditor::skillUptime(warcry, {"+25% Cooldown Recovery Speed for this skill"}) - 0.9375) < 1e-9,
                  "Fearless Warcry: 3s every 4s is up 75%, changed by its duration and cooldown mods");
            check(FollowerEditor::skillUptime(game.skills["Tartarus: Swift Shadow Raid III"], {}) == 1.0,
                  "a buff without a cooldown is always up");
            // Black Hole III lasts 4 s every 6 s and buffs "for 4 s when this skill deals damage": renewed while it lasts,
            // the buff is up 4 + 4 s of every 6 s, all the time (owner, 2026-11-01).
            const auto& hole = game.skills["Tartarus: Black Hole III"];
            check(FollowerEditor::skillUptime(hole, {}) == 1.0 &&
                      std::abs(FollowerEditor::skillUptime(hole, {"+3s Cooldown for this skill"}) - 8.0 / 9.0) < 1e-9,
                  "Black Hole III's on-damage buff is up for the skill's 4 s plus the buff's 4 s");
            nlohmann::json shout = {{"follower", {{"letter", rat["follower"]["letter"]},
                                                  {"innate", {{"name", "Tartarus: Fearless Warcry III"}}}}}};
            FollowerEditor::writeLines(shout, data.followers, game.skills);
            const auto& shoutLines = shout["follower"]["player_lines"];
            const bool scaled = std::any_of(shoutLines.begin(), shoutLines.end(), [](const nlohmann::json& l) {
                return l.is_object() && l.value("text", "") == "+160% Attack Critical Strike Rating for allies" &&
                       std::abs(l.value("uptime", 0.0) - 0.75) < 1e-9;
            });
            check(scaled, "the warcry's ally buff is written with its uptime");
            const tob::BuildState state = tob::loadBuild(game, shout);
            const bool counted = std::any_of(state.mods.mods().begin(), state.mods.mods().end(), [](const tob::Mod& m) {
                return m.source.starts_with("Follower") && std::abs(m.value - 120.0) < 1e-9;
            });
            check(counted, "the engine counts the buff at 75%: +120% Attack Critical Strike Rating");
        }
        {   // Girth's Mammoth (owner, 2026-11-01): Raging Warcry (4 s cooldown, 1/3 s a cast) takes 1/12 of the time and
            // Icy Blade and Thunder Slash take turns, each at 10 attacks a second with Instant Judgment (+100% additional):
            // Icy Blade 4.58 attacks a second at 50% Steep Strike chance (Raging Slash), 9.17 Steep Strikes and 9.17
            // Sweep Slashes in 4 s.
            nlohmann::json girth = readJson(dataDir / "builds" / "Girth_Rosa.json");
            const nlohmann::json saved = girth["follower"];
            FollowerEditor::writeLines(girth, data.followers, game.skills);
            const auto& f = girth["follower"];
            const double icy = (1.0 - 1.0 / 12.0) / 0.2;
            check(std::abs(f.value("steep_strikes_recently", 0.0) - icy * 2.0) < 1e-9 &&
                      std::abs(f.value("sweep_slashes_recently", 0.0) - icy * 2.0) < 1e-9,
                  "the follower's Steep Strikes and Sweep Slashes in the last 4 s");
            check(f["player_lines"] == saved["player_lines"], "Girth's follower lines are what the editor writes");
        }
        check(FollowerEditor::problems(rat, data.followers, game.skills).isEmpty(), "a Witch Rat Origin skill fits");
        check(std::none_of(lines.begin(), lines.end(), [](const nlohmann::json& l) {
                  return (l.is_string() ? l.get<std::string>() : l.value("text", "")).find("for Followers while being Silenced") !=
                         std::string::npos;
              }),
              "a support that only helps followers stays off");
        rat["follower"]["skills"][0]["name"] = "Tartarus: Lightning Storm III";
        check(FollowerEditor::problems(rat, data.followers, game.skills).isEmpty(), "a regular Tartarus skill can be equipped");
        rat["follower"]["skills"][0]["name"] = "Origin Tartarus: Ice Shot III";
        rat["follower"]["skills"].push_back({{"name", "Origin Tartarus: Ice Shot II"}});
        rat["follower"]["skills"].push_back({{"name", "Origin Tartarus: Ice Shot I"}});
        check(!FollowerEditor::problems(rat, data.followers, game.skills).isEmpty(), "too many equipped skills are reported");
        std::cout << "Follower lines: " << lines.dump() << "\n";
        // The game-style tab (owner, 2026-10-31): a Skill Slot's Tartarus panel greys another type's skills and a
        // second Origin skill; equipping one and picking its support and tempered mod write the follower.
        {
            rat["follower"]["skills"] = nlohmann::json::array({rat["follower"]["skills"][0]});
            FollowerEditor shown(data.followers, game.skills);
            shown.setBuild(&rat);
            shown.resize(1400, 900);
            shown.show();
            QApplication::processEvents();
            const char* shot = env("TOB_FOLLOWER_SHOT");
            const QString shotBase = shot ? QString(shot).chopped(4) : QString();
            if (shot) shown.grab().save(shot);
            shown.showSkillCard(1);
            QApplication::processEvents();
            const bool cardShown = shown.skillCard()->isVisible();
            if (shot && cardShown) shown.skillCard()->grab().save(shotBase + "_card.png");
            shown.openSlot(2);
            QApplication::processEvents();
            const auto choices = shown.tartarusChoices();
            QString originWhy, otherWhy, open;
            for (const auto& c : choices) {
                if (c.name.startsWith("Origin") && c.why == "Max 1 Origin Tartarus Skill") originWhy = c.why;
                if (c.why.startsWith("Not a") && otherWhy.isEmpty()) otherWhy = c.why;
                if (!c.name.startsWith("Origin") && c.why.isEmpty() && open.isEmpty()) open = c.name;
            }
            shown.equip(open);
            const std::string firstDrop = data.followers["mods"][open.toStdString()]["drop"][0].value("name", "");
            const std::string firstTemper = data.followers["mods"][open.toStdString()]["temper"][0].value("name", "");
            shown.pickMod(0, QString::fromStdString(firstDrop));
            shown.pickMod(2, QString::fromStdString(firstTemper));
            QApplication::processEvents();
            if (shot) shown.grab().save(shotBase + "_panel.png");
            const auto second = rat["follower"]["skills"].size() > 1 ? rat["follower"]["skills"][1] : nlohmann::json::object();
            shown.setCategory("Fire");
            const auto fire = shown.tartarusChoices();
            const bool fireOnly = !fire.empty() && std::all_of(fire.begin(), fire.end(), [&](const FollowerEditor::Choice& c) {
                const auto tags = game.skills[c.name.toStdString()]["tags"];
                return std::find(tags.begin(), tags.end(), "Fire") != tags.end();
            });
            shown.setCategory("All");
            shown.searchTartarus("Black Hole");
            const auto found = shown.tartarusChoices();
            const bool searched = !found.empty() && std::all_of(found.begin(), found.end(), [](const FollowerEditor::Choice& c) {
                return c.name.contains("Black Hole");
            });
            shown.searchTartarus({});
            QDialog* change = shown.changeFollowerDialog();
            change->show();
            QApplication::processEvents();
            const int tiles = static_cast<int>(change->findChildren<ItemTile*>().size());
            if (shot) change->grab().save(shotBase + "_change.png");
            delete change;
            std::printf("    follower tab: %d choices, origin '%s', other '%s', equipped %s + %s / %s, %d follower tiles\n",
                        int(choices.size()), qPrintable(originWhy), qPrintable(otherWhy), qPrintable(open), firstDrop.c_str(),
                        firstTemper.c_str(), tiles);
            check(cardShown && originWhy == "Max 1 Origin Tartarus Skill" && otherWhy == "Not a Witch Rat skill" && !open.isEmpty() &&
                      second.value("name", "") == open.toStdString() && second["supports"][0] == firstDrop &&
                      second.value("tempered", "") == firstTemper && fireOnly && searched &&
                      tiles == static_cast<int>(data.followers["letters"].size()),
                  "Follower tab: hover card, Tartarus panel with its reasons and search, equipping, supports, tempering, Change Follower");
        }
    }

    // Creative Genius: one node from each of the two groups at 45, 60 and 75, all six kept.
    nlohmann::json genius = {{"traits", {{"tree", "Creative_Genius"},
                                         {"picks", {"Inspiration Overflow", "Mind Domain", "Brainstorm"}},
                                         {"picks_b", {"Super Sonic Protocol", "Law of Ingenuity", "Hyper-Resonance Hypothesis"}}}}};
    HeroEditor geniusHero(game.traits, data.crafting);
    geniusHero.setBuild(&genius);
    std::cout << "Creative Genius nodes: " << genius["traits"]["nodes"].dump() << "\n";
    check(genius["traits"]["nodes"].size() == 7, "Creative Genius keeps base + 3 group A + 3 group B picks");

    // An Ultimate memory offers every tier down to T0 for its random affixes.
    heroBuild["hero_memories"][0]["memory"] = {{"rarity", 4}, {"level", 50}, {"base", 2},
                                               {"fixed", nlohmann::json::array()},
                                               {"random", {{{"family", "+#% Skill Area"}, {"tier", "0"}, {"values", {45}}}}}};
    hero.setBuild(&heroBuild);
    QStringList tierLists;
    for (QComboBox* box : hero.findChildren<QComboBox*>()) {
        QStringList items;
        for (int i = 0; i < box->count(); ++i) items << box->itemText(i);
        if (items.contains("T1") || items.contains("T0")) tierLists << items.join(",");
    }
    std::cout << "tier lists: " << tierLists.join(" | ").toStdString() << "\n";
    check(std::any_of(tierLists.begin(), tierLists.end(), [](const QString& s) { return s.startsWith("T0"); }),
          "Ultimate random affix offers T0");

    // Gear from the game log: a crafted STR Helmet and a Crosser with one corroded line, worn in game slots 1 and 2.
    {
        const std::string log =
            "[2026.10.26] LogTemp: role data\n"
            "|   +equip+1+PageId [-1]\n"
            "|   |     | +Item+Level [100]\n"
            "|   |     | |    +BaseId [999]\n"
            "|   |     | |    +Prefix+1+Id [104700001]\n"
            "|   |     | |    |      | +DynArgs+1 [200.0]\n"
            "|   |     | |    +Suffix+1+Id [104700101]\n"
            "|   |     | |    |      | +DynArgs+1 [300.0]\n"
            "|   |     | |    +BaseAffix+1+Id [77]\n"
            "|   |     | |    |         | +DynArgs+1 [60.0]\n"
            "|   |     | +Index [1]\n"
            "|   |     +2+PageId [-1]\n"
            "|   |     | +Item+UniqueItmId [888]\n"
            "|   |     | |    +Prefix+1+Id [51230110]\n"
            "|   |     | |    |      | +DynArgs+1 [85.0]\n"
            "|   |     | +Index [2]\n"
            "[2026.10.26] LogTemp: done\n";
        const auto worn = gamelog::wornItems(log);
        check(worn.size() == 2 && worn[0].slot == "Helmet" && worn[0].prefixes.size() == 1 &&
                  worn[0].prefixes[0].values == std::vector<double>{200} && worn[1].slot == "Main Hand" && worn[1].legendary == 888,
              "the game log's worn items are read with their slots and rolls");
        const nlohmann::json ids = {
            {"bases", {{"999", {{"type", "STR Helmet"}, {"name", "Ranger's Broken Mask"}}}}},
            {"legendaries", {{"888", {{"name", "Crosser"}}}}},
            {"affixes", {{"77", "+(54\xE2\x80\x93" "74) Max Life"}}},
        };
        const auto imported = gamelog::importGear(worn, data, ids);
        for (const auto& i : imported)
            for (const auto& n : i.notes) std::cout << "    import note: " << n << "\n";
        check(imported.size() == 2 && imported[0].craft.value("kind", "") == "crafted" &&
                  imported[0].craft["prefixes"].size() == 1 && imported[0].craft["prefixes"][0].value("tier", "") == "1" &&
                  imported[0].craft["base_affixes"].size() == 1 && imported[1].craft["corrosion"] == "arrogance" &&
                  imported[1].craft["legendary"]["lines"][0].value("corroded", false),
              "the game log's items become crafter blocks (tier from the id, corroded legendary line)");
        check(std::none_of(imported.begin(), imported.end(), [](const gamelog::Imported& i) {
                  return std::any_of(i.notes.begin(), i.notes.end(), [](const std::string& n) { return n.find("no rolls") != std::string::npos; });
              }),
              "items with every roll logged get no missing-roll note");
        checkRolllessImport(data, ids);
        nlohmann::json logBuild = nlohmann::json::object();
        GearEditor logTab(data);
        logTab.setBuild(&logBuild);
        std::vector<std::pair<std::string, nlohmann::json>> items;
        for (const auto& i : imported) items.push_back({i.slot, i.craft});
        logTab.importItems(items);
        std::cout << "    imported items: " << logBuild["items"].dump() << "\n";
        auto hasLine = [&](const std::string& slot, const std::string& line) {
            for (const auto& it : logBuild["items"])
                if (it.value("slot", "") == slot)
                    for (const auto& l : it["lines"])
                        if (l == line) return true;
            return false;
        };
        check(logBuild["items"].size() == 2 && hasLine("Helmet", "+200 Max Life") && hasLine("Helmet", "+60 Max Life") &&
                  hasLine("Main Hand", "+85% Gear Physical Damage"),
              "imported game-log items are worn with their rolled lines");
        checkPrayerImport(data, ids);

        // The owner's worn items (2026-10-28 log), with the real id table: tier 80 is the corroded T0 ("0+"), a two-part
        // base affix and Blending line ("Immune to Slow Immune to Weaken" in the id table, " | " in ours), a shield's
        // TOWER line under another group's id, a corroded Vorax limb with no corroded organ, a ring affix tier tlidb
        // lacks (T7), and a corroded legendary belt with a Blending line.
        const std::string ownerLog =
            "|   +wearItems+1+PageId [-1]\n"
            "|   |         | +Item+BaseId [4531]\n"
            "|   |         | |    +Level [100]\n"
            "|   |         | |    +Corrode [true]\n"
            "|   |         | |    +Prefix+1+Id [130200080]\n"
            "|   |         | |    |      | +DynArgs+1 [4.0]\n"
            "|   |         | |    +Suffix+1+Id [140200080]\n"
            "|   |         | |    |      | +DynArgs+1 [76.0]\n"
            "|   |         | +Index [5]\n"
            "|   |         +2+PageId [-1]\n"
            "|   |         | +Item+BaseId [4411]\n"
            "|   |         | |    +Level [100]\n"
            "|   |         | |    +ChipAffix+1+Id [160584082]\n"
            "|   |         | |    |         | +DynArgs+1 [25.0]\n"
            "|   |         | |    |         | |       +2 [-25.0]\n"
            "|   |         | +Index [3]\n"
            "|   |         +3+PageId [-1]\n"
            "|   |         | +Item+BaseId [4731]\n"
            "|   |         | |    +Level [100]\n"
            "|   |         | |    +BaseAffix+1+Id [1502317]\n"
            "|   |         | |    +EnchantAffixs+1+Id [3502008]\n"
            "|   |         | +Index [8]\n"
            "|   |         +4+PageId [-1]\n"
            "|   |         | +Item+BaseId [380004]\n"
            "|   |         | |    +Level [89]\n"
            "|   |         | |    +Corrode [true]\n"
            "|   |         | |    +cost [61]\n"
            "|   |         | |    +Prefix+1+Id [51413051]\n"
            "|   |         | |    |      | +DynArgs+1 [19.0]\n"
            "|   |         | |    |      +2+Id [251320900]\n"
            "|   |         | |    |      | +DynArgs+1 [3.0]\n"
            "|   |         | +Index [4]\n"
            "|   |         +5+PageId [-1]\n"
            "|   |         | +Item+BaseId [4643]\n"
            "|   |         | |    +Level [90]\n"
            "|   |         | |    +Suffix+1+Id [110210007]\n"
            "|   |         | |    |      | +DynArgs+1 [11.0]\n"
            "|   |         | +Index [6]\n";
        const auto ownerItems = gamelog::importGear(gamelog::wornItems(ownerLog), data, data.itemIds);
        std::map<std::string, const gamelog::Imported*> bySlot;
        std::vector<std::string> ownerNotes;
        for (const auto& i : ownerItems) {
            bySlot[i.slot] = &i;
            for (const auto& n : i.notes) {
                std::cout << "    owner item note: " << n << "\n";
                ownerNotes.push_back(n);
            }
        }
        auto craftOf = [&](const std::string& slot) { return bySlot.contains(slot) ? bySlot[slot]->craft : nlohmann::json(); };
        const nlohmann::json pendant = craftOf("Amulet"), shield = craftOf("Off Hand"), belt = craftOf("Belt"),
                             limb = craftOf("Chest"), ring = craftOf("Ring 1");
        check(pendant.is_object() && pendant["prefixes"].size() == 1 && pendant["prefixes"][0].value("tier", "") == "0+" &&
                  pendant["suffixes"].size() == 1 && pendant["suffixes"][0].value("tier", "") == "0+" &&
                  pendant.value("corrosion", "") == "void",
              "a game-log affix tier 80 is the corroded T0 (0+), and a corroded crafted item reads as Void");
        check(shield.is_object() && shield.contains("tower") &&
                  shield["tower"].value("text", "").starts_with("Converts 25% of Physical Damage taken"),
              "a shield's TOWER line is found under another gear group's id");
        check(belt.is_object() && belt["base_affixes"].size() == 1 &&
                  belt["base_affixes"][0].value("text", "") == "Immune to Slow | Immune to Weaken" && belt.contains("blending") &&
                  belt["blending"].value("text", "").starts_with("[Bunch]"),
              "two-part base affix and Blending lines match the id table's text");
        check(limb.is_object() && limb.value("corrosion", "") == "festered" && limb.contains("organ"),
              "a corroded Vorax limb with no corroded organ reads as Festered");
        checkOwnerRingTier(ring, ownerNotes);
        check(std::none_of(ownerNotes.begin(), ownerNotes.end(), [](const std::string& n) { return n.find("left out") != std::string::npos || n.find("check it") != std::string::npos; }),
              "the owner's worn crafted items import with no left-out lines");
        check(std::count_if(ownerItems.begin(), ownerItems.end(), [](const gamelog::Imported& i) { return i.energy == 61; }) == 1 &&
                  std::count_if(ownerItems.begin(), ownerItems.end(), [](const gamelog::Imported& i) { return i.energy == 0; }) ==
                      static_cast<long long>(ownerItems.size()) - 1,
              "a worn item's Energy is the log's \"cost\" (none logged: 0)");
        const std::string omniLog =
            "|   +wearItems+1+PageId [-1]\n"
            "|   |         | +Item+BaseId [4725]\n"
            "|   |         | |    +UniqueItmId [113342]\n"
            "|   |         | |    +Corrode [true]\n"
            "|   |         | |    +Prefix+1+Id [51534210]\n"
            "|   |         | |    |      | +DynArgs+1 [54.0]\n"
            "|   |         | |    |      +2+Id [51534221]\n"
            "|   |         | |    |      | +DynArgs+1 [20.0]\n"
            "|   |         | |    |      +3+Id [51534240]\n"
            "|   |         | |    |      | +DynArgs+1 [78.0]\n"
            "|   |         | |    +EnchantAffixs+1+Id [3704000]\n"
            "|   |         | +Index [8]\n";
        const auto omni = gamelog::importGear(gamelog::wornItems(omniLog), data, data.itemIds);
        for (const auto& n : omni.empty() ? std::vector<std::string>() : omni[0].notes) std::cout << "    omni note: " << n << "\n";
        check(omni.size() == 1 && omni[0].craft.value("corrosion", "") == "desecration" && omni[0].notes.empty() &&
                  omni[0].craft.contains("blending") && omni[0].craft["blending"].value("text", "").starts_with("[Divine Grace]"),
              "a legendary with two corroded lines reads as Desecration without a warning, and keeps its blend (the id "
              "table names Divine Grace only)");
        nlohmann::json omniBuild = nlohmann::json::object();
        GearEditor omniTab(data);
        omniTab.setBuild(&omniBuild);
        omniTab.importItems({{omni[0].slot, omni[0].craft}}, {37});
        std::cout << "    omni item: " << omniBuild["items"].dump() << "\n";
        check(omniBuild["items"].size() == 1 && omniBuild["items"][0].value("energy", 0) == 37 &&
                  omniBuild["inventory"][0].value("energy", 0) == 37,
              "an imported item keeps the log's Energy, worn and in the inventory");
        bool graceLines = false, fixedLine = false;
        for (const auto& omniItem : omniBuild["items"])
            for (const auto& l : omniItem["lines"]) {
                graceLines |= l.get<std::string>().starts_with("[Divine Grace] Changes the base effect of all Blessings");
                fixedLine |= l == "Max stacks of each Blessing: 4";
            }
        check(graceLines && fixedLine, "a legendary belt's blend becomes its lines in the build");

        // Talents (Goddess of Knowledge: x 3, y 1 is column 0, row 2; core 1200 is the second 12-point core), the
        // trait tree from its node ids, and a level 50 Origin memory (trait level 3).
        // Skills come from the per-omniItem login lines; a support's level from its record in a dump.
        const std::string charLog =
            "[2026.10.26] TLLua: Display: [Game] ItemChange@ Add Id=7349_aa BagNum=1 in PageId=-6 SlotId=1\n"
            "[2026.10.26] TLLua: Display: [Game] ItemChange@ Add Id=7416_bb BagNum=1 in PageId=-6 SlotId=101\n"
            "[2026.10.26] TLLua: Display: [Game] ItemChange@ Add Id=8315_cc BagNum=1 in PageId=-6 SlotId=1013\n"
            "[2026.10.26] TLLua: Display: [Game] ItemChange@ Add Id=8118_dd BagNum=1 in PageId=-6 SlotId=103\n"
            "[2026.10.26] TLLua: Display: [Game] ItemChange@ Add Id=8000_ee BagNum=1 in PageId=-6 SlotId=104\n"
            "+dressSkillItems+1+Item+Level [6]\n"
            "|               | |    +BaseId [7416]\n"
            "|               | |    +Id [7416_bb]\n"
            "|               +2+Item+Level [5]\n"
            "|               | |    +BaseId [8118]\n"
            "|               | |    +Id [8118_dd]\n"
            "|               | |    +Prefix+1+Id [771033160]\n"
            "|               | |    |      | +DynArgs+1 [30.0]\n"
            "|               +3+Item+Level [20]\n"
            "|               | |    +BaseId [8000]\n"
            "|               | |    +Id [8000_ee]\n"
            "|               | |    +Prefix+1+Id [771000002]\n"
            "|               | |    |      | +DynArgs+1 [6.0]\n"
            "|               | |    |      +2+Id [771000020]\n"
            "|               | |    |      | +DynArgs+1 [25.0]\n"
            "+player+GeniusCareerId+1 [3]\n"
            "+geniusInfos+info+1+geniusCareerId [3]\n"
            "|           |    | +geniusList+1+geniusId [30010300]\n"
            "|           |    | |          | +point [3]\n"
            "|           |    | |          | +position+x [3]\n"
            "|           |    | |          | |        +y [1]\n"
            "|           |    | +bonusGeniusInfo+1+key [0]\n"
            "|           |    |                 | +value+geniusId [30001200]\n"
            "+heroCharacterv3OverView+treeActivatedNodes+1+node_id [1320001]\n"
            "|                       |                  +2+node_id [1320013]\n"
            "|                       |                  | +matched_slot [1]\n"
            "|                       +reminiscenceOverView+reminiscence+1+index [1]\n"
            "|                       |                    |            | +detail+ReminiscenceLevel [50]\n"
            "|                       |                    |            | |      +RareValue [5]\n"
            "|                       |                    |            | |      +BaseId [71001]\n"
            "|                       |                    |            | |      +BaseAttrAffix+1+Id [403103501]\n"
            "|                       |                    |            | |      |             | +DynArgs+1 [110.0]\n"
            "|                       |                    |            | |      +BaseAffix+1+Id [402172801]\n"
            "|                       |                    |            | |      |         | +DynArgs+1 [21.0]\n"
            "|                       |                    |            | |      |         +2+Id [402152003]\n"
            "|                       |                    |            | |      |         | +DynArgs+1 [16.0]\n"
            "|                       |                    |            | |      +Suffix+1+Id [402157701]\n"
            "|                       |                    |            | |      |      | +DynArgs+1 [40.0]\n"
            "|                       |                    |            | |      |      +2+Id [402167500]\n"
            "|                       |                    |            | |      |      | +DynArgs+1 [26.0]\n"
            "+playerData+HeroPurchaseId [8003]\n"
            "|          +Level [97]\n"
            "|          +HeroId [1300]\n";
        const nlohmann::json boards = readJson(json / "talent_boards.json");
        // Frost Barb's tier table as tlidb's page shows it (scraper `canvas`); the card text shows T1.
        nlohmann::json skillJson = readJson(json / "skills.json");
        const std::string barb = "Homing Frost Bolt: Frost Barb (Magnificent)";
        const std::string barbLine = "% additional damage for the supported skill when having at least 6 unfired Frost Bolt(s)";
        skillJson[barb]["tiers"] = {{{"tier", "2"}, {"lines", {"+(19\xE2\x80\x93" "21)" + barbLine}}},
                                    {{"tier", "1"}, {"lines", {"+(23\xE2\x80\x93" "25)" + barbLine}}},
                                    {{"tier", "0"}, {"lines", {"+(27\xE2\x80\x93" "31)" + barbLine}}}};
        // Memory affix texts as tlidb's Hero Memories page gives them; 402167500 is left out to stand for an id the page
        // lacks.
        const nlohmann::json memoryIds = {{"memories",
                                           {{"402172801", "+(15\xE2\x80\x93" "21)% Spell Block Chance"},
                                            {"402152003", "+16% Projectile Speed"},
                                            {"402157701", "+40% Projectile Speed"}}}};
        const auto character = gamelog::importCharacter(charLog, skillJson, boards, readJson(json / "hero_traits.json"), memoryIds);
        nlohmann::json charBuild = nlohmann::json::object();
        const auto charNotes = gamelog::applyCharacter(charBuild, character);
        std::cout << "    imported character: " << charBuild.dump() << "\n";
        check(charBuild.value("character_level", 0) == 97, "a game-log character level is read from the player record");
        {
            // The owner's copy of the alpha tester's Ranger page (2026-10-28): a prism replacing the core talent, on a
            // page with a core talent, crashed alpha 8 (its core became a string).
            const std::string rangerLog =
                "+geniusInfos+info+1+geniusCareerId [43]\n"
                "|           |    | +geniusList+1+geniusId [43010300]\n"
                "|           |    | |          | +point [3]\n"
                "|           |    | |          | +position+x [3]\n"
                "|           |    | |          | |        +y [1]\n"
                "|           |    | +prismInfo+geniusId [43060200]\n"
                "|           |    | |         +item+BaseAttrAffix+1+Id [1204509011]\n"
                "|           |    | |         |    +BaseAffix+1+Id [1204210141]\n"
                "|           |    | |         |    +Prefix+1+Id [1234308011]\n"
                "|           |    | |         |    |      +2+Id [1234300081]\n"
                "|           |    | +bonusGeniusInfo+1+key [0]\n"
                "|           |    |                 | +value+geniusId [43001100]\n"
                "+playerData+HeroPurchaseId [8003]\n"
                "|          +Level [97]\n"
                "|          +HeroId [1300]\n";
            const auto ranger = gamelog::importCharacter(rangerLog, skillJson, boards, readJson(json / "hero_traits.json"),
                                                         readJson(json / "item_ids.json"), data.prisms);
            const nlohmann::json page = ranger.talents.is_array() && ranger.talents.size() == 1 ? ranger.talents[0] : nlohmann::json();
            // The owner's Elementalist page (2026-10-28): an Inverse Image at column 6, row 1 (Micro and Medium -100,
            // Legendary +50) and a reflected talent at column 1, row 5 carrying the id of column 7, row 1.
            const std::string inverseLog =
                "+geniusInfos+info+1+geniusCareerId [33]\n"
                "|           |    | +prismInfo+geniusId [33060100]\n"
                "|           |    | |         +item+FixedBaseAffix+1+Id [1224626031]\n"
                "|           |    | |         |    |              | +DynArgs+1 [-100.0]\n"
                "|           |    | |         |    |              +2+Id [1224626041]\n"
                "|           |    | |         |    |              | +DynArgs+1 [-100.0]\n"
                "|           |    | |         |    |              +3+Id [1224626021]\n"
                "|           |    | |         |    |              | +DynArgs+1 [50.0]\n"
                "|           |    | |         |    +BaseId [360701]\n"
                "|           |    | +geniusList+1+geniusId [33010100]\n"
                "|           |    | |          | +position+x [1]\n"
                "|           |    | |          | |        +y [1]\n"
                "|           |    | |          | +point [2]\n"
                "|           |    | |          +2+position+x [5]\n"
                "|           |    | |          | |        +y [1]\n"
                "|           |    | |          | +geniusId [33070100]\n"
                "|           |    | |          | +isMapping [true]\n"
                "|           |    | |          | +effectEnhance [50]\n"
                "|           |    | |          | +point [1]\n"
                "+playerData+HeroPurchaseId [8003]\n"
                "|          +Level [99]\n"
                "|          +HeroId [1300]\n";
            checkCanvasTierLines(readJson(json / "skills.json"));
            checkInverseImport(inverseLog, [&](const std::string& log) {
                return gamelog::importCharacter(log, skillJson, boards, readJson(json / "hero_traits.json"), readJson(json / "item_ids.json"), data.prisms);
            });
            // Cut after 30 talents (the owner's Elementalist page): the reflected cell at column 1, row 4, where the board
            // has no node, is named for checking.
            std::string cutLog = inverseLog;
            cutLog.replace(cutLog.find("+playerData"), 0, "|           |    | |          +31+...\n");
            const auto cutChar = gamelog::importCharacter(cutLog, skillJson, boards, readJson(json / "hero_traits.json"),
                                                          readJson(json / "item_ids.json"), data.prisms);
            check(std::any_of(cutChar.talentNotes.begin(), cutChar.talentNotes.end(),
                              [](const std::string& n) { return n.find("column 1, row 4 (reflected)") != std::string::npos; }),
                  "a cut-off page with an Inverse Image names the reflected cells the log left out");
            // The owner's Steel Vanguard prism (2026-10-28): Towering Presence, a 3x4 area, +6% Aura Effect for Legendary
            // Medium talents, and the Towering Presence mutation, whose id text has "Weapon 's".
            const std::string mutatedLog =
                "+geniusInfos+info+1+geniusCareerId [62]\n"
                "|           |    | +prismInfo+geniusId [62050300]\n"
                "|           |    | |         +item+Prefix+1+Id [1234308021]\n"
                "|           |    | |         |    |      +2+Id [1234300521]\n"
                "|           |    | |         |    |      +3+Id [1234333209]\n"
                "|           |    | |         |    +BaseAttrAffix+1+Id [1204509011]\n"
                "|           |    | |         |    +BaseAffix+1+Id [1204210091]\n"
                "|           |    | +bonusGeniusInfo+1+key [0]\n"
                "|           |    | |               | +value+geniusId [62001100]\n"
                "+playerData+HeroPurchaseId [8003]\n"
                "|          +Level [99]\n"
                "|          +HeroId [1300]\n";
            const auto mutatedChar = gamelog::importCharacter(mutatedLog, skillJson, boards, readJson(json / "hero_traits.json"),
                                                              readJson(json / "item_ids.json"), data.prisms);
            const nlohmann::json mutated =
                mutatedChar.talents.is_array() && mutatedChar.talents.size() == 1 ? mutatedChar.talents[0].value("prism", nlohmann::json())
                                                                                  : nlohmann::json();
            check(mutatedChar.talentNotes.empty() && mutated.is_object() && mutated.value("rarity", "") == "legendary" &&
                      mutated.value("area", "") == "3x4" && mutated["slot"] == nlohmann::json::array({4, 2}) &&
                      mutated.value("slot3_text", "").find("[Towering Presence]") != std::string::npos &&
                      mutated.value("slot2_text", "").find("Aura Effect") != std::string::npos && !mutated.contains("core_replace"),
                  "a game-log mutated prism keeps its area, slot 2 and slot 3 affixes (id text spacing ignored)");
            check(page.is_object() && page["core"].is_array() && page["core"].size() == 1 &&
                      page["core"][0] == "Unmatched Valor" && page.contains("prism"),
                  "a game-log prism replacing the core talent leaves the page's core a list of that one talent");
            // The owner's Bing (2026-10-28): a tree without links writes only the picked ids; Creative Genius's level 45
            // holds two node groups, Inspiration Overflow (82001x) first and Super Sonic Protocol (82004x) second.
            const std::string bingLog =
                "+heroCharacterv3OverView+skillOverView\n"
                "|                       +heroPurchaseId [4002]\n"
                "|                       +pointOverView+heroCharacterPointDefaultActive [true]\n"
                "|                       |             +activeId+1 [820041]\n"
                "|                       |             |        +2 [820011]\n"
                "+playerData+HeroPurchaseId [4002]\n"
                "|          +Level [98]\n"
                "|          +HeroId [810]\n";
            const auto bing = gamelog::importCharacter(bingLog, skillJson, boards, readJson(json / "hero_traits.json"), nlohmann::json::object());
            check(bing.traits.is_object() && bing.traits.value("tree", "") == "Creative_Genius" &&
                      bing.traits["picks"] == nlohmann::json::array({"Inspiration Overflow", "", ""}) &&
                      bing.traits["picks_b"] == nlohmann::json::array({"Super Sonic Protocol", "", ""}),
                  "game-log trait picks without a tree (Bing's activeId) land in their level groups");
        }
        // Two sheets: the imported hero's (8003), then another character's (18001) after a switch.
        const std::string sheetLog =
            "[x][0]TLLua: Display: [Game] UIModelShowCfgMgr:GetHeroShowResourceInfo HeroPurchaseId ==  8003\n"
            "[x][1]TLLua: Display: [Game] RoleAttrMgr@Attri.Id  Damage Bonus  20212\r\n"
            "[x][1]TLLua: Display: [Game] RoleAttrMgr@[1] = 534.1\r\n"
            "[x][1]TLLua: Display: [Game] RoleAttrMgr@Attri.Id  Total Spell Damage  11800\n"
            "[x][1]TLLua: Display: [Game] RoleAttrMgr@[1] = 29254344.623913, [2] = 32362618.740204\n"
            "[x][2]TLLua: Display: [Game] UIModelShowCfgMgr:GetHeroShowResourceInfo HeroPurchaseId ==  18001\n"
            "[x][2]TLLua: Display: [Game] RoleAttrMgr@Attri.Id  Damage Bonus  20212\n"
            "[x][2]TLLua: Display: [Game] RoleAttrMgr@[1] = 435.0\n";
        const auto sheet = gamelog::gameSheet(sheetLog, 8003), anySheet = gamelog::gameSheet(sheetLog, 0);
        check(character.heroId == 8003 && sheet.size() == 2 && sheet[0].name == "Damage Bonus" &&
                  sheet[0].values == std::vector<double>{534.1} && sheet[1].values.size() == 2 && sheet[1].values[1] > 3.2e7 &&
                  anySheet.size() == 1 && anySheet[0].values == std::vector<double>{435.0},
              "the game's logged character sheet is read, the last one of the imported character's hero");
        const nlohmann::json origin = charBuild["hero_memories"][0].value("memory", nlohmann::json());
        check(origin.value("rarity", -1) == 4 && origin.value("level", 0) == 50 && origin.value("base", -1) == 2 &&
                  origin["fixed"] == nlohmann::json::array({{{"family", "+#% Spell Block Chance"}, {"tier", "1"}, {"values", {21.0}}},
                                                            {{"family", "+#% Projectile Speed"}, {"tier", "3"}, {"values", nlohmann::json::array()}}}) &&
                  origin["random"].size() == 1 && origin["random"][0].value("family", "") == "+#% Projectile Speed" &&
                  std::any_of(charNotes.begin(), charNotes.end(), [](const std::string& n) { return n.find("402167500") != std::string::npos; }),
              "a game-log Hero Memory is read with rarity, level, base stat and affix tiers; an unknown affix is flagged");
        {
            HeroEditor memoryHero(game.traits, data.crafting);
            memoryHero.setBuild(&charBuild);
            memoryHero.refreshMemoryLines();
            const auto lines = charBuild["hero_memories"][0].value("lines", nlohmann::json::array());
            std::cout << "    imported memory lines: " << lines.dump() << "\n";
            check(std::find(lines.begin(), lines.end(), "+110 Intelligence") != lines.end() &&
                      std::find(lines.begin(), lines.end(), "+21% Spell Block Chance") != lines.end() &&
                      std::find(lines.begin(), lines.end(), "+40% Projectile Speed") != lines.end(),
                  "an imported Hero Memory gets its lines from the Hero tab");
        }
        {
            // Memory Revival lifted a fixed affix past the pool (owner): T0 Critical Strike Rating +128%, which tlidb
            // lacks (402155900; T1 is 402155901, +80%). The log's value is kept, and the Hero tab keeps the tier.
            // Also a T0 Critical Strike Damage (in game +(60–68)%, owner's screenshot; tlidb stops at T1), and a base
            // stat Memory Revival raised by 60% (owner): Movement Speed 30 at Ultimate level 50 -> 48.
            const nlohmann::json upIds = {{"memories",
                                           {{"402155901", "+80% Critical Strike Rating"},
                                            {"402155701", "+(38\xE2\x80\x93" "42)% Critical Strike Damage"}}}};
            const std::string upLog =
                "+reminiscenceOverView+reminiscence+1+index [3]\n"
                "|                    |            | +detail+ReminiscenceLevel [50]\n"
                "|                    |            | |      +RareValue [5]\n"
                "|                    |            | |      +BaseAttrAffix+1+Id [403113501]\n"
                "|                    |            | |      |             | +DynArgs+1 [48.0]\n"
                "|                    |            | |      +BaseAffix+1+Id [402155900]\n"
                "|                    |            | |      |         | +DynArgs+1 [128.0]\n"
                "|                    |            | |      |         +2+Id [402155700]\n"
                "|                    |            | |      |         | +DynArgs+1 [64.0]\n";
            const auto up = gamelog::importCharacter(upLog, skillJson, boards, readJson(json / "hero_traits.json"), upIds);
            nlohmann::json upBuild = nlohmann::json::object();
            gamelog::applyCharacter(upBuild, up);
            HeroEditor upHero(game.traits, data.crafting);
            upHero.setBuild(&upBuild);
            upHero.refreshMemoryLines();
            const nlohmann::json progress = upBuild["hero_memories"][2];
            std::cout << "    upgraded memory: " << progress.dump() << "\n";
            const auto upLines = progress.value("lines", nlohmann::json::array());
            check(progress["memory"]["fixed"].size() == 2 && progress["memory"]["fixed"][0].value("tier", "") == "0" &&
                      progress["memory"]["fixed"][0].value("upgraded", false) &&
                      std::find(upLines.begin(), upLines.end(), "+128% Critical Strike Rating") != upLines.end(),
                  "a Hero Memory affix Memory Revival raised past tlidb's tiers keeps its tier and logged value");
            check(progress["memory"]["fixed"][1].value("tier", "") == "0" &&
                      progress["memory"]["fixed"][1].value("text", "").find("(60") != std::string::npos &&
                      std::find(upLines.begin(), upLines.end(), "+64% Critical Strike Damage") != upLines.end(),
                  "a fixed T0 the game has and tlidb lacks (Critical Strike Damage 60-68%) comes from the owner's table");
            check(progress["memory"].value("base_boost", false) &&
                      std::find(upLines.begin(), upLines.end(), "+48% Movement Speed") != upLines.end(),
                  "a logged base stat 60% above its curve value reads as Memory Revival's base affix boost");
        }
        {
            // Memory Revival in the log (the owner's Origin memory, 2026-11-01): AwakenAffix names the Revived Affix by
            // its tlidb id, 500201200 "Artificial Moon: Origin". It becomes the memory's revival; a memory the log gives
            // without one loses the build's.
            const nlohmann::json awakenIds = {{"memories", {{"402175901", "+10% Movement Speed"}}},
                                              {"affixes", {{"500201200", "Artificial Moon: Origin"}}}};
            const std::string awakenLog =
                "+reminiscenceOverView+reminiscence+1+index [1]\n"
                "|                    |            | +detail+ReminiscenceLevel [50]\n"
                "|                    |            | |      +RareValue [5]\n"
                "|                    |            | |      +AwakenType [3]\n"
                "|                    |            | |      +AwakenAffix+1+Id [500201200]\n"
                "|                    |            | |      |           | +DynArgs+1 [-60.0]\n"
                "|                    |            | |      +BaseAffix+1+Id [402175901]\n"
                "|                    |            | |      |         | +DynArgs+1 [10.0]\n"
                "|                    |            +2+index [2]\n"
                "|                    |            | +detail+ReminiscenceLevel [50]\n"
                "|                    |            | |      +RareValue [5]\n"
                "+heroCharacterv3OverView+defaultReminis+typeRequire [1]\n"
                "|                       |              +detail+ReminiscenceLevel [40]\n"
                "|                       |              |      +RareValue [4]\n"
                "|                       |              |      +BaseId [71001]\n"
                "|                       |              |      +BaseAffix+1+Id [402175901]\n"
                "|                       |              |      |         | +DynArgs+1 [10.0]\n"
                "|                       |              +affixBoost [-60]\n";
            const nlohmann::json revivals = data.crafting.value("memory_revival", nlohmann::json::array());
            const auto awaken = gamelog::importCharacter(awakenLog, skillJson, boards, readJson(json / "hero_traits.json"),
                                                         awakenIds, nullptr, revivals);
            nlohmann::json awakenBuild = {{"hero_memories", {{{"slot", "Discipline"}, {"name", "Memory of Discipline"},
                                                              {"revival", {{"text", "stale"}, {"values", nlohmann::json::array()}}}}}}};
            gamelog::applyCharacter(awakenBuild, awaken);
            std::cout << "    revived memory: " << awakenBuild["hero_memories"].dump() << "\n";            const nlohmann::json* origin = nullptr;
            const nlohmann::json* discipline = nullptr;
            for (const auto& m : awakenBuild["hero_memories"]) {
                if (m.value("slot", "") == "Origin") origin = &m;
                if (m.value("slot", "") == "Discipline") discipline = &m;
            }
            check(origin && origin->contains("revival") &&
                      (*origin)["revival"].value("text", "").starts_with("[Artificial Moon: Origin]") && awaken.heroNotes.empty(),
                  "a game log's Memory Revival (AwakenAffix) is read as the memory's Revived Affix");
            check(discipline && !discipline->contains("revival"), "a logged memory with no revival drops the build's revival");
            // Artificial Moon's Base Trait slot holds a Legendary Origin memory (log "defaultReminis"); the Hero tab
            // keeps it as its fourth memory.
            HeroEditor awakenHero(game.traits, data.crafting);
            awakenHero.setBuild(&awakenBuild);
            awakenHero.refreshMemoryLines();
            const nlohmann::json& worn = awakenBuild["hero_memories"];
            std::cout << "    base slot memory: " << (worn.size() > 3 ? worn[3].dump() : std::string("none")) << "\n";
            check(worn.size() == 4 && worn[3].value("slot", "") == "Base" && worn[3].value("name", "") == "Memory of Origin" &&
                      worn[3]["memory"].value("level", 0) == 40 && worn[3]["memory"].value("rarity", 0) == 3 &&
                      worn[3]["memory"]["fixed"].size() == 1,
                  "the memory in a revival's Base Trait slot is imported from the game log");
        }
        {
            // A log with the memories but no Base Trait slot: the build's Base memory (here a sample's) goes.
            const std::string plainLog =
                "+reminiscenceOverView+reminiscence+1+index [1]\n"
                "|                    |            | +detail+ReminiscenceLevel [50]\n"
                "|                    |            | |      +RareValue [5]\n"
                "|                    |            | |      +BaseAffix+1+Id [402175901]\n"
                "|                    |            | |      |         | +DynArgs+1 [10.0]\n";
            const nlohmann::json plainIds = {{"memories", {{"402175901", "+10% Movement Speed"}}}};
            const auto plain = gamelog::importCharacter(plainLog, skillJson, boards, readJson(json / "hero_traits.json"), plainIds);
            nlohmann::json sample = {{"hero_memories", {{{"slot", "Base"}, {"name", "Memory of Origin"},
                                                         {"memory", {{"level", 40}}}}}}};
            gamelog::applyCharacter(sample, plain);
            bool baseLeft = false;
            for (const auto& m : sample["hero_memories"]) baseLeft = baseLeft || m.value("slot", "") == "Base";
            check(!baseLeft, "a log without a Base Trait slot memory removes the build's");

            // A build opened with Artificial Moon but nothing in its slot keeps the slot empty: a spare Origin memory in
            // the inventory is not put in (owner, 2026-11-01: a share code got one unasked).
            std::string revivalsMoon;
            for (const auto& r : data.crafting.value("memory_revival", nlohmann::json::array()))
                if (r.value("text", "").starts_with("[Artificial Moon: Origin]")) revivalsMoon = r.value("text", "");
            nlohmann::json opened = {{"hero", "Spacetime Witness|Youga"}, {"traits", {{"tree", "The_Ultimate_One"}}},
                                     {"hero_memories", {{{"slot", "Origin"}, {"name", "Memory of Origin"}, {"lines", nlohmann::json::array()},
                                                         {"memory", {{"rarity", 4}, {"level", 50}, {"base", 0},
                                                                     {"fixed", nlohmann::json::array()}, {"random", nlohmann::json::array()}}},
                                                         {"revival", {{"text", revivalsMoon}, {"values", nlohmann::json::array()}}}}}},
                                     {"memory_inventory", {{{"id", 900}, {"name", "Memory of Origin"}, {"lines", nlohmann::json::array()},
                                                            {"memory", {{"rarity", 3}, {"level", 40}, {"base", 0},
                                                                        {"fixed", nlohmann::json::array()}, {"random", nlohmann::json::array()}}}}}}};
            HeroEditor openedHero(game.traits, data.crafting);
            openedHero.setBuild(&opened);
            // Wearing the revived memory again reloads the memories, which once filled the slot from the inventory.
            openedHero.wearMemory(0, opened["memory_equipped"].value("Origin", 0LL));
            const nlohmann::json& openedMemories = opened["hero_memories"];
            check((openedMemories.size() < 4 || !openedMemories[3].contains("memory")) &&
                      !opened.value("memory_equipped", nlohmann::json::object()).contains("Base"),
                  "an opened build's empty Base Trait slot stays empty (no spare memory put in)");
        }
        {
            // Scent Bottle Ingredients (the owner's Sage, 2026-11-01): the bottle in Active Skill slot 2 picked options
            // 1134, 1214 and 1313, which are Scattered Spore, Resilient Moss and Husk (owner).
            const std::string scentLog =
                "+customSkillSlots+customSkillSlots+1+customId [1]\n"
                "|                |                | +state [CustomSlotState_Active]\n"
                "|                |                | +materialSlots+1+key [1]\n"
                "|                |                | |             | +value+chooseOptionId [1134]\n"
                "|                |                | |             | |     +index [1]\n"
                "|                |                | |             +2+key [3]\n"
                "|                |                | |             | +value+chooseOptionId [1313]\n"
                "|                |                | |             | |     +index [3]\n"
                "|                |                | |             +3+key [2]\n"
                "|                |                | |             | +value+chooseOptionId [1214]\n"
                "|                |                | |             | |     +index [2]\n"
                "|                |                | +id [2]\n";
            const auto scent = gamelog::importCharacter(scentLog, skillJson, boards, readJson(json / "hero_traits.json"));
            nlohmann::json scentBuild = {{"skills", {{"active", {{{"name", "True Flame Immolation"}},
                                                                 {{"name", "Scorpion Stinger Distillate"}}}}}}};
            gamelog::applyCharacter(scentBuild, scent);
            std::cout << "    imported ingredients: " << scentBuild["skills"]["active"][1].dump() << "\n";
            check(scentBuild["skills"]["active"][1].value("ingredients", nlohmann::json::array()) ==
                          nlohmann::json({"Scattered Spore", "Resilient Moss", "Husk"}) &&
                      !scentBuild["skills"]["active"][0].contains("ingredients") && scent.heroNotes.empty(),
                  "a Sage's Scent Bottle Ingredients are read from the game log");
        }
        {
            // A T0 fixed affix whose in-game line adds a second one (owner's pool screenshots, 2026-10-27): T0 Immune
            // to Slow is "Immune to Slow | +6% additional damage". Its id is T1's minus 1 (402173801 -> 402173800); the
            // owner's table names the line, and each part is its own engine line.
            const nlohmann::json slowIds = {{"memories", {{"402173801", "Immune to Slow"}}}};
            const std::string slowLog =
                "+reminiscenceOverView+reminiscence+1+index [1]\n"
                "|                    |            | +detail+ReminiscenceLevel [50]\n"
                "|                    |            | |      +RareValue [5]\n"
                "|                    |            | |      +BaseAffix+1+Id [402173800]\n"
                "|                    |            | |      |         | +DynArgs+1 [6.0]\n";
            const auto slow = gamelog::importCharacter(slowLog, skillJson, boards, readJson(json / "hero_traits.json"), slowIds);
            nlohmann::json slowBuild = nlohmann::json::object();
            gamelog::applyCharacter(slowBuild, slow);
            HeroEditor slowHero(game.traits, data.crafting);
            slowHero.setBuild(&slowBuild);
            slowHero.refreshMemoryLines();
            const auto slowLines = slowBuild["hero_memories"][0].value("lines", nlohmann::json::array());
            std::cout << "    T0 Slow memory lines: " << slowLines.dump() << "\n";
            check(std::find(slowLines.begin(), slowLines.end(), "Immune to Slow") != slowLines.end() &&
                      std::find(slowLines.begin(), slowLines.end(), "+6% additional damage") != slowLines.end(),
                  "a logged T0 fixed affix reads as the owner's in-game line, split into its own lines");
        }
        {
            // The Pact page (owner, 2026-10-26): area 1 is the first battle Pactspirit (Witch of the Night, 21230), area 3 the
            // third (Preserver of Eternity, 5330); node area*100+point, points 1-6 Micro, 7-9 Medium, index = point - 1.
            // Witch's point 1 is listed without a Fate (the build's Block Ratio there goes), point 2 has one; Preserver,
            // new to the build, gets Kismet: Stone Bear on point 9.
            const std::string pactLog =
                "+ContractInfosV2+schemeIndex [7]\n"
                "|               +pointDatas+1+contractPointId [102]\n"
                "|               |          | +selectContract [2]\n"
                "|               |          | +tattoInfo+BaseAffix+1+Id [100350102]\n"
                "|               |          | |         |         | +DynArgs+1 [2.0]\n"
                "|               |          +2+contractPointId [101]\n"
                "|               |          | +selectContract [1]\n"
                "|               |          +3+contractPointId [309]\n"
                "|               |          | +tattoInfo+BaseAffix+1+Id [100350536]\n"
                "|               +ContractDatas+1+servantId [21230]\n"
                "|               |             | +areaId [1]\n"
                "|               |             +2+servantId [5330]\n"
                "|               |             | +areaId [3]\n";
            const nlohmann::json pactIds = {{"fates",
                                             {{"100350102", "+(1\xE2\x80\x93" "3)% Block Ratio"},
                                              {"100350536", "Gains 1 stack(s) of Tenacity Blessing when Regaining"}}}};
            const nlohmann::json servants = {{"21230", "Witch of the Night"}, {"5330", "Preserver of Eternity"}};
            std::vector<std::string> pactNotes;
            const nlohmann::json pacts = gamelog::importPacts(pactLog, pactIds, data.fates, servants, pactNotes);
            nlohmann::json witchBefore = {{"name", "Witch of the Night"}, {"kind", "pact"}, {"level", 5}, {"fates", nlohmann::json::object()}};
            witchBefore["fates"]["0"] = {{"name", "Micro Fate: Block Ratio"}, {"values", {2.5}}};
            nlohmann::json pactBuild = nlohmann::json::object();
            // The build's order differs from the page's (as the owner's does): Witch is matched by name.
            pactBuild["pactspirits"] = nlohmann::json::array(
                {{{"name", "Dreamweaver"}, {"kind", "pact"}, {"level", 6}, {"fates", nlohmann::json::object()}},
                 witchBefore,
                 {{"name", ""}, {"kind", "custom"}, {"lines", nlohmann::json::array()}}});
            gamelog::applyPacts(pactBuild, pacts);
            std::cout << "    imported Pact page: " << pactBuild["pactspirits"].dump() << "\n";
            const nlohmann::json& witch = pactBuild["pactspirits"][0];
            const nlohmann::json& preserver = pactBuild["pactspirits"][2];
            check(witch.value("level", 0) == 5 && witch["fates"].size() == 1 && witch["fates"].contains("1") &&
                      witch["fates"]["1"].value("name", "") == "Micro Fate: Block Ratio" &&
                      witch["fates"]["1"]["values"] == nlohmann::json::array({2.0}) &&
                      pactBuild["pactspirits"][1].value("name", "") == "Dreamweaver" &&
                      preserver.value("name", "") == "Preserver of Eternity" && preserver.value("level", 0) == 6 &&
                      preserver["fates"].contains("8") && preserver["fates"]["8"].value("name", "") == "Kismet: Stone Bear",
                  "the game log's Pact page fills the battle Pactspirits and their Fates by area and point");

            // The owner's newer page (2026-10-28 log): point 11 holds an Undetermined Fate (omniItem 350900) whose
            // ExtraContractPoints name its extra slots, and points 12-16 (tlidb's Destiny Slots) the Fates in them.
            // Dreamweaver (area 1): 2 Medium, Dual Kismets on 112 and 113. Preserver (area 3): 3 Micro, Seal
            // Compensation on 313 and 314; 315 is not listed (the log's cut), so the build's Fate there stays.
            const std::string destinyLog =
                "+ContractInfosV2+schemeIndex [7]\n"
                "|               +pointDatas+1+contractPointId [111]\n"
                "|               |          | +selectContract [2]\n"
                "|               |          | +tattoInfo+BaseId [350900]\n"
                "|               |          | |         +ExtraContractPoints+1 [CPT_MIDDLE]\n"
                "|               |          | |         |                   +2 [CPT_MIDDLE]\n"
                "|               |          +2+contractPointId [112]\n"
                "|               |          | +pointType [CPT_MIDDLE]\n"
                "|               |          | +tattoInfo+BaseAffix+1+Id [100350749]\n"
                "|               |          +3+contractPointId [113]\n"
                "|               |          | +pointType [CPT_MIDDLE]\n"
                "|               |          | +tattoInfo+BaseAffix+1+Id [100350744]\n"
                "|               |          +4+contractPointId [311]\n"
                "|               |          | +tattoInfo+BaseId [350900]\n"
                "|               |          | |         +ExtraContractPoints+1 [CPT_SMALL]\n"
                "|               |          | |         |                   +2 [CPT_SMALL]\n"
                "|               |          | |         |                   +3 [CPT_SMALL]\n"
                "|               |          +5+contractPointId [313]\n"
                "|               |          | +pointType [CPT_SMALL]\n"
                "|               |          | +tattoInfo+BaseAffix+1+Id [100350104]\n"
                "|               |          | |         |         | +DynArgs+1 [3.0]\n"
                "|               |          +6+contractPointId [312]\n"
                "|               |          | +pointType [CPT_SMALL]\n"
                "|               |          | +tattoInfo+BaseAffix+1+Id [100350104]\n"
                "|               |          | |         |         | +DynArgs+1 [2.0]\n"
                "|               +ContractDatas+1+servantId [2330]\n"
                "|               |             | +areaId [1]\n"
                "|               |             +2+servantId [5330]\n"
                "|               |             | +areaId [3]\n"
                "+ServantInfos+servantData+1+starLevel [3]\n"
                "|            |           | +servantId [2330]\n";
            std::vector<std::string> destinyNotes;
            const nlohmann::json destinyPacts =
                gamelog::importPacts(destinyLog, data.itemIds, data.fates, readJson(json / "pactspirit_ids_owner.json")["servants"], destinyNotes);
            nlohmann::json keptSlot = {{"name", "Micro Fate: Aura Effect"}, {"values", {3.0}}};
            nlohmann::json destinyBuild = {{"pactspirits", nlohmann::json::array(
                {{{"name", "Preserver of Eternity"}, {"kind", "pact"}, {"level", 6}, {"fates", nlohmann::json::object()},
                  {"undetermined", {{"variant", "3 Micro"}, {"slots", {nullptr, nullptr, keptSlot}}}}}})}};
            gamelog::applyPacts(destinyBuild, destinyPacts);
            for (const auto& n : destinyNotes) std::cout << "    destiny note: " << n << "\n";
            std::cout << "    imported Undetermined Fates: " << destinyBuild["pactspirits"].dump() << "\n";
            const nlohmann::json& dream = destinyBuild["pactspirits"][0];
            const nlohmann::json& keeper = destinyBuild["pactspirits"][2];
            const nlohmann::json dreamSlots = dream.value("undetermined", nlohmann::json::object()).value("slots", nlohmann::json::array());
            const nlohmann::json keeperSlots = keeper.value("undetermined", nlohmann::json::object()).value("slots", nlohmann::json::array());
            check(dream["undetermined"].value("variant", "") == "2 Medium" && dreamSlots.size() == 2 &&
                      dreamSlots[0].value("name", "") == "Dual Kismet: Bird in a Pond" &&
                      dreamSlots[1].value("name", "") == "Dual Kismet: Unholy Grail",
                  "an Undetermined Fate's variant and its Destiny slot Fates come from the log");
            check(keeper["undetermined"].value("variant", "") == "3 Micro" && keeperSlots.size() == 3 &&
                      keeperSlots[0].value("name", "") == "Micro Fate: Seal Compensation" && keeperSlots[0]["values"] == nlohmann::json::array({2.0}) &&
                      keeperSlots[1]["values"] == nlohmann::json::array({3.0}) && keeperSlots[2] == keptSlot && destinyNotes.empty(),
                  "a Destiny slot the log did not list keeps the build's Fate");
            check(dream.value("level", 0) == 4 && keeper.value("level", 0) == 6,
                  "a Pactspirit's level is its star level + 1 from the log's Pactspirit list; one the list leaves out keeps the build's");
        }
        {
            // Slates (owner's board, 2026-10-26): Index = 10 * (column + 1) + (row + 1) of the anchor, Direction quarter
            // turns clockwise. Fallen Starlight at 31 turned once lies across columns 3-4 of row 1; the Nether King slate
            // (Judgment) has its Source at 25 (column 2, row 5).
            const std::string slateLog =
                "+bag+1+PageId [-4]\n"
                "|   | +Item+UniqueItmId [1003]\n"
                "|   | |    +ShapeId [2020]\n"
                "|   | |    +Direction [1]\n"
                "|   | |    +Level [86]\n"
                "|   | +Index [31]\n"
                "|   +2+PageId [-4]\n"
                "|   | +Item+BaseId [394004]\n"
                "|   | |    +talentSlotList+1+talentId [92100014]\n"
                "|   | +Index [25]\n"
                "|   +3+PageId [-4]\n"
                "|   | +Item+UniqueItmId [1001]\n"
                "|   | |    +ShapeId [2010]\n"
                "|   | |    +InfluenceId [1003]\n"
                "|   | +Index [64]\n";
            std::vector<std::string> slateNotes;
            const nlohmann::json slates = gamelog::importSlates(slateLog, boards, {{"slate_talents", {{"92100014", "+1 to All Skills' Levels"}}}}, data.slates,
                                                                nlohmann::json::array(), slateNotes);
            std::cout << "    imported slates: " << slates.dump() << "\n";
            check(slates.size() == 3 && slates[0].value("shape", "") == "Fallen Starlight" && slates[0].value("rotation", 0) % 2 == 1 &&
                      slates[0]["cell"] == nlohmann::json::array({2, 0}) && slates[0].value("name", "") == "Fallen Starlight (Lv86)" &&
                      slates[1].value("kind", "") == "netherking" && slates[1]["cell"] == nlohmann::json::array({1, 4}) &&
                      slates[1]["branded"] == nlohmann::json::array({"+1 to All Skills' Levels"}) &&
                      slates[1].value("divinity", "") == "Judgment" && slates[1].value("rotation", -1) == 0 &&
                      slates[2].value("slate", "") == "Sparks of Moth Fire" && slates[2].value("side", "") == "Down" &&
                      slates[2]["cell"] == nlohmann::json::array({5, 3}),
                  "game-log slates land on their board cells, turned as the log says (Sparks' InfluenceId 1003: down)");
            // The alpha tester's board (owner's copy, 2026-10-28): S shapes 1012 and 1020, and A Corner of Divinity.
            const std::string testerLog =
                "+bag+1+PageId [-4]\n"
                "|   | +Item+ShapeId [1012]\n"
                "|   | |    +BaseTalentList+1 [34050500]\n"
                "|   | |    +Direction [1]\n"
                "|   | +Index [46]\n"
                "|   +2+PageId [-4]\n"
                "|   | +Item+ShapeId [1020]\n"
                "|   | |    +BaseTalentList+1 [21070200]\n"
                "|   | |    +Direction [1]\n"
                "|   | +Index [41]\n"
                "|   +3+PageId [-4]\n"
                "|   | +Item+UniqueItmId [1005]\n"
                "|   | |    +ShapeId [2030]\n"
                "|   | |    +BaseTalentList+1 [24050500]\n"
                "|   | |    +Direction [3]\n"
                "|   | +Index [35]\n";
            std::vector<std::string> testerNotes;
            const nlohmann::json tester = gamelog::importSlates(testerLog, boards, nlohmann::json::object(), data.slates, nlohmann::json::array(), testerNotes);
            std::cout << "    imported tester slates: " << tester.dump() << "\n";
            auto covers = [](const nlohmann::json& s) {
                const auto cells = SlateEditor::shapeCells(s.value("shape", ""), s.value("rotation", 0), {s["cell"][0].get<int>(), s["cell"][1].get<int>()},
                                                           s.value("flip", false));
                return std::set<std::pair<int, int>>(cells.begin(), cells.end());
            };
            using Cells = std::set<std::pair<int, int>>;
            check(tester.size() == 3 && covers(tester[0]) == Cells{{3, 4}, {4, 4}, {2, 5}, {3, 5}} &&
                      covers(tester[1]) == Cells{{2, 0}, {3, 0}, {3, 1}, {4, 1}} &&
                      tester[2].value("slate", "") == "A Corner of Divinity" && covers(tester[2]) == Cells{{2, 3}, {1, 4}, {2, 4}},
                  "game-log S slates (1012, 1020) and A Corner of Divinity (2030) cover the tester's board cells");
            // The owner's test board (2026-10-28): a Box (1052) and two Ts (1062 turned twice, 1060 three times).
            const std::string boxLog =
                "+bag+1+PageId [-4]\n"
                "|   | +Item+ShapeId [1062]\n"
                "|   | |    +BaseTalentList+1 [34050500]\n"
                "|   | |    +talentSlotList+1+talentId [30070400]\n"
                "|   | |    +Direction [2]\n"
                "|   | +Index [35]\n"
                "|   +2+PageId [-4]\n"
                "|   | +Item+ShapeId [1052]\n"
                "|   | |    +BaseTalentList+1 [33020300]\n"
                "|   | +Index [31]\n"
                "|   +3+PageId [-4]\n"
                "|   | +Item+ShapeId [1060]\n"
                "|   | |    +BaseTalentList+1 [21070200]\n"
                "|   | |    +Direction [3]\n"
                "|   | +Index [53]\n";
            std::vector<std::string> boxNotes;
            const nlohmann::json boxes = gamelog::importSlates(boxLog, boards, nlohmann::json::object(), data.slates, nlohmann::json::array(), boxNotes);
            check(boxes.size() == 3 && covers(boxes[0]) == Cells{{2, 3}, {1, 4}, {2, 4}, {3, 4}} &&
                      covers(boxes[1]) == Cells{{2, 0}, {3, 0}, {2, 1}, {3, 1}} &&
                      covers(boxes[2]) == Cells{{4, 1}, {4, 2}, {4, 3}, {5, 2}},
                  "game-log T (1060, 1062) and Box (1052) slates cover the owner's test board cells");
            check(boxes.size() == 3 && boxes[0]["fixed"] == nlohmann::json::array({"Inflicts Cold Infiltration when dealing damage to "
                                                                                  "Frostbitten enemies(Max Active Divinity: 1)"}) &&
                      boxes[0]["branded"] == nlohmann::json::array({"+1 to Max Focus Blessing Stacks(Max Active Divinity: 1)"}),
                  "game-log god slate talents read as the slate pools write them (Max Active Divinity)");
            // The owner's second test board (2026-10-28): two 1040 slates turned once and three times.
            const std::string lLog =
                "+bag+1+PageId [-4]\n"
                "|   | +Item+ShapeId [1040]\n"
                "|   | |    +BaseTalentList+1 [20070200]\n"
                "|   | |    +Direction [1]\n"
                "|   | +Index [36]\n"
                "|   +2+PageId [-4]\n"
                "|   | +Item+ShapeId [1040]\n"
                "|   | |    +BaseTalentList+1 [21070200]\n"
                "|   | |    +Direction [3]\n"
                "|   | +Index [41]\n";
            std::vector<std::string> lNotes;
            const nlohmann::json ls = gamelog::importSlates(lLog, boards, nlohmann::json::object(), data.slates, nlohmann::json::array(), lNotes);
            check(ls.size() == 2 && covers(ls[0]) == Cells{{2, 3}, {2, 4}, {2, 5}, {3, 5}} &&
                      covers(ls[1]) == Cells{{2, 0}, {3, 0}, {3, 1}, {3, 2}},
                  "game-log L slates (1040) turned once and three times cover the owner's second test board");
            // The owner's third test board (2026-10-28): a legacy God of Machines slate (six-digit ids), and Space Rift
            // (InfluenceId 7001: copies from the left) down column 4.
            const std::string riftLog =
                "+bag+1+PageId [-4]\n"
                "|   | +Item+ShapeId [1014]\n"
                "|   | |    +BaseTalentList+1 [610701]\n"
                "|   | |    |              +2 [620903]\n"
                "|   | |    +Direction [1]\n"
                "|   | +Index [24]\n"
                "|   +2+PageId [-4]\n"
                "|   | +Item+ShapeId [2080]\n"
                "|   | |    +UniqueItmId [1009]\n"
                "|   | |    +InfluenceId [7001]\n"
                "|   | +Index [44]\n";
            std::vector<std::string> riftNotes;
            const nlohmann::json rift = gamelog::importSlates(riftLog, boards, nlohmann::json::object(), data.slates, nlohmann::json::array(), riftNotes);
            check(rift.size() == 1 && rift[0].value("slate", "") == "Space Rift" && rift[0].value("side", "") == "RiftLeft" &&
                      covers(rift[0]) == Cells{{3, 0}, {3, 1}, {3, 2}, {3, 3}, {3, 4}, {3, 5}},
                  "game-log Space Rift fills its column and copies from the left (7001); a legacy slate is left out");
            // The owner's Contamination (2026-10-28): BaseId 394005, InfluenceId 11001, Source at column 4, row 4, and
            // Brands that are talent-board ids.
            const std::string contaminationLog =
                "+bag+1+PageId [-4]\n"
                "|   | +Item+talentSlotList+1+talentId [42050200]\n"
                "|   | |    |              +2+talentId [40030400]\n"
                "|   | |    |              +3+talentId [43040500]\n"
                "|   | |    +BaseTalentList+1 [90000205]\n"
                "|   | |    +InfluenceId [11001]\n"
                "|   | |    +BaseId [394005]\n"
                "|   | +Index [44]\n";
            std::vector<std::string> contaminationNotes;
            const nlohmann::json contamination =
                gamelog::importSlates(contaminationLog, boards, readJson(json / "item_ids.json"), data.slates, nlohmann::json::array(),
                                      contaminationNotes);
            check(contamination.size() == 1 && contamination[0].value("divinity", "") == "Contamination" &&
                      contamination[0]["cell"] == nlohmann::json::array({3, 3}) &&
                      contamination[0]["fixed"] == nlohmann::json::array({"Immune to both Blinding and Weaken"}) &&
                      contamination[0]["branded"].size() == 3 &&
                      contamination[0]["branded"][0].get<std::string>().find("Strength") != std::string::npos,
                  "a game-log Contamination slate (BaseId 394005) keeps its Source cell and its talent-board Brands");
            // The owner's Banishment (2026-10-28): BaseId 394006, InfluenceId 12009, Source at column 4, row 6.
            const std::string banishmentLog =
                "+bag+1+PageId [-4]\n"
                "|   | +Item+talentSlotList+1+talentId [43040500]\n"
                "|   | |    +BaseTalentList+1 [90000063]\n"
                "|   | |    +InfluenceId [12009]\n"
                "|   | |    +BaseId [394006]\n"
                "|   | +Index [46]\n";
            std::vector<std::string> banishmentNotes;
            const nlohmann::json banishment =
                gamelog::importSlates(banishmentLog, boards, readJson(json / "item_ids.json"), data.slates, nlohmann::json::array(),
                                      banishmentNotes);
            check(banishment.size() == 1 && banishment[0].value("divinity", "") == "Banishment" &&
                      banishment[0].value("effect", "") == "Tangle" && banishment[0]["cell"] == nlohmann::json::array({3, 5}) &&
                      banishment[0].value("rotation", -1) == 0,
                  "a game-log Banishment slate (BaseId 394006) reads its effect from InfluenceId 12009 and turns with its anchor");
            // The owner's Residence of Stars (2026-10-28): unique 1011, shape 2101, anchor at column 4, row 4.
            const std::string residenceLog =
                "+bag+1+PageId [-4]\n"
                "|   | +Item+ShapeId [2101]\n"
                "|   | |    +UniqueItmId [1011]\n"
                "|   | |    +InfluenceId [8001]\n"
                "|   | +Index [44]\n";
            std::vector<std::string> residenceNotes;
            const nlohmann::json residence =
                gamelog::importSlates(residenceLog, boards, nlohmann::json::object(), data.slates, nlohmann::json::array(), residenceNotes);
            check(residence.size() == 1 && residence[0].value("slate", "") == "Residence of Stars" &&
                      residence[0].value("side", "") == "Residence" &&
                      covers(residence[0]) == Cells{{2, 1}, {2, 2}, {3, 2}, {4, 2}, {1, 3}, {2, 3}, {3, 3}, {3, 4}},
                  "a game-log Residence of Stars covers the owner's test board cells");
            // The owner's other Residence of Stars: shape 2100, the mirror image, anchor at column 3, row 4.
            std::vector<std::string> mirroredNotes;
            const nlohmann::json mirrored = gamelog::importSlates(
                "+bag+1+PageId [-4]\n|   | +Item+ShapeId [2100]\n|   | |    +UniqueItmId [1011]\n|   | +Index [34]\n", boards,
                nlohmann::json::object(), data.slates, nlohmann::json::array(), mirroredNotes);
            check(mirrored.size() == 1 && covers(mirrored[0]) == Cells{{3, 1}, {1, 2}, {2, 2}, {3, 2}, {2, 3}, {3, 3}, {4, 3}, {2, 4}},
                  "a game-log Residence of Stars with shape 2100 is the mirror image");
        }
        {
            // A replacement prism replaces the core talent; with its mutation in slot 3 it adds on, once (owner).
            const std::string ripple = "Replaces the Core Talent on the God of Might/Goddess of Hunting/Goddess of Knowledge/God of War/"
                                       "Goddess of Deception/God of Machines Advanced Talent Panel with Spell Ripple";
            std::string mutation;
            for (const auto& s : data.prisms["slot3"])
                if (s.value("text", "").find("[Spell Ripple]") != std::string::npos) mutation = s.value("text", "");
            const nlohmann::json plain = PrismDialog(data.prisms, {{"rarity", "legendary"}, {"base_text", ripple}}).prism();
            const nlohmann::json mutated =
                PrismDialog(data.prisms, {{"rarity", "legendary"}, {"base_text", ripple}, {"slot3_text", mutation}}).prism();
            check(plain.contains("core_replace") && !plain.contains("core_add") && !mutated.contains("core_replace") &&
                      mutated.value("core_add", nlohmann::json::array()).size() == 1,
                  "Spell Ripple replaces the core talent, and with its mutation adds to it once");
        }
        check(charBuild["talents"].size() == 1 && charBuild["talents"][0]["board"] == "Goddess_of_Knowledge" &&
                  charBuild["talents"][0]["nodes"] == nlohmann::json::array({nlohmann::json::array({0, 2, 3})}) &&
                  charBuild["talents"][0]["core"] == nlohmann::json::array({"Insight"}),
              "a game-log talent page is read with its board, talents and core");
        check(charBuild["traits"].value("tree", "") == "The_Ultimate_One" && charBuild["traits"]["picks"][0] == "I Meet the Selves" &&
                  charBuild["hero_memories"][0].value("trait_level_bonus", 0) == 3,
              "game-log hero traits fill the memory slot they match, at the memory's trait level");
        check(charBuild["skills"]["main"] == "Homing Frost Bolt" &&
                  charBuild["skills"]["active"][0]["supports"][0].value("name", "") == "Extended Duration" &&
                  charBuild["skills"]["active"][0]["supports"][0].value("level", 0) == 6 &&
                  charBuild["skills"]["passive"][2].value("name", "") == "Precise: Steadfast",
              "game-log skills land in their slots, with a level from the dump");
        const nlohmann::json barbEntry = charBuild["skills"]["active"][0]["supports"][2];
        std::cout << "    imported Frost Barb: " << barbEntry.dump() << "\n";
        const auto barbLines = barbEntry.value("lines", nlohmann::json::array());
        check(barbEntry.value("tier", "") == "0" && barbEntry.value("stars", 0) == 5 &&
                  std::find(barbLines.begin(), barbLines.end(), "+30" + barbLine) != barbLines.end() &&
                  std::find(barbLines.begin(), barbLines.end(),
                            "+2 Penetration(s) for the supported skill when having at least 6 unfired Frost Bolt(s)") != barbLines.end() &&
                  barbLines.size() == 2,
              "a game-log canvas support takes its tier from the affix id and its roll inside that tier");
        // The owner's Preparation: trigger T2 (6 s), bonus T0 (25%); no saved bonus to keep, so it is flagged.
        const nlohmann::json prep = charBuild["skills"]["active"][0]["supports"][3];
        std::cout << "    imported medium: " << prep.dump() << "\n";
        check(prep.value("name", "") == "Activation Medium: Preparation" &&
                  prep.value("line_tiers", nlohmann::json()) == nlohmann::json::array({"2", "0"}) &&
                  prep.value("values", nlohmann::json()) == nlohmann::json::array({6.0, 25.0}) && !prep.contains("_bonus"),
              "a game-log Activation Medium takes each line's own tier and roll");
        // The owner's Perpetual Motion (2026-10-28 log): its trigger line (771002001, T1) has no roll, its bonus
        // (771002022, line 2, T2) rolled 8%. Both are placed, so the rolls are read; line 2 is Duration (owner).
        const std::string motionLog =
            "[2026.10.28] TLLua: Display: [Game] ItemChange@ Add Id=7143_aa BagNum=1 in PageId=-6 SlotId=1\n"
            "[2026.10.28] TLLua: Display: [Game] ItemChange@ Add Id=8002_bb BagNum=1 in PageId=-6 SlotId=101\n"
            "+dressSkillItems+1+Item+Level [20]\n"
            "|               | |    +BaseId [8002]\n"
            "|               | |    +Id [8002_bb]\n"
            "|               | |    +Prefix+1+Id [771002001]\n"
            "|               | |    |      +2+Id [771002022]\n"
            "|               | |    |      | +DynArgs+1 [8.0]\n";
        const auto motion = gamelog::importCharacter(motionLog, skillJson, boards, readJson(json / "hero_traits.json"), memoryIds);
        const nlohmann::json motionEntry = motion.skills.is_object() ? motion.skills["active"][0]["supports"][0] : nlohmann::json();
        std::cout << "    imported Perpetual Motion: " << motionEntry.dump() << "\n";
        check(motionEntry.value("name", "") == "Activation Medium: Perpetual Motion" && !motionEntry.contains("_keep") &&
                  motionEntry.value("values", nlohmann::json()) == nlohmann::json::array({8.0}),
              "a medium affix with no roll (Perpetual Motion's trigger line) no longer stops its rolls being read");
        check(motionEntry.value("bonus", "") == "duration" && !motionEntry.contains("_bonus"),
              "a medium's bonus line 2 in its affix id is Duration, so the import does not ask for it");
        // Line 1 (an inventory Preparation, 771000011) reads as Cooldown, with a note until it is checked in game.
        const std::string cooldownLog =
            "[2026.10.28] TLLua: Display: [Game] ItemChange@ Add Id=7143_aa BagNum=1 in PageId=-6 SlotId=1\n"
            "[2026.10.28] TLLua: Display: [Game] ItemChange@ Add Id=8000_cc BagNum=1 in PageId=-6 SlotId=101\n"
            "+dressSkillItems+1+Item+Level [20]\n"
            "|               | |    +BaseId [8000]\n"
            "|               | |    +Id [8000_cc]\n"
            "|               | |    +Prefix+1+Id [771000002]\n"
            "|               | |    |      | +DynArgs+1 [6.0]\n"
            "|               | |    |      +2+Id [771000011]\n"
            "|               | |    |      | +DynArgs+1 [15.0]\n";
        const auto cooldown = gamelog::importCharacter(cooldownLog, skillJson, boards, readJson(json / "hero_traits.json"), memoryIds);
        const nlohmann::json cooldownEntry = cooldown.skills.is_object() ? cooldown.skills["active"][0]["supports"][0] : nlohmann::json();
        for (const auto& n : cooldown.skillNotes) std::cout << "    cooldown note: " << n << "\n";
        check(cooldownEntry.value("bonus", "") == "cooldown" && !cooldownEntry.contains("_cooldown_assumed") &&
                  std::any_of(cooldown.skillNotes.begin(), cooldown.skillNotes.end(), [](const std::string& n) { return n.find("read as Cooldown Recovery Speed") != std::string::npos; }),
              "a medium's bonus line 1 reads as Cooldown Recovery Speed, with a note (not yet checked in game)");
        // A log with two characters (the owner's 15:40 log held four): every part reads the last one only, from the
        // login after the other character's last record.
        const std::string twoCharacters =
            "[1] ----Socket SendMessage STT----GetPlayerData@@\n"
            "+player+Level [98]\n"
            "|      +PlayerId [111]\n"
            "|      +HeroPurchaseId [8003]\n"
            "+heroCharacterv3OverView+treeActivatedNodes+1+node_id [1320013]\n"
            "|                       |                  | +matched_slot [1]\n"
            "[2] ----Socket SendMessage STT----GetPlayerData@@\n"
            "+player+Level [99]\n"
            "|      +PlayerId [222]\n"
            "|      +HeroId [1800]\n"
            "|      +HeroPurchaseId [18001]\n"
            "+heroCharacterv3OverView+reminiscenceOverView+reminiscence+1+state [Unlocked]\n"
            "|                       |                    |            | +index [1]\n";
        const std::size_t sageStart = gamelog::lastCharacterStart(twoCharacters);
        check(twoCharacters.compare(sageStart, 3, "[2]") == 0, "the import starts at the last character's first login");
        const std::string sageText = twoCharacters.substr(sageStart);
        const nlohmann::json heroIds = {{"heroes", {{"18001", "Licorice_Note"}, {"8003", "The_Ultimate_One"}}}};
        const auto sage = gamelog::importCharacter(sageText, skillJson, boards, readJson(json / "hero_traits.json"), heroIds);
        nlohmann::json sageBuild = {{"hero", "Spacetime Witness|Youga"}, {"traits", {{"tree", "The_Ultimate_One"}, {"picks", {"I Meet the Selves", "", ""}}}},
                                    {"hero_memories", {{{"slot", "Origin"}, {"name", "Memory of Origin"}}, {{"slot", "Discipline"}, {"name", "Memory of Discipline"}}}}};
        const auto sageNotes = gamelog::applyCharacter(sageBuild, sage);
        check(sageBuild["hero_memories"].size() == 1 && sageBuild["hero_memories"][0].value("slot", "") == "Discipline" &&
                  !sageNotes.empty() && sageNotes.back().find("no memory equipped") != std::string::npos,
              "an unlocked Hero Memory slot with nothing in it removes the build's memory there, with a note");
        std::cout << "    hero from its id: " << sageBuild["hero"].dump() << " " << sageBuild["traits"].dump() << "\n";
        check(sageBuild.value("hero", "") == "Scent Weaver|Sage" && sageBuild["traits"].value("tree", "") == "Licorice_Note" &&
                  sageBuild["traits"]["picks"] == nlohmann::json::array({"", "", ""}),
              "with no picked traits in the log, the hero and its trait tree come from the login's HeroPurchaseId");
        nlohmann::json sameTree = {{"hero", "Scent Weaver|Sage"}, {"traits", {{"tree", "Licorice_Note"}, {"picks", {"Pungent Stimulant Salt", "", ""}}}}};
        gamelog::applyCharacter(sameTree, sage);
        check(sameTree["traits"]["picks"][0] == "Pungent Stimulant Salt", "the build's picks stay when it has the same trait tree");
        {
            // A re-import keeps the Scent Bottle's Ingredients (the log has none), but a Module's affixes come from the log.
            nlohmann::json elixirBefore = {{"skills", {{"active", {{{"name", "Scorpion Stinger Distillate"}, {"ingredients", {"Husk"}}},
                                                             {{"name", "Module: Ratlin Stormer Captain"},
                                                              {"module_affixes", {"Agile Protocol", "Cold Protocol", "Fire Protocol"}},
                                                              {"module_ultimate", true}}}}}}};
            gamelog::Character again;
            again.skills = {{"active", {{{"name", "Scorpion Stinger Distillate"}},
                                        {{"name", "Module: Ratlin Stormer Captain"}, {"module_affix_ids", {772000021, 772000018}}}}},
                            {"passive", nlohmann::json::array()}};
            gamelog::applyCharacter(elixirBefore, again);
            const nlohmann::json& active = elixirBefore["skills"]["active"];
            check(active[0]["ingredients"] == nlohmann::json::array({"Husk"}) && !active[1].contains("module_affixes") &&
                      !active[1].contains("module_ultimate") && active[1].contains("module_affix_ids"),
                  "a re-import keeps the Ingredients and takes a Module's affixes from the log, not the old names");
        }
        check(canvasTier(skillJson[barb], nlohmann::json::object({{"name", barb}})) == "1",
              "a canvas support saved before tiers reads as the tier its card text shows (T1)");
    }

    // Dev hook: TOB_GAMELOG=<UE_game.log> (and TOB_ITEM_IDS=<item_ids.json>, else data's) prints that log's import.
    if (const char* logPath = env("TOB_GAMELOG")) {
        std::cout << std::unitbuf;   // a crash in the import still shows how far it got
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::ifstream in(logPath, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        text.erase(0, gamelog::lastCharacterStart(text));   // as the app does
        const char* idsPath = env("TOB_ITEM_IDS");
        const nlohmann::json ids = idsPath ? readJson(idsPath) : data.itemIds;
        nlohmann::json logBuild = nlohmann::json::object();
        GearEditor logTab(data);
        logTab.setBuild(&logBuild);
        std::vector<std::pair<std::string, nlohmann::json>> items;
        std::vector<int> energy;
        for (const auto& i : gamelog::importGear(gamelog::wornItems(text), data, ids)) {
            for (const auto& n : i.notes) std::cout << "  note: " << n << "\n";
            if (!i.craft.is_null()) {
                items.push_back({i.slot, i.craft});
                energy.push_back(i.energy);
            }
        }
        logTab.importItems(items, energy);
        for (const auto& it : logBuild["items"]) std::cout << "  " << it.dump() << "\n";
        const nlohmann::json boards = readJson(json / "talent_boards.json");
        const auto character = gamelog::importCharacter(text, readJson(json / "skills.json"), boards, readJson(json / "hero_traits.json"), ids,
                                                        data.prisms);
        std::cout << "  skills: " << character.skills.dump() << "\n";
        for (const auto* list : {&character.skillNotes, &character.talentNotes, &character.heroNotes})
            for (const auto& n : *list) std::cout << "  note: " << n << "\n";
        gamelog::applyCharacter(logBuild, character);
        std::cout << "  talents: " << logBuild["talents"].dump() << "\n  hero: " << logBuild["hero"].dump()
                  << "\n  traits: " << logBuild["traits"].dump() << "\n  memories: " << logBuild["hero_memories"].dump() << "\n";
        for (const QString& p : TalentEditor::problems(logBuild, boards)) std::cout << "  talent problem: " << p.toStdString() << "\n";
        for (const auto& t : logBuild["talents"])
            if (t.contains("prism")) std::cout << "  prism on " << t.value("board", "") << ": " << t["prism"].dump() << "\n";
        // The game's sheet beside the engine's rows of the owner's build, by name.
        {
            std::map<std::string, std::vector<double>> gameRows;
            for (const auto& s : gamelog::gameSheet(text, character.heroId)) gameRows.try_emplace(QString::fromStdString(s.name).toLower().toStdString(), s.values);
            const auto r = tob::calculateMainSkillDps(tob::loadBuild(game, readJson(dataDir / "builds" / "youga_ultimate_one.json")));
            int matched = 0;
            for (const auto& s : r.sheet) {
                const auto g = gameRows.find(QString::fromStdString(s.name).toLower().toStdString());
                std::cout << "  sheet " << s.group << " / " << s.name << ": " << s.value;
                if (g != gameRows.end()) {
                    ++matched;
                    std::cout << "   game " << nlohmann::json(g->second).dump();
                }
                std::cout << "\n";
            }
            std::printf("  sheet rows with a game value: %d of %zu (the game logs %zu stats)\n", matched, r.sheet.size(), gameRows.size());
        }
        // The same character over the owner's saved build: what changes, and the DPS before and after.
        nlohmann::json own = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        const double ownBefore = tob::buildDps(game, own);
        for (const auto& n : gamelog::applyCharacter(own, character)) std::cout << "  left (own build): " << n << "\n";
        // As the app does next: the Hero tab writes the trait nodes, then the trait's Clockwork Core is placed.
        HeroEditor ownHero(game.traits, data.crafting);
        ownHero.setBuild(&own);
        ownHero.refreshMemoryLines();
        std::cout << "  memories over the own build: " << own["hero_memories"].dump() << "\n";
        SkillsEditor::applyTraitSupports(own, game.skills, game.traits);
        try {
            std::printf("  own build DPS %.4gT, with the log's skills, talents and traits %.4gT\n", ownBefore / 1e12,
                        tob::buildDps(game, own) / 1e12);
        } catch (const std::exception& e) {
            std::cout << "  imported DPS failed: " << e.what() << "\n";
        }
        {
            // The log's slates over the owner's build: placed, with their mods; the Slates tab fills in the copies.
            nlohmann::json slateOwn = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            std::vector<std::string> slateNotes;
            slateOwn["slates"] = gamelog::importSlates(text, boards, ids, data.slates, slateOwn["slates"], slateNotes);
            for (const auto& n : slateNotes) std::cout << "  slate note: " << n << "\n";
            SlateEditor slateTab(data.slates);
            slateTab.setBuild(&slateOwn);
            for (const auto& s : slateOwn["slates"])
                std::cout << "  slate " << s.value("name", "") << " " << s.value("shape", "") << " rot " << s.value("rotation", 0)
                          << (s.value("flip", false) ? " flipped" : "") << " at " << s.value("cell", nlohmann::json()).dump() << ": "
                          << s.value("lines", nlohmann::json::array()).dump() << " cores "
                          << s.value("core_talents", nlohmann::json::array()).dump() << "\n";
            for (const QString& p : SlateEditor::problems(slateOwn)) std::cout << "  slate problem: " << p.toStdString() << "\n";
            std::printf("  only the log's slates: %.4gT\n", tob::buildDps(game, slateOwn) / 1e12);
        }
        {
            // The log's Pact page over the owner's build.
            nlohmann::json pactOwn = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            std::vector<std::string> pactNotes;
            const nlohmann::json pacts = gamelog::importPacts(text, ids, data.fates, readJson(json / "pactspirit_ids_owner.json")["servants"],
                                                              pactNotes);
            for (const auto& n : gamelog::applyPacts(pactOwn, pacts)) pactNotes.push_back(n);
            for (const auto& n : pactNotes) std::cout << "  pact note: " << n << "\n";
            PactEditor::writeLines(pactOwn, data.pactspirits, data.fates);
            for (const auto& p : pactOwn["pactspirits"]) std::cout << "  pact " << p.value("name", "") << ": " << p["fates"].dump() << "\n";
            std::printf("  only the log's Pactspirits: %.4gT\n", tob::buildDps(game, pactOwn) / 1e12);
        }
        for (const char* part : {"skills", "talents", "traits", "memories"}) {
            nlohmann::json one = readJson(dataDir / "builds" / "youga_ultimate_one.json");
            gamelog::Character only;
            if (std::string(part) == "skills") only.skills = character.skills;
            if (std::string(part) == "talents") only.talents = character.talents;
            if (std::string(part) == "traits") {
                only.hero = character.hero;
                only.traits = character.traits;
                only.memoryLevels = character.memoryLevels;
            }
            if (std::string(part) == "memories") {
                only.memoryLevels = character.memoryLevels;
                only.memories = character.memories;
            }
            gamelog::applyCharacter(one, only);
            HeroEditor oneHero(game.traits, data.crafting);
            oneHero.setBuild(&one);
            oneHero.refreshMemoryLines();
            SkillsEditor::applyTraitSupports(one, game.skills, game.traits);
            std::printf("  only the log's %s: %.4gT\n", part, tob::buildDps(game, one) / 1e12);
        }
    }

    {
        // Loading a build through the tabs (as the window's applyBuild does) tidies older files; loading the tidied
        // build again must leave it as it is, or Undo back to the opened build shows "unsaved changes" (bug review,
        // 2026-11-03).
        std::cout << "loading twice\n";
        HeroEditor heroTab(game.traits, data.crafting);
        TalentEditor talents(game.boards, data.prisms);
        SlateEditor slateTabs(data.slates);
        PactEditor pacts(data.pactspirits, data.fates);
        FollowerEditor followers(data.followers, game.skills);
        SkillsEditor skillTabs(game.skills, game.traits);
        GearEditor gearTabs(data);
        UpgradesPage upgrades(game);
        auto load = [&](nlohmann::json& b, bool keepView) {
            heroTab.setBuild(&b);
            talents.setBuild(&b);
            slateTabs.setBuild(&b, keepView);
            pacts.setBuild(&b);
            followers.setBuild(&b, keepView);
            skillTabs.setBuild(&b, keepView);
            gearTabs.setBuild(&b, keepView);
            if (SkillsEditor::applyGrantedMain(b, game.skills)) skillTabs.setBuild(&b, keepView);
            upgrades.setBuild(&b);
        };
        for (const auto& entry : std::filesystem::directory_iterator(dataDir / "builds")) {
            if (entry.path().extension() != ".json") continue;
            nlohmann::json once = readJson(entry.path());
            load(once, false);
            nlohmann::json twice = once;
            load(twice, true);
            if (once != twice) std::cout << "  changed by the second load: " << nlohmann::json::diff(once, twice).dump().substr(0, 600) << "\n";
            check(once == twice, entry.path().filename().string() + " is unchanged by loading it again");
        }
        // An older file: slates saved before kinds, a Z shape and a turned Space Rift.
        nlohmann::json older = readJson(dataDir / "builds" / "youga_ultimate_one.json");
        for (auto& s : older["slates"]) s.erase("kind");
        older["slates"].push_back({{"name", "Old slate (Z, Lv86)"}, {"lines", {"+10% Spell Damage"}}});
        older["slates"].push_back({{"name", "Old rift"}, {"shape", "Space Rift"}, {"rotation", 1}, {"lines", nlohmann::json::array()}});
        load(older, false);
        nlohmann::json olderAgain = older;
        load(olderAgain, true);
        check(older == olderAgain && older["slates"][older["slates"].size() - 2].value("shape", "") == "S",
              "an older build file is tidied once and unchanged by loading it again");
    }

    std::cout << (failures ? "FAILED" : "all passed") << "\n";
    return failures ? 1 : 0;
}
