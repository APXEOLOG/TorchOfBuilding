#include "SlateEditor.h"
#include "Searchable.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <set>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

using Cell = std::pair<int, int>;

// Base cells (column, row) of each shape before flipping and rotation. God slates are Tetris shapes; S and Z
// are one shape, flipped (owner). Named legendary slates have fixed shapes, read from the owner's screenshots.
const std::map<std::string, std::vector<Cell>>& shapes() {
    static const std::map<std::string, std::vector<Cell>> k = {
        {"L", {{0, 0}, {0, 1}, {0, 2}, {1, 2}}},
        {"T", {{0, 0}, {1, 0}, {2, 0}, {1, 1}}},
        {"Box", {{0, 0}, {1, 0}, {0, 1}, {1, 1}}},
        {"S", {{1, 0}, {2, 0}, {0, 1}, {1, 1}}},
        {"1x1", {{0, 0}}},
        {"Fallen Starlight", {{0, 0}, {0, 1}}},
        {"A Corner of Divinity", {{0, 0}, {0, 1}, {1, 1}}},
        {"Space Rift", {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}}},
        {"Pedigree of Gods", {{0, 0}, {1, 0}, {0, 1}, {1, 1}, {2, 1}, {1, 2}, {2, 2}}},
        {"Residence of Stars", {{2, 0}, {0, 1}, {1, 1}, {2, 1}, {1, 2}, {2, 2}, {3, 2}, {1, 3}}},
    };
    return k;
}

// Shapes that look the same flipped.
bool symmetric(const std::string& shape) { return shape == "T" || shape == "Box" || shape == "1x1" || shape == "Fallen Starlight" || shape == "Space Rift"; }

const QColor kSlateColours[] = {QColor(52, 101, 164), QColor(115, 72, 160), QColor(46, 139, 87),  QColor(178, 120, 30),
                                QColor(160, 60, 70),  QColor(40, 130, 140), QColor(120, 120, 50), QColor(150, 80, 130),
                                QColor(90, 90, 160),  QColor(60, 120, 60)};

// The six god slates (owner). A god slate rolls its god's talents and its professions' talents; there are no
// profession slates. Each god's colour: Knowledge blue, Deception purple, War red, Machines light blue,
// Hunting green, Might light brown.
struct God {
    const char* name;
    QColor colour;
    std::vector<std::string> professions;
};
const std::vector<God>& gods() {
    static const std::vector<God> k = {
        {"Goddess of Knowledge", QColor(45, 95, 205), {"Magister", "Arcanist", "Elementalist", "Prophet"}},
        {"Goddess of Deception", QColor(130, 70, 185), {"Shadowmaster", "Psychic", "Warlock", "Lich"}},
        {"God of War", QColor(185, 50, 50), {"Shadowdancer", "Ronin", "Ranger", "Sentinel"}},
        {"God of Machines", QColor(90, 180, 230), {"Machinist", "Steel Vanguard", "Alchemist", "Artisan"}},
        {"Goddess of Hunting", QColor(50, 150, 70), {"Marksman", "Bladerunner", "Druid", "Assassin"}},
        {"God of Might", QColor(175, 135, 85), {"The Brave", "Onslaughter", "Warlord", "Warrior"}},
    };
    return k;
}

// The god a pool name belongs to (a god or one of its professions); null for anything else.
const God* godOf(const std::string& pool) {
    for (const God& g : gods())
        if (pool == g.name || std::find(g.professions.begin(), g.professions.end(), pool) != g.professions.end()) return &g;
    return nullptr;
}

// The slates.json pools a god slate rolls from.
std::vector<std::string> poolKeys(const std::string& god) {
    const God* g = godOf(god);
    if (!g) return {god};
    std::vector<std::string> keys = {g->name};
    keys.insert(keys.end(), g->professions.begin(), g->professions.end());
    return keys;
}

// Named slates (owner): kind, fixed shape and copying side. Only god slates and custom lines pick a shape.
struct NamedSlate {
    const char* name;
    const char* kind;
    const char* shape;
    const char* side;
};
constexpr NamedSlate kNamed[] = {
    {"Pedigree of Gods", "legendary", "Pedigree of Gods", ""},
    {"Fallen Starlight", "legendary", "Fallen Starlight", ""},
    {"A Corner of Divinity", "legendary", "A Corner of Divinity", ""},
    {"Sparks of Moth Fire", "sparks", "1x1", "Up"},
    {"When Sparks Set the Prairie Ablaze", "sparks", "1x1", "All"},
    {"Space Rift", "sparks", "Space Rift", "RiftLeft"},
    {"Residence of Stars", "sparks", "Residence of Stars", "Residence"},
};

const NamedSlate* namedSlate(const std::string& name) {
    for (const NamedSlate& n : kNamed)
        if (name == n.name) return &n;
    return nullptr;
}

// A named slate from a free-text title such as "Fallen Starlight (Lv93)" (older build files).
const NamedSlate* namedByTitle(const std::string& title) {
    if (title.find("Prairie") != std::string::npos) return namedSlate("When Sparks Set the Prairie Ablaze");
    for (const NamedSlate& n : kNamed)
        if (title.rfind(n.name, 0) == 0) return &n;
    return nullptr;
}

// What the "Slate" box shows: "god", "custom" or a named slate.
std::string slateType(const nlohmann::json& s) {
    const std::string kind = s.value("kind", "custom");
    if (kind == "god" || kind == "custom") return kind;
    if (const NamedSlate* n = namedSlate(s.value("slate", ""))) return n->name;
    if (kind == "sparks") {
        const std::string side = s.value("side", "Up");
        return side == "All"         ? "When Sparks Set the Prairie Ablaze"
               : side == "Residence" ? "Residence of Stars"
               : side.rfind("Rift", 0) == 0 ? "Space Rift"
                                       : "Sparks of Moth Fire";
    }
    const NamedSlate* n = namedByTitle(s.value("name", ""));
    return n && std::string(n->kind) == "legendary" ? n->name : "Pedigree of Gods";
}

// Mod rules of the legendary slates (owner): core talents only through Pedigree of Gods' own 1 or 2 core
// talent pickers; Pedigree of Gods has 4 mods in total, counting those core talents; Fallen Starlight at most 2 Legendary Medium talents; A Corner of Divinity only Legendary
// Medium talents, at most 2.
int modLimit(const std::string& type, int coreCount) {
    if (type == "Pedigree of Gods") return 4 - coreCount;
    if (type == "A Corner of Divinity") return 2;
    return -1;
}

bool modAllowed(const std::string& type, const std::string& kind, int legendaryMods) {
    if (kind == "core") return false;
    if (type == "A Corner of Divinity") return kind == "legendary";
    if (type == "Fallen Starlight" && kind == "legendary") return legendaryMods < 2;
    return true;
}

// The named slate whose fixed shape this slate has, if any (custom slates by their title).
const NamedSlate* fixedShape(const nlohmann::json& s) {
    const std::string kind = s.value("kind", "custom");
    if (kind == "god") return nullptr;
    if (kind == "custom") return namedByTitle(s.value("name", ""));
    return namedSlate(slateType(s));
}

