#include "SlateEditor.h"
#include "GameImages.h"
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
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <QApplication>
#include <QHelpEvent>
#include <QIcon>
#include <QMessageBox>
#include <QTimer>
#include <QToolTip>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <functional>
#include <tuple>
#include <map>
#include <optional>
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

// Shapes that look the same flipped (a Nether King slate is never flipped or turned).
bool symmetric(const std::string& shape) {
    return shape == "T" || shape == "Box" || shape == "1x1" || shape == "Fallen Starlight" || shape == "Space Rift" ||
           shape == "Nether King";
}

// Shapes turned by hand: not 1x1, a Nether King slate (turned only through its anchor cells) or Space Rift,
// which cannot be rotated (owner).
bool turnable(const std::string& shape) { return shape != "1x1" && shape != "Nether King" && shape != "Space Rift"; }

const QColor kSlateColours[] = {QColor(52, 101, 164), QColor(115, 72, 160), QColor(46, 139, 87),  QColor(178, 120, 30),
                                QColor(160, 60, 70),  QColor(40, 130, 140), QColor(120, 120, 50), QColor(150, 80, 130),
                                QColor(90, 90, 160),  QColor(60, 120, 60)};

// The six god slates (owner). A god slate rolls its god's talents and its professions' talents; there are no
// profession slates. Each god's colour: Knowledge blue, Deception magenta, War red, Machines light blue,
// Hunting green, Might light brown.
struct God {
    const char* name;
    QColor colour;
    std::vector<std::string> professions;
};
const std::vector<God>& gods() {
    static const std::vector<God> k = {
        {"Goddess of Knowledge", QColor(45, 95, 205), {"Magister", "Arcanist", "Elementalist", "Prophet"}},
        {"Goddess of Deception", QColor(170, 65, 165), {"Shadowmaster", "Psychic", "Warlock", "Lich"}},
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
    {"Nether King's Divinity", "netherking", "Nether King", ""},
};

// Most of each named slate one board holds (owner).
int slateCap(const std::string& type) {
    if (type == "A Corner of Divinity" || type == "Sparks of Moth Fire") return 3;
    if (type == "When Sparks Set the Prairie Ablaze" || type == "Pedigree of Gods" || type == "Nether King's Divinity" ||
        type == "Space Rift" || type == "Residence of Stars")
        return 1;
    return -1;
}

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
    if (kind == "netherking") return "Nether King's Divinity";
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
    static const QColor yellow(205, 170, 40), pink(220, 100, 170), netherKing(95, 70, 170);
    const std::string type = slateType(slate);
    if (type == "Nether King's Divinity") return netherKing;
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

// The slate's picture: a god slate by its god, shape and flip, a named slate by its name; custom slates by what
// their title names ("Fallen Starlight (Lv93)", "Goddess of Knowledge's Divinity (Z, Lv86)").
QPixmap slatePicture(const nlohmann::json& s) {
    const std::string type = slateType(s);
    const std::string shape = s.value("shape", "");
    const bool flip = s.value("flip", false);
    if (type == "god") {
        const God* g = godOf(s.value("god", ""));
        return g ? slateImage("", g->name, shape, flip) : QPixmap();
    }
    if (type == "custom") {
        const std::string title = s.value("name", "");
        if (const NamedSlate* n = namedByTitle(title)) return slateImage(n->name, "", "", false);
        for (const God& g : gods())
            if (title.find(g.name) != std::string::npos) return slateImage("", g.name, shape, flip);
        return {};
    }
    if (type == "Nether King's Divinity")   // one picture per divinity; Judgment until one is chosen
        return slateImage(type + " " + s.value("divinity", std::string("Judgment")), "", "", false);
    return slateImage(type, "", "", false);
}

// A list icon: the picture fitted into one square, so every row of the list is as tall as the others.
QIcon listIcon(const QPixmap& picture, int side, double dpr) {
    QPixmap square(QSize(side, side) * dpr);
    square.setDevicePixelRatio(dpr);
    square.fill(Qt::transparent);
    if (!picture.isNull()) {
        const QSizeF size = QSizeF(picture.size()).scaled(QSizeF(side, side), Qt::KeepAspectRatio);
        QPainter p(&square);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawPixmap(QRectF(QPointF((side - size.width()) / 2, (side - size.height()) / 2), size), picture, picture.rect());
    }
    return QIcon(square);
}

// --- How slates look on the board ---------------------------------------------------------------------------
// Drawn, not pictures (owner): each slate is filled with a nebula in its kind's colours that drifts slowly, with
// twinkling stars and the divinity emblem upright in every cell, so it stays sharp at any size, turn or flip.

// A slate's nebula: its god, "legendary" (gold), "prairie" (pink), "netherking", or "" (custom lines naming no god:
// its own colour).
std::string slateLook(const nlohmann::json& s) {
    const std::string type = slateType(s);
    if (type == "Nether King's Divinity") return "netherking";
    if (type == "When Sparks Set the Prairie Ablaze") return "prairie";
    if (type == "god") {
        const God* g = godOf(s.value("god", ""));
        return g ? g->name : "";
    }
    if (type == "custom") {
        const std::string title = s.value("name", "");
        if (const NamedSlate* n = namedByTitle(title)) return std::string(n->side) == "All" ? "prairie" : "legendary";
        for (const God& g : gods())
            if (title.find(g.name) != std::string::npos) return g.name;
        return "";
    }
    return "legendary";
}

struct Palette {
    QColor dark, mid, bright, accent;
};

// Colours sampled from the owner's in-game screenshots.
Palette lookPalette(const std::string& look, const QColor& tint) {
    static const std::map<std::string, Palette> k = {
        {"Goddess of Knowledge", {QColor("#060a33"), QColor("#1a35a8"), QColor("#5d86ff"), QColor("#7a4dff")}},
        {"Goddess of Deception", {QColor("#24072e"), QColor("#82278f"), QColor("#d66ad6"), QColor("#ff6ab8")}},
        {"God of War", {QColor("#250405"), QColor("#a3131b"), QColor("#ff5a3c"), QColor("#ffae4a")}},
        {"God of Machines", {QColor("#03203a"), QColor("#0b7cc2"), QColor("#55e0ff"), QColor("#2ad0a8")}},
        {"Goddess of Hunting", {QColor("#03231b"), QColor("#1a8656"), QColor("#8fe070"), QColor("#ffd060")}},
        {"God of Might", {QColor("#1c0c05"), QColor("#73361a"), QColor("#d68a52"), QColor("#ffb070")}},
        {"legendary", {QColor("#5a2400"), QColor("#d9840f"), QColor("#ffe062"), QColor("#fff3b8")}},
        {"prairie", {QColor("#6e1040"), QColor("#f25c98"), QColor("#ffc8dc"), QColor("#ffd060")}},
        {"netherking", {QColor("#05030f"), QColor("#24104f"), QColor("#5a3fc0"), QColor("#4f8cff")}},
    };
    const auto it = k.find(look);
    if (it != k.end()) return it->second;
    return {tint.darker(320), tint, tint.lighter(160), tint.lighter(130)};
}

// Value noise that wraps every `period` cells, so the texture tiles without a seam.
double tiledNoise(double x, double y, int period, unsigned seed) {
    auto hash = [&](int ix, int iy) {
        ix = ((ix % period) + period) % period;
        iy = ((iy % period) + period) % period;
        unsigned h = seed ^ (unsigned(ix) * 374761393u) ^ (unsigned(iy) * 668265263u);
        h = (h ^ (h >> 13)) * 1274126177u;
        return double((h ^ (h >> 16)) & 0xffff) / 65535.0;
    };
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const double fx = x - x0, fy = y - y0;
    const double sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
    const double a = hash(x0, y0) + (hash(x0 + 1, y0) - hash(x0, y0)) * sx;
    const double b = hash(x0, y0 + 1) + (hash(x0 + 1, y0 + 1) - hash(x0, y0 + 1)) * sx;
    return a + (b - a) * sy;
}

// A seamless nebula for one look: billowing clouds in its colours, with darker lanes and lighter wisps.
const QPixmap& nebulaTexture(const std::string& look, const QColor& tint) {
    static std::map<std::string, QPixmap> cache;
    const std::string key = look.empty() ? "tint" + tint.name().toStdString() : look;
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    const Palette pal = lookPalette(look, tint);
    constexpr int size = 256;
    const unsigned seed = unsigned(std::hash<std::string>{}(key));
    QImage img(size, size, QImage::Format_RGB32);
    auto mix = [](const QColor& a, const QColor& b, double t) {
        t = std::clamp(t, 0.0, 1.0);
        return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t), float(a.greenF() + (b.greenF() - a.greenF()) * t),
                                float(a.blueF() + (b.blueF() - a.blueF()) * t));
    };
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            double cloud = 0, wisp = 0, amp = 0.5;
            for (int o = 0, period = 4; o < 5; ++o, period *= 2, amp *= 0.5) {
                cloud += amp * tiledNoise(x * period / double(size), y * period / double(size), period, seed + o);
                wisp += amp * tiledNoise(x * period / double(size), y * period / double(size), period, seed + 101 + o);
            }
            const double v = std::pow(std::clamp((cloud - 0.25) / 0.6, 0.0, 1.0), 1.4);
            QColor c = v < 0.55 ? mix(pal.dark, pal.mid, v / 0.55) : mix(pal.mid, pal.bright, (v - 0.55) / 0.45);
            c = mix(c, pal.accent, std::clamp((wisp - 0.55) * 2.2, 0.0, 0.45));
            img.setPixel(x, y, c.rgb());
        }
    return cache[key] = QPixmap::fromImage(img);
}