// Slate colours (owner): legendary slates yellow, Prairie pink, god slates their god's colour. Custom-line
// slates take the colour their title names; anything else cycles through kSlateColours.
QColor slateColour(const nlohmann::json& slate, std::size_t index) {
    static const QColor yellow(205, 170, 40), pink(220, 100, 170);
    const std::string type = slateType(slate);
    std::string god = slate.value("god", "");
    if (type == "custom") {
        const std::string title = slate.value("name", "");
        if (const NamedSlate* n = namedByTitle(title)) return std::string(n->side) == "All" ? pink : yellow;
        for (const God& g : gods())
            if (title.find(g.name) != std::string::npos) return g.colour;   // "Goddess of Knowledge's Divinity (Z)"
    } else if (type == "When Sparks Set the Prairie Ablaze") {
        return pink;
    } else if (type != "god") {
        return yellow;
    }
    if (const God* g = godOf(god)) return g->colour;
    return kSlateColours[index % std::size(kSlateColours)];
}

QStringList splitLines(const std::string& text) {
    QStringList out;
    for (const QString& part : qs(text).split(" | "))
        if (!part.trimmed().isEmpty()) out << part.trimmed();
    return out;
}

} // namespace

std::vector<Cell> SlateEditor::shapeCells(const std::string& shape, int rotation, Cell cell, bool flip) {
    std::vector<Cell> out;
    if (!shapes().contains(shape)) return out;
    std::vector<Cell> pts = shapes().at(shape);
    if (flip)
        for (Cell& p : pts) p.first = -p.first;   // mirrored left to right
    for (int r = 0; r < ((rotation % 4) + 4) % 4; ++r)
        for (Cell& p : pts) p = {-p.second, p.first};   // a quarter turn clockwise
    int minC = 99, minR = 99;
    for (const Cell& p : pts) {
        minC = std::min(minC, p.first);
        minR = std::min(minR, p.second);
    }
    for (const Cell& p : pts) out.push_back({p.first - minC + cell.first, p.second - minR + cell.second});
    return out;
}

// Rows of 2, 4, 6, 6, 4, 2 cells, centred on a 6-wide grid (owner).
bool SlateEditor::onBoard(Cell cell) {
    const auto [c, r] = cell;
    if (r < 0 || r > 5 || c < 0 || c > 5) return false;
    const int inset = (r == 0 || r == 5) ? 2 : (r == 1 || r == 4) ? 1 : 0;
    return c >= inset && c <= 5 - inset;
}

namespace {

std::vector<Cell> cellsOf(const nlohmann::json& slate) {
    const auto cell = slate.value("cell", std::vector<int>{});
    if (cell.size() != 2 || slate.value("shape", "").empty()) return {};
    return SlateEditor::shapeCells(slate.value("shape", ""), slate.value("rotation", 0), {cell[0], cell[1]},
                                   slate.value("flip", false));
}

// Copying slates (owner), by "side": Sparks of Moth Fire (Up/Down/Left/Right) copies the bottom mod of the slate
// on that side; Prairie ("All") the bottom mod of every slate touching it; Space Rift (RiftLeft/RiftRight, two
// variants) the Medium, Legendary Medium and Ultimate Nether King talents of the slate on its left or right;
// Residence of Stars ("Residence") the Medium talents (not Legendary Medium) of every slate touching it.
bool isRift(const std::string& side) { return side == "RiftLeft" || side == "RiftRight"; }
bool copiesTalents(const std::string& side) { return isRift(side) || side == "Residence"; }

// Slates touching a copying slate on its copying side(s).
std::set<int> touching(const nlohmann::json& slates, std::size_t copier) {
    const auto mine = cellsOf(slates[copier]);
    const std::string side = slates[copier].value("side", "Up");
    std::vector<Cell> steps;
    if (side == "All" || side == "Residence") {
        steps = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
    } else if (isRift(side)) {
        // ASSUMED: left and right turn with the slate (an upright Space Rift's left is the board's left).
        Cell step = side == "RiftLeft" ? Cell{-1, 0} : Cell{1, 0};
        for (int r = 0; r < ((slates[copier].value("rotation", 0) % 4) + 4) % 4; ++r) step = {-step.second, step.first};
        steps = {step};
    } else {
        steps = {side == "Down" ? Cell{0, 1} : side == "Left" ? Cell{-1, 0} : side == "Right" ? Cell{1, 0} : Cell{0, -1}};
    }
    std::set<int> found;
    for (const Cell& step : steps)
        for (const Cell& c : mine) {
            const Cell n{c.first + step.first, c.second + step.second};
            if (std::find(mine.begin(), mine.end(), n) != mine.end()) continue;
            for (std::size_t i = 0; i < slates.size(); ++i) {
                if (i == copier) continue;
                const auto cells = cellsOf(slates[i]);
                if (std::find(cells.begin(), cells.end(), n) != cells.end()) found.insert(static_cast<int>(i));
            }
        }
    return found;
}

// A slate's bottom mod as lines; empty when it is a core talent, which cannot be copied (owner).
QStringList bottomMod(const nlohmann::json& slate) {
    const std::string kind = slate.value("kind", "custom");
    if (kind == "legendary") {
        const auto mods = slate.value("mods", nlohmann::json::array());
        if (mods.empty() || mods.back().value("kind", "") == "core") return {};
        return splitLines(mods.back().value("text", ""));
    }
    if (kind == "god") {
        const auto branded = slate.value("branded", nlohmann::json::array());
        const auto fixed = slate.value("fixed", nlohmann::json::array());
        if (!branded.empty()) return splitLines(branded.back().get<std::string>());
        if (!fixed.empty()) return splitLines(fixed.back().get<std::string>());
        return {};
    }
    if (kind == "sparks") return {};   // copied lines are not copied again
    const auto lines = slate.value("lines", nlohmann::json::array());
    return lines.empty() ? QStringList{} : QStringList{qs(lines.back().get<std::string>())};
}

// A mod's talent class from its pool kind and node name: "medium", "legendary" (Legendary Medium), "ultimate"
// (Ultimate Nether King) or other.
std::string talentClass(const std::string& kind, const std::string& name) {
    if (name == "Ultimate Nether King Talent Node") return "ultimate";
    if (kind == "legendary" || name == "Legendary Medium Nether King Talent Node") return "legendary";
    if (kind == "medium" || name == "Medium Nether King Talent Node") return "medium";
    return "other";
}

} // namespace

QStringList SlateEditor::problems(const nlohmann::json& build) {
    QStringList out;
    const auto slates = build.value("slates", nlohmann::json::array());
    std::map<Cell, int> taken;
    std::map<std::string, int> divinity;
    for (std::size_t i = 0; i < slates.size(); ++i) {
        const auto& s = slates[i];
        const QString name = QString("Slate %1 (%2)").arg(i + 1).arg(qs(s.value("name", "")));
        const auto cells = cellsOf(s);
        if (cells.empty()) out << name + " is not placed on the board";
        for (const Cell& c : cells) {
            if (!onBoard(c)) {
                out << name + " sticks out of the board";
                break;
            }
            if (taken.contains(c)) {
                out << QString("%1 overlaps slate %2").arg(name).arg(taken[c] + 1);
                break;
            }
            taken[c] = static_cast<int>(i);
        }
        const std::string kind = s.value("kind", "custom");
        const std::string title = s.value("name", "");
        if (kind == "legendary") {
            int cores = 0, legendary = 0;
            const auto mods = s.value("mods", nlohmann::json::array());
            for (const auto& m : mods) {
                cores += m.value("kind", "") == "core";
                legendary += m.value("kind", "") == "legendary";
            }
            const bool pedigree = title.find("Pedigree") != std::string::npos;
            if (cores > 0 && !pedigree) out << name + ": core talents only roll on Pedigree of Gods";
            if (pedigree && cores > 2) out << name + ": at most 2 core talents";
            if (pedigree && mods.size() > 4) out << name + QString(": %1 mods, Pedigree of Gods has 4").arg(mods.size());
            if (title.find("Fallen Starlight") != std::string::npos && legendary > 2)
                out << name + ": at most 2 legendary mods on Fallen Starlight";
        }
        if (kind == "sparks") {
            const auto sources = touching(slates, i);
            const bool all = s.value("side", "Up") == "All" || s.value("side", "Up") == "Residence";
            if (sources.empty()) out << name + (all ? ": no slate touches it" : ": no slate touches its " + qs(s.value("side", "Up")).toLower() + " side");
            if (!all && sources.size() > 1) out << name + ": more than one slate touches its side";
            for (int src : sources)
                if (!copiesTalents(s.value("side", "Up")) && bottomMod(slates[src]).isEmpty() &&
                    slates[src].value("kind", "") != "sparks")
                    out << QString("%1: slate %2's bottom mod is a core talent and cannot be copied").arg(name).arg(src + 1);
        }
        for (const auto& l : s.value("lines", nlohmann::json::array()))
            if (l.get<std::string>().find("Max Active Divinity: 1") != std::string::npos) ++divinity[l.get<std::string>()];
    }
    for (const auto& [line, count] : divinity)
        if (count > 1)
            out << QString("\"%1\" is on %2 slates but applies once (Max Active Divinity 1)").arg(qs(line)).arg(count);
    return out;
}