// The nebula texture already scaled by `factor` for a screen scale of `dpr`, so a frame tiles it without scaling.
const QPixmap& scaledNebula(const std::string& look, const QColor& tint, double factor, double dpr) {
    static std::map<std::tuple<std::string, int, int>, QPixmap> cache;
    const int px = std::max(8, int(std::lround(256 * factor * dpr)));
    const auto key = std::make_tuple(look.empty() ? "tint" + tint.name().toStdString() : look, px, int(std::lround(dpr * 100)));
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    if (cache.size() > 64) cache.clear();   // the window was resized many times
    QPixmap p = nebulaTexture(look, tint).scaled(px, px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    p.setDevicePixelRatio(dpr);
    return cache[key] = p;
}

// The divinity emblem (in a unit square), upright: a diamond over two swept wings and a stem.
const QPainterPath& emblemPath() {
    static const QPainterPath path = [] {
        QPainterPath p;
        p.setFillRule(Qt::WindingFill);
        p.addPolygon(QPolygonF({{0.5, 0.17}, {0.58, 0.27}, {0.5, 0.37}, {0.42, 0.27}}));
        p.addPolygon(QPolygonF({{0.5, 0.56}, {0.24, 0.36}, {0.17, 0.40}, {0.30, 0.52}, {0.46, 0.64}}));
        p.addPolygon(QPolygonF({{0.5, 0.56}, {0.76, 0.36}, {0.83, 0.40}, {0.70, 0.52}, {0.54, 0.64}}));
        p.addPolygon(QPolygonF({{0.46, 0.50}, {0.54, 0.50}, {0.54, 0.80}, {0.5, 0.86}, {0.46, 0.80}}));
        p.addPolygon(QPolygonF({{0.30, 0.60}, {0.36, 0.58}, {0.44, 0.72}, {0.40, 0.76}}));
        p.addPolygon(QPolygonF({{0.70, 0.60}, {0.64, 0.58}, {0.56, 0.72}, {0.60, 0.76}}));
        return p.simplified();
    }();
    return path;
}

// A see-through widget that paints with a callback (the slate pictures over the board cells).
class PaintLayer : public QWidget {
public:
    using QWidget::QWidget;
    std::function<void(QPainter&)> paint;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        if (paint) paint(p);
    }
};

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

// Nether King's Divinity (owner): a Source cell, then one Offspring per further Brand. Brand 1 sits on the
// Source, brand 2 on Offspring 1, brand 3 on Offspring 2; the Divinity is active once all three are inscribed.
// The slate is never turned by hand. Each kind has 4 anchor cells, quarter turns of each other about the
// board centre; putting the Source on one turns the shape to match, anywhere else it keeps its last turn.
// Turn 0 (the default): Judgment from (1,4), 3 up then 3 right; Banishment from (3,5), 1 up-right twice;
// Contamination a vertical strip, 1 below then 1 above the Source. Anchors from the owner's screenshots:
// Banishment (3,5), (0,3), (2,0), (5,2); Judgment (1,4), (1,1), (4,1), (4,4). Contamination has no anchors
// and is always the vertical strip (owner, tested).
const char* kDivinities[] = {"Judgment", "Contamination", "Banishment"};

struct DivinityShape {
    std::vector<Cell> offsets;   // Offspring 1 and 2 from the Source, turn 0
    std::optional<Cell> anchor;  // the turn-0 anchor
};

DivinityShape divinityShape(const std::string& divinity) {
    if (divinity == "Contamination") return {{{0, 1}, {0, -1}}, std::nullopt};
    if (divinity == "Banishment") return {{{1, -1}, {2, -2}}, Cell{3, 5}};
    return {{{0, -3}, {3, -3}}, Cell{1, 4}};
}

Cell turnOffset(Cell p, int turns) {
    for (int r = 0; r < ((turns % 4) + 4) % 4; ++r) p = {-p.second, p.first};   // a quarter turn clockwise
    return p;
}

Cell turnCell(Cell c, int turns) {   // about the board centre
    for (int r = 0; r < ((turns % 4) + 4) % 4; ++r) c = {5 - c.second, c.first};
    return c;
}

std::vector<Cell> netherKingCells(const nlohmann::json& slate) {
    const auto cell = slate.value("cell", std::vector<int>{});
    if (cell.size() != 2) return {};
    const DivinityShape shape = divinityShape(slate.value("divinity", "Judgment"));
    const int turns = shape.anchor ? slate.value("rotation", 0) : 0;
    const int brands = static_cast<int>(slate.value("branded", nlohmann::json::array()).size());
    std::vector<Cell> out = {{cell[0], cell[1]}};
    for (int k = 0; k < 2 && k < brands - 1; ++k) {
        const Cell o = turnOffset(shape.offsets[k], turns);
        out.push_back({cell[0] + o.first, cell[1] + o.second});
    }
    return out;
}

// A Source on an anchor cell turns the shape to that anchor's direction; elsewhere nothing changes.
void applyAnchor(nlohmann::json& slate) {
    const auto cell = slate.value("cell", std::vector<int>{});
    const DivinityShape shape = divinityShape(slate.value("divinity", "Judgment"));
    if (cell.size() != 2 || !shape.anchor) return;
    for (int turns = 0; turns < 4; ++turns)
        if (turnCell(*shape.anchor, turns) == Cell{cell[0], cell[1]}) slate["rotation"] = turns;
}

bool isNetherKing(const nlohmann::json& slate) { return slate.value("kind", "") == "netherking"; }

std::vector<Cell> cellsOf(const nlohmann::json& slate) {
    if (isNetherKing(slate)) return netherKingCells(slate);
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

// Slates touching a copying slate on its copying side(s); `hit` gets the cells touched on each.
std::set<int> touching(const nlohmann::json& slates, std::size_t copier, std::map<int, std::set<Cell>>* hit = nullptr) {
    const auto mine = cellsOf(slates[copier]);
    const std::string side = slates[copier].value("side", "Up");
    std::vector<Cell> steps;
    if (side == "All" || side == "Residence") {
        steps = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
    } else if (isRift(side)) {
        steps = {side == "RiftLeft" ? Cell{-1, 0} : Cell{1, 0}};   // a Space Rift is never turned (owner)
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
                if (std::find(cells.begin(), cells.end(), n) != cells.end()) {
                    found.insert(static_cast<int>(i));
                    if (hit) (*hit)[static_cast<int>(i)].insert(n);
                }
            }
        }
    return found;
}

// The talent texts on one Nether King cell: its Brand (Source: brand 1, Offspring 1: brand 2, ...). The Fixed
// nodes belong to the slate as a whole, on no cell, so nothing copies them (owner: a cell's card lists only its Brand).
std::vector<std::string> netherKingCellTalents(const nlohmann::json& slate, const Cell& cell) {
    const auto cells = netherKingCells(slate);
    const auto branded = slate.value("branded", nlohmann::json::array());
    std::vector<std::string> out;
    for (std::size_t k = 0; k < cells.size() && k < branded.size(); ++k)
        if (cells[k] == cell) out.push_back(branded[k].get<std::string>());
    return out;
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
    if (kind == "netherking") {   // the whole slate: its last Brand (copiers take the touched cell's own)
        const auto branded = slate.value("branded", nlohmann::json::array());
        return branded.empty() ? QStringList{} : splitLines(branded.back().get<std::string>());
    }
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

// The Divinity a "When Judgment is active, ..." line needs; empty for lines any Nether King slate rolls.
std::string requiredDivinity(const std::string& text) {
    for (const char* d : kDivinities)
        if (text.rfind(std::string("When ") + d + " is active", 0) == 0) return d;
    return {};
}

} // namespace

// A talent line with its values times `factor`, as Judgment's boost, its -30% on its own Brands and
// Contamination's projections change them. Scaled: signed values ("+9%", "-20 ..."), a value opening the line
// ("14% chance ..."), and both values of "Adds A - B ..."; not counts after "every" or "up to". Rounding
// (owner): % values keep one decimal as the game shows them ("+12.6% Melee Damage"), whole numbers round
// half up (+1 Max Focus Blessing Stack x1.52 -> +2).
QString scaleLine(const QString& line, double factor) {
    if (factor == 1.0) return line;
    static const QRegularExpression number(QStringLiteral("([+-]?)(\\d+(?:\\.\\d+)?)"));
    const bool adds = line.startsWith("Adds ");
    QString out;
    qsizetype last = 0;
    int seen = 0;
    for (auto it = number.globalMatch(line); it.hasNext();) {
        const auto m = it.next();
        const qsizetype at = m.capturedStart();
        if (at > 0 && (line[at - 1].isLetterOrNumber() || line[at - 1] == '.')) continue;   // part of a word
        const QString before = line.left(at);
        const bool signedValue = !m.captured(1).isEmpty();
        bool scale = (signedValue || at == 0 || (adds && seen < 2)) && !before.endsWith("every ") &&
                     !before.endsWith("up to ");
        ++seen;
        if (!scale) continue;
        const double v = m.captured(2).toDouble() * factor;
        const bool percent = line.mid(m.capturedEnd(), 1) == "%";
        const double rounded = percent ? std::round(v * 10.0) / 10.0 : std::floor(v + 0.5);
        out += line.mid(last, at - last) + m.captured(1) + QString::number(rounded, 'g', 12);
        last = m.capturedEnd();
    }
    return out + line.mid(last);
}