SlateEditor::SlateEditor(const nlohmann::json& data, QWidget* parent) : QWidget(parent), data_(data) {
    auto* outer = new QHBoxLayout(this);

    // Board.
    auto* boardBox = new QGroupBox("Board");
    auto* boardLayout = new QVBoxLayout(boardBox);
    auto* grid = new QGridLayout;
    grid->setSpacing(4);
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c) {
            auto* b = new QToolButton;
            b->setFixedSize(64, 64);
            b->setProperty("col", c);
            b->setProperty("row", r);
            b->installEventFilter(this);   // drag, click and right-click: see eventFilter()
            grid->addWidget(b, r, c);
            cells_[c][r] = b;
            b->setVisible(onBoard({c, r}));
        }
    board_ = boardBox;
    boardLayout->addLayout(grid);
    auto* layoutRow = new QHBoxLayout;
    layoutButton_ = new QPushButton("Edit layout");
    layoutButton_->setToolTip("Move, turn and flip slates freely; the board is checked and applied when you press Done");
    cancelLayout_ = new QPushButton("Cancel");
    takeOff_ = new QPushButton("Take off board");
    layoutRow->addWidget(layoutButton_);
    layoutRow->addWidget(takeOff_);
    layoutRow->addWidget(cancelLayout_);
    layoutRow->addStretch(1);
    boardLayout->addLayout(layoutRow);
    connect(layoutButton_, &QPushButton::clicked, this, [this] { layoutMode_ ? finishLayout() : startLayout(); });
    connect(cancelLayout_, &QPushButton::clicked, this, [this] { cancelLayout(); });
    connect(takeOff_, &QPushButton::clicked, this, [this] { layoutKey(Qt::Key_Delete); });
    cancelLayout_->setVisible(false);
    takeOff_->setVisible(false);
    auto* hint = new QLabel("Click a slate to select it. Use Edit layout to move, turn, flip or place slates.");
    hint->setWordWrap(true);
    boardLayout->addWidget(hint);
    notice_ = new QLabel;
    notice_->setWordWrap(true);
    notice_->setStyleSheet("color: #e0a030");
    notice_->setVisible(false);
    boardLayout->addWidget(notice_);
    warnings_ = new QLabel;
    warnings_->setWordWrap(true);
    warnings_->setStyleSheet("color: #e05555");
    boardLayout->addWidget(warnings_);
    boardLayout->addStretch(1);
    outer->addWidget(boardBox);

    // Slate list and details.
    auto* side = new QVBoxLayout;
    list_ = new QListWidget;
    list_->setMaximumHeight(170);
    side->addWidget(list_);
    auto* buttons = new QHBoxLayout;
    auto* add = addSlate_ = new QPushButton("Add slate");
    auto* remove = removeSlate_ = new QPushButton("Remove slate");
    buttons->addWidget(add);
    buttons->addWidget(remove);
    side->addLayout(buttons);

    auto* form = new QFormLayout;
    name_ = new QLineEdit;
    kind_ = new QComboBox;
    kind_->addItem("God slate", "god");
    for (const NamedSlate& n : kNamed) kind_->addItem(n.name, n.name);
    kind_->addItem("Custom lines", "custom");
    shape_ = new QComboBox;
    shape_->addItem("(not placed)", QString());
    // God slates are Tetris shapes; 1x1 is only for Sparks of Moth Fire and Prairie (owner).
    for (const char* s : {"L", "T", "Box", "S"}) shape_->addItem(s == std::string("S") ? "S / Z" : s, s);
    flip_ = new QCheckBox("Flip");
    rotation_ = new QSpinBox;
    rotation_->setRange(0, 3);
    rotation_->setSuffix(" x 90°");
    rotation_->setWrapping(true);
    col_ = new QSpinBox;
    col_->setRange(0, 5);
    row_ = new QSpinBox;
    row_->setRange(0, 5);
    auto* place = new QHBoxLayout;
    place->addWidget(shape_);
    place->addWidget(new QLabel("Rotate"));
    place->addWidget(rotation_);
    place->addWidget(flip_);
    place->addWidget(new QLabel("Column"));
    place->addWidget(col_);
    place->addWidget(new QLabel("Row"));
    place->addWidget(row_);
    form->addRow("Name", name_);
    form->addRow("Slate", kind_);
    form->addRow("Placement", place);
    side->addLayout(form);

    godPage_ = new QWidget;
    auto* godForm = new QFormLayout(godPage_);
    godForm->setContentsMargins(0, 0, 0, 0);
    god_ = new QComboBox;
    for (const God& g : gods()) god_->addItem(g.name);
    godForm->addRow("God", god_);
    for (int i = 0; i < 2; ++i) {
        fixed_[i] = new QComboBox;
        makeSearchable(fixed_[i]);
        godForm->addRow(QString("Fixed mod %1").arg(i + 1), fixed_[i]);
    }
    for (int i = 0; i < 3; ++i) {
        branded_[i] = new QComboBox;
        makeSearchable(branded_[i]);
        godForm->addRow(QString("Branded mod %1").arg(i + 1), branded_[i]);
    }
    side->addWidget(godPage_);

    legendaryPage_ = new QWidget;
    auto* legLayout = new QVBoxLayout(legendaryPage_);
    legLayout->setContentsMargins(0, 0, 0, 0);
    // Pedigree of Gods: 1 or 2 core talents from the god and profession talent trees.
    pedigreeBox_ = new QWidget;
    auto* pedigreeForm = new QFormLayout(pedigreeBox_);
    pedigreeForm->setContentsMargins(0, 0, 0, 0);
    coreCount_ = new QComboBox;
    coreCount_->addItem("1 core talent", 1);
    coreCount_->addItem("2 core talents", 2);
    pedigreeForm->addRow("Core talents", coreCount_);
    for (int k = 0; k < 2; ++k) {
        pedigreeCore_[k] = new QComboBox;
        makeSearchable(pedigreeCore_[k]);
        pedigreeCore_[k]->addItem("(none)", QString());
        for (const God& g : gods())
            for (const std::string& tree : poolKeys(g.name))
                if (data_["pools"].contains(tree))
                    for (const auto& e : data_["pools"][tree])
                        if (e.value("kind", "") == "core") {
                            const QString label = tree == g.name ? QString("%1: %2").arg(qs(tree), qs(e.value("name", "")))
                                                                 : QString("%1 / %2: %3").arg(qs(g.name), qs(tree), qs(e.value("name", "")));
                            pedigreeCore_[k]->addItem(label, qs(e.value("name", "")));
                            pedigreeCore_[k]->setItemData(pedigreeCore_[k]->count() - 1,
                                                          qs(e.value("text", "")).replace(" | ", "\n"), Qt::ToolTipRole);
                        }
        pedigreeForm->addRow(QString("Core talent %1").arg(k + 1), pedigreeCore_[k]);
        connect(pedigreeCore_[k], &QComboBox::currentIndexChanged, this, [this] {
            if (!updating_) pedigreeEdited();
        });
    }
    connect(coreCount_, &QComboBox::currentIndexChanged, this, [this] {
        if (!updating_) pedigreeEdited();
    });
    legLayout->addWidget(pedigreeBox_);
    modsLabel_ = new QLabel;
    legLayout->addWidget(modsLabel_);
    mods_ = new QListWidget;
    legLayout->addWidget(mods_);
    auto* modButtons = new QHBoxLayout;
    auto* addMod = new QPushButton("Add mod");
    auto* removeMod = new QPushButton("Remove mod");
    modButtons->addWidget(addMod);
    modButtons->addWidget(removeMod);
    legLayout->addLayout(modButtons);
    side->addWidget(legendaryPage_);

    sparksPage_ = new QWidget;
    auto* sparksForm = new QFormLayout(sparksPage_);
    sparksForm->setContentsMargins(0, 0, 0, 0);
    side_ = new QComboBox;   // filled per slate in showSlate()
    sideLabel_ = new QLabel;
    sideLabel_->setWordWrap(true);
    sparksCopy_ = new QLabel;
    sparksCopy_->setWordWrap(true);
    sparksForm->addRow(sideLabel_, side_);
    sparksForm->addRow("Copied lines", sparksCopy_);
    side->addWidget(sparksPage_);

    customPage_ = new QWidget;
    auto* customLayout = new QVBoxLayout(customPage_);
    customLayout->setContentsMargins(0, 0, 0, 0);
    customLayout->addWidget(new QLabel("Lines, one per line, as shown in game"));
    lines_ = new QPlainTextEdit;
    customLayout->addWidget(lines_);
    side->addWidget(customPage_);
    side->addStretch(1);
    outer->addLayout(side, 1);

    connect(list_, &QListWidget::currentRowChanged, this, [this] {
        if (!updating_) {
            showSlate();
            refreshBoard();
        }
    });
    connect(add, &QPushButton::clicked, this, [this] {
        if (!build_) return;
        slates().push_back({{"name", "New slate"}, {"kind", "god"}, {"god", god_->itemText(0).toStdString()},
                            {"shape", "L"}, {"rotation", 0}, {"flip", false}, {"fixed", nlohmann::json::array()},
                            {"branded", nlohmann::json::array()}, {"lines", nlohmann::json::array()}});
        refresh();
        list_->setCurrentRow(list_->count() - 1);
        emit changed();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const int row = list_->currentRow();
        if (!build_ || row < 0) return;
        slates().erase(slates().begin() + row);
        updateSparks();
        refresh();
        emit changed();
    });
    for (QComboBox* box : {kind_, shape_, god_, side_})
        connect(box, &QComboBox::currentIndexChanged, this, [this] {
            if (!updating_) slateEdited();
        });
    for (QSpinBox* spin : {rotation_, col_, row_})
        connect(spin, &QSpinBox::valueChanged, this, [this] {
            if (!updating_) slateEdited();
        });
    for (QComboBox* box : fixed_)
        connect(box, &QComboBox::currentIndexChanged, this, [this] {
            if (!updating_) slateEdited();
        });
    for (QComboBox* box : branded_)
        connect(box, &QComboBox::currentIndexChanged, this, [this] {
            if (!updating_) slateEdited();
        });
    connect(name_, &QLineEdit::textChanged, this, [this] {
        if (!updating_) slateEdited();
    });
    connect(lines_, &QPlainTextEdit::textChanged, this, [this] {
        if (!updating_) slateEdited();
    });
    connect(flip_, &QCheckBox::toggled, this, [this] {
        if (!updating_) slateEdited();
    });
    addMod_ = addMod;
    connect(addMod, &QPushButton::clicked, this, [this] {
        nlohmann::json* s = selected();
        if (!s) return;
        const std::string type = slateType(*s);
        const auto mods = s->value("mods", nlohmann::json::array());
        const int limit = modLimit(type, s->value("core_count", 1));
        if (limit >= 0 && static_cast<int>(mods.size()) >= limit) return;   // the button is disabled then too
        const int legendary = static_cast<int>(std::count_if(mods.begin(), mods.end(), [](const nlohmann::json& m) {
            return m.value("kind", "") == "legendary";
        }));
        const QString pick = pickMod(type, legendary);
        if (pick.isEmpty()) return;
        // "[God] kind: text" back to its pool entry.
        for (auto it = data_["pools"].begin(); it != data_["pools"].end(); ++it)
            for (const auto& e : *it)
                if (pick == QString("[%1] %2: %3").arg(qs(it.key()), qs(e.value("kind", "")), qs(e.value("text", "")))) {
                    (*s)["mods"].push_back({{"god", it.key()}, {"kind", e.value("kind", "")}, {"text", e.value("text", "")},
                                            {"name", e.value("name", "")}});
                }
        slateEdited();
    });
    connect(removeMod, &QPushButton::clicked, this, [this] {
        nlohmann::json* s = selected();
        const int row = mods_->currentRow();
        if (!s || row < 0) return;
        (*s)["mods"].erase((*s)["mods"].begin() + row);
        slateEdited();
    });
}

void SlateEditor::setBuild(nlohmann::json* build) {
    build_ = build;
    if (!build_) return;
    // Older build files: slates without a kind keep their lines as custom slates.
    for (auto& s : slates()) {
        if (!s.contains("kind")) s["kind"] = "custom";
        if (s.value("shape", "") == "Z") s["shape"] = "S", s["flip"] = !s.value("flip", false);   // Z is a flipped S
        // There are no profession slates: a profession's pool is part of its god's slate (owner).
        if (s.value("kind", "") == "god")
            if (const God* g = godOf(s.value("god", ""))) s["god"] = g->name;
        // A custom slate's shape from its title: "Fallen Starlight (Lv93)", "Goddess of Knowledge's Divinity (Z, Lv86)".
        if (s.value("kind", "") == "custom" && !s.contains("shape")) {
            const std::string title = s.value("name", "");
            if (const NamedSlate* n = namedByTitle(title)) s["shape"] = n->shape;
            else if (title.find("(Z") != std::string::npos) s["shape"] = "S", s["flip"] = true;
            else if (title.find("(S") != std::string::npos) s["shape"] = "S";
            else if (title.find("(2x2") != std::string::npos) s["shape"] = "Box";
            else if (title.find("(L") != std::string::npos) s["shape"] = "L";
            else if (title.find("(T") != std::string::npos) s["shape"] = "T";
        }
    }
    updateSparks();   // copies follow the board as saved
    refresh();
    if (list_->count() > 0) list_->setCurrentRow(0);
}

nlohmann::json& SlateEditor::slates() {
    nlohmann::json& s = (*build_)["slates"];
    if (!s.is_array()) s = nlohmann::json::array();
    return s;
}

nlohmann::json* SlateEditor::selected() {
    const int row = list_->currentRow();
    if (!build_ || row < 0 || row >= static_cast<int>(slates().size())) return nullptr;
    return &slates()[row];
}

// Pool entries as "[God] kind: text"; one god's non-core pool, or every god's pool (cores included).
QStringList SlateEditor::poolTexts(const QString& god, bool allPools, bool cores) const {
    QStringList out;
    const QStringList unique = {"Nether King", "New God"};
    const auto keys = poolKeys(god.toStdString());
    for (auto it = data_["pools"].begin(); it != data_["pools"].end(); ++it) {
        const QString g = qs(it.key());
        if (unique.contains(g) || (!allPools && std::find(keys.begin(), keys.end(), it.key()) == keys.end())) continue;
        for (const auto& e : *it) {
            const std::string kind = e.value("kind", "");
            if (kind == "core" && !cores) continue;
            out << (allPools ? QString("[%1] %2: %3").arg(g, qs(kind), qs(e.value("text", ""))) : qs(e.value("text", "")));
        }
    }
    return out;
}

void SlateEditor::refresh() {
    if (!build_) return;
    const bool wasUpdating = updating_;
    updating_ = true;
    const int current = list_->currentRow();
    list_->clear();
    for (std::size_t i = 0; i < slates().size(); ++i) {
        const auto& s = slates()[i];
        auto* item = new QListWidgetItem(QString("%1. %2%3").arg(i + 1).arg(qs(s.value("name", ""))).arg(
            s.contains("cell") ? QString() : QString("   (not on the board)")));
        item->setForeground(slateColour(s, i).lighter(115));   // the board colour, a touch brighter for text
        list_->addItem(item);
    }
    list_->setCurrentRow(std::min(current, list_->count() - 1));
    updating_ = wasUpdating;
    showSlate();
    refreshBoard();
}

void SlateEditor::refreshBoard() {
    if (!build_) return;
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c) {
            cells_[c][r]->setText(QString());
            cells_[c][r]->setToolTip(QString());
            cells_[c][r]->setStyleSheet("QToolButton { background: #1c1f26; border: 1px solid #3a3f4a; }");
        }
    const auto& list = slates();
    std::map<Cell, QStringList> occupants;   // overlaps only happen while the layout is edited
    for (std::size_t i = 0; i < list.size(); ++i)
        for (const Cell& cell : cellsOf(list[i]))
            if (onBoard(cell)) occupants[cell] << QString::number(i + 1);
    for (std::size_t i = 0; i < list.size(); ++i) {
        const QColor colour = slateColour(list[i], i);
        const bool chosen = static_cast<int>(i) == list_->currentRow();
        QString tip = "<b>" + qs(list[i].value("name", "")).toHtmlEscaped() + "</b>";
        for (const auto& l : list[i].value("lines", nlohmann::json::array())) tip += "<br>" + qs(l.get<std::string>()).toHtmlEscaped();
        for (const Cell& cell : cellsOf(list[i])) {
            if (!onBoard(cell)) continue;
            // The selected slate is drawn on top of an overlap.
            const QStringList& here = occupants[cell];
            if (here.size() > 1 && !chosen && slateAt(cell) != static_cast<int>(i)) continue;
            QToolButton* b = cells_[cell.first][cell.second];
            b->setText(here.join("+"));
            b->setToolTip(tip);
            const QString border = here.size() > 1 ? "3px solid #e05555" : chosen ? "3px solid #f0f0f0" : "1px solid #3a3f4a";
            b->setStyleSheet(QString("QToolButton { background: %1; color: #f0f0f0; font-weight: bold; border: %2; }")
                                 .arg(colour.name(), border));
        }
    }
    const QStringList issues = problems(*build_);
    warnings_->setText(issues.join("\n"));
    warnings_->setVisible(!issues.isEmpty());
}