namespace {

// The slate types the game counts as legendary for Judgment's and Contamination's type-specific bonuses.
bool legendarySlate(const nlohmann::json& s) {
    const std::string type = slateType(s);
    if (type == "Pedigree of Gods" || type == "Fallen Starlight" || type == "A Corner of Divinity") return true;
    if (type == "custom")
        if (const NamedSlate* n = namedByTitle(s.value("name", ""))) return std::string(n->kind) == "legendary";
    return false;
}

// Where a Nether King slate stands on the board. Judgment's lines run Source -> Offspring 1 -> Offspring 2;
// a slate with any cell strictly between two of them is on a line, except copying slates (Sparks, Prairie,
// Space Rift, Residence), which have no talents of their own to boost (owner). Adjacent slates touch a
// Nether King cell (diagonal neighbours too with Contamination's Autocracy line); the rest are non-adjacent.
struct NetherKingBoard {
    bool inscribed = false;   // all three Brands
    bool placed = false;      // every cell on the board
    std::set<int> onLine, adjacent, nonAdjacent;
    bool active() const { return inscribed && placed; }
};

NetherKingBoard netherKingBoard(const nlohmann::json& slates, std::size_t index, bool diagonal) {
    NetherKingBoard b;
    const auto& nk = slates[index];
    const auto cells = cellsOf(nk);
    b.inscribed = nk.value("branded", nlohmann::json::array()).size() >= 3;
    b.placed = !cells.empty() && std::all_of(cells.begin(), cells.end(), [](const Cell& c) { return SlateEditor::onBoard(c); });
    std::set<Cell> line;
    if (nk.value("divinity", "") == "Judgment")
        for (std::size_t k = 0; k + 1 < cells.size(); ++k) {
            const auto [c0, r0] = cells[k];
            const auto [c1, r1] = cells[k + 1];
            const int dc = (c1 > c0) - (c1 < c0), dr = (r1 > r0) - (r1 < r0);
            for (Cell c{c0 + dc, r0 + dr}; c != cells[k + 1]; c = {c.first + dc, c.second + dr}) line.insert(c);
        }
    const std::set<Cell> own(cells.begin(), cells.end());
    for (std::size_t i = 0; i < slates.size(); ++i) {
        if (i == index) continue;
        const auto theirs = cellsOf(slates[i]);
        if (theirs.empty()) continue;
        bool touches = false, onLine = false;
        for (const Cell& c : theirs) {
            onLine = onLine || line.contains(c);
            for (int dc = -1; dc <= 1; ++dc)
                for (int dr = -1; dr <= 1; ++dr)
                    if ((dc != 0 || dr != 0) && (diagonal || dc == 0 || dr == 0) && own.contains({c.first + dc, c.second + dr}))
                        touches = true;
        }
        if (onLine && slates[i].value("kind", "") != "sparks") b.onLine.insert(static_cast<int>(i));
        (touches ? b.adjacent : b.nonAdjacent).insert(static_cast<int>(i));
    }
    return b;
}

} // namespace