void SlateEditor::showSlate() {
    const bool wasUpdating = updating_;
    updating_ = true;
    nlohmann::json* s = selected();
    for (QWidget* w : std::initializer_list<QWidget*>{name_, kind_, shape_, rotation_, flip_, col_, row_}) w->setEnabled(s != nullptr);
    const std::string kind = s ? s->value("kind", "custom") : "";
    godPage_->setVisible(kind == "god");
    legendaryPage_->setVisible(kind == "legendary");
    sparksPage_->setVisible(kind == "sparks");
    customPage_->setVisible(kind == "custom");
    if (s) {
        const std::string type = slateType(*s);
        name_->setText(qs(s->value("name", "")));
        kind_->setCurrentIndex(std::max(0, kind_->findData(qs(type))));
        // Named slates have a fixed shape: only god slates and custom lines pick one (owner).
        shape_->setVisible(!fixedShape(*s));
        shape_->setCurrentIndex(std::max(0, shape_->findData(qs(s->value("shape", "")))));
        rotation_->setValue(s->value("rotation", 0));
        flip_->setChecked(s->value("flip", false));
        flip_->setEnabled(!symmetric(s->value("shape", "")));
        rotation_->setEnabled(s->value("shape", "") != "1x1");
        side_->clear();
        if (type == "Sparks of Moth Fire") {
            for (const char* side : {"Up", "Down", "Left", "Right"}) side_->addItem(side, side);
            sideLabel_->setText("Copies the bottom mod of the slate on its");
        } else if (type == "Space Rift") {
            side_->addItem("Left", "RiftLeft");
            side_->addItem("Right", "RiftRight");
            sideLabel_->setText("Copies Medium, Legendary Medium and Ultimate Nether King talents from the slate on its");
        }
        side_->setVisible(side_->count() > 0);
        sideLabel_->setVisible(side_->count() > 0);
        const auto cell = s->value("cell", std::vector<int>{});
        col_->setValue(cell.size() == 2 ? cell[0] : 0);
        row_->setValue(cell.size() == 2 ? cell[1] : 0);
        if (kind == "god") {
            god_->setCurrentText(qs(s->value("god", "")));
            const QStringList pool = poolTexts(god_->currentText(), false, false);
            for (int i = 0; i < 2; ++i) {
                fixed_[i]->clear();
                fixed_[i]->addItem("(none)");
                fixed_[i]->addItems(pool);
                const auto f = s->value("fixed", nlohmann::json::array());
                fixed_[i]->setCurrentIndex(i < static_cast<int>(f.size()) ? std::max(0, fixed_[i]->findText(qs(f[i]))) : 0);
            }
            for (int i = 0; i < 3; ++i) {
                branded_[i]->clear();
                branded_[i]->addItem("(none)");
                branded_[i]->addItems(pool);
                const auto b = s->value("branded", nlohmann::json::array());
                branded_[i]->setCurrentIndex(i < static_cast<int>(b.size()) ? std::max(0, branded_[i]->findText(qs(b[i]))) : 0);
            }
        }
        mods_->clear();
        const auto mods = s->value("mods", nlohmann::json::array());
        for (const auto& m : mods)
            mods_->addItem(QString("[%1] %2: %3").arg(qs(m.value("god", "")), qs(m.value("kind", "")), qs(m.value("text", ""))));
        const bool pedigree = type == "Pedigree of Gods";
        pedigreeBox_->setVisible(pedigree);
        const int coreCount = s->value("core_count", 1);
        coreCount_->setCurrentIndex(coreCount == 2 ? 1 : 0);
        const auto cores = s->value("core_talents", nlohmann::json::array());
        for (int k = 0; k < 2; ++k) {
            pedigreeCore_[k]->setVisible(pedigree && k < coreCount);
            if (auto* label = qobject_cast<QFormLayout*>(pedigreeBox_->layout())->labelForField(pedigreeCore_[k]))
                label->setVisible(pedigree && k < coreCount);
            const QString chosen = k < static_cast<int>(cores.size()) ? qs(cores[k].get<std::string>()) : QString();
            pedigreeCore_[k]->setCurrentIndex(std::max(0, pedigreeCore_[k]->findData(chosen)));
        }
        const int limit = modLimit(type, coreCount);
        modsLabel_->setText(type == "A Corner of Divinity" ? QString("Legendary Medium talents (%1 of 2)").arg(mods.size())
                            : limit >= 0               ? QString("Mods (%1 of %2)").arg(mods.size()).arg(limit)
                            : type == "Fallen Starlight" ? "Mods (at most 2 Legendary Medium talents)"
                                                         : "Mods");
        addMod_->setEnabled(limit < 0 || static_cast<int>(mods.size()) < limit);
        side_->setCurrentIndex(std::max(0, side_->findData(qs(s->value("side", "Up")))));
        QStringList lines;
        for (const auto& l : s->value("lines", nlohmann::json::array())) lines << qs(l.get<std::string>());
        lines_->setPlainText(lines.join('\n'));
        sparksCopy_->setText(lines.isEmpty() ? "(nothing to copy from the slates it touches)" : lines.join("\n"));
    }
    updating_ = wasUpdating;
}

// The engine reads "lines": a god slate's fixed and branded mods, a legendary slate's mods, the custom text.
void SlateEditor::writeLines(nlohmann::json& s) {
    const std::string kind = s.value("kind", "custom");
    nlohmann::json lines = nlohmann::json::array();
    auto add = [&](const std::string& text) {
        for (const QString& l : splitLines(text)) lines.push_back(l.toStdString());
    };
    if (kind == "god") {
        for (const char* key : {"fixed", "branded"})
            for (const auto& t : s.value(key, nlohmann::json::array())) add(t.get<std::string>());
    } else if (kind == "legendary") {
        for (const auto& m : s.value("mods", nlohmann::json::array())) add(m.value("text", ""));
    } else if (kind == "custom") {
        for (const QString& l : lines_->toPlainText().split('\n'))
            if (!l.trimmed().isEmpty()) lines.push_back(l.trimmed().toStdString());
    } else {
        return;   // sparks: filled in by updateSparks()
    }
    s["lines"] = lines;
}

// Sparks of Moth Fire copies the bottom mod of the one slate touching its side; Prairie of every slate
// touching it. Core talents are not copied (owner).
void SlateEditor::updateSparks() {
    auto& list = slates();
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i].value("kind", "") != "sparks") continue;
        const auto sources = touching(list, i);
        const std::string side = list[i].value("side", "Up");
        const bool all = side == "All" || side == "Residence";
        nlohmann::json lines = nlohmann::json::array();
        if (all || sources.size() == 1)
            for (int src : sources) {
                if (!copiesTalents(side)) {
                    for (const QString& l : bottomMod(list[src])) lines.push_back(l.toStdString());
                    continue;
                }
                for (const auto& [text, cls] : talents(list[src])) {
                    const bool copied = side == "Residence" ? cls == "medium" : cls != "other";
                    if (copied)
                        for (const QString& l : splitLines(text)) lines.push_back(l.toStdString());
                }
            }
        list[i]["lines"] = lines;
    }
}

// A slate's mods with their talent class: a legendary slate's mods carry kind and node name; a god slate's
// texts are looked up in its god's pool. Copying slates and custom lines have none to copy.
std::vector<std::pair<std::string, std::string>> SlateEditor::talents(const nlohmann::json& slate) const {
    std::vector<std::pair<std::string, std::string>> out;
    const std::string kind = slate.value("kind", "custom");
    if (kind == "legendary") {
        for (const auto& m : slate.value("mods", nlohmann::json::array()))
            out.push_back({m.value("text", ""), talentClass(m.value("kind", ""), m.value("name", ""))});
    } else if (kind == "god") {
        const auto keys = poolKeys(slate.value("god", ""));
        for (const char* key : {"fixed", "branded"})
            for (const auto& t : slate.value(key, nlohmann::json::array())) {
                std::string cls = "other";
                for (const std::string& pool : keys)
                    if (data_["pools"].contains(pool))
                        for (const auto& e : data_["pools"][pool])
                            if (e.value("text", "") == t.get<std::string>()) cls = talentClass(e.value("kind", ""), e.value("name", ""));
                out.push_back({t.get<std::string>(), cls});
            }
    }
    return out;
}

void SlateEditor::slateEdited() {
    nlohmann::json* s = selected();
    if (!s) return;
    nlohmann::json placement = nlohmann::json::object();   // to put back a placement that does not fit
    for (const char* key : {"shape", "rotation", "flip", "cell"})
        if (s->contains(key)) placement[key] = (*s)[key];
    const std::string type = kind_->currentData().toString().toStdString();
    const bool typeChanged = type != slateType(*s);
    const NamedSlate* named = namedSlate(type);
    const std::string kind = named ? named->kind : type;
    const bool kindChanged = kind != s->value("kind", "custom");
    if (typeChanged) {
        // A named slate brings its kind, fixed shape and copying side (owner); it is named after itself unless
        // the owner gave it a name of their own.
        const std::string old = s->value("name", "");
        if (named && (old.empty() || old == "New slate" || namedSlate(old))) {
            updating_ = true;
            name_->setText(qs(named->name));
            updating_ = false;
        }
        if (named) (*s)["slate"] = named->name, (*s)["side"] = named->side;
        else s->erase("slate");
        (*s)["rotation"] = 0;
        (*s)["flip"] = false;
        if (kind == "legendary" && !s->contains("mods")) (*s)["mods"] = nlohmann::json::array();
    }
    (*s)["name"] = name_->text().toStdString();
    (*s)["kind"] = kind;
    const NamedSlate* fixedSlate = fixedShape(*s);
    const std::string shape = fixedSlate ? fixedSlate->shape : shape_->currentData().toString().toStdString();
    if (shape.empty()) {
        s->erase("shape");
        s->erase("cell");
    } else {
        (*s)["shape"] = shape;
        if (!typeChanged) {
            (*s)["rotation"] = shape == "1x1" ? 0 : rotation_->value();
            (*s)["flip"] = flip_->isChecked() && !symmetric(shape);
        }
        if (!s->contains("cell") || sender() == col_ || sender() == row_) (*s)["cell"] = {col_->value(), row_->value()};
    }
    if (named && !typeChanged && side_->count() > 0) (*s)["side"] = side_->currentData().toString().toStdString();
    if (kind == "god" && !kindChanged) {
        const bool godChanged = god_->currentText().toStdString() != s->value("god", "");
        (*s)["god"] = god_->currentText().toStdString();
        nlohmann::json fixed = nlohmann::json::array(), branded = nlohmann::json::array();
        if (!godChanged) {
            for (QComboBox* b : fixed_)
                if (b->currentIndex() > 0) fixed.push_back(b->itemText(b->currentIndex()).toStdString());
            for (QComboBox* b : branded_)
                if (b->currentIndex() > 0) branded.push_back(b->itemText(b->currentIndex()).toStdString());
        }
        (*s)["fixed"] = fixed;
        (*s)["branded"] = branded;
    }
    if (kind == "god" && kindChanged && !s->contains("god")) (*s)["god"] = god_->itemText(0).toStdString();
    if (typeChanged && type == "Pedigree of Gods" && !s->contains("core_count")) (*s)["core_count"] = 1;
    if (layoutMode_) {   // placement only, checked when the layout is done
        layoutChanged();
        return;
    }
    // A slate never overlaps another or leaves the board (owner): a new slate type that does not fit where the
    // old one was is taken off the board; any other change that does not fit is undone.
    QString refused;
    if (s->contains("cell") && !fits(list_->currentRow())) {
        if (typeChanged) {
            s->erase("cell");
            refused = "the new slate does not fit there; place it again on the board";
        } else {
            for (const char* key : {"shape", "rotation", "flip", "cell"}) s->erase(key);
            for (auto it = placement.begin(); it != placement.end(); ++it) (*s)[it.key()] = it.value();
            refused = "it would overlap another slate or leave the board";
        }
    }
    notify(refused);
    writeLines(*s);
    commit();
}

// After any slate change: copies follow the board, the list and board redraw, the build is marked changed.
void SlateEditor::commit() {
    updateSparks();
    const int row = list_->currentRow();
    refresh();
    list_->setCurrentRow(row);
    emit changed();
}

// The slate on a board cell: the selected one if it covers the cell (so it can be grabbed out of an overlap
// while editing the layout), else the one drawn on top.
int SlateEditor::slateAt(std::pair<int, int> cell) {
    const auto& list = slates();
    auto covers = [&](int i) {
        const auto cells = cellsOf(list[i]);
        return std::find(cells.begin(), cells.end(), cell) != cells.end();
    };
    if (const int sel = list_->currentRow(); sel >= 0 && sel < static_cast<int>(list.size()) && covers(sel)) return sel;
    for (int i = static_cast<int>(list.size()) - 1; i >= 0; --i)
        if (covers(i)) return i;
    return -1;
}

// Edit layout (owner's request): slates move, turn and flip freely, may overlap or hang off the board while you
// rearrange, and nothing is recalculated. Done checks the board and applies it; Cancel puts it back.
void SlateEditor::startLayout() {
    if (!build_ || layoutMode_) return;
    layoutBackup_ = slates();
    layoutMode_ = true;
    setLayoutControls();
    layoutChanged();
}

void SlateEditor::finishLayout() {
    if (!layoutMode_) return;
    const QStringList conflicts = layoutConflicts();
    if (!conflicts.isEmpty()) {
        notify("fix the board before Done: " + conflicts.join("; "));
        return;
    }
    layoutMode_ = false;
    setLayoutControls();
    notify({});
    if (slates() == layoutBackup_) refresh();
    else commit();
}

void SlateEditor::cancelLayout() {
    if (!layoutMode_) return;
    slates() = layoutBackup_;
    layoutMode_ = false;
    setLayoutControls();
    notify({});
    refresh();
}

// What stops Done: slates that overlap or leave the board.
QStringList SlateEditor::layoutConflicts() {
    QStringList out;
    const auto& list = slates();
    std::map<Cell, int> taken;
    for (std::size_t i = 0; i < list.size(); ++i) {
        bool off = false;
        for (const Cell& c : cellsOf(list[i])) {
            if (!onBoard(c)) off = true;
            else if (taken.contains(c)) out << QString("slates %1 and %2 overlap").arg(taken[c] + 1).arg(i + 1);
            else taken[c] = static_cast<int>(i);
        }
        if (off) out << QString("slate %1 leaves the board").arg(i + 1);
    }
    out.removeDuplicates();
    return out;
}

// Board and form follow a layout edit; no copies, no recalculation.
void SlateEditor::layoutChanged() {
    const int row = list_->currentRow();
    refresh();
    list_->setCurrentRow(row);
    const QStringList conflicts = layoutConflicts();
    notice_->setText("Editing the layout: drag to move, right-click or R to turn, F to flip, arrow keys to nudge, "
                     "Delete to take off the board. Click an empty cell to put the selected slate there. "
                     "Enter is Done, Esc cancels." +
                     (conflicts.isEmpty() ? QString() : "\nStill to fix: " + conflicts.join("; ")));
    notice_->setVisible(true);
}

void SlateEditor::setLayoutControls() {
    layoutButton_->setText(layoutMode_ ? "Done" : "Edit layout");
    cancelLayout_->setVisible(layoutMode_);
    takeOff_->setVisible(layoutMode_);
    // Only placement can change while the layout is edited.
    for (QWidget* w : std::initializer_list<QWidget*>{name_, kind_, godPage_, legendaryPage_, sparksPage_, customPage_, addSlate_,
                                                      removeSlate_})
        w->setEnabled(!layoutMode_);
}