QStringList SlateEditor::problems(const nlohmann::json& build) {
    QStringList out;
    const auto slates = build.value("slates", nlohmann::json::array());
    std::map<Cell, int> taken;
    std::map<std::string, int> divinity;
    std::map<std::string, int> named;   // named slates on the board, for the per-board caps
    for (std::size_t i = 0; i < slates.size(); ++i) {
        const auto& s = slates[i];
        const QString name = QString("Slate %1 (%2)").arg(i + 1).arg(qs(s.value("name", "")));
        const auto cells = cellsOf(s);
        if (cells.empty()) out << name + " is not placed on the board";
        else ++named[slateType(s)];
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
    for (const auto& [type, count] : named)
        if (const int cap = slateCap(type); cap >= 0 && count > cap)
            out << QString("%1 %2 slates on the board; a board holds at most %3").arg(count).arg(qs(type)).arg(cap);
    return out;
}

SlateEditor::SlateEditor(const nlohmann::json& data, QWidget* parent) : QWidget(parent), data_(data) {
    auto* outer = new QHBoxLayout(this);

    // Board.
    auto* boardBox = new QGroupBox("Board");
    auto* boardLayout = new QVBoxLayout(boardBox);
    // The cells are placed by hand (layoutCells) so the board grows and shrinks with the window and stays square.
    // Slates are drawn as one shape; empty cells keep a gap through their own border.
    boardArea_ = new QWidget;
    boardArea_->setMinimumSize(6 * 44, 6 * 44);
    boardArea_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    boardArea_->installEventFilter(this);   // resize: see eventFilter()
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c) {
            auto* b = new QToolButton(boardArea_);
            b->setProperty("col", c);
            b->setProperty("row", r);
            b->installEventFilter(this);   // drag, click and right-click: see eventFilter()
            cells_[c][r] = b;
            b->setVisible(onBoard({c, r}));
        }
    auto* layer = new PaintLayer(boardArea_);   // above the cells: see paintArt()
    layer->paint = [this](QPainter& p) { paintArt(p); };
    layer->setAttribute(Qt::WA_TransparentForMouseEvents);
    layer->setAttribute(Qt::WA_OpaquePaintEvent);   // it draws the board's background and empty cells itself
    artLayer_ = layer;
    // The nebulae drift and the stars twinkle (about 30 frames a second, fewer when a frame is slow to paint), only
    // while the board is on screen.
    clock_.start();
    auto* tick = new QTimer(this);
    connect(tick, &QTimer::timeout, this, [this, tick] {
        tick->setInterval(std::clamp(int(paintMs_ * 4), 33, 250));
        if (artLayer_->isVisible() && !window()->isMinimized() && !drawn_.empty()) artLayer_->update();
    });
    tick->start(33);
    board_ = boardBox;
    boardLayout->addWidget(boardArea_, 1);
    below_ = new QWidget(boardArea_);   // Edit layout, hint and warnings, kept right under the cells
    below_->installEventFilter(this);
    auto* belowLayout = new QVBoxLayout(below_);
    belowLayout->setContentsMargins(0, 0, 0, 0);
    auto* layoutRow = new QHBoxLayout;
    layoutButton_ = new QPushButton("Edit layout");
    layoutButton_->setToolTip("Move, turn and flip slates freely; the board is checked and applied when you press Done");
    cancelLayout_ = new QPushButton("Cancel");
    takeOff_ = new QPushButton("Take off board");
    layoutRow->addWidget(layoutButton_);
    bestSpot_ = new QPushButton("Best spot");
    bestSpot_->setToolTip("Try the selected slate in every free spot, turned and flipped, and in every other slate's "
                          "place; copies and the Nether King are worked out for each. Then move it to the best one.");
    layoutRow->addWidget(bestSpot_);
    connect(bestSpot_, &QPushButton::clicked, this, [this] { moveToBestSpot(); });
    layoutRow->addWidget(takeOff_);
    layoutRow->addWidget(cancelLayout_);
    layoutRow->addStretch(1);
    belowLayout->addLayout(layoutRow);
    connect(layoutButton_, &QPushButton::clicked, this, [this] { layoutMode_ ? finishLayout() : startLayout(); });
    connect(cancelLayout_, &QPushButton::clicked, this, [this] { cancelLayout(); });
    connect(takeOff_, &QPushButton::clicked, this, [this] { layoutKey(Qt::Key_Delete); });
    cancelLayout_->setVisible(false);
    takeOff_->setVisible(false);
    auto* hint = new QLabel("Click a slate to select it. Use Edit layout to move, turn, flip or place slates.");
    hint->setWordWrap(true);
    belowLayout->addWidget(hint);
    notice_ = new QLabel;
    notice_->setWordWrap(true);
    notice_->setStyleSheet("color: #e0a030");
    notice_->setVisible(false);
    belowLayout->addWidget(notice_);
    warnings_ = new QLabel;
    warnings_->setWordWrap(true);
    warnings_->setStyleSheet("color: #e05555");
    belowLayout->addWidget(warnings_);
    outer->addWidget(boardBox, 1);

    // Slate list and details.
    auto* side = new QVBoxLayout;
    list_ = new QListWidget;
    list_->setMaximumHeight(170);
    list_->setIconSize(QSize(30, 30));
    list_->setUniformItemSizes(true);   // every row as tall as the others (see listIcon())
    list_->viewport()->installEventFilter(this);   // hover: DPS without the slate and its best spot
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
    kind_->addItem("Custom affixes", "custom");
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
    picture_ = new QLabel;   // the slate's picture from tlidb, when downloaded
    picture_->setFixedSize(72, 72);
    picture_->setAlignment(Qt::AlignCenter);
    auto* named = new QHBoxLayout;
    named->addWidget(name_, 1);
    named->addWidget(picture_);
    form->addRow("Name", named);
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
    sparksForm->addRow("Copied affixes", sparksCopy_);
    side->addWidget(sparksPage_);

    netherPage_ = new QWidget;
    auto* netherForm = new QFormLayout(netherPage_);
    netherForm->setContentsMargins(0, 0, 0, 0);
    divinity_ = new QComboBox;
    for (const char* d : kDivinities) divinity_->addItem(QString("Nether King's Divinity: %1").arg(d), d);
    netherForm->addRow("Divinity", divinity_);
    banishEffect_ = new QComboBox;
    const nlohmann::json effects = data_.value("banishment_effects", nlohmann::json::object());
    for (auto it = effects.begin(); it != effects.end(); ++it) {
        QStringList lines;
        for (const auto& l : it.value()) lines << qs(l.get<std::string>());
        banishEffect_->addItem("Banishment: " + qs(it.key()), qs(it.key()));
        banishEffect_->setItemData(banishEffect_->count() - 1, lines.join("\n"), Qt::ToolTipRole);
    }
    netherForm->addRow("Banishment effect", banishEffect_);
    for (int i = 0; i < 2; ++i) {
        nkFixed_[i] = new QComboBox;
        makeSearchable(nkFixed_[i]);
        netherForm->addRow(QString("Fixed node %1").arg(i + 1), nkFixed_[i]);
    }
    const char* brandLabels[] = {"Brand 1 (Source)", "Brand 2 (Offspring 1)", "Brand 3 (Offspring 2)"};
    for (int i = 0; i < 3; ++i) {
        nkBrand_[i] = new QComboBox;
        makeSearchable(nkBrand_[i]);
        netherForm->addRow(brandLabels[i], nkBrand_[i]);
    }
    nkStatus_ = new QLabel;
    nkStatus_->setWordWrap(true);
    netherForm->addRow(nkStatus_);
    side->addWidget(netherPage_);

    customPage_ = new QWidget;
    auto* customLayout = new QVBoxLayout(customPage_);
    customLayout->setContentsMargins(0, 0, 0, 0);
    customLayout->addWidget(new QLabel("Affixes, one per row, as shown in game"));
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
    for (QComboBox* box : {divinity_, banishEffect_, nkFixed_[0], nkFixed_[1], nkBrand_[0], nkBrand_[1], nkBrand_[2]})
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

void SlateEditor::setBuild(nlohmann::json* build, bool keepView) {
    build_ = build;
    if (!build_) return;
    const int row = keepView ? list_->currentRow() : -1;
    // Older build files: slates without a kind keep their lines as custom slates.
    for (auto& s : slates()) {
        if (!s.contains("kind")) s["kind"] = "custom";
        if (s.value("shape", "") == "Z") s["shape"] = "S", s["flip"] = !s.value("flip", false);   // Z is a flipped S
        if (s.value("shape", "") == "Space Rift") s["rotation"] = 0;   // saved turned by an older version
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
    if (list_->count() > 0) list_->setCurrentRow(row >= 0 && row < list_->count() ? row : 0);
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
        item->setIcon(listIcon(slatePicture(s), list_->iconSize().width(), list_->devicePixelRatioF()));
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
            cells_[c][r]->setStyleSheet(
                "QToolButton { background: #1c1f26; border: 2px solid transparent; border-radius: 4px; }"
                " QToolButton:hover { border-color: #5a6272; }");
        }
    const auto& list = slates();
    std::map<Cell, QStringList> occupants;   // overlaps only happen while the layout is edited
    for (std::size_t i = 0; i < list.size(); ++i)
        for (const Cell& cell : cellsOf(list[i]))
            if (onBoard(cell)) occupants[cell] << QString::number(i + 1);
    // Each slate is one shape: its colour (and picture), one outline round the whole shape in a light shade of
    // its colour (light blue when selected, red on an overlap, teal when a Nether King's Divinity changes it), set
    // in evenly from the cells, inside corners too, so the board shows through between neighbouring slates; a
    // faint line between its own cells. Each Nether King cell is its own 1x1, labelled Source or Offspring. The
    // selected slate is drawn last, on top of an overlap. The cell buttons stay (clicks, drags, tooltips) but are
    // see-through under a slate.
    drawn_.clear();
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < list.size(); ++i)
        if (static_cast<int>(i) != list_->currentRow()) order.push_back(i);
    if (list_->currentRow() >= 0 && list_->currentRow() < static_cast<int>(list.size())) order.push_back(list_->currentRow());
    for (const std::size_t i : order) {
        const QColor colour = slateColour(list[i], i);
        const bool chosen = static_cast<int>(i) == list_->currentRow();
        const bool netherKing = isNetherKing(list[i]);
        const bool touched = list[i].contains("effective_lines");   // boosted by Judgment or projected onto
        QString tip = "<b>" + qs(list[i].value("name", "")).toHtmlEscaped() + "</b>";
        if (list[i].contains("status")) tip += "<br><i>" + qs(list[i].value("status", "")).toHtmlEscaped() + "</i>";
        for (const auto& l : list[i].value(touched ? "effective_lines" : "lines", nlohmann::json::array()))
            tip += "<br>" + qs(l.get<std::string>()).toHtmlEscaped();
        const std::vector<Cell> own = cellsOf(list[i]);
        bool overlapped = false;
        for (const Cell& cell : own) overlapped = overlapped || (onBoard(cell) && occupants[cell].size() > 1);
        BoardSlate slate;
        slate.look = slateLook(list[i]);
        slate.tint = colour;
        slate.flip = list[i].value("flip", false);
        slate.seed = int(i) * 7919 + 17;
        if (slateType(list[i]) == "Pedigree of Gods" || (slate.look == "legendary" && list[i].value("name", "").starts_with("Pedigree")))
            slate.portrait = slatePicture(list[i]).toImage();
        slate.inner = colour.darker(135);
        slate.line = overlapped ? QColor("#e05555") : chosen ? QColor("#4fc3f7") : touched ? QColor("#2ec4a0")
                     : netherKing ? QColor("#7d6cff") : colour.lighter(165);
        slate.shape.assign(own.begin(), own.end());
        std::vector<std::pair<int, int>> shown;
        for (std::size_t k = 0; k < own.size(); ++k) {
            const Cell& cell = own[k];
            if (!onBoard(cell)) continue;
            shown.push_back(cell);
            if (netherKing) slate.groups.push_back({cell});
            const QStringList& here = occupants[cell];
            slate.labels[cell] = netherKing && here.size() == 1 ? QString("%1\n%2").arg(i + 1).arg(k == 0 ? "Source" : QString("Offspring %1").arg(k))
                                                                : here.join("+");
            QToolButton* b = cells_[cell.first][cell.second];
            b->setToolTip(tip);
            b->setStyleSheet("QToolButton { background: transparent; border: none; }");
        }
        if (!netherKing && !shown.empty()) slate.groups.push_back(shown);
        if (!slate.groups.empty()) drawn_.push_back(std::move(slate));
    }
    art_.valid = false;
    artLayer_->update();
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
    netherPage_->setVisible(kind == "netherking");
    const QPixmap pic = s ? slatePicture(*s) : QPixmap();
    picture_->setPixmap(pic.isNull() ? QPixmap() : pic.scaled(picture_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    picture_->setVisible(!pic.isNull());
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
        rotation_->setEnabled(turnable(s->value("shape", "")) && kind != "netherking");
        if (kind == "netherking") showNetherKing(*s);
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
        return;   // sparks and Nether King: filled in from the board by updateSparks()
    }
    s["lines"] = lines;
}

// Sparks of Moth Fire copies the bottom mod of the one slate touching its side; Prairie of every slate
// touching it. Core talents are not copied (owner).
void SlateEditor::updateSparks() {
    auto& list = slates();
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i].value("kind", "") != "sparks") continue;
        std::map<int, std::set<Cell>> hit;
        const auto sources = touching(list, i, &hit);
        const std::string side = list[i].value("side", "Up");
        const bool all = side == "All" || side == "Residence";
        nlohmann::json lines = nlohmann::json::array();
        if (all || sources.size() == 1)
            for (int src : sources) {
                if (isNetherKing(list[src])) {
                    // Each Nether King cell is its own 1x1: a copier takes the touched cells' talents (owner:
                    // Prairie copies an Offspring's "+1 to All Skills' Levels").
                    for (const Cell& cell : hit[src])
                        for (const std::string& text : netherKingCellTalents(list[src], cell)) {
                            if (copiesTalents(side)) {
                                std::string cls = "other";
                                for (const auto& e : data_["pools"].value("Nether King", nlohmann::json::array()))
                                    if (e.value("text", "") == text) cls = talentClass("", e.value("name", ""));
                                if (side == "Residence" ? cls != "medium" : cls == "other") continue;
                            }
                            for (const QString& l : splitLines(text)) lines.push_back(l.toStdString());
                        }
                    continue;
                }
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
    updateNetherKing();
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

// The Nether King slate's own lines and what it does to the board (owner's rules; see the header).
// Every slate's board-changed lines are rebuilt here from its own "lines", so repeated passes never stack.
void SlateEditor::updateNetherKing() {
    auto& list = slates();
    for (auto& s : list)
        for (const char* key : {"effective_lines", "core_talent_effect", "inactive_lines", "status"}) s.erase(key);
    int nk = -1;   // the board holds one (the cap); only the first acts on the board
    for (std::size_t k = 0; k < list.size(); ++k) {
        if (!isNetherKing(list[k])) continue;
        if (nk < 0) nk = static_cast<int>(k);
        nlohmann::json& s = list[k];
        const std::string divinity = s.value("divinity", "Judgment");
        const bool first = nk == static_cast<int>(k);
        // Contamination's Autocracy line lets diagonal neighbours count as touching.
        bool diagonal = false;
        for (const char* key : {"fixed", "branded"})
            for (const auto& t : s.value(key, nlohmann::json::array()))
                diagonal = diagonal || t.get<std::string>().find("diagonally adjacent spaces") != std::string::npos;
        const NetherKingBoard board = netherKingBoard(list, k, diagonal && divinity == "Contamination");
        const bool active = board.active() && first;
        const double brandEffect = divinity == "Judgment" && active ? 0.7 : 1.0;   // Judgment: -30% own Brands

        nlohmann::json lines = nlohmann::json::array(), inactive = nlohmann::json::array();
        auto add = [&](const std::string& text, double effect) {
            const QStringList pieces = splitLines(text);
            if (const std::string need = requiredDivinity(text); !need.empty() && (!active || need != divinity)) {
                for (const QString& p : pieces) inactive.push_back(p.toStdString());
                return;
            }
            // "..., for every 1 [adjacent|non-adjacent] Divinity Slate [along the connecting line], gain(s): | X":
            // X once per counted slate.
            static const QRegularExpression perSlate(
                QStringLiteral("for every 1 (adjacent |non-adjacent )?Divinity Slate(?: along the connecting line)?, gains?:$"));
            if (const auto m = perSlate.match(pieces.value(0)); m.hasMatch() && pieces.size() > 1) {
                const QString which = m.captured(1).trimmed();
                const std::size_t count = which == "adjacent"       ? board.adjacent.size()
                                          : which == "non-adjacent" ? board.nonAdjacent.size()
                                                                    : board.onLine.size();
                lines.push_back(pieces[0].toStdString());
                for (int p = 1; p < pieces.size(); ++p) lines.push_back(scaleLine(pieces[p], effect * count).toStdString());
                return;
            }
            for (const QString& p : pieces) lines.push_back(scaleLine(p, effect).toStdString());
        };
        for (const auto& t : s.value("fixed", nlohmann::json::array())) add(t.get<std::string>(), 1.0);
        for (const auto& t : s.value("branded", nlohmann::json::array())) add(t.get<std::string>(), brandEffect);
        // Banishment's effect needs at least 3 touching and 3 non-touching slates (owner).
        const bool banished = divinity == "Banishment" && active && board.adjacent.size() >= 3 && board.nonAdjacent.size() >= 3;
        if (divinity == "Banishment")
            for (const auto& l : data_.value("banishment_effects", nlohmann::json::object()).value(s.value("effect", ""), nlohmann::json::array()))
                (banished ? lines : inactive).push_back(l);
        s["lines"] = lines;
        s["inactive_lines"] = inactive;

        // Sums of "+X% <bonus> for <target> ..." lines on the active slate, by target.
        auto bonuses = [&](const QString& pattern) {
            std::map<QString, double> out;
            const QRegularExpression re(pattern);
            for (const auto& l : lines)
                if (const QString text = qs(l.get<std::string>()); !text.contains("empty slot"))   // the Statue line: below
                    if (const auto m = re.match(text); m.hasMatch()) out[m.captured(2)] += m.captured(1).toDouble();
            return out;
        };
        QString status;
        if (!first) {
            status = "Only one Nether King's Divinity acts on the board.";
        } else if (!board.inscribed) {
            status = QString("Nether King's Authority: inactive until all three Brands are inscribed (%1 of 3).")
                         .arg(s.value("branded", nlohmann::json::array()).size());
        } else if (!board.placed) {
            status = "Nether King's Authority: inactive until every cell is on the board.";
        } else if (divinity == "Judgment") {
            // Each slate on a line: +40% plus the Effect Increase Multipliers that apply to its type.
            const auto eim = bonuses(QStringLiteral("\\+(\\d+(?:\\.\\d+)?)% Effect Increase Multiplier for (.+?) along the connecting line"));
            auto value = [&](const char* key) { return eim.contains(key) ? eim.at(key) : 0.0; };
            QStringList boosted;
            for (int i : board.onLine) {
                nlohmann::json& t = list[i];
                const std::string type = slateType(t);
                double pct = 40.0 + value("Divinity Slate");
                if (!legendarySlate(t)) pct += value("Non-Legendary Divinity Slate");
                if (type == "A Corner of Divinity" || type == "Fallen Starlight") pct += value("A Corner of Divinity and Fallen Starlight");
                nlohmann::json effective = nlohmann::json::array();
                for (const auto& l : t.value("lines", nlohmann::json::array()))
                    effective.push_back(scaleLine(qs(l.get<std::string>()), 1.0 + pct / 100.0).toStdString());
                t["effective_lines"] = effective;
                if (!t.value("core_talents", nlohmann::json::array()).empty()) t["core_talent_effect"] = 1.0 + pct / 100.0;
                t["status"] = QString("On Judgment's line: +%1% effect").arg(pct).toStdString();
                boosted << QString("%1 (+%2%)").arg(i + 1).arg(pct);
            }
            status = "Judgment active. Slates on its lines: " + (boosted.isEmpty() ? QString("none") : boosted.join(", ")) + ".";
        } else if (divinity == "Contamination") {
            // Its Brands go to every touching slate, each its own copy, at -88% plus Projection Effect.
            const auto pe = bonuses(QStringLiteral("\\+(\\d+(?:\\.\\d+)?)% Projection Effect for all (.+?)(?: \\(|$)"));
            bool emptyCell = false;   // "... and Statue of The New God has an empty slot"
            std::set<Cell> taken;
            for (const auto& t : list)
                for (const Cell& c : cellsOf(t)) taken.insert(c);
            for (int r = 0; r < 6; ++r)
                for (int c = 0; c < 6; ++c) emptyCell = emptyCell || (onBoard({c, r}) && !taken.contains({c, r}));
            double statue = 0.0;
            for (const auto& l : lines)
                if (const auto m = QRegularExpression(QStringLiteral("has an empty slot, \\+(\\d+(?:\\.\\d+)?)% Projection Effect"))
                                       .match(qs(l.get<std::string>()));
                    m.hasMatch() && emptyCell)
                    statue += m.captured(1).toDouble();
            auto value = [&](const char* key) { return pe.contains(key) ? pe.at(key) : 0.0; };
            QStringList projected;
            for (int i : board.adjacent) {
                nlohmann::json& t = list[i];
                const std::string type = slateType(t);
                double pct = -88.0 + value("Divinity Slate") + statue;
                if (type == "Pedigree of Gods") pct += value("Pedigree of Gods");
                if (type == "Fallen Starlight") pct += value("Fallen Starlight");
                if (type == "A Corner of Divinity") pct += value("A Corner of Divinity");
                if (!legendarySlate(t)) pct += value("Non-Legendary Divinity Slate");
                const double effect = std::max(0.0, 1.0 + pct / 100.0);
                nlohmann::json effective = t.value("lines", nlohmann::json::array());
                for (const auto& b : s.value("branded", nlohmann::json::array()))
                    if (requiredDivinity(b.get<std::string>()).empty())
                        for (const QString& p : splitLines(b.get<std::string>()))
                            effective.push_back(scaleLine(p, effect).toStdString());
                t["effective_lines"] = effective;
                t["status"] = QString("Contamination projects onto it at %1% effect").arg(pct).toStdString();
                projected << QString("%1 (%2%)").arg(i + 1).arg(pct);
            }
            status = "Contamination active. Projected onto: " + (projected.isEmpty() ? QString("none") : projected.join(", ")) + ".";
        } else {
            status = QString("Banishment active. Touching slates: %1, not touching: %2. Effect %3.")
                         .arg(board.adjacent.size())
                         .arg(board.nonAdjacent.size())
                         .arg(banished ? "applies" : "needs at least 3 of each");
        }
        s["status"] = status.toStdString();
    }
}

// The Nether King page: Divinity, Banishment effect, Fixed nodes and Brands from the Nether King pool, each from
// its own part of it ("socket": fixed or brand) and "When X is active" lines only on X; each Brand open only once
// the one before it is inscribed.
void SlateEditor::showNetherKing(const nlohmann::json& s) {
    const std::string divinity = s.value("divinity", "Judgment");
    divinity_->setCurrentIndex(std::max(0, divinity_->findData(qs(divinity))));
    banishEffect_->setCurrentIndex(std::max(0, banishEffect_->findData(qs(s.value("effect", "")))));
    banishEffect_->setVisible(divinity == "Banishment");
    if (auto* label = qobject_cast<QFormLayout*>(netherPage_->layout())->labelForField(banishEffect_))
        label->setVisible(divinity == "Banishment");
    auto fill = [&](QComboBox* box, const std::string& current, const char* socket) {
        box->clear();
        box->addItem("(none)", QString());
        for (const auto& e : data_["pools"].value("Nether King", nlohmann::json::array())) {
            const std::string text = e.value("text", "");
            if (const std::string need = requiredDivinity(text); !need.empty() && need != divinity) continue;
            if (e.value("socket", socket) != socket) continue;
            QString node = qs(e.value("name", ""));
            node.remove(" Nether King Talent Node");
            box->addItem(QString("%1: %2").arg(node, qs(text).replace(" | ", "  |  ")), qs(text));
        }
        // A lower-rarity slate's Brands are talent-board talents, outside the Nether King pool (owner, 2026-10-28).
        if (!current.empty() && box->findData(qs(current)) < 0)
            box->addItem(QString("Talent: %1").arg(qs(current).replace(" | ", "  |  ")), qs(current));
        box->setCurrentIndex(std::max(0, box->findData(qs(current))));
    };
    const auto fixed = s.value("fixed", nlohmann::json::array());
    const auto branded = s.value("branded", nlohmann::json::array());
    for (int i = 0; i < 2; ++i) fill(nkFixed_[i], i < static_cast<int>(fixed.size()) ? fixed[i].get<std::string>() : "", "fixed");
    for (int i = 0; i < 3; ++i) {
        fill(nkBrand_[i], i < static_cast<int>(branded.size()) ? branded[i].get<std::string>() : "", "brand");
        nkBrand_[i]->setEnabled(i <= static_cast<int>(branded.size()));
    }
    QString status = qs(s.value("status", ""));
    QStringList inactive;
    for (const auto& l : s.value("inactive_lines", nlohmann::json::array())) inactive << qs(l.get<std::string>());
    if (!inactive.isEmpty()) status += "\nNot applied while inactive or out of reach:\n  " + inactive.join("\n  ");
    nkStatus_->setText(status);
}

// The page back into the slate. A changed Divinity drops lines only another Divinity rolls; Brands are kept
// in order up to the first empty one.
void SlateEditor::readNetherKing(nlohmann::json& s) {
    const std::string divinity = divinity_->currentData().toString().toStdString();
    const bool changed = divinity != s.value("divinity", "Judgment");
    s["divinity"] = divinity;
    s["effect"] = banishEffect_->currentData().toString().toStdString();
    auto keep = [&](const QString& text) {
        const std::string need = requiredDivinity(text.toStdString());
        return !text.isEmpty() && (need.empty() || need == divinity);
    };
    nlohmann::json fixed = nlohmann::json::array(), branded = nlohmann::json::array();
    for (QComboBox* b : nkFixed_)
        if (keep(b->currentData().toString())) fixed.push_back(b->currentData().toString().toStdString());
    for (QComboBox* b : nkBrand_) {
        if (!keep(b->currentData().toString())) break;
        branded.push_back(b->currentData().toString().toStdString());
    }
    s["fixed"] = fixed;
    s["branded"] = branded;
    if (changed) s["rotation"] = 0;
    applyAnchor(s);
}

void SlateEditor::slateEdited() {
    nlohmann::json* s = selected();
    if (!s) return;
    const nlohmann::json before = *s;   // a Nether King change that no longer fits is undone whole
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
        if (kind == "netherking") {
            (*s)["divinity"] = "Judgment";
            (*s)["effect"] = banishEffect_->itemData(0).toString().toStdString();
            (*s)["fixed"] = nlohmann::json::array();
            (*s)["branded"] = nlohmann::json::array();
        }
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
        if (!typeChanged && kind != "netherking") {   // a Nether King slate turns only through its anchors
            (*s)["rotation"] = turnable(shape) ? rotation_->value() : 0;
            (*s)["flip"] = flip_->isChecked() && !symmetric(shape);
        }
        // A slate off the board is placed only by a new type or by Column/Row; editing its talents leaves it off
        // (else a Nether King slate's talent change that does not fit there would be undone whole).
        if ((typeChanged && !s->contains("cell")) || sender() == col_ || sender() == row_)
            (*s)["cell"] = {col_->value(), row_->value()};
    }
    if (kind == "netherking") {
        if (!kindChanged) readNetherKing(*s);
        applyAnchor(*s);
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
        } else if (kind == "netherking") {   // a new Offspring or a move that lands on a slate or off the board
            *s = before;
            refused = "a Nether King cell would overlap another slate or leave the board";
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
    for (auto& s : slates())   // a Nether King Source dropped on an anchor takes that anchor's shape
        if (isNetherKing(s)) applyAnchor(s);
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
    if (key == Qt::Key_R && (!turnable(shape) || isNetherKing(*s))) return true;   // these never turn by hand
    if (key == Qt::Key_R) (*s)["rotation"] = (s->value("rotation", 0) + 1) % 4;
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

// The outline of a group of cells (union of squares) set in by `by` on every side, inside corners included: each
// corner of the rectilinear outline moves `by` along both of its edges' inward normals.
static QPainterPath insetOutline(const std::vector<QRectF>& squares, double by) {
    QPainterPath all;
    for (const QRectF& s : squares) {
        QPainterPath p;
        p.addRect(s);
        all = all.united(p);
    }
    QPainterPath out;
    for (QPolygonF poly : all.simplified().toSubpathPolygons()) {
        if (!poly.isEmpty() && poly.first() == poly.last()) poly.removeLast();
        // Drop points in the middle of a straight edge.
        QPolygonF corners;
        for (int k = 0; k < poly.size(); ++k) {
            const QPointF a = poly[(k + poly.size() - 1) % poly.size()], b = poly[k], c = poly[(k + 1) % poly.size()];
            const double cross = (b.x() - a.x()) * (c.y() - b.y()) - (b.y() - a.y()) * (c.x() - b.x());
            if (std::abs(cross) > 1e-6) corners << b;
        }
        if (corners.size() < 4) continue;
        double area = 0;
        for (int k = 0; k < corners.size(); ++k) {
            const QPointF& p = corners[k];
            const QPointF& q = corners[(k + 1) % corners.size()];
            area += p.x() * q.y() - q.x() * p.y();
        }
        const double side = area > 0 ? 1 : -1;
        auto inward = [&](const QPointF& from, const QPointF& to) {
            const QPointF e = to - from;
            const double len = std::hypot(e.x(), e.y());
            return QPointF(-e.y() / len, e.x() / len) * side;
        };
        QPolygonF moved;
        for (int k = 0; k < corners.size(); ++k) {
            const QPointF& prev = corners[(k + corners.size() - 1) % corners.size()];
            const QPointF& here = corners[k];
            const QPointF& next = corners[(k + 1) % corners.size()];
            moved << here + (inward(prev, here) + inward(here, next)) * by;
        }
        moved << moved.first();
        out.addPolygon(moved);
    }
    return out;
}

double SlateEditor::animationSeconds() const { return clock_.elapsed() / 1000.0; }

void SlateEditor::changeEvent(QEvent* event) {
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
        art_.valid = false;
        artLayer_->update();
    }
    QWidget::changeEvent(event);
}

// Each slate as one set-in shape: its nebula (or picture) across the whole shape, twinkling stars, its emblem in
// each cell, faint lines between its own cells, one outline, and the cells' labels. The still parts are drawn
// once into art_ (buildArt); a frame paints the drifting nebulae and the stars between them.
void SlateEditor::buildArt() {
    const double dpr = artLayer_->devicePixelRatioF();
    art_ = {};
    art_.valid = true;
    art_.size = artLayer_->size();
    art_.dpr = dpr;
    art_.cellPx = cellPx_;
    art_.origin = cells_[0][0]->geometry().topLeft();
    auto canvas = [&] {
        QPixmap p(art_.size * dpr);
        p.setDevicePixelRatio(dpr);
        p.fill(Qt::transparent);
        return p;
    };
    art_.under = canvas();
    art_.over = canvas();
    QPainter under(&art_.under), over(&art_.over);
    for (QPainter* p : {&under, &over}) {
        p->setRenderHint(QPainter::Antialiasing);
        p->setRenderHint(QPainter::SmoothPixmapTransform);
    }
    QFont f = font();
    f.setBold(true);
    f.setPixelSize(std::max(10, cellPx_ / 6));
    over.setFont(f);
    auto rectOf = [&](int c, int r) { return QRectF(art_.origin + QPoint(c * cellPx_, r * cellPx_), QSizeF(cellPx_, cellPx_)); };
    // The layer hides what is under it (so a frame repaints only the layer): the board's background and its empty
    // cells, as their buttons would draw them.
    {
        QPixmap back(art_.size * dpr);
        back.setDevicePixelRatio(dpr);
        board_->render(&back, QPoint(), QRegion(QRect(artLayer_->mapTo(board_, QPoint()), art_.size)), QWidget::DrawWindowBackground);
        under.drawPixmap(0, 0, back);
    }
    std::set<std::pair<int, int>> covered;
    for (const BoardSlate& slate : drawn_)
        for (const auto& group : slate.groups) covered.insert(group.begin(), group.end());
    under.setPen(Qt::NoPen);
    under.setBrush(QColor("#1c1f26"));
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c)
            if (onBoard({c, r}) && !covered.contains({c, r})) under.drawRoundedRect(rectOf(c, r), 4, 4);
    const double gap = std::max(2, cellPx_ / 24);
    const double pen = std::max(2.0, cellPx_ / 36.0);
    const double scale = cellPx_ / 64.0;
    for (const BoardSlate& slate : drawn_) {
        QRectF whole;
        for (const auto& [c, r] : slate.shape) whole |= rectOf(c, r);
        QRegion area;
        const Palette pal = lookPalette(slate.look, slate.tint);
        for (const auto& group : slate.groups) {
            std::vector<QRectF> squares;
            for (const auto& [c, r] : group) squares.push_back(rectOf(c, r));
            const QPainterPath outline = insetOutline(squares, gap + pen / 2);
            area += QRegion(outline.toFillPolygon().toPolygon());
            if (!slate.portrait.isNull()) {
                // Cover the slate's whole shape, mirrored to match its flip (the screenshot's slate is flipped).
                const QImage art = slate.flip ? slate.portrait : slate.portrait.mirrored(true, false);
                const QSizeF size = QSizeF(art.size()).scaled(whole.size(), Qt::KeepAspectRatioByExpanding);
                under.save();
                under.setClipPath(outline);
                under.drawImage(QRectF(whole.center() - QPointF(size.width() / 2, size.height() / 2), size), art);
                under.restore();
            } else {
                // The emblem in each cell, softly glowing.
                QColor light = pal.bright.lighter(130);
                light.setAlphaF(0.34f);
                over.setPen(Qt::NoPen);
                over.setBrush(light);
                for (const auto& [c, r] : group) {
                    const QRectF cell = rectOf(c, r);
                    const QRectF box = cell.adjusted(cell.width() * 0.16, cell.height() * 0.14, -cell.width() * 0.16, -cell.height() * 0.18);
                    QTransform map;
                    map.translate(box.left(), box.top());
                    map.scale(box.width(), box.height());
                    over.drawPath(map.map(emblemPath()));
                }
            }
            // Faint lines where two of the slate's own cells meet.
            over.save();
            over.setClipPath(outline);
            over.setPen(QPen(slate.inner, 1));
            for (const auto& [c, r] : group)
                for (const auto& [dc, dr] : {std::pair{1, 0}, std::pair{0, 1}})
                    if (std::find(group.begin(), group.end(), std::pair{c + dc, r + dr}) != group.end()) {
                        const QRectF cell = rectOf(c, r);
                        over.drawLine(dc ? QLineF(cell.topRight(), cell.bottomRight()) : QLineF(cell.bottomLeft(), cell.bottomRight()));
                    }
            over.restore();
            over.setPen(QPen(slate.line, pen, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
            over.setBrush(Qt::NoBrush);
            over.drawPath(outline);
            for (const auto& cell : group) {
                const auto it = slate.labels.find(cell);
                if (it == slate.labels.end() || it->second.isEmpty()) continue;
                const QRectF box = rectOf(cell.first, cell.second);
                over.setPen(QColor(0, 0, 0, 200));
                over.drawText(box.translated(1, 1), Qt::AlignCenter, it->second);
                over.setPen(QColor(245, 245, 245));
                over.drawText(box, Qt::AlignCenter, it->second);
            }
        }
        // Stars: fixed spots per slate, inside its shape, each twinkling at its own pace.
        std::vector<Star> stars;
        const std::size_t wanted = slate.shape.size() * 5;
        unsigned h = unsigned(slate.seed) * 2654435761u + 40503u;
        auto next = [&h] {
            h ^= h << 13, h ^= h >> 17, h ^= h << 5;
            return (h & 0xffff) / 65535.0;
        };
        for (std::size_t k = 0; k < wanted * 4 && stars.size() < wanted; ++k) {
            Star s{QPointF(whole.left() + next() * whole.width(), whole.top() + next() * whole.height()),
                   (0.3 + 0.7 * next()) * scale, 0.8 + 2.2 * next(), next() * 6.283};
            const double reach = s.size * 2.6;
            if (area.contains(QRectF(s.at - QPointF(reach, reach), QSizeF(2 * reach, 2 * reach)).toAlignedRect())) stars.push_back(s);
        }
        art_.areas.push_back(area);
        art_.wholes.push_back(whole);
        art_.stars.push_back(std::move(stars));
    }
}

void SlateEditor::paintArt(QPainter& painter) {
    QElapsedTimer cost;
    cost.start();
    if (!art_.valid || art_.size != artLayer_->size() || art_.dpr != artLayer_->devicePixelRatioF() || art_.cellPx != cellPx_ ||
        art_.origin != cells_[0][0]->geometry().topLeft())
        buildArt();
    const double t = animationSeconds();
    const double scale = cellPx_ / 64.0;   // the texture is drawn for 64 px cells
    painter.drawPixmap(0, 0, art_.under);
    // The nebulae: two layers of each slate's texture drifting apart, inside its shape.
    for (std::size_t i = 0; i < drawn_.size(); ++i) {
        const BoardSlate& slate = drawn_[i];
        if (!slate.portrait.isNull()) continue;   // its picture covers it
        painter.setClipRegion(art_.areas[i]);
        const QRectF& whole = art_.wholes[i];
        auto layer = [&](double zoom, QPointF drift, double opacity, QPainter::CompositionMode mode) {
            const QPixmap& tex = scaledNebula(slate.look, slate.tint, scale * zoom, art_.dpr);
            const double w = tex.width() / art_.dpr, z = scale * zoom;
            painter.setOpacity(opacity);
            painter.setCompositionMode(mode);
            painter.drawTiledPixmap(whole, tex, QPointF(std::fmod((drift.x() * t + slate.seed) * z, w),
                                                        std::fmod((drift.y() * t + slate.seed * 0.37) * z, w)));
        };
        layer(1.0, {6, 2.5}, 1.0, QPainter::CompositionMode_SourceOver);
        layer(1.7, {-4, 3.5}, 0.45, QPainter::CompositionMode_Screen);
    }
    painter.setClipping(false);
    painter.setOpacity(1.0);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    for (std::size_t i = 0; i < drawn_.size(); ++i) {
        QColor glow = lookPalette(drawn_[i].look, drawn_[i].tint).accent.lighter(150);
        for (const Star& s : art_.stars[i]) {
            const double twinkle = 0.5 + 0.5 * std::sin(t * s.speed + s.phase);
            const double r = s.size * (0.6 + 0.4 * twinkle);
            glow.setAlphaF(float(0.08 + 0.35 * twinkle));
            painter.setBrush(glow);
            painter.drawEllipse(s.at, r * 2.6, r * 2.6);
            painter.setBrush(QColor(255, 255, 255, int(90 + 165 * twinkle)));
            painter.drawEllipse(s.at, r, r);
        }
    }
    painter.drawPixmap(0, 0, art_.over);
    paintMs_ = cost.nsecsElapsed() / 1e6;
}

// Board mouse handling. Outside Edit layout a click only selects a slate. In Edit layout: drag a slate to move
// it, right-click to turn it, click an empty cell to put the selected slate there.
// Square cells as big as the board area allows (44-128 px), centred, with the controls right under them.
void SlateEditor::layoutCells() {
    const int w = boardArea_->width();
    const int belowHeight = below_->layout()->totalHeightForWidth(w);
    const int px = std::clamp(std::min(w, boardArea_->height() - belowHeight - 8) / 6, 44, 128);
    const int left = (w - 6 * px) / 2;
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c) cells_[c][r]->setGeometry(left + c * px, r * px, px, px);
    artLayer_->setGeometry(0, 0, w, 6 * px);
    artLayer_->update();
    below_->setGeometry(0, 6 * px + 8, w, belowHeight);
    boardArea_->setMinimumHeight(6 * 44 + 8 + belowHeight);
    if (px != cellPx_) {
        cellPx_ = px;
        refreshBoard();   // the label size follows the cells
    }
}

bool SlateEditor::eventFilter(QObject* watched, QEvent* event) {
    if (watched == boardArea_ || watched == below_) {
        // The controls grow and shrink with the notice and warnings, which moves the cells too.
        if ((watched == boardArea_ && event->type() == QEvent::Resize) ||
            (watched == below_ && event->type() == QEvent::LayoutRequest))
            layoutCells();
        return false;
    }
    if (event->type() == QEvent::KeyPress && layoutMode_ && build_ && layoutKey(static_cast<QKeyEvent*>(event)->key()))
        return true;
    // Hovering a slate (on the board or in the list): DPS without it and its best spot.
    if (event->type() == QEvent::ToolTip && dpsOf_ && build_ && !layoutMode_) {
        auto* help = static_cast<QHelpEvent*>(event);
        int index = -1;
        QString head;
        if (watched == list_->viewport()) {
            if (QListWidgetItem* item = list_->itemAt(help->pos())) index = list_->row(item);
        } else if (auto* cell = qobject_cast<QToolButton*>(watched); cell && cell->property("col").isValid()) {
            index = slateAt({cell->property("col").toInt(), cell->property("row").toInt()});
            head = cell->toolTip();
        }
        if (index >= 0) {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            const QString dps = slateTooltip(index);
            QApplication::restoreOverrideCursor();
            QToolTip::showText(help->globalPos(), head.isEmpty() ? dps : head + "<hr>" + dps, static_cast<QWidget*>(watched));
            return true;
        }
    }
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

// --- DPS: what a slate is worth and its best spot -------------------------------------------------------------

namespace {

// 7.941e12 -> "7.941T".
QString dpsText(double v) {
    static const char* kSuffix[] = {"", "K", "M", "B", "T", "Qa", "Qi"};
    int i = 0;
    while (std::abs(v) >= 1000.0 && i < 6) {
        v /= 1000.0;
        ++i;
    }
    return QString::number(v, 'f', i == 0 ? 1 : 3) + kSuffix[i];
}

QString changeText(double base, double now) {
    if (!std::isfinite(now) || !std::isfinite(base)) return "DPS could not be worked out";
    if (base <= 0.0) return dpsText(now) + " DPS";
    const double change = now / base - 1.0;
    QString pct = (change >= 0 ? "+" : "") + QString::number(change * 100.0, 'f', 2) + "%";
    const QString color = change > 1e-9 ? "#3aa655" : change < -1e-9 ? "#e05555" : "";
    if (!color.isEmpty()) pct = "<span style='color:" + color + "'>" + pct + "</span>";
    return dpsText(now) + " DPS (" + pct + ")";
}

} // namespace

void SlateEditor::boardEffects(nlohmann::json& build) {
    nlohmann::json* saved = build_;
    build_ = &build;
    updateSparks();   // also works out the Nether King
    build_ = saved;
}

nlohmann::json SlateEditor::withoutSlate(int index) {
    nlohmann::json copy = *build_;
    auto& list = copy["slates"];
    list.erase(list.begin() + index);
    boardEffects(copy);
    return copy;
}

nlohmann::json SlateEditor::withPlacement(int index, const Placement& p, bool apply) {
    nlohmann::json copy = *build_;
    auto& list = copy["slates"];
    auto place = [](nlohmann::json& s, const std::vector<int>& cell, int rotation, bool flip) {
        s["cell"] = cell;
        if (isNetherKing(s)) {
            applyAnchor(s);
        } else {
            s["rotation"] = rotation;
            s["flip"] = flip;
        }
    };
    place(list[index], p.cell, p.rotation, p.flip);
    if (p.swapWith >= 0) place(list[p.swapWith], p.otherCell, p.otherRotation, p.otherFlip);
    boardEffects(copy);
    if (apply) {
        (*build_)["slates"] = copy["slates"];
        commit();
    }
    return copy;
}

std::vector<SlateEditor::Placement> SlateEditor::placements(int index, int* checked) {
    std::vector<Placement> out;
    if (!dpsOf_ || !build_ || index < 0 || index >= static_cast<int>(slates().size())) return out;
    const std::size_t key = std::hash<std::string>{}(build_->dump());
    if (key == searchKey_ && index == searchIndex_) {
        if (checked) *checked = searchChecked_;
        return searchResult_;
    }
    const auto& list = slates();
    const nlohmann::json& s = list[index];
    const std::string shape = s.value("shape", "");
    const bool nk = isNetherKing(s);
    const std::vector<int> rotations =
        turnable(shape) && !nk ? std::vector<int>{0, 1, 2, 3} : std::vector<int>{s.value("rotation", 0)};
    const std::vector<bool> flips =
        !symmetric(shape) && !nk ? std::vector<bool>{false, true} : std::vector<bool>{s.value("flip", false)};
    std::set<Cell> others;
    for (std::size_t i = 0; i < list.size(); ++i)
        if (static_cast<int>(i) != index)
            for (const Cell& c : cellsOf(list[i])) others.insert(c);
    const auto here = cellsOf(s);
    const std::set<Cell> current(here.begin(), here.end());
    std::set<std::set<Cell>> seen;   // the same cells turned another way change nothing
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c)
            for (int rot : rotations)
                for (bool flip : flips) {
                    nlohmann::json test = s;
                    test["cell"] = {c, r};
                    test["rotation"] = rot;
                    test["flip"] = flip;
                    if (nk) applyAnchor(test);
                    const auto cells = cellsOf(test);
                    if (cells.empty()) continue;
                    const std::set<Cell> set(cells.begin(), cells.end());
                    const bool blocked = std::any_of(cells.begin(), cells.end(),
                                                     [&](const Cell& x) { return !onBoard(x) || others.contains(x); });
                    if (blocked || !seen.insert(set).second) continue;
                    Placement p;
                    p.cell = {c, r};
                    p.rotation = test.value("rotation", 0);
                    p.flip = test.value("flip", false);
                    if (set == current) {
                        p.text = "Where it is now";
                    } else {
                        p.text = QString("Move to column %1, row %2").arg(c + 1).arg(r + 1);
                        if (!nk && p.rotation != s.value("rotation", 0)) p.text += QString(", turned %1°").arg(p.rotation * 90);
                        if (!nk && p.flip != s.value("flip", false)) p.text += p.flip ? ", flipped" : ", unflipped";
                    }
                    out.push_back(p);
                }
    // Rearranging with one other slate: the two re-tile the cells they cover between them, each in any legal
    // turn and flip (on a full board this is the only way a slate can move).
    struct Option {
        std::vector<int> cell;
        int rotation;
        bool flip;
        std::set<Cell> cells;
    };
    auto optionsWithin = [&](const nlohmann::json& slate, const std::set<Cell>& region) {
        std::vector<Option> found;
        const std::string sh = slate.value("shape", "");
        const bool king = isNetherKing(slate);
        const std::vector<int> rots = turnable(sh) && !king ? std::vector<int>{0, 1, 2, 3} : std::vector<int>{slate.value("rotation", 0)};
        const std::vector<bool> fls = !symmetric(sh) && !king ? std::vector<bool>{false, true} : std::vector<bool>{slate.value("flip", false)};
        std::set<std::set<Cell>> known;
        for (const Cell& at : region)   // an anchor can only sit on one of the region's cells
            for (int rot : rots)
                for (bool flip : fls) {
                    nlohmann::json test = slate;
                    test["cell"] = {at.first, at.second};
                    test["rotation"] = rot;
                    test["flip"] = flip;
                    if (king) applyAnchor(test);
                    const auto cells = cellsOf(test);
                    const std::set<Cell> set(cells.begin(), cells.end());
                    if (cells.empty() || !std::all_of(cells.begin(), cells.end(), [&](const Cell& x) { return region.contains(x); }) ||
                        !known.insert(set).second)
                        continue;
                    found.push_back({{at.first, at.second}, test.value("rotation", 0), test.value("flip", false), set});
                }
        return found;
    };
    if (!here.empty())
        for (std::size_t j = 0; j < list.size(); ++j) {
            const auto theirs = cellsOf(list[j]);
            if (static_cast<int>(j) == index || theirs.empty()) continue;
            std::set<Cell> region(here.begin(), here.end());
            region.insert(theirs.begin(), theirs.end());
            const std::set<Cell> theirSet(theirs.begin(), theirs.end());
            for (const Option& a : optionsWithin(s, region))
                for (const Option& b : optionsWithin(list[j], region)) {
                    if (a.cells.size() + b.cells.size() != region.size()) continue;
                    std::set<Cell> both = a.cells;
                    both.insert(b.cells.begin(), b.cells.end());
                    if (both != region || (a.cells == current && b.cells == theirSet)) continue;
                    Placement p;
                    p.cell = a.cell;
                    p.rotation = a.rotation;
                    p.flip = a.flip;
                    p.swapWith = static_cast<int>(j);
                    p.otherCell = b.cell;
                    p.otherRotation = b.rotation;
                    p.otherFlip = b.flip;
                    p.text = QString("Rearrange with slate %1 (%2)").arg(j + 1).arg(qs(list[j].value("name", "")));
                    if (a.cells == theirSet && b.cells == current) p.text = QString("Trade places with slate %1 (%2)").arg(j + 1).arg(qs(list[j].value("name", "")));
                    if (!nk && a.rotation != s.value("rotation", 0)) p.text += QString(", turned %1°").arg(a.rotation * 90);
                    if (!nk && a.flip != s.value("flip", false)) p.text += a.flip ? ", flipped" : ", unflipped";
                    out.push_back(p);
                }
        }
    for (Placement& p : out) p.dps = dpsOf_(withPlacement(index, p));
    std::stable_sort(out.begin(), out.end(), [](const Placement& a, const Placement& b) { return a.dps > b.dps; });
    searchKey_ = key;
    searchIndex_ = index;
    searchResult_ = out;
    searchChecked_ = static_cast<int>(out.size());
    if (checked) *checked = searchChecked_;
    return out;
}

QString SlateEditor::slateTooltip(int index) {
    if (!dpsOf_ || !build_ || index < 0 || index >= static_cast<int>(slates().size())) return {};
    const nlohmann::json& s = slates()[index];
    const double base = dpsOf_(*build_);
    QString tip = "<b>" + qs(s.value("name", "")).toHtmlEscaped() + "</b>";
    if (!cellsOf(s).empty()) tip += "<br>Without it: " + changeText(base, dpsOf_(withoutSlate(index)));
    int checked = 0;
    const auto spots = placements(index, &checked);
    if (spots.empty()) return tip + "<br>No free spot on the board fits it.";
    const Placement& best = spots.front();
    const auto now = std::find_if(spots.begin(), spots.end(), [](const Placement& p) { return p.text == "Where it is now"; });
    const double from = now != spots.end() ? now->dps : base;
    if (now != spots.end() && best.dps <= from * (1.0 + 1e-6))
        return tip + QString("<br>Best spot: where it is now (%1 placements checked)").arg(checked);
    tip += "<br>Best spot: " + best.text.toHtmlEscaped() + ", " + changeText(from, best.dps);
    tip += QString("<br><i>%1 placements checked. Select it and press Best spot to move it.</i>").arg(checked);
    return tip;
}

void SlateEditor::moveToBestSpot() {
    const int index = list_->currentRow();
    if (!dpsOf_ || !build_ || index < 0) return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    int checked = 0;
    const auto spots = placements(index, &checked);
    QApplication::restoreOverrideCursor();
    if (spots.empty()) {
        QMessageBox::information(this, "Best spot", "No free spot on the board fits this slate.");
        return;
    }
    const Placement best = spots.front();
    const auto now = std::find_if(spots.begin(), spots.end(), [](const Placement& p) { return p.text == "Where it is now"; });
    const double from = now != spots.end() ? now->dps : dpsOf_(*build_);
    if (now != spots.end() && best.dps <= from * (1.0 + 1e-6)) {
        QMessageBox::information(this, "Best spot", QString("It is already in its best spot (%1 placements checked).").arg(checked));
        return;
    }
    QString list;
    for (std::size_t k = 0; k < spots.size() && k < 5; ++k)
        list += "<br>" + spots[k].text.toHtmlEscaped() + ": " + changeText(from, spots[k].dps);
    if (QMessageBox::question(this, "Best spot",
                              QString("%1 placements checked. Best first:%2<br><br>Move it to the best one?").arg(checked).arg(list)) ==
        QMessageBox::Yes)
        withPlacement(index, best, true);
}