// Layout keys: R turn, F flip, arrows nudge, Delete take off the board, Enter done, Esc cancel.
bool SlateEditor::layoutKey(int key) {
    if (key == Qt::Key_Return || key == Qt::Key_Enter) return finishLayout(), true;
    if (key == Qt::Key_Escape) return cancelLayout(), true;
    nlohmann::json* s = selected();
    if (!s || !s->contains("shape")) return false;
    const std::string shape = s->value("shape", "");
    if (key == Qt::Key_R && shape != "1x1") (*s)["rotation"] = (s->value("rotation", 0) + 1) % 4;
    else if (key == Qt::Key_F && !symmetric(shape)) (*s)["flip"] = !s->value("flip", false);
    else if (key == Qt::Key_Delete || key == Qt::Key_Backspace) s->erase("cell");
    else if (s->contains("cell") && (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down)) {
        auto cell = s->value("cell", std::vector<int>{0, 0});
        cell[0] += key == Qt::Key_Left ? -1 : key == Qt::Key_Right ? 1 : 0;
        cell[1] += key == Qt::Key_Up ? -1 : key == Qt::Key_Down ? 1 : 0;
        (*s)["cell"] = cell;
    } else {
        return false;
    }
    layoutChanged();
    return true;
}

// Board mouse handling. Outside Edit layout a click only selects a slate. In Edit layout: drag a slate to move
// it, right-click to turn it, click an empty cell to put the selected slate there.
bool SlateEditor::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress && layoutMode_ && build_ && layoutKey(static_cast<QKeyEvent*>(event)->key()))
        return true;
    auto* button = qobject_cast<QToolButton*>(watched);
    const bool mouse = event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove ||
                       event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick;
    if (!button || !build_ || !mouse || !button->property("col").isValid()) return QWidget::eventFilter(watched, event);
    auto* me = static_cast<QMouseEvent*>(event);
    const Cell at{button->property("col").toInt(), button->property("row").toInt()};
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
        button->setFocus();   // layout keys go to the board
        const int i = slateAt(at);
        dragSlate_ = -1;
        dragMoved_ = false;
        if (i >= 0) list_->setCurrentRow(i);
        if (!layoutMode_) return true;
        if (me->button() == Qt::RightButton) {
            if (i >= 0) layoutKey(Qt::Key_R);
            return true;
        }
        if (me->button() == Qt::LeftButton && i >= 0) {
            const auto anchor = slates()[i].value("cell", std::vector<int>{0, 0});
            dragSlate_ = i;
            dragGrab_ = {at.first - anchor[0], at.second - anchor[1]};
            dragFrom_ = at;
        }
        return true;
    }
    if (event->type() == QEvent::MouseMove) {
        if (!layoutMode_ || dragSlate_ < 0 || !(me->buttons() & Qt::LeftButton)) return true;
        auto* over = qobject_cast<QToolButton*>(board_->childAt(board_->mapFromGlobal(me->globalPosition().toPoint())));
        if (!over || !over->property("col").isValid()) return true;
        const Cell target{over->property("col").toInt(), over->property("row").toInt()};
        if (target == dragFrom_ && !dragMoved_) return true;
        const std::vector<int> cell = {target.first - dragGrab_.first, target.second - dragGrab_.second};
        if (slates()[dragSlate_].value("cell", std::vector<int>{}) == cell) return true;
        dragMoved_ = true;
        slates()[dragSlate_]["cell"] = cell;
        layoutChanged();
        return true;
    }
    // Release: in Edit layout, a click on an empty cell puts the selected slate there.
    if (layoutMode_ && me->button() == Qt::LeftButton && dragSlate_ < 0 && slateAt(at) < 0)
        if (nlohmann::json* s = selected(); s && s->contains("shape")) {
            (*s)["cell"] = {at.first, at.second};
            layoutChanged();
        }
    dragSlate_ = -1;
    dragMoved_ = false;
    return true;
}

// Pedigree of Gods' core talents: 1 or 2, by name (the engine reads them from the talent trees). Choosing 2
// leaves room for fewer other mods; a change that would not fit the mods already on it is refused.
void SlateEditor::pedigreeEdited() {
    nlohmann::json* s = selected();
    if (!s) return;
    const int count = coreCount_->currentData().toInt();
    const auto mods = s->value("mods", nlohmann::json::array());
    nlohmann::json cores = nlohmann::json::array();
    for (int k = 0; k < count; ++k)
        if (!pedigreeCore_[k]->currentData().toString().isEmpty()) cores.push_back(pedigreeCore_[k]->currentData().toString().toStdString());
    QString refused;
    if (static_cast<int>(mods.size()) > modLimit("Pedigree of Gods", count))
        refused = QString("Pedigree of Gods has %1 mods; remove one before choosing 2 core talents").arg(mods.size());
    else if (cores.size() == 2 && cores[0] == cores[1])
        refused = "The same core talent cannot be chosen twice";
    notify(refused);
    if (refused.isEmpty()) {
        (*s)["core_count"] = count;
        (*s)["core_talents"] = cores;
        commit();
    } else {
        showSlate();
    }
}

// Shows why the last slate change was refused (cleared by the next allowed one).
void SlateEditor::notify(const QString& reason) {
    notice_->setText(reason.isEmpty() ? QString() : "Not allowed: " + reason);
    notice_->setVisible(!reason.isEmpty());
}

// Whether slate `index` sits on the board without overlapping another slate.
bool SlateEditor::fits(int index) {
    const auto& list = slates();
    const auto mine = cellsOf(list[index]);
    for (const Cell& c : mine) {
        if (!onBoard(c)) return false;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (static_cast<int>(i) == index) continue;
            const auto other = cellsOf(list[i]);
            if (std::find(other.begin(), other.end(), c) != other.end()) return false;
        }
    }
    return true;
}

// The Add mod picker: the pools a slate of this type can roll (no core talents), filtered as you type.
QString SlateEditor::pickMod(const std::string& type, int legendaryMods) {
    QDialog dialog(this);
    dialog.setWindowTitle("Add mod");
    auto* layout = new QVBoxLayout(&dialog);
    auto* filter = new QLineEdit;
    filter->setPlaceholderText("Filter, e.g. Knowledge, medium, Spell Damage");
    filter->setClearButtonEnabled(true);
    layout->addWidget(filter);
    auto* list = new QListWidget;
    list->setTextElideMode(Qt::ElideRight);
    const QStringList unique = {"Nether King", "New God"};
    for (auto it = data_["pools"].begin(); it != data_["pools"].end(); ++it) {
        if (unique.contains(qs(it.key()))) continue;
        for (const auto& e : *it)
            if (modAllowed(type, e.value("kind", ""), legendaryMods))
                list->addItem(QString("[%1] %2: %3").arg(qs(it.key()), qs(e.value("kind", "")), qs(e.value("text", ""))));
    }
    layout->addWidget(list, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    connect(filter, &QLineEdit::textChanged, list, [list](const QString& text) {
        const QStringList words = text.split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < list->count(); ++i) {
            QListWidgetItem* item = list->item(i);
            item->setHidden(!std::all_of(words.begin(), words.end(),
                                         [&](const QString& w) { return item->text().contains(w, Qt::CaseInsensitive); }));
        }
    });
    dialog.resize(760, 460);
    if (dialog.exec() != QDialog::Accepted || !list->currentItem() || list->currentItem()->isHidden()) return {};
    return list->currentItem()->text();
}
