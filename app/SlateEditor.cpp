#include "SlateEditor.h"
#include "CheckColour.h"
#include "CraftBoard.h"
#include "DpsAsk.h"
#include "CraftUndo.h"
#include "DpsStrip.h"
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
#include <QButtonGroup>
#include <QDrag>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>
#include <QShortcut>
#include <QGuiApplication>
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
#include <QCursor>
#include <QHideEvent>
#include <QIcon>
#include <QMessageBox>
#include <QProgressDialog>
#include <QTimer>

#include "Effects.h"
#include <QToolTip>
#include <QTransform>

#include <algorithm>
#include <future>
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
    if (type == "A Corner of Divinity" || type == "Sparks of Moth Fire" || type == "Fallen Starlight") return 3;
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
// talent pickers; Pedigree of Gods has 4 mods in total, counting those core talents; Fallen Starlight 4: 2 Micro, and 2 that
// are Micro, Legendary Medium or Medium (Myth, 2026-11-03); A Corner of Divinity only Legendary Medium talents, at most 2.
int modLimit(const std::string& type, int coreCount) {
    if (type == "Pedigree of Gods") return 4 - coreCount;
    if (type == "Fallen Starlight") return 4;
    if (type == "A Corner of Divinity") return 2;
    return -1;
}

// `larger` counts the slate's other Legendary Medium and Medium mods.
bool modAllowed(const std::string& type, const std::string& kind, int larger) {
    if (kind == "core") return false;
    if (type == "A Corner of Divinity") return kind == "legendary";
    if (type == "Fallen Starlight" && kind != "micro") return larger < 2;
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

// The first figure in a picture that holds several apart (the Nether King's skulls): the bounding box of the first
// opaque pixel's connected area, so each of its cells can show one.
QImage firstFigure(const QImage& picture) {
    const QImage img = picture.convertToFormat(QImage::Format_ARGB32);
    const int w = img.width(), h = img.height();
    if (w == 0 || h == 0) return {};
    auto solid = [&](int x, int y) { return qAlpha(img.pixel(x, y)) > 40; };
    std::vector<char> seen(std::size_t(w) * h, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (!solid(x, y)) continue;
            QRect box(x, y, 1, 1);
            std::vector<QPoint> todo = {{x, y}};
            seen[std::size_t(y) * w + x] = 1;
            while (!todo.empty()) {
                const QPoint q = todo.back();
                todo.pop_back();
                box |= QRect(q, QSize(1, 1));
                for (const QPoint d : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) {
                    const QPoint n = q + d;
                    if (n.x() < 0 || n.y() < 0 || n.x() >= w || n.y() >= h || seen[std::size_t(n.y()) * w + n.x()] || !solid(n.x(), n.y()))
                        continue;
                    seen[std::size_t(n.y()) * w + n.x()] = 1;
                    todo.push_back(n);
                }
            }
            return img.copy(box);
        }
    return {};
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

// The game's moving nebula a slate plays (see slateLoop()), "" when there is none for it: a god slate its god's, the
// named slates their own; Space Rift plays Residence of Stars' (owner, 2026-11-09).
std::string loopLook(const nlohmann::json& s) {
    std::string type = slateType(s);
    if (type == "god") {
        const God* g = godOf(s.value("god", ""));
        type = g ? g->name : "";
    } else if (type == "custom") {
        const std::string title = s.value("name", "");
        type.clear();
        if (const NamedSlate* n = namedByTitle(title)) type = n->name;
        else
            for (const God& g : gods())
                if (title.find(g.name) != std::string::npos) type = g.name;
    }
    if (type == "Space Rift") type = "Residence of Stars";
    return !type.empty() && slateLoop(type).frames() > 0 ? type : std::string();
}

// One moment of a slate's moving nebula, as the game draws it (owner's recordings, 2026-11-08). A god's: its picture a
// fixed size (`extent` cells across) centred on the slate's bounding box `whole`, upright, never turned or flipped with
// the slate, every slate of the god showing the same moment; grown only for a slate bigger than it. A named slate's or a
// Nether King cell's (recorded on fewer slates): what its recording showed, fitted over `whole`, turned a quarter when it
// lies the other way. Clipped by the caller. Its frames crossfade into each other.
void drawLoop(QPainter& p, const SlateLoop& loop, const QRectF& whole, double cell, double seconds) {
    if (loop.frames() == 0) return;
    const double at = std::fmod(seconds / loop.seconds, 1.0) * loop.frames();
    const int a = int(at) % loop.frames();
    const double mix = at - std::floor(at);
    const QPixmap now = loop.frame(a);
    if (now.isNull()) return;
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.translate(whole.center());
    QSizeF size;
    if (loop.cover) {
        const bool wide = now.width() > now.height() * 1.15, tall = now.height() > now.width() * 1.15;
        const bool turn = (wide && whole.height() > whole.width() * 1.15) || (tall && whole.width() > whole.height() * 1.15);
        if (turn) p.rotate(90);
        const QSizeF box = turn ? whole.size().transposed() : whole.size();
        size = QSizeF(now.size()).scaled(box, Qt::KeepAspectRatioByExpanding);
    } else {
        const double side = cell * loop.extent * std::max({1.0, whole.width() / (cell * loop.extent), whole.height() / (cell * loop.extent)});
        size = QSizeF(side, side);
    }
    const QRectF target(-size.width() / 2, -size.height() / 2, size.width(), size.height());
    const double opacity = p.opacity();
    p.drawPixmap(target, now, QRectF(now.rect()));
    if (mix > 0.02) {
        const QPixmap next = loop.frame(a + 1);
        p.setOpacity(opacity * mix);
        p.drawPixmap(target, next, QRectF(next.rect()));
    }
    p.restore();
}

// A Nether King cell's own film ("" none): its Source's (k 0) or an Offspring's (1, 2), by its Divinity (owner's
// recording, 2026-11-08: each of Judgment's three cells has its own picture).
std::string netherKingLoop(const nlohmann::json& s, std::size_t k) {
    const std::string look = "Nether King " + s.value("divinity", std::string("Judgment")) + " " + std::to_string(k);
    return slateLoop(look).frames() > 0 ? look : std::string();
}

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

// The divinity emblem as the game draws it in each slate cell (traced from the owner's clips, 2026-11-09), in cell
// units: 70% of the cell wide, its top 21% down, centred (measured on 188 px cells). A diamond over a V of two swept wings that ends in a long
// point, with a hooked diamond each side. The game brightens what is under it (about x1.28): drawn with ColorDodge.
const QPainterPath& emblemPath() {
    static const QPainterPath path = [] {
        // In the emblem's own box (0..1 both ways, 1.373 wide for 1 high), the right half; the left mirrors it.
        const std::vector<QPolygonF> right = {
            {{0.5, 0.0}, {0.6, 0.18}, {0.5, 0.325}, {0.4, 0.18}},   // the diamond (whole)
            {{0.734, 0.441}, {0.620, 0.605}, {0.742, 0.790}, {0.816, 0.688}, {0.736, 0.578}, {0.736, 0.555},
             {0.757, 0.528}, {0.769, 0.528}, {0.897, 0.697}, {0.899, 0.662}},   // the right hook
        };
        // The wings and point (whole): outer wing tip, its bevel, down the V's outside to the point and back.
        const QPolygonF body = {{0.0, 0.192},   {0.069, 0.281}, {0.241, 0.282}, {0.436, 0.580}, {0.5, 1.0},
                                {0.564, 0.580}, {0.759, 0.282}, {0.931, 0.281}, {1.0, 0.192},   {0.709, 0.192},
                                {0.5, 0.52},    {0.291, 0.192}};
        QPainterPath unit;
        unit.setFillRule(Qt::WindingFill);
        unit.addPolygon(right[0]);
        unit.addPolygon(body);
        QPolygonF hook = right[1], mirrored;
        for (const QPointF& q : hook) mirrored << QPointF(1.0 - q.x(), q.y());
        unit.addPolygon(hook);
        unit.addPolygon(mirrored);
        constexpr double width = 0.695, aspect = 1.373, top = 0.21;
        QTransform toCell;
        toCell.translate((1.0 - width) / 2, top);
        toCell.scale(width, width / aspect);
        return toCell.map(unit).simplified();
    }();
    return path;
}

// The emblem in each of these cells, in place.
QPainterPath emblemsIn(const std::vector<QRectF>& cells) {
    QPainterPath out;
    out.setFillRule(Qt::WindingFill);
    for (const QRectF& cell : cells) {
        QTransform map;
        map.translate(cell.left(), cell.top());
        map.scale(cell.width(), cell.height());
        out.addPath(map.map(emblemPath()));
    }
    return out;
}

// Draws emblems over what is painted there already, brightening it as the game does.
void drawEmblems(QPainter& p, const QPainterPath& emblems) {
    if (emblems.isEmpty()) return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setCompositionMode(QPainter::CompositionMode_ColorDodge);
    p.setOpacity(1.0);
    p.fillPath(emblems, QColor(56, 56, 56));   // 1 / (1 - 56/255) = 1.28
    p.restore();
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

// Key presses anywhere in the app, for a key held while hovering (Alt over a Nether King's Source).
class KeyWatch : public QObject {
public:
    using QObject::QObject;
    std::function<bool(QKeyEvent*)> onKey;

protected:
    bool eventFilter(QObject*, QEvent* e) override {
        if ((e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) && onKey) return onKey(static_cast<QKeyEvent*>(e));
        return false;
    }
};

// Every event in the app while a slate is dragged (the pointer, R, F, Esc, a right-click).
class DragWatch : public QObject {
public:
    using QObject::QObject;
    std::function<bool(QEvent*)> on;

protected:
    bool eventFilter(QObject*, QEvent* e) override { return on && on(e); }
};

// The dragged slate's picture, over everything and see-through to the mouse.
class DragGhost : public QWidget {
public:
    explicit DragGhost(QWidget* owner)
        : QWidget(owner, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::NoDropShadowWindowHint) {
        setObjectName("slateDragGhost");
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    QPixmap picture;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setOpacity(0.88);
        p.drawPixmap(0, 0, picture);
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

// Every cell the slate covers where it lies, counted or not (the board draws it there).
std::vector<Cell> drawnCells(const nlohmann::json& slate) {
    if (isNetherKing(slate)) return netherKingCells(slate);
    const auto cell = slate.value("cell", std::vector<int>{});
    if (cell.size() != 2 || slate.value("shape", "").empty()) return {};
    return SlateEditor::shapeCells(slate.value("shape", ""), slate.value("rotation", 0), {cell[0], cell[1]},
                                   slate.value("flip", false));
}

// The cells a slate counts on: none while it is unsettled (see settle()).
std::vector<Cell> cellsOf(const nlohmann::json& slate) {
    return slate.contains("unsettled") ? std::vector<Cell>{} : drawnCells(slate);
}

const char* kPending = "pending";   // just moved: settle() decides
const char* kSlateMime = "application/x-tob-item";   // what the inventory's tiles carry when dragged (GearView)

// Which slates on the board count (owner, 2026-11-02: a slate dropped where it does not fit still lands, but counts
// only once it is properly placed). The counted slates keep their places first, in order, then the slates just moved,
// then those not counted before: each counts if every cell is on the board, clear of the slates counted so far, and
// fewer of its kind than the board's cap count. The others keep "unsettled": why not; the engine leaves them out.
void settle(nlohmann::json& list) {
    std::vector<std::size_t> order[3];
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (!list[i].contains("cell")) {
            list[i].erase("unsettled");
            continue;
        }
        const bool pending = list[i].contains("unsettled") && list[i]["unsettled"] == kPending;
        order[!list[i].contains("unsettled") ? 0 : pending ? 1 : 2].push_back(i);
    }
    std::set<Cell> taken;
    std::map<std::string, int> counted;
    for (const auto& group : order)
        for (std::size_t i : group) {
            nlohmann::json& s = list[i];
            s.erase("unsettled");
            const auto cells = drawnCells(s);
            // Caps by name: an older legendary slate with a title naming none has no cap.
            const std::string kind = s.value("kind", "custom");
            const std::string type = kind == "netherking" || kind == "sparks" || namedSlate(s.value("slate", "")) ? slateType(s)
                                     : kind == "legendary" && namedByTitle(s.value("name", ""))           ? namedByTitle(s.value("name", ""))->name
                                                                                                           : std::string();
            const int cap = type.empty() ? -1 : slateCap(type);
            std::string why;
            if (cells.empty()) why = "it has no shape to place";
            else if (std::any_of(cells.begin(), cells.end(), [](const Cell& c) { return !SlateEditor::onBoard(c); }))
                why = "it hangs off the board";
            else if (std::any_of(cells.begin(), cells.end(), [&](const Cell& c) { return taken.contains(c); }))
                why = "it overlaps another slate";
            else if (cap >= 0 && counted[type] >= cap)
                why = "a board holds at most " + std::to_string(cap) + " " + type;
            if (!why.empty()) {
                s["unsettled"] = why;
                continue;
            }
            taken.insert(cells.begin(), cells.end());
            ++counted[type];
        }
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

// A slate's bottom mod as one talent text (" | " between its lines); empty when it is a core talent, which cannot be
// copied (owner).
std::string bottomText(const nlohmann::json& slate) {
    const std::string kind = slate.value("kind", "custom");
    if (kind == "legendary") {
        const auto mods = slate.value("mods", nlohmann::json::array());
        if (mods.empty() || mods.back().value("kind", "") == "core") return {};
        return mods.back().value("text", "");
    }
    if (kind == "god") {
        const auto branded = slate.value("branded", nlohmann::json::array());
        const auto fixed = slate.value("fixed", nlohmann::json::array());
        if (!branded.empty()) return branded.back().get<std::string>();
        if (!fixed.empty()) return fixed.back().get<std::string>();
        return {};
    }
    if (kind == "sparks") return {};   // copied lines are not copied again
    if (kind == "netherking") {   // the whole slate: its last Brand (copiers take the touched cell's own)
        const auto branded = slate.value("branded", nlohmann::json::array());
        return branded.empty() ? std::string() : branded.back().get<std::string>();
    }
    const auto lines = slate.value("lines", nlohmann::json::array());
    return lines.empty() ? std::string() : lines.back().get<std::string>();
}

// The same as lines.
QStringList bottomMod(const nlohmann::json& slate) {
    const std::string text = bottomText(slate);
    if (text.empty()) return {};
    return slate.value("kind", "custom") == "custom" ? QStringList{qs(text)} : splitLines(text);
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
// ("14% chance ..."), both values of "Adds A - B ...", and the share after "Consumes" or "Restores" (Fallen Starlight's
// "Consumes 4% of current Mana ..." and "Restores 1% Missing Life ...", owner 2026-12-05: Judgment boosts both); not counts after "every" or "up to", nor an Interval. Rounding
// (owner): % values keep one decimal as the game shows them ("+12.6% Melee Damage"), whole numbers round
// half up (+1 Max Focus Blessing Stack x1.52 -> +2), except a rate ("+1 Mana per 6 Intelligence", "0.3% Attack Speed
// for every 1% of Life lost"), which keeps two decimals: GRosa2_Mana's sheet gives the Goddess of Knowledge slate's line
// at +47% 161 Mana (1.47 per 6), and A Corner of Divinity's at +40% fits its Attack Speed only as 0.42 (2026-12-05).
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
        bool scale = (signedValue || at == 0 || (adds && seen < 2) || before.endsWith("Consumes ") ||
                      before.endsWith("Restores ")) &&
                     !before.endsWith("every ") && !before.endsWith("up to ");
        ++seen;
        if (!scale) continue;
        const double v = m.captured(2).toDouble() * factor;
        const bool percent = line.mid(m.capturedEnd(), 1) == "%";
        static const QRegularExpression rate(QStringLiteral("^%? [A-Za-z ]+ (?:per|for every) [0-9]"));
        const bool perStat = rate.match(line.mid(m.capturedEnd())).hasMatch();
        const double rounded = perStat ? std::round(v * 100.0) / 100.0 : percent ? std::round(v * 10.0) / 10.0 : std::floor(v + 0.5);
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

// One Nether King talent as the board applies it, into `lines` (or `inactive` while it is off): a "When <Divinity> is
// active, ..." talent only while that Divinity acts; "..., for every 1 [adjacent|non-adjacent] Divinity Slate [along
// the connecting line], gain(s): | X" gives X once per slate the Nether King counts. A copy (Prairie, Sparks of Moth
// Fire, Space Rift) is applied the same way, with the Nether King's own count: slates touching the Nether King count,
// slates touching the copier do not (owner, tested in game 2026-12-04, Banishment with Prairie).
// `shown`, when given, gets the same lines as the cards show them: a per-slate gain keeps its own value (at `effect`)
// with the count in brackets, "+1% Max Elemental Resistance (3)", never the total (owner, 2026-12-05); the engine
// reads `lines`.
void applyNetherKingTalent(const std::string& text, const std::string& divinity, bool active, const NetherKingBoard& board,
                           double effect, nlohmann::json& lines, nlohmann::json& inactive, nlohmann::json* shown = nullptr) {
    const QStringList pieces = splitLines(text);
    if (const std::string need = requiredDivinity(text); !need.empty() && (!active || need != divinity)) {
        for (const QString& p : pieces) inactive.push_back(p.toStdString());
        return;
    }
    static const QRegularExpression perSlate(
        QStringLiteral("for every 1 (adjacent |non-adjacent )?Divinity Slate(?: along the connecting line)?, gains?:$"));
    if (const auto m = perSlate.match(pieces.value(0)); m.hasMatch() && pieces.size() > 1) {
        const QString which = m.captured(1).trimmed();
        const std::size_t count = which == "adjacent"       ? board.adjacent.size()
                                  : which == "non-adjacent" ? board.nonAdjacent.size()
                                                            : board.onLine.size();
        lines.push_back(pieces[0].toStdString());
        if (shown) shown->push_back(pieces[0].toStdString());
        for (int p = 1; p < pieces.size(); ++p) {
            lines.push_back(scaleLine(pieces[p], effect * count).toStdString());
            if (shown) shown->push_back(QString("%1 (%2)").arg(scaleLine(pieces[p], effect)).arg(count).toStdString());
        }
        return;
    }
    for (const QString& p : pieces) {
        lines.push_back(scaleLine(p, effect).toStdString());
        if (shown) shown->push_back(lines.back());
    }
}

// A Nether King as it acts on the board: its divinity, what it counts, whether it acts (only the first on the board
// does: `first`) and the effect of its own Brands (Judgment: -30% while it acts).
struct NetherKingState {
    std::string divinity;
    NetherKingBoard board;
    bool active = false;
    double brandEffect = 1.0;
};

NetherKingState netherKingState(const nlohmann::json& list, std::size_t k, bool first) {
    const nlohmann::json& s = list[k];
    NetherKingState st;
    st.divinity = s.value("divinity", "Judgment");
    // Contamination's Autocracy line lets diagonal neighbours count as touching.
    bool diagonal = false;
    for (const char* key : {"fixed", "branded"})
        for (const auto& t : s.value(key, nlohmann::json::array()))
            diagonal = diagonal || t.get<std::string>().find("diagonally adjacent spaces") != std::string::npos;
    st.board = netherKingBoard(list, k, diagonal && st.divinity == "Contamination");
    st.active = st.board.active() && first;
    st.brandEffect = st.divinity == "Judgment" && st.active ? 0.7 : 1.0;
    return st;
}

// A copying slate's copied talents ({text, nk: the Nether King it came from}) as they apply, into `lines` (and
// `inactive`); each entry gets "lines", what it gave (and "shown", those lines as the card shows them). One copied
// from the Nether King is applied as that Nether King applies its own (applyNetherKingTalent), at full effect
// (Judgment's -30% is on the Nether King's own Brands).
void applyCopies(const nlohmann::json& list, nlohmann::json& entries, nlohmann::json& lines, nlohmann::json& inactive) {
    int first = -1;
    for (std::size_t k = 0; k < list.size() && first < 0; ++k)
        if (isNetherKing(list[k])) first = static_cast<int>(k);
    for (auto& entry : entries) {
        const std::string text = entry.value("text", "");
        nlohmann::json given = nlohmann::json::array();
        if (const int nk = entry.value("nk", -1); nk >= 0 && nk < static_cast<int>(list.size())) {
            const NetherKingState king = netherKingState(list, nk, nk == first);
            nlohmann::json off = nlohmann::json::array(), shown = nlohmann::json::array();
            applyNetherKingTalent(text, king.divinity, king.active, king.board, 1.0, given, off, &shown);
            for (const auto& l : off) inactive.push_back(l);
            for (const auto& l : given) lines.push_back(l);
            entry["lines"] = given.empty() ? off : given;
            if (!given.empty()) entry["shown"] = shown;   // as the card shows them (per-slate gains with their count)
            continue;
        }
        for (const QString& l : splitLines(text)) given.push_back(l.toStdString());
        for (const auto& l : given) lines.push_back(l);
        entry["lines"] = given;
    }
}

// A Nether King's talents (fixed, then branded) as its card shows them: each as the board applies it, a per-slate
// gain with its own value and the count in brackets (applyNetherKingTalent's `shown`); one that is off as written.
std::vector<QStringList> netherKingShown(const nlohmann::json& list, std::size_t k) {
    std::size_t first = k;
    for (std::size_t j = 0; j < k; ++j)
        if (isNetherKing(list[j])) first = std::min(first, j);
    const NetherKingState st = netherKingState(list, k, first == k);
    std::vector<QStringList> out;
    for (const char* key : {"fixed", "branded"})
        for (const auto& t : list[k].value(key, nlohmann::json::array())) {
            nlohmann::json lines = nlohmann::json::array(), off = nlohmann::json::array(), shown = nlohmann::json::array();
            applyNetherKingTalent(t.get<std::string>(), st.divinity, st.active, st.board,
                                  std::string(key) == "branded" ? st.brandEffect : 1.0, lines, off, &shown);
            QStringList node;
            for (const auto& l : lines.empty() ? off : shown) node << qs(l.get<std::string>());
            out.push_back(node);
        }
    return out;
}

// The copying slates' "lines" (and "inactive_lines") from the "copied" talents updateSparks() left on them, which
// are not kept (the card works them out again).
void writeCopies(nlohmann::json& list) {
    for (auto& s : list) {
        if (s.value("kind", "") != "sparks" || !s.contains("copied")) continue;
        nlohmann::json entries = s["copied"], lines = nlohmann::json::array(), inactive = nlohmann::json::array();
        s.erase("copied");
        applyCopies(list, entries, lines, inactive);
        s["lines"] = lines;
        if (!inactive.empty()) s["inactive_lines"] = inactive;
    }
}

} // namespace

QStringList SlateEditor::problems(const nlohmann::json& build) {
    QStringList out;
    const auto slates = build.value("slates", nlohmann::json::array());
    std::map<Cell, int> taken;
    std::map<QString, std::pair<int, QString>> divinity;   // a talent at any values -> copies, as first written
    std::map<std::string, int> named;   // named slates on the board, for the per-board caps
    for (std::size_t i = 0; i < slates.size(); ++i) {
        const auto& s = slates[i];
        const QString name = QString("Slate %1 (%2)").arg(i + 1).arg(qs(s.value("name", "")));
        if (!s.contains("cell")) continue;   // in the inventory
        if (s.contains("unsettled")) {
            out << name + ": not counted, " + qs(s.value("unsettled", "")) + "; move it to a free spot";
            continue;
        }
        const auto cells = cellsOf(s);
        ++named[slateType(s)];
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
                legendary += m.value("kind", "") == "legendary" || m.value("kind", "") == "medium";
            }
            const bool pedigree = title.find("Pedigree") != std::string::npos;
            if (cores > 0 && !pedigree) out << name + ": core talents only roll on Pedigree of Gods";
            if (pedigree && cores > 2) out << name + ": at most 2 core talents";
            if (pedigree && mods.size() > 4) out << name + QString(": %1 mods, Pedigree of Gods has 4").arg(mods.size());
            if (title.find("Fallen Starlight") != std::string::npos) {
                if (mods.size() > 4) out << name + QString(": %1 mods, Fallen Starlight has 4").arg(mods.size());
                if (legendary > 2) out << name + ": at most 2 Legendary Medium or Medium talents on Fallen Starlight";
            }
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
        // The same talent at other values (a copy Judgment boosted) is still a copy: the engine applies the strongest.
        for (const auto& l : s.value(s.contains("effective_lines") ? "effective_lines" : "lines", nlohmann::json::array()))
            if (const QString line = qs(l.get<std::string>()); line.contains("Max Active Divinity: 1")) {
                auto& [count, shown] = divinity[QString(line).replace(QRegularExpression(QStringLiteral("[+-]?\\d+(?:\\.\\d+)?")), "#")];
                if (count++ == 0) shown = line;
            }
    }
    for (const auto& [key, copies] : divinity)
        if (copies.first > 1)
            out << QString("\"%1\" is on %2 slates but applies once (Max Active Divinity 1)").arg(copies.second).arg(copies.first);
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
            b->setAcceptDrops(true);       // slates dragged from the inventory or around the board
            b->installEventFilter(this);   // drag, drop, click and right-click: see eventFilter()
            cells_[c][r] = b;
            b->setVisible(onBoard({c, r}));
        }
    auto* layer = new PaintLayer(boardArea_);   // above the cells: see paintArt()
    layer->paint = [this](QPainter& p) { paintArt(p); };
    layer->setAttribute(Qt::WA_TransparentForMouseEvents);
    layer->setAttribute(Qt::WA_OpaquePaintEvent);   // it draws the board's background and empty cells itself
    artLayer_ = layer;
    // The nebulae drift and the stars twinkle (about 30 frames a second, fewer when a frame is slow to paint), only
    // while the board is on screen. Settings > "Slate animations" off: one still frame (the board as at its start).
    clock_.start();
    auto* tick = new QTimer(this);
    connect(tick, &QTimer::timeout, this, [this, tick, animated = true]() mutable {
        tick->setInterval(std::clamp(int(paintMs_ * 4), 33, 250));
        const bool on = effects::slateAnimations();
        if (!on && !animated) return;
        animated = on;
        if (artLayer_->isVisible() && !window()->isMinimized() && !drawn_.empty()) artLayer_->update();
    });
    tick->start(33);
    board_ = boardBox;
    boardLayout->addWidget(boardArea_, 1);
    below_ = new QWidget(boardArea_);   // Optimize board, hint and warnings, kept right under the cells
    below_->installEventFilter(this);
    auto* belowLayout = new QVBoxLayout(below_);
    belowLayout->setContentsMargins(0, 0, 0, 0);
    auto* buttonRow = new QHBoxLayout;
    optimize_ = new QPushButton("Optimize board");
    optimize_->setToolTip("Try every slate in every free spot, turned and flipped, and rearranged with each other slate "
                          "(copies and the Nether King worked out for each); make the best move, and again until no move "
                          "raises the DPS. One Undo takes it all back.");
    buttonRow->addWidget(optimize_);
    connect(optimize_, &QPushButton::clicked, this, [this] { optimizeBoard(); });
    buttonRow->addStretch(1);
    belowLayout->addLayout(buttonRow);
    auto* hint = new QLabel("Drag slates between the inventory and the board; while dragging, R or a right-click turns the "
                            "slate, F flips it and Esc cancels. Right-click a slate to turn, flip or "
                            "reshape it; double-click to inscribe its talents. Keys for the selected slate: R turns, F flips, "
                            "Delete takes it off the board.\nHold Alt over a Nether King's Source cell to see only its Source "
                            "talent.");
    hint->setWordWrap(true);
    hint->setStyleSheet("color: palette(placeholder-text)");
    belowLayout->addWidget(hint);
    notice_ = new QLabel;
    notice_->setWordWrap(true);
    notice_->setStyleSheet(checkcolour::css());
    notice_->setVisible(false);
    belowLayout->addWidget(notice_);
    warnings_ = new QLabel;
    warnings_->setWordWrap(true);
    warnings_->setStyleSheet("color: #e05555");
    belowLayout->addWidget(warnings_);
    outer->addWidget(boardBox, 3);

    // The Slate Inventory: the slates not on the board, as the Gear tab's inventory (owner, 2026-11-02).
    auto* right = new QVBoxLayout;
    auto* bagHead = new QHBoxLayout;
    bagTitle_ = new QLabel("Slate Inventory");
    QFont titleFont = bagTitle_->font();
    titleFont.setBold(true);
    bagTitle_->setFont(titleFont);
    bagHead->addWidget(bagTitle_);
    bagHead->addStretch();
    picker_ = new InventoryPicker;
    bagHead->addWidget(picker_);
    connect(picker_, &InventoryPicker::deleteRequested, this, [this] { deletePicked(); });
    auto* add = new QPushButton("Add Slate");
    add->setToolTip("Craft a new slate into the inventory");
    stylePrimaryButton(add);
    connect(add, &QPushButton::clicked, this, [this] {
        if (QDialog* dialog = addSlateDialog()) dialog->open();
    });
    bagHead->addWidget(add);
    right->addLayout(bagHead);
    bagSearch_ = new QLineEdit;
    bagSearch_->setPlaceholderText("Search the inventory by name or talent");
    bagSearch_->setClearButtonEnabled(true);
    connect(bagSearch_, &QLineEdit::textChanged, this, [this] { refreshInventory(); });
    right->addWidget(bagSearch_);
    bag_ = new TileGrid;
    // A slate dragged off the board onto the inventory is taken off.
    bag_->setDropHandler(
        [this](long long id) { return build_ && id > 0 && id <= static_cast<long long>(slates().size()) && slates()[id - 1].contains("cell"); },
        [this](long long id) { takeOffBoard(static_cast<int>(id - 1)); });
    auto* scroll = new QScrollArea;
    scroll->setWidget(bag_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    right->addWidget(scroll, 1);
    auto* help = new QLabel("Hover a slate for its card. Drag it onto the board to place it, or off the board onto the "
                            "inventory to take it off; right-click for more. Ctrl- or Shift-click slates in the "
                            "inventory (or Select) to delete several at once.");
    help->setWordWrap(true);
    help->setStyleSheet("color: palette(placeholder-text)");
    right->addWidget(help);
    outer->addLayout(right, 2);

    // Alt held over a Nether King's Source shows its Brand only, as the game's card does (owner, 2026-11-02). Taken
    // while a slate's card shows, so the menu bar does not open.
    auto* alt = new KeyWatch(this);
    alt->onKey = [this](QKeyEvent* e) {
        if (e->key() != Qt::Key_Alt || e->isAutoRepeat()) return false;
        altHeld_ = e->type() == QEvent::KeyPress;
        if (!card_ || !card_->isVisible() || cardIndex_ < 0 || cardIndex_ >= static_cast<int>(slates().size())) return false;
        if (isNetherKing(slates()[cardIndex_])) showSlateCard(cardIndex_, cardCell_, cardAnchor_, cardDps_);
        return true;
    };
    qApp->installEventFilter(alt);

    // Keys for the selected slate (owner, 2026-11-02): R turns it, F flips it, Delete takes it off the board (one in
    // the inventory is deleted).
    auto key = [this](const QKeySequence& sequence, auto act) {
        auto* shortcut = new QShortcut(sequence, this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, act] {
            if (selected()) act(selected_);
        });
    };
    key(QKeySequence(Qt::Key_R), [this](int i) { slateAction(i, "Rotate"); });
    key(QKeySequence(Qt::Key_F), [this](int i) { slateAction(i, "Flip"); });
    // With slates ticked in the inventory, Delete deletes them (after asking).
    for (const auto k : {Qt::Key_Delete, Qt::Key_Backspace}) {
        auto* shortcut = new QShortcut(QKeySequence(k), this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, [this] {
            if (!picker_->picked().empty()) deletePicked();
            else if (selected()) slateAction(selected_, slates()[selected_].contains("cell") ? "Take off the board" : "Delete");
        });
    }
    // An inventory slate's hover DPS: once worked out, the card still showing it gets its line.
    dpsAsker_ = new DpsAsker(this);
    dpsAsker_->done = [this] {
        if (card_ && card_->isVisible() && cardIndex_ >= 0 && cardIndex_ < static_cast<int>(slates().size()) &&
            !slates()[cardIndex_].contains("cell"))
            showSlateCard(cardIndex_, cardCell_, cardAnchor_, false);
    };
}

void SlateEditor::setDpsFunction(std::function<double(const nlohmann::json&)> dps) {
    dpsOf_ = std::move(dps);
    dpsAsker_->setDps(dpsOf_);
    if (craftDps_) craftDps_->setFunctions(dpsOf_, [this] { return build_ ? *build_ : nlohmann::json::object(); });
}

void SlateEditor::setBuild(nlohmann::json* build, bool keepView) {
    const bool other = build != build_;
    build_ = build;
    if (!build_) return;
    if (other && craftDps_ && crafter_->isVisible()) craftDps_->snapshotBase();   // weighed against the new build
    if (!keepView) selected_ = -1;
    picker_->clear();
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
}

nlohmann::json& SlateEditor::slates() {
    nlohmann::json& s = (*build_)["slates"];
    if (!s.is_array()) s = nlohmann::json::array();
    return s;
}

nlohmann::json* SlateEditor::selected() {
    if (!build_ || selected_ < 0 || selected_ >= static_cast<int>(slates().size())) return nullptr;
    return &slates()[selected_];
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
    std::map<Cell, QStringList> occupants;   // overlaps: a slate dropped where it does not fit (not counted)
    for (std::size_t i = 0; i < list.size(); ++i)
        for (const Cell& cell : drawnCells(list[i]))
            if (onBoard(cell)) occupants[cell] << QString::number(i + 1);
    // Each slate is one shape: its colour (and picture), one outline round the whole shape in a light shade of
    // its colour (light blue when selected, red on an overlap, teal when a Nether King's Divinity changes it), set
    // in evenly from the cells, inside corners too, so the board shows through between neighbouring slates; a
    // faint line between its own cells. Each Nether King cell is its own 1x1. A slate not counted (dropped where it
    // does not fit) has a red outline and is drawn over the others. The selected slate is drawn last. The cell buttons
    // stay (clicks, drags, tooltips) but are see-through under a slate.
    drawn_.clear();
    std::vector<std::size_t> order;
    for (int pass = 0; pass < 2; ++pass)   // the counted slates, then those not counted, on top
        for (std::size_t i = 0; i < list.size(); ++i)
            if (static_cast<int>(i) != selected_ && list[i].contains("unsettled") == (pass == 1)) order.push_back(i);
    if (selected_ >= 0 && selected_ < static_cast<int>(list.size())) order.push_back(selected_);
    for (const std::size_t i : order) {
        const QColor colour = slateColour(list[i], i);
        const bool chosen = static_cast<int>(i) == selected_;
        const bool netherKing = isNetherKing(list[i]);
        const bool touched = list[i].contains("effective_lines");   // boosted by Judgment or projected onto
        const std::vector<Cell> own = drawnCells(list[i]);
        bool overlapped = list[i].contains("unsettled");
        for (const Cell& cell : own) overlapped = overlapped || (onBoard(cell) && occupants[cell].size() > 1);
        BoardSlate slate;
        slate.look = slateLook(list[i]);
        slate.loop = loopLook(list[i]);
        slate.tint = colour;
        slate.flip = list[i].value("flip", false);
        slate.seed = int(i) * 7919 + 17;
        if (slateType(list[i]) == "Pedigree of Gods" || (slate.look == "legendary" && list[i].value("name", "").starts_with("Pedigree")))
            slate.portrait = slatePicture(list[i]).toImage();
        if (netherKing)
            for (std::size_t k = 0; k < own.size(); ++k) slate.cellLoops[own[k]] = netherKingLoop(list[i], k);
        if (netherKing) {
            static std::map<std::string, QImage> skulls;   // one per divinity, cut once
            const std::string divinity = list[i].value("divinity", "Judgment");
            if (!skulls.contains(divinity)) skulls[divinity] = firstFigure(slatePicture(list[i]).toImage());
            slate.portrait = skulls[divinity];
            slate.perCell = !slate.portrait.isNull();
        }
        slate.inner = colour.darker(135);
        // Outlines as the game's (owner's screenshot, 2026-11-02): named slates orange, Nether King magenta, god slates
        // a dark edge; a slate the Nether King changes gets a teal chain. Selected light blue, an overlap red.
        const std::string kindOf = list[i].value("kind", "custom");
        const bool named = kindOf == "legendary" || kindOf == "sparks" || (kindOf == "custom" && namedByTitle(list[i].value("name", "")));
        slate.chain = touched && !overlapped && !chosen && list[i].value("status", "").find("Judgment") != std::string::npos;
        slate.line = overlapped ? QColor("#e05555") : chosen ? QColor("#4fc3f7") : touched ? QColor("#2ee0b0")
                     : netherKing ? QColor("#e040c8") : named ? QColor("#e8902c") : colour.darker(170);
        slate.shape.assign(own.begin(), own.end());
        std::vector<std::pair<int, int>> shown;
        for (const Cell& cell : own) {
            if (!onBoard(cell)) continue;
            shown.push_back(cell);
            if (netherKing) slate.groups.push_back({cell});
            const QStringList& here = occupants[cell];
            // No numbers on the board (the game has none), only where slates overlap.
            if (here.size() > 1) slate.labels[cell] = here.join("+");
            QToolButton* b = cells_[cell.first][cell.second];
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
    } else {
        return;   // custom: as typed (Edit affixes); sparks and Nether King: filled in from the board by updateSparks()
    }
    s["lines"] = lines;
}

// Sparks of Moth Fire copies the bottom mod of the one slate touching its side; Prairie of every slate
// touching it. Core talents are not copied (owner). Each copied talent is whole ({text, nk: the Nether King it came
// from}), so a Nether King's per-slate Brand is applied as one and the card shows it as one node.
nlohmann::json SlateEditor::copiedTalents(const nlohmann::json& list, std::size_t i) const {
    std::map<int, std::set<Cell>> hit;
    const auto sources = touching(list, i, &hit);
    const std::string side = list[i].value("side", "Up");
    const bool all = side == "All" || side == "Residence";
    nlohmann::json copied = nlohmann::json::array();
    auto copy = [&](const std::string& text, int nk) {
        if (text.empty()) return;
        nlohmann::json entry = {{"text", text}};
        if (nk >= 0) entry["nk"] = nk;
        copied.push_back(entry);
    };
    if (!all && sources.size() != 1) return copied;
    for (int src : sources) {
        if (isNetherKing(list[src])) {
            // Each Nether King cell is its own 1x1: a copier takes the touched cells' talents (owner: Prairie
            // copies an Offspring's "+1 to All Skills' Levels").
            for (const Cell& cell : hit[src])
                for (const std::string& text : netherKingCellTalents(list[src], cell)) {
                    if (copiesTalents(side)) {
                        std::string cls = "other";
                        for (const auto& e : data_["pools"].value("Nether King", nlohmann::json::array()))
                            if (e.value("text", "") == text) cls = talentClass("", e.value("name", ""));
                        if (side == "Residence" ? cls != "medium" : cls == "other") continue;
                    }
                    copy(text, src);
                }
            continue;
        }
        if (!copiesTalents(side)) {
            copy(bottomText(list[src]), -1);
            continue;
        }
        for (const auto& [text, cls] : talents(list[src]))
            if (side == "Residence" ? cls == "medium" : cls != "other") copy(text, -1);
    }
    return copied;
}

void SlateEditor::updateSparks() {
    auto& list = slates();
    settle(list);
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i].value("kind", "") == "sparks") list[i]["copied"] = copiedTalents(list, i);
    updateNetherKing();   // writes their lines (writeCopies)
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
    writeCopies(list);   // before the Nether King's effects, which read the copiers' lines
    int nk = -1;   // the board holds one (the cap); only the first acts on the board
    for (std::size_t k = 0; k < list.size(); ++k) {
        if (!isNetherKing(list[k])) continue;
        if (nk < 0) nk = static_cast<int>(k);
        nlohmann::json& s = list[k];
        const bool first = nk == static_cast<int>(k);
        const NetherKingState state = netherKingState(list, k, first);
        const std::string& divinity = state.divinity;
        const NetherKingBoard& board = state.board;
        const bool active = state.active;
        const double brandEffect = state.brandEffect;   // Judgment: -30% own Brands

        nlohmann::json lines = nlohmann::json::array(), inactive = nlohmann::json::array();
        auto add = [&](const std::string& text, double effect) {
            applyNetherKingTalent(text, divinity, active, board, effect, lines, inactive);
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

// After any slate change: copies follow the board, the list and board redraw, the build is marked changed.
void SlateEditor::commit() {
    updateSparks();
    refresh();
    emit changed();
}

// The slate on a board cell: the selected one if it covers the cell (so it can be grabbed out of an overlap), else
// the one drawn on top (one not counted before a counted one).
int SlateEditor::slateAt(std::pair<int, int> cell) {
    const auto& list = slates();
    auto covers = [&](int i) {
        const auto cells = drawnCells(list[i]);
        return std::find(cells.begin(), cells.end(), cell) != cells.end();
    };
    if (selected_ >= 0 && selected_ < static_cast<int>(list.size()) && covers(selected_)) return selected_;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = static_cast<int>(list.size()) - 1; i >= 0; --i)
            if (list[i].contains("unsettled") == (pass == 0) && covers(i)) return i;
    return -1;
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

double SlateEditor::animationSeconds() const { return effects::slateAnimations() ? clock_.elapsed() / 1000.0 : 0.0; }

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
    // The board as the game's (owner's screenshot, 2026-11-02): deep blue with faint diagonal light, and each empty
    // cell a slab of dark marble with a bevel and a few fine veins.
    {
        QLinearGradient sky(0, 0, art_.size.width(), art_.size.height());
        sky.setColorAt(0, QColor("#0f1a26"));
        sky.setColorAt(0.5, QColor("#16283a"));
        sky.setColorAt(1, QColor("#0c1520"));
        under.fillRect(QRectF(QPointF(0, 0), QSizeF(art_.size)), sky);
        under.setPen(QPen(QColor(150, 190, 230, 18), std::max(1.0, cellPx_ / 40.0)));
        for (int k = -6; k < 12; ++k) {
            const double x = k * cellPx_ * 1.3;
            under.drawLine(QPointF(x, art_.size.height()), QPointF(x + art_.size.height(), 0));
        }
    }
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c) {
            if (!onBoard({c, r}) || covered.contains({c, r})) continue;
            const QRectF cell = rectOf(c, r).adjusted(2, 2, -2, -2);
            QLinearGradient stone(cell.topLeft(), cell.bottomRight());
            stone.setColorAt(0, QColor("#2a2c30"));
            stone.setColorAt(1, QColor("#1a1b1e"));
            under.setPen(Qt::NoPen);
            under.setBrush(stone);
            under.drawRect(cell);
            const double bevel = std::max(2.0, cellPx_ / 22.0);
            under.setPen(QPen(QColor(255, 255, 255, 34), bevel));
            under.drawLine(cell.topLeft() + QPointF(bevel / 2, bevel / 2), cell.topRight() + QPointF(-bevel / 2, bevel / 2));
            under.drawLine(cell.topLeft() + QPointF(bevel / 2, bevel / 2), cell.bottomLeft() + QPointF(bevel / 2, -bevel / 2));
            under.setPen(QPen(QColor(0, 0, 0, 120), bevel));
            under.drawLine(cell.bottomLeft() + QPointF(bevel / 2, -bevel / 2), cell.bottomRight() - QPointF(bevel / 2, bevel / 2));
            under.drawLine(cell.topRight() + QPointF(-bevel / 2, bevel / 2), cell.bottomRight() - QPointF(bevel / 2, bevel / 2));
            unsigned h = unsigned(c * 31 + r * 17 + 7) * 2654435761u;
            auto next = [&h] {
                h ^= h << 13, h ^= h >> 17, h ^= h << 5;
                return (h & 0xffff) / 65535.0;
            };
            under.setPen(QPen(QColor(200, 205, 215, 26), 1));
            for (int v = 0; v < 3; ++v) {
                const QPointF from(cell.left() + next() * cell.width(), cell.top() + next() * cell.height());
                const QPointF to(cell.left() + next() * cell.width(), cell.top() + next() * cell.height());
                under.drawLine(from, to);
            }
        }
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
            if (slate.perCell && std::all_of(group.begin(), group.end(), [&](const Cell& c) {
                    const auto it = slate.cellLoops.find(c);
                    return it != slate.cellLoops.end() && !it->second.empty();
                })) {
                for (const Cell& c : group) art_.cellLoops.push_back({outline, rectOf(c.first, c.second), slate.cellLoops.at(c)});
            } else if (slate.perCell && !netherKingCellLoop().isNull()) {
                for (const auto& [c, r] : group) art_.skulls.push_back({outline, rectOf(c, r)});   // played each frame
            } else if (!slate.portrait.isNull() && slate.perCell) {
                under.save();
                under.setClipPath(outline);
                for (const auto& [c, r] : group) {
                    const QRectF cell = rectOf(c, r);
                    const QSizeF size = QSizeF(slate.portrait.size()).scaled(cell.size(), Qt::KeepAspectRatioByExpanding);
                    under.drawImage(QRectF(cell.center() - QPointF(size.width() / 2, size.height() / 2), size), slate.portrait);
                }
                under.restore();
            } else if (!slate.portrait.isNull()) {
                // Cover the slate's whole shape, mirrored to match its flip (the screenshot's slate is flipped).
                const QImage art = slate.flip ? slate.portrait : slate.portrait.mirrored(true, false);
                const QSizeF size = QSizeF(art.size()).scaled(whole.size(), Qt::KeepAspectRatioByExpanding);
                under.save();
                under.setClipPath(outline);
                under.drawImage(QRectF(whole.center() - QPointF(size.width() / 2, size.height() / 2), size), art);
                under.restore();
            } else {
                // The emblem in each cell, brightening the drifting nebula under it (drawn each frame, paintArt).
                art_.emblems.addPath(emblemsIn(squares));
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
            over.setBrush(Qt::NoBrush);
            if (slate.chain) {
                art_.chains.push_back({outline, slate.line});   // drawn moving, each frame (paintArt)
                art_.chainPen = pen;
            } else {
                over.setPen(QPen(slate.line, pen, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
                over.drawPath(outline);
            }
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
        const std::size_t wanted = slate.loop.empty() ? slate.shape.size() * 5 : 0;   // a game loop has its own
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
    // Nether King cells: the game's moving skull, its loop's frames crossfaded in turn (owner's recording: 42 frames
    // over 20.9 s).
    if (!art_.skulls.empty()) {
        const QPixmap& loop = netherKingCellLoop();
        constexpr int kFrames = 42, kColumns = 7;
        constexpr double kLoopSeconds = 20.9;
        const double side = loop.width() / double(kColumns);
        const double at = std::fmod(t / kLoopSeconds, 1.0) * kFrames;
        const int a = int(at) % kFrames, b = (a + 1) % kFrames;
        auto source = [&](int k) { return QRectF((k % kColumns) * side, (k / kColumns) * side, side, side); };
        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        for (const auto& [shape, cell] : art_.skulls) {
            painter.setClipPath(shape);
            painter.setOpacity(1.0);
            painter.drawPixmap(cell, loop, source(a));
            painter.setOpacity(at - std::floor(at));
            painter.drawPixmap(cell, loop, source(b));
        }
        painter.restore();
    }
    // Nether King cells with their own films.
    for (const auto& [shape, cell, look] : art_.cellLoops) {
        painter.save();
        painter.setClipPath(shape);
        drawLoop(painter, slateLoop(look), cell, cellPx_, t);
        painter.restore();
    }
    // The nebulae: two layers of each slate's texture drifting apart, inside its shape.
    for (std::size_t i = 0; i < drawn_.size(); ++i) {
        const BoardSlate& slate = drawn_[i];
        if (!slate.portrait.isNull()) continue;   // its picture covers it
        painter.setClipRegion(art_.areas[i]);
        const QRectF& whole = art_.wholes[i];
        if (!slate.loop.empty()) {   // the game's own moving nebula
            painter.setOpacity(1.0);
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            drawLoop(painter, slateLoop(slate.loop), whole, cellPx_, t);
            continue;
        }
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
    drawEmblems(painter, art_.emblems);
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
    // Judgment's ghostly chains (owner, 2026-11-02): a soft glow that breathes, and links that creep round the slate,
    // each link a pale ring over a darker one so they read as interlocking; a second, fainter run drifts the other way.
    const double pen = art_.chainPen;
    for (const auto& [path, colour] : art_.chains) {
        const double breathe = 0.5 + 0.5 * std::sin(t * 1.6);
        QColor glow = colour;
        glow.setAlphaF(float(0.10 + 0.16 * breathe));
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(glow, pen * 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
        glow.setAlphaF(float(0.18 + 0.2 * breathe));
        painter.setPen(QPen(glow, pen * 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
        auto links = [&](double width, const QColor& c, double offset) {
            QPen p(c, width, Qt::CustomDashLine, Qt::RoundCap, Qt::RoundJoin);
            p.setDashPattern({2.4, 1.6});
            p.setDashOffset(offset);
            painter.setPen(p);
            painter.drawPath(path);
        };
        const double creep = std::fmod(t * 2.0, 4.0);   // in pen widths: one link and gap every 4
        QColor dark = colour.darker(220);
        dark.setAlphaF(0.75f);
        QColor pale = colour.lighter(150);
        pale.setAlphaF(float(0.55 + 0.35 * breathe));
        links(pen * 1.7, dark, -creep);
        links(pen * 0.95, pale, -creep);
        QColor ghost = colour.lighter(170);
        ghost.setAlphaF(float(0.18 + 0.22 * (1.0 - breathe)));
        links(pen * 0.7, ghost, creep + 2.0);
    }
    // A slate dragged over the board: where it lands, blue where it counts, red where it would not (it lands anyway).
    if (!dropCells_.empty()) {
        painter.setPen(QPen(dropFits_ ? QColor("#4fc3f7") : QColor("#e05555"), 2.5));
        painter.setBrush(dropFits_ ? QColor(79, 195, 247, 70) : QColor(224, 85, 85, 70));
        for (const Cell& c : dropCells_)
            if (c.first >= 0 && c.first < 6 && c.second >= 0 && c.second < 6)
                painter.drawRoundedRect(QRectF(cells_[c.first][c.second]->geometry()).adjusted(3, 3, -3, -3), 4, 4);
    }
    paintMs_ = cost.nsecsElapsed() / 1e6;
}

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
    auto* cell = qobject_cast<QToolButton*>(watched);
    if (!cell || !build_ || !cell->property("col").isValid()) return QWidget::eventFilter(watched, event);
    const Cell at{cell->property("col").toInt(), cell->property("row").toInt()};
    switch (event->type()) {
    // Hovering a slate: its card at once, with the DPS without it once the pointer rests (the tooltip delay).
    case QEvent::Enter:
    case QEvent::ToolTip: {
        altHeld_ = QGuiApplication::queryKeyboardModifiers() & Qt::AltModifier;
        const int index = slateAt(at);
        if (index < 0) hideSlateCard();
        else showSlateCard(index, at, QRect(cell->mapToGlobal(QPoint(0, 0)), cell->size()), event->type() == QEvent::ToolTip);
        return event->type() == QEvent::ToolTip;
    }
    case QEvent::Leave:
        hideSlateCard();
        return false;
    // A slate dragged over the board: where it would land, blue if it counts there, red if not (it still lands).
    case QEvent::DragEnter:
    case QEvent::DragMove: {
        auto* e = static_cast<QDragMoveEvent*>(event);
        const long long id = e->mimeData()->data(kSlateMime).toLongLong();
        if (!e->mimeData()->hasFormat(kSlateMime) || id <= 0 || id > static_cast<long long>(slates().size())) return false;
        hideSlateCard();
        const auto [placed, ok] = dropAt(static_cast<int>(id - 1), at, boardDrag_ ? std::optional<Cell>(dragGrab_) : std::nullopt);
        nlohmann::json shown = placed;
        shown.erase("unsettled");
        dropCells_ = drawnCells(shown);
        dropFits_ = ok;
        artLayer_->update();
        e->acceptProposedAction();
        return true;
    }
    case QEvent::DragLeave:
        dropCells_.clear();
        artLayer_->update();
        return true;
    case QEvent::Drop: {
        auto* e = static_cast<QDropEvent*>(event);
        const long long id = e->mimeData()->data(kSlateMime).toLongLong();
        dropCells_.clear();
        if (!e->mimeData()->hasFormat(kSlateMime) || id <= 0 || id > static_cast<long long>(slates().size())) return false;
        e->acceptProposedAction();
        const std::optional<Cell> grab = boardDrag_ ? std::optional<Cell>(dragGrab_) : std::nullopt;
        // Placed once the drag has finished (the board is rebuilt then, the dragged cell with it).
        QTimer::singleShot(0, this, [this, id, at, grab] { placeSlate(static_cast<int>(id - 1), at, grab); });
        return true;
    }
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick: {
        auto* me = static_cast<QMouseEvent*>(event);
        const int i = slateAt(at);
        dragSlate_ = -1;
        select(i);
        if (i < 0) return true;
        if (me->button() == Qt::RightButton) {
            slateMenu(i, me->globalPosition().toPoint());
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            hideSlateCard();
            openCrafter();
        } else if (me->button() == Qt::LeftButton) {
            const auto anchor = slates()[i].value("cell", std::vector<int>{0, 0});
            dragSlate_ = i;
            dragGrab_ = {at.first - anchor[0], at.second - anchor[1]};
            pressAt_ = me->globalPosition().toPoint();
        }
        return true;
    }
    case QEvent::MouseMove: {
        auto* me = static_cast<QMouseEvent*>(event);
        if (dragSlate_ < 0 || !(me->buttons() & Qt::LeftButton) ||
            (me->globalPosition().toPoint() - pressAt_).manhattanLength() < QApplication::startDragDistance())
            return true;
        // The slate is dragged as the inventory's tiles are: onto another spot on the board, or off it onto the inventory.
        const int index = dragSlate_;
        dragSlate_ = -1;
        startDrag(index, dragGrab_, me->globalPosition().toPoint());
        return true;
    }
    case QEvent::MouseButtonRelease:
        dragSlate_ = -1;
        return true;
    default:
        return QWidget::eventFilter(watched, event);
    }
}

nlohmann::json SlateEditor::dragged() const {
    nlohmann::json s = (*build_)["slates"][drag_.index];
    s.erase("unsettled");
    if (!isNetherKing(s)) {   // a Nether King slate turns only through its anchor cells
        s["rotation"] = drag_.rotation;
        s["flip"] = drag_.flip;
    }
    return s;
}

std::vector<Cell> SlateEditor::dragOffsets() const {
    nlohmann::json probe = dragged();
    probe["cell"] = {0, 0};
    return drawnCells(probe);
}

QPoint SlateEditor::boardCellCentreForTest(Cell cell) const {
    const QToolButton* b = cells_[cell.first][cell.second];
    return b->mapToGlobal(b->rect().center());
}

void SlateEditor::startDrag(int index, std::optional<Cell> grab, const QPoint& global) {
    if (!build_ || drag_.index >= 0 || index < 0 || index >= static_cast<int>(slates().size())) return;
    const nlohmann::json& s = slates()[index];
    if (s.value("shape", "").empty()) return;   // an older custom slate with no shape: nothing to place
    hideSlateCard();
    drag_ = {};
    drag_.index = index;
    drag_.rotation = s.value("rotation", 0);
    drag_.flip = s.value("flip", false);
    drag_.fromBoard = s.contains("cell");
    const std::vector<Cell> offsets = dragOffsets();
    if (offsets.empty()) {
        drag_.index = -1;
        return;
    }
    // Held by the pressed cell; from the inventory by the cell nearest the shape's middle.
    std::size_t held = 0;
    if (grab) {
        const auto it = std::find(offsets.begin(), offsets.end(), *grab);
        held = it == offsets.end() ? 0 : std::size_t(it - offsets.begin());
    } else {
        double cx = 0, cy = 0;
        for (const Cell& c : offsets) cx += c.first, cy += c.second;
        cx /= double(offsets.size());
        cy /= double(offsets.size());
        double best = 1e9;
        for (std::size_t k = 0; k < offsets.size(); ++k)
            if (const double d = std::hypot(offsets[k].first - cx, offsets[k].second - cy); d < best - 1e-9) best = d, held = k;
    }
    drag_.grabbed = int(held);
    if (!ghost_) ghost_ = new DragGhost(this);
    ghostKey_.clear();
    auto* watch = new DragWatch(this);
    watch->on = [this](QEvent* e) {
        switch (e->type()) {
        case QEvent::MouseMove:
            moveDrag(static_cast<QMouseEvent*>(e)->globalPosition().toPoint());
            return true;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
            if (static_cast<QMouseEvent*>(e)->button() == Qt::RightButton) turnDrag(false);
            return true;
        case QEvent::MouseButtonRelease:
            if (static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton) endDrag(true);
            return true;
        case QEvent::ContextMenu:
        case QEvent::Wheel:
            return true;
        case QEvent::ShortcutOverride:
        case QEvent::KeyPress: {
            auto* k = static_cast<QKeyEvent*>(e);
            if (k->key() != Qt::Key_R && k->key() != Qt::Key_F && k->key() != Qt::Key_Escape) return false;
            if (e->type() == QEvent::ShortcutOverride) {   // the keys go to the drag, not the selected slate's shortcuts
                e->accept();
                return true;
            }
            if (k->key() == Qt::Key_Escape) endDrag(false);
            else if (!k->isAutoRepeat()) turnDrag(k->key() == Qt::Key_F);
            return true;
        }
        case QEvent::ApplicationStateChange:
            if (QGuiApplication::applicationState() != Qt::ApplicationActive) endDrag(false);
            return false;
        default:
            return false;
        }
    };
    dragWatch_ = watch;
    qApp->installEventFilter(watch);
    moveDrag(global);
}

void SlateEditor::moveDrag(const QPoint& global) {
    if (drag_.index < 0) return;
    drag_.at = global;
    const nlohmann::json s = dragged();
    const std::vector<Cell> offsets = dragOffsets();
    const Cell held = offsets[std::size_t(drag_.grabbed) % offsets.size()];
    // The board cell under the pointer (any of the 6x6, so it may hang off the board, red, as a drop there would).
    const QPoint origin = cells_[0][0]->geometry().topLeft();
    const QPoint local = boardArea_->mapFromGlobal(global) - origin;
    drag_.target.reset();
    if (local.x() >= 0 && local.y() >= 0 && local.x() < 6 * cellPx_ && local.y() < 6 * cellPx_ && boardArea_->isVisible())
        drag_.target = Cell{local.x() / cellPx_, local.y() / cellPx_};
    const QRect bag(bag_->parentWidget()->mapToGlobal(QPoint()), bag_->parentWidget()->size());
    nlohmann::json shown = s;
    QColor line;
    QPoint topLeft;
    const std::vector<Cell> before = dropCells_;
    if (drag_.target) {
        // On the board: lying on the cells it would land on, outlined blue where it counts, red where not.
        auto [landing, ok] = dropAt(drag_.index, *drag_.target, held, &s);
        drag_.landing = landing;
        drag_.fits = ok;
        shown = landing;
        dropCells_ = drawnCells(landing);
        dropFits_ = ok;
        line = ok ? QColor("#4fc3f7") : QColor("#e05555");
        int minC = 99, minR = 99;
        for (const Cell& c : dropCells_) minC = std::min(minC, c.first), minR = std::min(minR, c.second);
        topLeft = boardArea_->mapToGlobal(origin + QPoint(minC * cellPx_, minR * cellPx_));
    } else {
        // Off the board: the held cell's middle under the pointer; gold over the inventory when it would be taken off.
        dropCells_.clear();
        shown["cell"] = {0, 0};   // drawn from its own shape (one from the inventory has no cell yet)
        const std::string kind = s.value("kind", "custom");
        const bool named = kind == "legendary" || kind == "sparks" || (kind == "custom" && namedByTitle(s.value("name", "")));
        line = drag_.fromBoard && bag.contains(global) ? QColor("#f2d070")
               : isNetherKing(s)                       ? QColor("#e040c8")
               : named                                 ? QColor("#e8902c")
                                                       : slateColour(s, std::size_t(drag_.index)).darker(170);
        int minC = 99, minR = 99;
        for (const Cell& c : offsets) minC = std::min(minC, c.first), minR = std::min(minR, c.second);
        topLeft = global - QPoint((held.first - minC) * cellPx_ + cellPx_ / 2, (held.second - minR) * cellPx_ + cellPx_ / 2);
    }
    if (dropCells_ != before) artLayer_->update();
    // A new picture only when its cells, colour or size change (not every pointer move).
    QString key = line.name() + QString::number(cellPx_);
    for (const Cell& c : drawnCells(shown)) key += QString(";%1,%2").arg(c.first).arg(c.second);
    auto* ghost = static_cast<DragGhost*>(ghost_);
    if (key != ghostKey_) {
        ghostKey_ = key;
        ghost->picture = ghostPicture(shown, line);
        ghost->resize(ghost->picture.deviceIndependentSize().toSize());
        ghost->update();
    }
    ghost->move(topLeft);
    if (!ghost->isVisible()) ghost->show();
    ghost->raise();
}

void SlateEditor::turnDrag(bool flip) {
    if (drag_.index < 0) return;
    const nlohmann::json& s = slates()[drag_.index];
    const std::string shape = s.value("shape", "");
    if (isNetherKing(s)) return;   // turned only by its anchor cells
    if (flip) {
        if (symmetric(shape)) return;
        drag_.flip = !drag_.flip;
    } else {
        if (!turnable(shape)) return;
        drag_.rotation = (drag_.rotation + 1) % 4;
    }
    moveDrag(drag_.at);   // the held cell stays under the pointer
}

void SlateEditor::endDrag(bool drop) {
    if (drag_.index < 0) return;
    const Drag done = drag_;
    const nlohmann::json s = dragged();
    const std::vector<Cell> offsets = dragOffsets();
    const Cell held = offsets[std::size_t(done.grabbed) % offsets.size()];
    drag_.index = -1;
    dragWatch_->deleteLater();   // the app's events go back to normal (not deleted inside its own filter call)
    qApp->removeEventFilter(dragWatch_);
    dragWatch_ = nullptr;
    if (ghost_) ghost_->hide();
    if (!dropCells_.empty()) {
        dropCells_.clear();
        artLayer_->update();
    }
    if (!drop) return;
    const QRect bag(bag_->parentWidget()->mapToGlobal(QPoint()), bag_->parentWidget()->size());
    const int index = done.index;
    // After the pointer's event (the board and inventory are rebuilt, the pressed tile with them).
    if (done.target) {
        QTimer::singleShot(0, this, [this, index, s, held, target = *done.target] { placeSlate(index, target, held, &s); });
    } else if (done.fromBoard && bag.contains(done.at)) {
        QTimer::singleShot(0, this, [this, index, s] {
            if (index >= static_cast<int>(slates().size())) return;
            slates()[index]["rotation"] = s.value("rotation", 0);
            slates()[index]["flip"] = s.value("flip", false);
            takeOffBoard(index);
        });
    }
}

// The slate as the board draws it (its moving nebula's first moment, or its picture, the emblems, faint lines between its
// cells and one outline in `line`, or its resting outline when `line` is invalid), cut to its own cells of `px`, where
// it lies (anywhere, when it is not on the board). `index`: where it is in the build (its stars' and colour's seed).
QPixmap slateRender(const nlohmann::json& slate, int px, double dpr, QColor line, int index) {
    nlohmann::json s = slate;
    s.erase("unsettled");
    if (!s.contains("cell")) s["cell"] = {0, 0};
    std::vector<Cell> cells = drawnCells(s);
    if (cells.empty()) return {};
    int minC = 99, minR = 99, maxC = -99, maxR = -99;
    for (const Cell& c : cells) {
        minC = std::min(minC, c.first), minR = std::min(minR, c.second);
        maxC = std::max(maxC, c.first), maxR = std::max(maxR, c.second);
    }
    for (Cell& c : cells) c = {c.first - minC, c.second - minR};
    QPixmap out(QSize((maxC - minC + 1) * px, (maxR - minR + 1) * px) * dpr);
    out.setDevicePixelRatio(dpr);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const bool netherKing = isNetherKing(s);
    const std::string look = slateLook(s);
    const QColor tint = slateColour(s, std::size_t(std::max(0, index)));
    if (!line.isValid()) {   // as the board outlines it at rest
        const std::string kind = s.value("kind", "custom");
        const bool named = kind == "legendary" || kind == "sparks" || (kind == "custom" && namedByTitle(s.value("name", "")));
        line = netherKing ? QColor("#e040c8") : named ? QColor("#e8902c") : tint.darker(170);
    }
    const Palette pal = lookPalette(look, tint);
    QImage portrait;
    if (slateType(s) == "Pedigree of Gods" || (look == "legendary" && s.value("name", "").starts_with("Pedigree")))
        portrait = slatePicture(s).toImage();
    else if (netherKing)
        portrait = firstFigure(slatePicture(s).toImage());
    std::vector<std::vector<Cell>> groups;
    if (netherKing)
        for (const Cell& c : cells) groups.push_back({c});
    else
        groups.push_back(cells);
    auto rectOf = [&](const Cell& c) { return QRectF(c.first * px, c.second * px, px, px); };
    QRectF whole;
    for (const Cell& c : cells) whole |= rectOf(c);
    const double gap = std::max(2, px / 24), pen = std::max(2.0, px / 36.0), scale = px / 64.0;
    const int seed = std::max(0, index) * 7919 + 17;
    for (const auto& group : groups) {
        std::vector<QRectF> squares;
        for (const Cell& c : group) squares.push_back(rectOf(c));
        const QPainterPath outline = insetOutline(squares, gap + pen / 2);
        p.save();
        p.setClipPath(outline);
        const std::string cellLoop = netherKing ? netherKingLoop(s, std::size_t(&group - &groups[0])) : std::string();
        if (!cellLoop.empty()) {
            for (const Cell& c : group) drawLoop(p, slateLoop(cellLoop), rectOf(c), px, 0.0);
        } else if (netherKing && !netherKingCellLoop().isNull()) {
            const QPixmap& loop = netherKingCellLoop();
            const double side = loop.width() / 7.0;   // its first frame
            for (const Cell& c : group) p.drawPixmap(rectOf(c), loop, QRectF(0, 0, side, side));
        } else if (netherKing && !portrait.isNull()) {
            for (const Cell& c : group) {
                const QRectF cell = rectOf(c);
                const QSizeF size = QSizeF(portrait.size()).scaled(cell.size(), Qt::KeepAspectRatioByExpanding);
                p.drawImage(QRectF(cell.center() - QPointF(size.width() / 2, size.height() / 2), size), portrait);
            }
        } else if (!portrait.isNull()) {
            const QImage art = s.value("flip", false) ? portrait : portrait.mirrored(true, false);
            const QSizeF size = QSizeF(art.size()).scaled(whole.size(), Qt::KeepAspectRatioByExpanding);
            p.drawImage(QRectF(whole.center() - QPointF(size.width() / 2, size.height() / 2), size), art);
        } else if (const std::string loop = loopLook(s); !loop.empty()) {
            drawLoop(p, slateLoop(loop), whole, px, 0.0);
            drawEmblems(p, emblemsIn(squares));
        } else {
            auto layer = [&](double zoom, double opacity, QPainter::CompositionMode mode) {
                const QPixmap& tex = scaledNebula(look, tint, scale * zoom, dpr);
                const double w = tex.width() / dpr;
                p.setOpacity(opacity);
                p.setCompositionMode(mode);
                p.drawTiledPixmap(whole, tex, QPointF(std::fmod(seed * scale * zoom, w), std::fmod(seed * 0.37 * scale * zoom, w)));
            };
            layer(1.0, 1.0, QPainter::CompositionMode_SourceOver);
            layer(1.7, 0.45, QPainter::CompositionMode_Screen);
            p.setOpacity(1.0);
            p.setCompositionMode(QPainter::CompositionMode_SourceOver);
            drawEmblems(p, emblemsIn(squares));
        }
        p.setPen(QPen(tint.darker(135), 1));
        for (const Cell& c : group)
            for (const auto& [dc, dr] : {std::pair{1, 0}, std::pair{0, 1}})
                if (std::find(group.begin(), group.end(), Cell{c.first + dc, c.second + dr}) != group.end()) {
                    const QRectF cell = rectOf(c);
                    p.drawLine(dc ? QLineF(cell.topRight(), cell.bottomRight()) : QLineF(cell.bottomLeft(), cell.bottomRight()));
                }
        p.restore();
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(line, pen, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        p.drawPath(outline);
    }
    return out;
}

QPixmap SlateEditor::ghostPicture(const nlohmann::json& s, const QColor& line) const {
    return slateRender(s, cellPx_, devicePixelRatioF(), line, drag_.index);
}

// A slate's picture for lists, cards and windows: drawn as the board draws it, in its own shape (owner, 2026-11-09: the
// pictures from tlidb looked off beside the board); Pedigree of Gods keeps its portrait, as on the board, and a Nether
// King's Divinity its three skulls (owner, 2026-11-09: Judgment, Banishment and Contamination as before).
QPixmap slateIcon(const nlohmann::json& s, int px, int index = 0) {
    const bool pedigree = slateType(s) == "Pedigree of Gods" || (slateLook(s) == "legendary" && s.value("name", "").starts_with("Pedigree"));
    if (pedigree || isNetherKing(s) || s.value("shape", "").empty()) return slatePicture(s);
    const QPixmap pic = slateRender(s, px, 2.0, QColor(), index);
    return pic.isNull() ? slatePicture(s) : pic;
}

// Shows why the last slate change was refused (cleared by the next allowed one).
void SlateEditor::notify(const QString& reason) {
    notice_->setText(reason.isEmpty() ? QString() : "Not allowed: " + reason);
    notice_->setVisible(!reason.isEmpty());
}

namespace {

// God slate shapes as Add Slate and the right-click menu offer them: Z is a flipped S (owner).
const std::pair<const char*, const char*> kGodShapes[] = {{"L", "L"}, {"T", "T"}, {"Box", "2x2"}, {"S", "S"}, {"Z", "Z"}};

QString shapeChoice(const nlohmann::json& s) {
    const std::string shape = s.value("shape", "");
    return qs(shape == "S" && s.value("flip", false) ? "Z" : shape);
}

// "Goddess of Knowledge's Divinity (Z)", as the game names a god slate (and older build files' titles read).
std::string godSlateName(const nlohmann::json& s) {
    const std::string shape = s.value("shape", "");
    const bool flip = s.value("flip", false);
    const std::string label = shape == "Box" ? "2x2" : shape == "S" && flip ? "Z" : shape;
    return s.value("god", "") + "'s Divinity (" + label + ")";
}

QString cardRarity(const nlohmann::json& s) {
    const std::string kind = s.value("kind", "custom");
    return kind == "netherking" ? "netherking" : kind == "god" ? "rare" : kind == "custom" && !namedByTitle(s.value("name", "")) ? "custom" : "legendary";
}

// What Add Slate says about each kind (the rules in SlateEditor.h).
QString slateBlurb(const std::string& type) {
    if (type == "god") return "Two Fixed and up to three Brand talents from its god's and professions' talents.";
    if (type == "Pedigree of Gods") return "Four talents from any god, one or two of them core talents.";
    if (type == "Fallen Starlight") return "Four talents from any god, at most two of them Legendary Medium or Medium.";
    if (type == "A Corner of Divinity") return "Up to two Legendary Medium talents from any god.";
    if (type == "Sparks of Moth Fire") return "Copies the bottom talent of the slate on the chosen side.";
    if (type == "When Sparks Set the Prairie Ablaze") return "Copies the bottom talent of every slate touching it.";
    if (type == "Space Rift") return "Copies the Medium, Legendary Medium and Ultimate Nether King talents of the slate on the chosen side.";
    if (type == "Residence of Stars") return "Copies the Medium talents of every slate touching it.";
    if (type == "Nether King's Divinity")
        return "Up to two Fixed nodes and three Brands; its Authority acts once all three Brands are inscribed.";
    return "Any affixes, typed as the game shows them.";
}

} // namespace

void SlateEditor::select(int index) {
    const int was = selected_;
    selected_ = build_ && index >= 0 && index < static_cast<int>(slates().size()) ? index : -1;
    if (craftUndo_ && selected_ != was) craftUndo_->reset();   // the crafting window's steps were the other slate's
    for (ItemTile* tile : bag_->tiles()) tile->setSelected(tile->id() == selected_ + 1);
    refreshBoard();
}

void SlateEditor::refresh() {
    if (!build_) return;
    if (selected_ >= static_cast<int>(slates().size())) selected_ = -1;
    refreshInventory();
    refreshBoard();
    if (crafter_ && crafter_->isVisible() && !selected()) crafter_->hide();
}

// The inventory holds the slates not on the board, as the game's does; the search keeps those whose name or
// talents hold every word typed.
void SlateEditor::refreshInventory() {
    if (!build_) return;
    std::vector<ItemTile*> tiles;
    const QStringList words = bagSearch_->text().split(' ', Qt::SkipEmptyParts);
    int off = 0;
    const auto& list = slates();
    for (std::size_t i = 0; i < list.size(); ++i) {
        const nlohmann::json& s = list[i];
        if (s.contains("cell")) continue;
        ++off;
        // Not the whole JSON: its field names ("flip", "rotation") and numbers matched almost every slate.
        QString text = qs(s.value("name", "")) + '\n' + qs(s.value("god", ""));
        for (const char* key : {"lines", "effective_lines", "fixed", "branded", "core_talents"})
            for (const auto& l : s.value(key, nlohmann::json::array()))
                if (l.is_string()) text += '\n' + qs(l.get<std::string>());
        for (const auto& m : s.value("mods", nlohmann::json::array()))
            if (m.is_object()) text += '\n' + qs(m.value("text", ""));
        if (std::any_of(words.begin(), words.end(), [&](const QString& w) { return !text.contains(w, Qt::CaseInsensitive); }))
            continue;
        const int index = static_cast<int>(i);
        auto* tile = new ItemTile;
        tile->setItem(index + 1, cardRarity(s), slateIcon(s, 40, index), qs(s.value("name", "")));
        tile->setDragStarter([this, index](const QPoint& global) { startDrag(index, std::nullopt, global); });
        tile->setSelected(index == selected_);
        connect(tile, &ItemTile::hovered, this, [this, tile, index] {
            showSlateCard(index, {-1, -1}, QRect(tile->mapToGlobal(QPoint(0, 0)), tile->size()), false);
        });
        connect(tile, &ItemTile::left, this, [this] { hideSlateCard(); });
        connect(tile, &ItemTile::clicked, this, [this, index] { clickTile(index, QGuiApplication::keyboardModifiers()); });
        connect(tile, &ItemTile::doubleClicked, this, [this, index] {
            if (picker_->selectMode()) return;
            select(index);
            openCrafter();
        });
        connect(tile, &ItemTile::menuRequested, this, [this, index](const QPoint& p) { slateMenu(index, p); });
        tiles.push_back(tile);
    }
    bag_->setTiles(tiles);
    if (pickedFor_ != list.size()) picker_->clear();   // a slate added or deleted: the ticks' indices moved
    pickedFor_ = list.size();
    picker_->setShown(bag_);
    bagTitle_->setText(words.isEmpty() ? QString("Slate Inventory (%1)").arg(off)
                                       : QString("Slate Inventory (%1 of %2)").arg(tiles.size()).arg(off));
}

void SlateEditor::clickTile(int index, Qt::KeyboardModifiers mods) {
    if (!picker_->click(index + 1, mods, selected_ + 1)) select(index);
}

int SlateEditor::deletePicked(bool ask) {
    if (!build_) return 0;
    std::vector<int> gone;   // indices, in the inventory's order
    QStringList names;
    for (long long id : picker_->picked())
        if (id > 0 && id <= static_cast<long long>(slates().size()) && !slates()[id - 1].contains("cell")) {
            gone.push_back(static_cast<int>(id - 1));
            names << qs(slates()[id - 1].value("name", ""));
        }
    if (gone.empty()) return 0;
    hideSlateCard();
    const int n = static_cast<int>(gone.size());
    if (ask && !confirmBatchDelete(this, "Delete slates",
                                   n == 1 ? QString("Delete 1 slate from the Slate Inventory?")
                                          : QString("Delete %1 slates from the Slate Inventory?").arg(n),
                                   names, "Slates on the board are not in the inventory and stay on it. Undo (Ctrl+Z) "
                                          "brings them all back."))
        return 0;
    std::sort(gone.begin(), gone.end(), std::greater<int>());   // from the back, so the others keep their indices
    for (int index : gone) {
        slates().erase(slates().begin() + index);
        if (selected_ == index) selected_ = -1;
        else if (selected_ > index) --selected_;
    }
    picker_->clear();
    notify({});
    commit();
    return n;
}

bool SlateEditor::editSlate(int index, const std::function<void(nlohmann::json&)>& change, bool moves) {
    if (!build_ || index < 0 || index >= static_cast<int>(slates().size())) return false;
    nlohmann::json& s = slates()[index];
    const nlohmann::json before = s;
    change(s);
    // A god slate named as the game names it follows its new god and shape; a name of the owner's own stays.
    const std::string old = before.value("name", "");
    if (s.value("kind", "") == "god" && s.value("name", "") == old && (old.empty() || old == "New slate" || old == godSlateName(before)))
        s["name"] = godSlateName(s);
    if (isNetherKing(s)) applyAnchor(s);
    if (moves && s.contains("cell")) s["unsettled"] = kPending;   // settles (counts) again only where it fits
    notify({});
    writeLines(s);
    commit();
    return !slates()[index].contains("unsettled");
}

std::pair<nlohmann::json, bool> SlateEditor::dropAt(int index, Cell target, std::optional<Cell> grab, const nlohmann::json* as) {
    const auto& list = slates();
    nlohmann::json s = as ? *as : list[index];
    s.erase("unsettled");
    if (s.value("shape", "").empty()) return {s, false};   // an older custom slate with no shape: nothing to place
    // The grabbed cell lands on the target; from the inventory, any of the slate's cells may (the first that fits).
    nlohmann::json probe = s;
    probe["cell"] = {0, 0};
    const std::vector<Cell> offsets = grab ? std::vector<Cell>{*grab} : cellsOf(probe);
    std::set<Cell> taken;
    for (std::size_t i = 0; i < list.size(); ++i)
        if (static_cast<int>(i) != index)
            for (const Cell& c : cellsOf(list[i])) taken.insert(c);
    std::optional<nlohmann::json> first;
    for (const Cell& o : offsets) {
        nlohmann::json test = s;
        test["cell"] = {target.first - o.first, target.second - o.second};
        if (isNetherKing(test)) applyAnchor(test);
        const auto cells = cellsOf(test);
        if (std::all_of(cells.begin(), cells.end(), [&](const Cell& c) { return onBoard(c) && !taken.contains(c); }))
            return {test, true};
        if (!first) first = test;
    }
    return {first.value_or(s), false};
}

bool SlateEditor::placeSlate(int index, Cell target, std::optional<Cell> grab, const nlohmann::json* as) {
    if (!build_ || index < 0 || index >= static_cast<int>(slates().size())) return false;
    auto [placed, ok] = dropAt(index, target, grab, as);
    if (placed.value("shape", "").empty()) {
        notify("this slate has no shape to place");
        return false;
    }
    // Dropped where it lands even when it does not fit (owner, 2026-11-02: dragging stays smooth); it counts once it
    // sits on the board clear of the counted slates and within its kind's cap (see settle()).
    selected_ = index;
    placed["unsettled"] = kPending;
    slates()[index] = placed;
    notify({});
    commit();
    return !slates()[index].contains("unsettled");
}

void SlateEditor::takeOffBoard(int index) {
    if (!build_ || index < 0 || index >= static_cast<int>(slates().size()) || !slates()[index].contains("cell")) return;
    slates()[index].erase("cell");
    notify({});
    commit();
}

QStringList SlateEditor::slateActionsForTest(int index) {
    QStringList out;
    if (!build_ || index < 0 || index >= static_cast<int>(slates().size())) return out;
    const nlohmann::json& s = slates()[index];
    const std::string shape = s.value("shape", "");
    const std::string kind = s.value("kind", "custom");
    const bool king = isNetherKing(s);
    if (s.contains("cell")) out << "Take off the board";
    else if (!shape.empty()) out << "Place on the board";
    if (!king && !shape.empty() && turnable(shape)) out << "Rotate";
    if (!king && !shape.empty() && !symmetric(shape)) out << "Flip";
    if (kind == "god" || (kind == "custom" && !fixedShape(s)))
        for (const auto& [value, label] : kGodShapes) out << QString("Shape: %1").arg(value);
    const std::string type = slateType(s);
    if (type == "Sparks of Moth Fire")
        for (const char* side : {"Up", "Down", "Left", "Right"}) out << QString("Side: %1").arg(side);
    if (type == "Space Rift") out << "Side: Left" << "Side: Right";
    out << "Delete";
    return out;
}

bool SlateEditor::slateAction(int index, const QString& action) {
    if (!slateActionsForTest(index).contains(action)) return false;
    if (action == "Rotate") return editSlate(index, [](nlohmann::json& t) { t["rotation"] = (t.value("rotation", 0) + 1) % 4; }, true);
    if (action == "Flip") return editSlate(index, [](nlohmann::json& t) { t["flip"] = !t.value("flip", false); }, true);
    if (action.startsWith("Shape: ")) {
        const std::string shape = action.mid(7).toStdString();
        return editSlate(index, [shape](nlohmann::json& t) {
            t["shape"] = shape == "Z" ? "S" : shape;
            t["flip"] = shape == "Z";
        }, true);
    }
    if (action.startsWith("Side: ")) {
        const std::string side = action.mid(6).toStdString();
        return editSlate(index, [side](nlohmann::json& t) { t["side"] = isRift(t.value("side", "")) ? "Rift" + side : side; });
    }
    if (action == "Take off the board") {
        takeOffBoard(index);
        return true;
    }
    if (action == "Place on the board") {   // the first free spot it fits, row by row
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 6; ++c)
                if (onBoard({c, r}) && dropAt(index, {c, r}, std::nullopt).second) return placeSlate(index, {c, r});
        notify("no free spot on the board fits it");
        return false;
    }
    // Delete.
    slates().erase(slates().begin() + index);
    selected_ = selected_ == index ? -1 : selected_ > index ? selected_ - 1 : selected_;
    notify({});
    commit();
    return true;
}

void SlateEditor::slateMenu(int index, const QPoint& global) {
    if (!build_ || index < 0 || index >= static_cast<int>(slates().size())) return;
    hideSlateCard();
    select(index);
    const nlohmann::json s = slates()[index];
    const std::string kind = s.value("kind", "custom");
    const QStringList actions = slateActionsForTest(index);
    QMenu menu(this);
    if (kind == "god" || kind == "legendary" || kind == "netherking") {
        QAction* craft = menu.addAction("Inscribe Divinity...");
        QFont bold = craft->font();
        bold.setBold(true);
        craft->setFont(bold);
        connect(craft, &QAction::triggered, this, [this] { openCrafter(); });
    } else if (kind == "custom") {
        connect(menu.addAction("Edit affixes..."), &QAction::triggered, this, [this, index] {
            QStringList lines;
            for (const auto& l : slates()[index].value("lines", nlohmann::json::array())) lines << qs(l.get<std::string>());
            bool ok = false;
            const QString text = QInputDialog::getMultiLineText(this, "Edit affixes", "Affixes, one per row, as shown in game",
                                                                lines.join('\n'), &ok);
            if (!ok) return;
            nlohmann::json typed = nlohmann::json::array();
            for (const QString& l : text.split('\n'))
                if (!l.trimmed().isEmpty()) typed.push_back(l.trimmed().toStdString());
            editSlate(index, [&typed](nlohmann::json& t) { t["lines"] = typed; });
        });
    }
    menu.addSeparator();
    auto add = [&](QMenu* to, const QString& label, const QString& action, bool current = false, const QKeySequence& keys = {}) {
        if (!actions.contains(action)) return;
        QAction* a = to->addAction(label);
        a->setShortcut(keys);   // shown beside it; the tab's own shortcuts act on the selected slate
        a->setCheckable(current);
        a->setChecked(current);
        connect(a, &QAction::triggered, this, [this, index, action] { slateAction(index, action); });
    };
    add(&menu, "Rotate 90°", "Rotate", false, QKeySequence(Qt::Key_R));
    add(&menu, "Flip", "Flip", false, QKeySequence(Qt::Key_F));
    if (actions.contains("Shape: L")) {
        QMenu* shapes = menu.addMenu("Shape");
        for (const auto& [value, label] : kGodShapes) add(shapes, label, QString("Shape: %1").arg(value), shapeChoice(s) == value);
    }
    if (std::any_of(actions.begin(), actions.end(), [](const QString& a) { return a.startsWith("Side: "); })) {
        QMenu* sides = menu.addMenu("Copies from");
        QString side = qs(s.value("side", "Up"));
        side.remove("Rift");
        for (const char* option : {"Up", "Down", "Left", "Right"}) add(sides, option, QString("Side: %1").arg(option), side == option);
    }
    menu.addSeparator();
    add(&menu, "Take off the board", "Take off the board", false, QKeySequence(Qt::Key_Delete));
    add(&menu, "Place on the board", "Place on the board");
    connect(menu.addAction("Rename..."), &QAction::triggered, this, [this, index] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, "Rename slate", "Name", QLineEdit::Normal,
                                                   qs(slates()[index].value("name", "")), &ok);
        if (ok && !name.trimmed().isEmpty())
            editSlate(index, [name](nlohmann::json& t) { t["name"] = name.trimmed().toStdString(); });
    });
    add(&menu, "Delete slate", "Delete", false, s.contains("cell") ? QKeySequence() : QKeySequence(Qt::Key_Delete));
    menu.exec(global);
}

QStringList SlateEditor::inventoryForTest() const {
    QStringList out;
    for (const ItemTile* tile : bag_->tiles()) out << qs((*build_)["slates"][tile->id() - 1].value("name", ""));
    return out;
}

nlohmann::json SlateEditor::newSlate(const std::string& type, const std::string& god, const std::string& shape,
                                     const std::string& variant) const {
    const std::string base = shape == "Z" ? "S" : shape.empty() ? "L" : shape;
    const bool flip = shape == "Z";
    const nlohmann::json none = nlohmann::json::array();
    if (type == "god") {
        const God* g = godOf(god);
        nlohmann::json s = {{"kind", "god"},  {"god", g ? g->name : gods()[0].name}, {"shape", base}, {"rotation", 0},
                            {"flip", flip},   {"fixed", none},                       {"branded", none}, {"lines", none}};
        s["name"] = godSlateName(s);
        return s;
    }
    if (const NamedSlate* n = namedSlate(type)) {
        nlohmann::json s = {{"name", n->name}, {"kind", n->kind}, {"slate", n->name}, {"side", n->side},
                            {"shape", n->shape}, {"rotation", 0},  {"flip", false},     {"lines", none}};
        const std::string kind = n->kind;
        if (kind == "legendary") s["mods"] = none;
        if (type == "Pedigree of Gods") s["core_count"] = 1, s["core_talents"] = none;
        if (kind == "sparks" && !variant.empty()) s["side"] = type == "Space Rift" ? "Rift" + variant : variant;
        if (kind == "netherking") {
            s["divinity"] = variant.empty() ? "Judgment" : variant;
            const nlohmann::json effects = data_.value("banishment_effects", nlohmann::json::object());
            s["effect"] = effects.empty() ? "" : effects.begin().key();
            s["fixed"] = none;
            s["branded"] = none;
        }
        return s;
    }
    return {{"name", "Custom slate"}, {"kind", "custom"}, {"shape", base}, {"rotation", 0}, {"flip", flip}, {"lines", none}};
}

void SlateEditor::addSlate(nlohmann::json slate) {
    if (!build_) return;
    slates().push_back(std::move(slate));
    selected_ = static_cast<int>(slates().size()) - 1;
    notify({});
    commit();
}

// Add Slate (owner, 2026-11-02): the kinds of slate on the left; on the right the chosen one's picture and what it
// can be made as (a god slate's god and starting shape, a copying slate's side, a Nether King slate's Divinity).
// Craft puts it in the inventory and opens its crafting.
QDialog* SlateEditor::addSlateDialog() {
    if (!build_) return nullptr;
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("addSlate");
    dialog->setWindowTitle("Add Slate");
    dialog->setStyleSheet(
        "#addSlate { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #1a2532, stop:1 #101820); }"
        "#addSlate QLabel { color: #d8dde6; background: transparent; }"
        "#addSlate QLabel#section { color: #aab2c0; font-size: 11pt; border-bottom: 1px solid #3a4452; padding: 4px 2px; }"
        "#addSlate QListWidget { background: #10161e; color: #e6e9f0; border: 1px solid #3a4452; }"
        "#addSlate QListWidget::item { padding: 6px; }"
        "#addSlate QListWidget::item:selected { background: #5a4520; color: #ffe2a0; }"
        "#addSlate QPushButton { background: #232c38; color: #e6e9f0; border: 1px solid #3a4452; padding: 6px 12px; }"
        "#addSlate QPushButton:hover { border-color: #8aa0c8; }"
        "#addSlate QPushButton:checked { background: #5a4520; border-color: #e8b04a; color: #ffe2a0; }");
    dialog->resize(940, 600);
    auto* outer = new QHBoxLayout(dialog);
    outer->setContentsMargins(18, 16, 18, 16);
    outer->setSpacing(18);

    struct Choice {
        std::string type, god = gods()[0].name, shape = "L", variant;
    };
    auto state = std::make_shared<Choice>();
    auto* types = new QListWidget;
    types->setObjectName("slateTypes");
    types->setIconSize(QSize(44, 44));
    types->setFixedWidth(320);
    auto addType = [&](const QString& label, const std::string& type) {
        auto* item = new QListWidgetItem(listIcon(slateIcon(newSlate(type), 24), 44, types->devicePixelRatioF()), label);
        item->setData(Qt::UserRole, qs(type));
        types->addItem(item);
    };
    addType("God slate", "god");
    for (const NamedSlate& n : kNamed) addType(n.name, n.name);   // no custom lines (owner, 2026-11-02): older files' only
    outer->addWidget(types);

    auto* right = new QVBoxLayout;
    right->setSpacing(10);
    auto* picture = new QLabel;
    picture->setFixedHeight(170);
    picture->setAlignment(Qt::AlignCenter);
    right->addWidget(picture);
    auto* title = new QLabel;
    title->setAlignment(Qt::AlignCenter);
    QFont big = title->font();
    big.setPointSizeF(big.pointSizeF() * 1.45);
    big.setBold(true);
    title->setFont(big);
    right->addWidget(title);
    auto* blurb = new QLabel;
    blurb->setWordWrap(true);
    blurb->setAlignment(Qt::AlignCenter);
    right->addWidget(blurb);
    // A row of choices: one button per option, one checked.
    auto group = [&](const QString& heading, const std::vector<std::pair<QString, std::string>>& options, std::string Choice::* field,
                     std::map<std::string, QPushButton*>* buttons = nullptr) {
        auto* box = new QWidget;
        auto* layout = new QVBoxLayout(box);
        layout->setContentsMargins(0, 4, 0, 0);
        auto* head = new QLabel(heading);
        head->setObjectName("section");
        layout->addWidget(head);
        auto* row = new QHBoxLayout;
        auto* exclusive = new QButtonGroup(box);
        for (const auto& [label, value] : options) {
            auto* b = new QPushButton(label);
            b->setCheckable(true);
            b->setProperty("value", qs(value));
            exclusive->addButton(b);
            row->addWidget(b);
            if (buttons) (*buttons)[value] = b;
        }
        row->addStretch(1);
        layout->addLayout(row);
        connect(exclusive, &QButtonGroup::buttonClicked, box, [state, field](QAbstractButton* b) {
            (*state).*field = b->property("value").toString().toStdString();
        });
        right->addWidget(box);
        return std::pair{box, exclusive};
    };
    std::vector<std::pair<QString, std::string>> godOptions, shapeOptions, sideOptions, riftOptions, divinityOptions;
    for (const God& g : gods()) godOptions.push_back({g.name, g.name});
    for (const auto& [value, label] : kGodShapes) shapeOptions.push_back({label, value});
    for (const char* side : {"Up", "Down", "Left", "Right"}) sideOptions.push_back({side, side});
    riftOptions = {{"Left", "Left"}, {"Right", "Right"}};
    for (const char* d : kDivinities) divinityOptions.push_back({d, d});
    std::map<std::string, QPushButton*> shapeButtons;
    const auto [godBox, godGroup] = group("God", godOptions, &Choice::god);
    const auto [shapeBox, shapeGroup] = group("Shape", shapeOptions, &Choice::shape, &shapeButtons);
    const auto [sideBox, sideGroup] = group("Copies from", sideOptions, &Choice::variant);
    const auto [riftBox, riftGroup] = group("Copies from", riftOptions, &Choice::variant);
    const auto [divinityBox, divinityGroup] = group("Divinity", divinityOptions, &Choice::variant);
    for (QAbstractButton* b : godGroup->buttons())   // each god's own colour
        if (const God* g = godOf(b->property("value").toString().toStdString()))
            b->setStyleSheet(QString("QPushButton { color: %1; }").arg(g->colour.lighter(140).name()));
    right->addStretch(1);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto* cancel = new QPushButton("Cancel");
    auto* craft = new QPushButton("Craft");
    craft->setObjectName("craftSlate");
    stylePrimaryButton(craft);
    buttons->addWidget(cancel);
    buttons->addWidget(craft);
    right->addLayout(buttons);
    outer->addLayout(right, 1);

    // Shows the chosen kind's options and picture; a group's first option is chosen when it has none checked.
    auto update = [=, this] {
        const std::string type = state->type;
        auto pick = [](QButtonGroup* g, const std::string& value) {
            for (QAbstractButton* b : g->buttons())
                if (b->property("value").toString().toStdString() == value) b->setChecked(true);
        };
        godBox->setVisible(type == "god");
        shapeBox->setVisible(type == "god");
        sideBox->setVisible(type == "Sparks of Moth Fire");
        riftBox->setVisible(type == "Space Rift");
        divinityBox->setVisible(type == "Nether King's Divinity");
        pick(godGroup, state->god);
        pick(shapeGroup, state->shape);
        QButtonGroup* variants = type == "Sparks of Moth Fire" ? sideGroup : type == "Space Rift" ? riftGroup
                                 : type == "Nether King's Divinity" ? divinityGroup : nullptr;
        if (variants) {
            bool known = false;
            for (QAbstractButton* b : variants->buttons()) known = known || b->property("value").toString().toStdString() == state->variant;
            if (!known) state->variant = variants->buttons().front()->property("value").toString().toStdString();
            pick(variants, state->variant);
        }
        // The shape buttons show the chosen god's slate in each shape.
        for (const auto& [value, b] : shapeButtons) {
            const QPixmap shot = type == "god" ? slateIcon(newSlate("god", state->god, value), 16) : QPixmap();
            b->setIcon(shot.isNull() ? QIcon() : listIcon(shot, 36, b->devicePixelRatioF()));
            b->setIconSize(QSize(36, 36));
        }
        const nlohmann::json made = newSlate(type, state->god, state->shape, variants ? state->variant : std::string());
        const QPixmap pic = slateIcon(made, 52);
        picture->setPixmap(pic.isNull() ? QPixmap() : pic.scaled(QSize(220, 160) * pic.devicePixelRatio(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        title->setText(qs(made.value("name", "")).toHtmlEscaped());
        title->setStyleSheet(QString("color: %1;").arg(type == "god" ? "#b49cff" : type == "Nether King's Divinity" ? "#f4a6e4" : "#f2a24a"));
        blurb->setText(slateBlurb(type));
    };
    for (QButtonGroup* g : {godGroup, shapeGroup, sideGroup, riftGroup, divinityGroup})
        connect(g, &QButtonGroup::buttonClicked, dialog, [update] { update(); });
    connect(types, &QListWidget::currentRowChanged, dialog, [=] {
        if (QListWidgetItem* item = types->currentItem()) state->type = item->data(Qt::UserRole).toString().toStdString();
        update();
    });
    auto accept = [=, this] {
        const bool variants = state->type == "Sparks of Moth Fire" || state->type == "Space Rift" || state->type == "Nether King's Divinity";
        nlohmann::json made = newSlate(state->type, state->god, state->shape, variants ? state->variant : std::string());
        const std::string kind = made.value("kind", "custom");
        dialog->accept();
        addSlate(std::move(made));
        if (kind == "god" || kind == "legendary" || kind == "netherking") openCrafter();
    };
    connect(craft, &QPushButton::clicked, dialog, accept);
    connect(types, &QListWidget::itemDoubleClicked, dialog, accept);
    connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
    types->setCurrentRow(0);
    return dialog;
}

std::vector<SlateEditor::CraftOption> SlateEditor::coreTalentOptions() const {
    std::vector<CraftOption> out;
    for (const God& g : gods())
        for (const std::string& tree : poolKeys(g.name))
            if (data_["pools"].contains(tree))
                for (const auto& e : data_["pools"][tree])
                    if (e.value("kind", "") == "core") {
                        const QString name = qs(e.value("name", ""));
                        CraftOption o{name, tree == g.name ? qs(tree) : QString("%1 / %2").arg(qs(g.name), qs(tree)), name, {}, "core", "core", name};
                        out.push_back(o);
                    }
    return out;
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
    auto place = [](nlohmann::json& s, const std::vector<int>& cell, int rotation, bool flip, const std::string& shape = {}) {
        if (!shape.empty()) s["shape"] = shape;   // a god slate made in another shape
        s["cell"] = cell;
        s["unsettled"] = kPending;   // counted where it fits (each placement tried is a legal one)
        if (isNetherKing(s)) {
            applyAnchor(s);
        } else {
            s["rotation"] = rotation;
            s["flip"] = flip;
        }
    };
    place(list[index], p.cell, p.rotation, p.flip, p.shape);
    if (p.swapWith >= 0) place(list[p.swapWith], p.otherCell, p.otherRotation, p.otherFlip, p.otherShape);
    boardEffects(copy);
    if (apply) {
        (*build_)["slates"] = copy["slates"];
        commit();
    }
    return copy;
}

std::vector<SlateEditor::Placement> SlateEditor::placements(int index, int* checked) {
    if (!dpsOf_ || !build_ || index < 0 || index >= static_cast<int>(slates().size())) return {};
    const std::size_t key = std::hash<std::string>{}(build_->dump());
    if (key == searchKey_ && index == searchIndex_) {
        if (checked) *checked = searchChecked_;
        return searchResult_;
    }
    std::vector<Placement> out = candidatePlacements(index);
    for (Placement& p : out) p.dps = dpsOf_(withPlacement(index, p));
    std::stable_sort(out.begin(), out.end(), [](const Placement& a, const Placement& b) { return a.dps > b.dps; });
    searchKey_ = key;
    searchIndex_ = index;
    searchResult_ = out;
    searchChecked_ = static_cast<int>(out.size());
    if (checked) *checked = searchChecked_;
    return out;
}

namespace {

struct Variant {
    std::string shape;
    int rotation;
    bool flip;
};

// The ways a slate can lie: each turn and flip its shape allows, and a god slate in any god-slate shape (owner,
// 2026-11-02: Optimize board tries shape changes too; the slate keeps its talents).
std::vector<Variant> variantsOf(const nlohmann::json& slate) {
    std::vector<Variant> out;
    const bool king = isNetherKing(slate);
    const std::string own = slate.value("shape", "");
    const std::vector<std::string> shapes =
        slate.value("kind", "") == "god" ? std::vector<std::string>{"L", "T", "Box", "S"} : std::vector<std::string>{own};
    for (const std::string& sh : shapes) {
        const std::vector<int> rots = turnable(sh) && !king ? std::vector<int>{0, 1, 2, 3} : std::vector<int>{slate.value("rotation", 0)};
        const std::vector<bool> fls = !symmetric(sh) && !king ? std::vector<bool>{false, true} : std::vector<bool>{slate.value("flip", false)};
        for (int r : rots)
            for (bool f : fls) out.push_back({sh, r, f});
    }
    return out;
}

QString shapeName(const std::string& shape) { return shape == "Box" ? "box" : QString("%1").arg(qs(shape)); }

} // namespace

// Every legal placement of the slate (its DPS not yet worked out).
std::vector<SlateEditor::Placement> SlateEditor::candidatePlacements(int index) {
    std::vector<Placement> out;
    const auto& list = slates();
    const nlohmann::json& s = list[index];
    const std::string shape = s.value("shape", "");
    const bool nk = isNetherKing(s);
    const std::vector<Variant> variants = variantsOf(s);
    std::set<Cell> others;
    for (std::size_t i = 0; i < list.size(); ++i)
        if (static_cast<int>(i) != index)
            for (const Cell& c : cellsOf(list[i])) others.insert(c);
    const auto here = cellsOf(s);
    const std::set<Cell> current(here.begin(), here.end());
    std::set<std::set<Cell>> seen;   // the same cells turned another way change nothing
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c)
            for (const Variant& v : variants) {
                    nlohmann::json test = s;
                    test.erase("unsettled");
                    test["cell"] = {c, r};
                    test["shape"] = v.shape;
                    test["rotation"] = v.rotation;
                    test["flip"] = v.flip;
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
                    if (v.shape != shape) p.shape = v.shape;
                    if (set == current) {
                        p.text = "Where it is now";
                    } else {
                        p.text = QString("Move to column %1, row %2").arg(c + 1).arg(r + 1);
                        if (!nk && p.rotation != s.value("rotation", 0)) p.text += QString(", turned %1°").arg(p.rotation * 90);
                        if (!nk && p.flip != s.value("flip", false)) p.text += p.flip ? ", flipped" : ", unflipped";
                        if (!p.shape.empty()) p.text += ", made as " + shapeName(p.shape);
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
        std::string shape;   // "" keeps it
    };
    auto optionsWithin = [&](const nlohmann::json& slate, const std::set<Cell>& region) {
        std::vector<Option> found;
        const std::string sh = slate.value("shape", "");
        const bool king = isNetherKing(slate);
        std::set<std::set<Cell>> known;
        for (const Cell& at : region)   // an anchor can only sit on one of the region's cells
            for (const Variant& v : variantsOf(slate)) {
                    nlohmann::json test = slate;
                    test.erase("unsettled");
                    test["cell"] = {at.first, at.second};
                    test["shape"] = v.shape;
                    test["rotation"] = v.rotation;
                    test["flip"] = v.flip;
                    if (king) applyAnchor(test);
                    const auto cells = cellsOf(test);
                    const std::set<Cell> set(cells.begin(), cells.end());
                    if (cells.empty() || !std::all_of(cells.begin(), cells.end(), [&](const Cell& x) { return region.contains(x); }) ||
                        !known.insert(set).second)
                        continue;
                    found.push_back({{at.first, at.second}, test.value("rotation", 0), test.value("flip", false), set, v.shape != sh ? v.shape : std::string()});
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
                    p.shape = a.shape;
                    p.otherShape = b.shape;
                    p.text = QString("Rearrange with slate %1 (%2)").arg(j + 1).arg(qs(list[j].value("name", "")));
                    if (a.cells == theirSet && b.cells == current) p.text = QString("Trade places with slate %1 (%2)").arg(j + 1).arg(qs(list[j].value("name", "")));
                    if (!nk && a.rotation != s.value("rotation", 0)) p.text += QString(", turned %1°").arg(a.rotation * 90);
                    if (!nk && a.flip != s.value("flip", false)) p.text += a.flip ? ", flipped" : ", unflipped";
                    if (!a.shape.empty()) p.text += ", made as " + shapeName(a.shape);
                    if (!b.shape.empty()) p.text += QString(" (it made as %1)").arg(shapeName(b.shape));
                    out.push_back(p);
                }
        }
    return out;
}

QString SlateEditor::slateTooltip(int index) {
    if (!dpsOf_ || !build_ || index < 0 || index >= static_cast<int>(slates().size())) return {};
    const nlohmann::json& s = slates()[index];
    QString tip = "<b>" + qs(s.value("name", "")).toHtmlEscaped() + "</b>";
    if (cellsOf(s).empty()) return tip + "<br>Not on the board.";
    const bool known = dpsReady(index);
    const double base = known ? searchBase_ : dpsOf_(*build_);
    return tip + "<br>Without it: " + changeText(base, known ? searchWithout_ : dpsOf_(withoutSlate(index)));
}

namespace {

// A talent's diamond colour (owner's in-game cards): Micro blue, Medium purple, Legendary Medium and core talents
// orange, Ultimate red; custom lines grey.
QColor talentColour(const std::string& cls) {
    if (cls == "medium") return QColor("#a45ce0");
    if (cls == "legendary" || cls == "core") return QColor("#f09232");
    if (cls == "ultimate") return QColor("#e8443a");
    if (cls == "custom") return QColor("#9aa0aa");
    return QColor("#3f94ec");
}

// What a copying slate's node says (Prairie's and Residence of Stars' from the owner's cards; Sparks of Moth Fire's
// and Space Rift's in the same words, from what they do).
QString copyText(const nlohmann::json& s) {
    const std::string side = s.value("side", "Up");
    if (side == "All") return "Copies the last Talent on all adjacent slates. Unable to copy Core Talents.";
    if (side == "Residence") return "Copies the Medium Talents on the adjacent slate to this slate. Unable to copy Legendary Medium Talents.";
    if (isRift(side))
        return QString("Copies the Medium, Legendary Medium and Ultimate Nether King Talents of the slate to its %1.")
            .arg(side == "RiftLeft" ? "left" : "right");
    const QString where = side == "Down" ? "below it" : side == "Left" ? "to its left" : side == "Right" ? "to its right" : "above it";
    return QString("Copies the last Talent on the adjacent slate %1. Unable to copy Core Talents.").arg(where);
}

} // namespace

// A line's talent class from the pools it is in ("other" when it is in none, a Micro talent or a custom line).
std::string SlateEditor::classOfText(const std::string& text) const {
    for (const auto& [pool, list] : data_["pools"].items())
        for (const auto& e : list)
            if (e.value("text", "") == text)
                return e.value("kind", "") == "core" && pool != "Nether King" ? "core" : talentClass(e.value("kind", ""), e.value("name", ""));
    return "other";
}

ItemCard SlateEditor::slateCard(int index, Cell cell, bool withDps, bool sourceOnly) {
    ItemCard card;
    if (!build_ || index < 0 || index >= static_cast<int>(slates().size())) return card;
    const nlohmann::json& s = slates()[index];
    const std::string kind = s.value("kind", "custom");
    const std::string type = slateType(s);
    const bool netherKing = isNetherKing(s);
    const std::vector<Cell> cells = drawnCells(s);
    const int offspring = netherKing ? int(std::find(cells.begin(), cells.end(), cell) - cells.begin()) : -1;
    // An Offspring cell shows its Brand only; the Source too while Alt is held (owner, 2026-11-02: as the game's).
    const bool oneCell = netherKing && offspring >= (sourceOnly ? 0 : 1) && offspring < static_cast<int>(cells.size());
    const QString part = offspring == 0 ? "Source" : "Offspring";
    const std::string divinity = s.value("divinity", "Judgment");

    card.bands = true;
    card.picture = slateIcon(s, 20, index);
    card.rarity = netherKing ? "netherking" : kind == "god" ? "rare" : kind == "custom" && !namedByTitle(s.value("name", "")) ? "custom" : "legendary";
    card.name = netherKing ? qs("Nether King's Divinity: " + divinity) + (oneCell ? "'s " + part : QString()) : qs(s.value("name", ""));
    card.typeLine = netherKing ? (oneCell ? "Nether King's Divinity's " + part : QString("Nether King's Divinity"))
                    : kind == "god" ? "Divinity Slate  ·  " + qs(s.value("god", ""))
                    : kind == "custom" ? QString("Divinity Slate (custom lines)") : QString("Divinity Slate");

    // The lines as the board makes them (Judgment's boost, Contamination's projection, Judgment's -30% on its own
    // Brands), laid over the nodes in order.
    const nlohmann::json shown = s.value(s.contains("effective_lines") ? "effective_lines" : "lines", nlohmann::json::array());
    std::set<std::string> inactive;
    for (const auto& l : s.value("inactive_lines", nlohmann::json::array()))
        if (l.is_string()) inactive.insert(l.get<std::string>());
    struct Node {
        QStringList lines;
        std::string cls;
        int section;
        bool brand = false;
    };
    std::vector<Node> nodes;
    auto addTexts = [&](const char* key, int section, bool brand) {
        for (const auto& t : s.value(key, nlohmann::json::array()))
            if (t.is_string()) nodes.push_back({splitLines(t.get<std::string>()), classOfText(t.get<std::string>()), section, brand});
    };
    constexpr int kStatus = 0, kDirection = 1, kAuthority = 2, kFixed = 3, kBrand = 4, kCopied = 5, kCap = 6;
    if (kind == "god" || netherKing) {
        addTexts("fixed", kFixed, false);
        addTexts("branded", kBrand, true);
    } else if (kind == "legendary") {
        for (const auto& m : s.value("mods", nlohmann::json::array()))
            nodes.push_back({splitLines(m.value("text", "")), m.value("kind", "") == "core" ? "core" : talentClass(m.value("kind", ""), m.value("name", "")), kFixed});
    } else if (kind == "custom") {
        for (const auto& l : s.value("lines", nlohmann::json::array()))
            if (l.is_string()) nodes.push_back({{qs(l.get<std::string>())}, "custom", kFixed});
    }
    std::size_t total = 0;
    for (const Node& n : nodes) total += n.lines.size();
    if (netherKing) {
        const std::vector<QStringList> applied = netherKingShown(slates(), static_cast<std::size_t>(index));
        for (std::size_t k = 0; k < nodes.size() && k < applied.size(); ++k) nodes[k].lines = applied[k];
    } else if (kind != "custom" && total == shown.size()) {
        std::size_t k = 0;
        for (Node& n : nodes)
            for (QString& line : n.lines) line = qs(shown[k++].get<std::string>());
    }
    auto addNode = [&](const Node& n, int section) {
        ItemCard::Row row;
        row.text = n.lines.join("\n");
        row.marker = talentColour(n.cls);
        row.brand = n.brand;
        row.section = section;
        if (std::any_of(n.lines.begin(), n.lines.end(), [&](const QString& l) { return inactive.contains(l.toStdString()); })) {
            row.textColor = QColor("#7d776f");
            row.text += "\n(inactive: another slate already gives it)";
        }
        card.rows.push_back(row);
    };
    auto plain = [&](const QString& text, const QColor& colour, int section) {
        ItemCard::Row row;
        row.text = text;
        row.textColor = colour;
        row.section = section;
        card.rows.push_back(row);
    };

    if (oneCell) {   // an Offspring (or the Source, with Alt): its Brand only
        card.headings[kBrand] = "Brand Talent Nodes";
        int brand = 0;
        for (const Node& n : nodes)
            if (n.brand && brand++ == offspring) addNode(n, kBrand);
        if (divinity == "Judgment") plain("Effect: (-30%)", QColor("#4fc8e0"), kBrand);
    } else {
        if (!netherKing && s.contains("status")) plain(qs(s.value("status", "")), QColor("#4fd6b4"), kStatus);
        if (netherKing) {
            const QString direction = divinity == "Contamination" ? "Both Ends" : divinity == "Banishment" ? "Diagonal" : "Clockwise";
            plain("Proliferation Direction: " + direction, QColor("#c8cfe0"), kDirection);
            card.headings[kAuthority] = "Nether King's Authority";
            const bool active = s.value("branded", nlohmann::json::array()).size() >= 3;
            QString name = qs(divinity);
            if (divinity == "Banishment" && !s.value("effect", "").empty()) name += ": " + qs(s.value("effect", ""));
            plain(name + (active ? "  Activated" : "  Not activated (inscribe all 3 Brands)"),
                  active ? QColor("#74d874") : QColor("#9a948a"), kAuthority);
            if (s.contains("status")) plain(qs(s.value("status", "")), QColor("#aaa298"), kAuthority);
        }
        card.headings[kFixed] = "Fixed Talent Nodes";
        const int brands = static_cast<int>(s.value("branded", nlohmann::json::array()).size());
        card.headings[kBrand] = QString("Brand Talent Nodes (%1/3)").arg(brands);
        if (kind == "sparks") {
            Node copy{{copyText(s)}, "legendary", kFixed};
            addNode(copy, kFixed);
            card.headings[kCopied] = "Talents Affected";
            // Each copied talent is one node in its source's colour (a Nether King Brand red, its per-slate header
            // and gain together); lines the board adds past the copies (Contamination's projections) follow.
            std::size_t own = 0;
            nlohmann::json copied = copiedTalents(slates(), static_cast<std::size_t>(index)), given, off;
            applyCopies(slates(), copied, given, off);
            for (const auto& entry : copied) {
                Node n{{}, classOfText(entry.value("text", "")), kCopied};
                for (const auto& l : entry.value("lines", nlohmann::json::array()))
                    if (l.is_string()) n.lines << qs(l.get<std::string>());
                if (n.lines.isEmpty()) continue;
                if (!inactive.contains(n.lines.front().toStdString())) own += n.lines.size();
                if (entry.contains("shown")) {   // per-slate gains with their count
                    n.lines.clear();
                    for (const auto& l : entry["shown"]) n.lines << qs(l.get<std::string>());
                }
                addNode(n, kCopied);
            }
            for (std::size_t k = own; k < shown.size(); ++k)
                if (shown[k].is_string()) addNode({{qs(shown[k].get<std::string>())}, classOfText(shown[k].get<std::string>()), kCopied}, kCopied);
            if (shown.empty() && copied.empty())
                plain("Nothing: no slate touches it where it copies.", QColor("#9a948a"), kCopied);
        }
        for (const Node& n : nodes) addNode(n, n.section);
        for (const auto& core : s.value("core_talents", nlohmann::json::array()))   // Pedigree of Gods' core talents
            if (core.is_string()) {
                ItemCard::Row row;
                row.text = qs(core.get<std::string>());
                row.marker = talentColour("core");
                row.ritual = false;
                row.textColor = QColor("#4fc8e0");
                row.section = kFixed;
                card.rows.push_back(row);
            }
        if (const int cap = slateCap(type); cap > 0 && kind != "god" && kind != "custom")
            plain(QString("(Max Active Divinity Slate%1: %2)").arg(cap > 1 ? "s" : "").arg(cap), QColor("#e0a860"), kCap);
    }
    if (s.contains("unsettled"))
        card.notes << QString("<span style='color:#e05555'>Not counted: %1. Move it to a free spot.</span>")
                          .arg(qs(s.value("unsettled", "")).toHtmlEscaped());
    else if (withDps && dpsOf_ && s.contains("cell")) {
        QString dps = slateTooltip(index);
        const int br = dps.indexOf("<br>");   // its first line is the name, which the card has
        if (br >= 0) card.notes << dps.mid(br + 4);
    } else if (dpsOf_ && s.contains("cell")) {
        card.notes << "<i>Hold still for the DPS without it.</i>";
    }
    return card;
}

void SlateEditor::showSlateCard(int index, Cell cell, const QRect& anchor, bool withDps) {
    if (!card_) card_ = new ItemCardPopup(this);
    // An Offspring cell has its own card, and the Source while Alt is held; other cells of one slate share theirs.
    const nlohmann::json& s = slates()[index];
    Cell key = {-1, -1};
    bool sourceOnly = false;
    if (isNetherKing(s)) {
        const auto cells = drawnCells(s);
        if (const auto at = std::find(cells.begin(), cells.end(), cell); at != cells.end() && (at != cells.begin() || altHeld_)) {
            key = cell;
            sourceOnly = at == cells.begin();
        }
    }
    // 0: no DPS yet, 1: working it out, 2: with it. An inventory slate's DPS is its own lines' (inventoryDpsNote).
    const bool inInventory = !s.contains("cell");
    const std::optional<QString> inventoryNote = inInventory ? inventoryDpsNote(index) : std::nullopt;
    const bool ready = withDps && dpsReady(index);
    const int stage = inInventory ? (inventoryNote && inventoryNote->startsWith("<i>Working") ? 1 : 2) : !withDps ? 0 : ready ? 2 : 1;
    const QString slate = QString("%1|%2|%3|").arg(index).arg(key.first).arg(key.second);
    if (card_->isVisible() && cardShown_.startsWith(slate) && cardShown_.mid(slate.size()).toInt() >= stage) return;
    cardShown_ = slate + QString::number(stage);
    cardAnchor_ = anchor;
    cardCell_ = cell;
    cardIndex_ = index;
    cardDps_ = withDps;
    ItemCard card = slateCard(index, cell, ready, sourceOnly);
    if (inventoryNote) card.notes << *inventoryNote;
    else if (stage == 1) {
        card.notes = {"<i>Working out the DPS without it...</i>"};
        startDpsSearch(index);
    }
    card_->showCard(card, anchor);
}

nlohmann::json SlateEditor::withOwnLines(int index) {
    nlohmann::json copy = *build_;
    nlohmann::json& s = copy["slates"][index];
    // Only its own lines, as written off the board: nothing the board would make of them.
    for (const char* key : {"effective_lines", "core_talent_effect", "unsettled"}) s.erase(key);
    s["cell"] = nlohmann::json::array({-1, -1});   // the engine counts a slate with a cell; where it lies is not read
    return copy;
}

DpsAsk SlateEditor::inventoryAsk(int index) {
    DpsAsk ask;
    if (!build_ || index < 0 || index >= static_cast<int>(slates().size())) return ask;
    const nlohmann::json& s = slates()[index];
    if (s.value("lines", nlohmann::json::array()).empty() && s.value("core_talents", nlohmann::json::array()).empty())
        return ask;
    ask.labels << "Adding its lines to the build: %1 DPS";
    ask.builds = {*build_, withOwnLines(index)};
    return ask;
}

std::optional<QString> SlateEditor::inventoryDpsNote(int index) {
    if (!dpsOf_ || !build_ || index < 0 || index >= static_cast<int>(slates().size())) return std::nullopt;
    const nlohmann::json& s = slates()[index];
    if (s.value("kind", "") == "sparks")
        return QString("<i>No lines of its own: it copies the slates it touches on the board.</i>");
    const std::optional<DpsLines> lines =
        dpsAsker_->ask(*build_, QString::number(index), [this, index] { return inventoryAsk(index); });
    if (!lines) return QString("<i>Working out the DPS of its lines...</i>");
    if (lines->empty()) return std::nullopt;
    return dpsLinesHtml(*lines) + "<br><i>Its own lines only, not what the board would make of them.</i>";
}

void SlateEditor::waitForDps() { dpsAsker_->wait(); }

bool SlateEditor::dpsReady(int index) {
    return build_ && index == withoutIndex_ && withoutKey_ == std::hash<std::string>{}(build_->dump());
}

void SlateEditor::stopDpsSearch(bool waitAll) {
    if (dpsCancel_) *dpsCancel_ = true;
    if (dpsThread_.joinable()) dpsCancelled_.emplace_back(std::move(dpsThread_), dpsDone_);
    // Finished jobs join at once; the others are joined later, or here when closing.
    std::erase_if(dpsCancelled_, [waitAll](auto& job) {
        if (!waitAll && !*job.second) return false;
        job.first.join();
        return true;
    });
}

SlateEditor::~SlateEditor() {
    stopDpsSearch(true);
    dpsAsker_->wait();
}

void SlateEditor::startDpsSearch(int index) {
    if (!dpsOf_ || !build_ || index < 0 || index >= static_cast<int>(slates().size())) return;
    const std::size_t key = std::hash<std::string>{}(build_->dump());
    if (dpsThread_.joinable() && dpsJobKey_ == key && dpsJobIndex_ == index && !*dpsCancel_) return;   // on its way
    stopDpsSearch();
    nlohmann::json base = *build_;
    nlohmann::json without = cellsOf(slates()[index]).empty() ? nlohmann::json() : withoutSlate(index);
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);
    dpsCancel_ = cancel;
    dpsDone_ = done;
    dpsJobKey_ = key;
    dpsJobIndex_ = index;
    dpsThread_ = std::thread([this, dps = dpsOf_, base = std::move(base), without = std::move(without), cancel, done, key, index] {
        struct Done {
            std::atomic<bool>& flag;
            ~Done() { flag = true; }
        } finished{*done};
        double baseDps = 0.0, withoutDps = 0.0;
        try {
            auto other = std::async(std::launch::async, [&] { return without.is_null() ? 0.0 : dps(without); });
            baseDps = dps(base);
            withoutDps = without.is_null() ? baseDps : other.get();
        } catch (...) {
            return;
        }
        if (*cancel) return;
        // Back on the window's thread (dropped with the window: its destructor stops and joins every job first).
        QMetaObject::invokeMethod(this, [this, baseDps, withoutDps, key, index] {
            withoutKey_ = key;
            withoutIndex_ = index;
            searchBase_ = baseDps;
            searchWithout_ = withoutDps;
            if (card_ && card_->isVisible() && cardShown_.startsWith(QString("%1|").arg(index)) && cardShown_.endsWith("|1"))
                showSlateCard(index, cardCell_, cardAnchor_, true);
        }, Qt::QueuedConnection);
    });
}

void SlateEditor::hideSlateCard() {
    if (card_) card_->hide();
    cardShown_.clear();
}

void SlateEditor::hideEvent(QHideEvent* event) {
    hideSlateCard();
    QWidget::hideEvent(event);
}

// --- Slate crafting --------------------------------------------------------------------------------------

namespace {

// A talent class's diamond for the crafting nodes: filled, or framed for a Brand. A Brand's frame is its talent's
// colour too (owner, 2026-11-02: gold only for a Legendary talent); an empty one is grey.
QPixmap craftDiamond(const QColor& colour, bool brand, bool empty) {
    constexpr int kSide = 22, kDpr = 2;
    QPixmap pix(QSize(kSide, kSide) * kDpr);
    pix.setDevicePixelRatio(kDpr);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    auto diamond = [](double inset) {
        QPainterPath d;
        d.moveTo(kSide / 2.0, inset);
        d.lineTo(kSide - inset, kSide / 2.0);
        d.lineTo(kSide / 2.0, kSide - inset);
        d.lineTo(inset, kSide / 2.0);
        d.closeSubpath();
        return d;
    };
    if (brand) {   // the normal diamond (owner, 2026-11-02: the inner one was too small) inside a frame
        p.setPen(QPen(empty ? QColor("#6a6f78") : colour.lighter(115), 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawPath(diamond(1.2));
        p.setPen(Qt::NoPen);
        p.setBrush(empty ? QColor(20, 22, 26) : colour);
        p.drawPath(diamond(5));
    } else {
        p.setPen(empty ? QPen(QColor("#6a6f78"), 1.4) : Qt::NoPen);
        p.setBrush(empty ? QColor(20, 22, 26) : colour);
        p.drawPath(diamond(5));
    }
    return pix;
}

// Filters and the classes they keep.
const std::vector<std::pair<QString, std::string>>& craftFilterClasses() {
    static const std::vector<std::pair<QString, std::string>> k = {
        {"Micro", "other"}, {"Medium", "medium"}, {"Legendary", "legendary"}, {"Ultimate", "ultimate"}, {"Core", "core"}};
    return k;
}

QString tierLabelOf(const std::string& cls) {
    if (cls == "medium") return "Med.";
    if (cls == "legendary") return "Leg.";
    if (cls == "ultimate") return "Ult.";
    if (cls == "core") return "Core";
    return "Micro";
}

} // namespace

std::vector<SlateEditor::CraftSlot> SlateEditor::craftSlots() {
    std::vector<CraftSlot> out;
    const nlohmann::json* s = selected();
    if (!s) return out;
    const std::string kind = s->value("kind", "custom");
    const std::string type = slateType(*s);
    auto textAt = [](const nlohmann::json& list, int i) {
        return i < static_cast<int>(list.size()) && list[i].is_string() ? qs(list[i].get<std::string>()) : QString();
    };
    if (kind == "god" || kind == "netherking") {
        const auto fixed = s->value("fixed", nlohmann::json::array());
        const auto branded = s->value("branded", nlohmann::json::array());
        for (int i = 0; i < 2; ++i) {
            const QString t = textAt(fixed, i);
            out.push_back({"Fixed Talent Nodes", 0, i, t, classOfText(t.toStdString()), kind == "god" || i <= static_cast<int>(fixed.size())});
        }
        const QString brandHead = QString("Brand Talent Nodes (%1/3)").arg(branded.size());
        for (int i = 0; i < 3; ++i) {
            const QString t = textAt(branded, i);
            out.push_back({brandHead, 1, i, t, classOfText(t.toStdString()), kind == "god" || i <= static_cast<int>(branded.size())});
        }
    } else if (kind == "legendary") {
        const int cores = s->value("core_count", 1);
        if (type == "Pedigree of Gods") {
            const auto chosen = s->value("core_talents", nlohmann::json::array());
            for (int k = 0; k < cores; ++k) out.push_back({"Core Talents", 3, k, textAt(chosen, k), "core", true});
        }
        const auto mods = s->value("mods", nlohmann::json::array());
        const int limit = modLimit(type, cores);
        const int count = limit >= 0 ? limit : static_cast<int>(mods.size()) + 1;
        for (int i = 0; i < count; ++i) {
            CraftSlot slot{"Fixed Talent Nodes", 2, i, {}, "other", i <= static_cast<int>(mods.size())};
            if (i < static_cast<int>(mods.size())) {
                slot.text = qs(mods[i].value("text", ""));
                slot.cls = talentClass(mods[i].value("kind", ""), mods[i].value("name", ""));
            }
            out.push_back(slot);
        }
    }
    return out;
}

std::vector<SlateEditor::CraftOption> SlateEditor::craftOptions(const CraftSlot& slot) {
    std::vector<CraftOption> out;
    const nlohmann::json* s = selected();
    if (!s) return out;
    const std::string kind = s->value("kind", "custom");
    const std::string type = slateType(*s);
    if (slot.group == 3) return coreTalentOptions();   // Pedigree of Gods' core talents
    if (kind == "netherking") {
        const std::string divinity = s->value("divinity", "Judgment");
        const char* socket = slot.group == 0 ? "fixed" : "brand";
        for (const auto& e : data_["pools"].value("Nether King", nlohmann::json::array())) {
            const std::string text = e.value("text", "");
            if (const std::string need = requiredDivinity(text); !need.empty() && need != divinity) continue;
            if (e.value("socket", socket) != socket) continue;
            out.push_back({qs(text), "Nether King", qs(e.value("name", "")), {}, e.value("kind", ""),
                           talentClass(e.value("kind", ""), e.value("name", ""))});
        }
        return out;
    }
    if (kind == "god") {
        // A Legendary talent rolls once on a god slate (owner, 2026-11-02): one in another of its slots is offered greyed.
        std::set<std::string> elsewhere;
        for (int group = 0; group < 2; ++group) {
            const auto texts = s->value(group == 0 ? "fixed" : "branded", nlohmann::json::array());
            for (int i = 0; i < static_cast<int>(texts.size()); ++i)
                if (texts[i].is_string() && !(group == slot.group && i == slot.index)) elsewhere.insert(texts[i].get<std::string>());
        }
        for (const std::string& pool : poolKeys(s->value("god", "")))
            for (const auto& e : data_["pools"].value(pool, nlohmann::json::array())) {
                if (e.value("kind", "") == "core") continue;
                CraftOption o{qs(e.value("text", "")), qs(pool), qs(e.value("name", "")), {}, e.value("kind", ""),
                              talentClass(e.value("kind", ""), e.value("name", ""))};
                if (o.kind == "legendary" && elsewhere.contains(e.value("text", ""))) {
                    o.enabled = false;
                    o.why = "already on this slate: a Legendary talent rolls once";
                }
                out.push_back(o);
            }
        return out;
    }
    // A named slate: any god's talents its rules allow (A Corner of Divinity only Legendary Medium ones; Fallen
    // Starlight at most 2 Legendary Medium or Medium, counting the others it has).
    const auto mods = s->value("mods", nlohmann::json::array());
    int larger = 0;
    for (int i = 0; i < static_cast<int>(mods.size()); ++i)
        if (i != slot.index && (mods[i].value("kind", "") == "legendary" || mods[i].value("kind", "") == "medium")) ++larger;
    const QStringList unique = {"Nether King", "New God"};
    for (auto it = data_["pools"].begin(); it != data_["pools"].end(); ++it) {
        if (unique.contains(qs(it.key()))) continue;
        for (const auto& e : *it) {
            const std::string k = e.value("kind", "");
            if (k == "core" || (type == "A Corner of Divinity" && k != "legendary")) continue;
            CraftOption o{qs(e.value("text", "")), qs(it.key()), qs(e.value("name", "")), {}, k, talentClass(k, e.value("name", ""))};
            o.enabled = modAllowed(type, k, larger);
            if (!o.enabled) o.why = "at most 2 Legendary Medium or Medium talents";
            out.push_back(o);
        }
    }
    return out;
}

void SlateEditor::openCrafter() {
    nlohmann::json* s = selected();
    if (!s) return;
    const std::string kind = s->value("kind", "custom");
    if (kind != "god" && kind != "legendary" && kind != "netherking") return;
    if (!crafter_) {
        crafter_ = new QDialog(this);
        crafter_->setObjectName("slateCrafter");
        crafter_->setStyleSheet(
            "#slateCrafter { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #1a2532, stop:1 #101820); }"
            "#slateCrafter QLabel { color: #d8dde6; background: transparent; }"
            "#slateCrafter QLabel#section { color: #aab2c0; font-size: 11pt; border-bottom: 1px solid #3a4452; padding: 4px 2px; }"
            "#slateCrafter QLineEdit { background: #10161e; color: #e6e9f0; border: 1px solid #3a4452; padding: 6px; }"
            "#slateCrafter QScrollArea { background: transparent; border: none; }"
            "#slateCrafter QScrollArea > QWidget > QWidget { background: transparent; }"
            "#slateCrafter QPushButton { background: #232c38; color: #e6e9f0; border: 1px solid #3a4452; padding: 6px 14px; }"
            "#slateCrafter QPushButton:hover { border-color: #8aa0c8; }"
            "#slateCrafter QPushButton:checked { background: #5a4520; border-color: #e8b04a; color: #ffe2a0; font-weight: bold; }"
            "#slateCrafter QScrollBar:vertical { background: #10161e; width: 10px; margin: 0; border: none; }"
            "#slateCrafter QScrollBar::handle:vertical { background: #3a4452; border-radius: 4px; min-height: 30px; margin: 1px; }"
            "#slateCrafter QScrollBar::handle:vertical:hover { background: #c9a23a; }"
            "#slateCrafter QScrollBar::add-line:vertical, #slateCrafter QScrollBar::sub-line:vertical { height: 0; border: none; }"
            "#slateCrafter QScrollBar::add-page:vertical, #slateCrafter QScrollBar::sub-page:vertical { background: none; }");
        crafter_->resize(1180, 760);
        auto* column = new QVBoxLayout(crafter_);
        column->setContentsMargins(18, 16, 18, 16);
        column->setSpacing(12);
        auto* outer = new QHBoxLayout;
        outer->setSpacing(18);
        column->addLayout(outer, 1);
        craftDps_ = new DpsStrip;   // the DPS with the board as the slate is crafted, against it when the window opened
        craftDps_->setTitle("DPS with this slate");
        craftDps_->setBaseOnShow("Before these changes");
        craftDps_->setFunctions(dpsOf_, [this] { return build_ ? *build_ : nlohmann::json::object(); });
        connect(this, &SlateEditor::changed, craftDps_, &DpsStrip::schedule);
        column->addWidget(craftDps_);

        // Left: the slate and its nodes.
        auto* left = new QVBoxLayout;
        left->setSpacing(8);
        craftPicture_ = new QLabel;
        craftPicture_->setFixedHeight(120);
        craftPicture_->setAlignment(Qt::AlignCenter);
        left->addWidget(craftPicture_);
        craftTitle_ = new QLabel;
        craftTitle_->setAlignment(Qt::AlignCenter);
        QFont big = craftTitle_->font();
        big.setPointSizeF(big.pointSizeF() * 1.45);
        big.setBold(true);
        craftTitle_->setFont(big);
        left->addWidget(craftTitle_);
        craftKind_ = new QLabel;
        craftKind_->setAlignment(Qt::AlignCenter);
        left->addWidget(craftKind_);
        auto* choices = new QHBoxLayout;
        craftDivinity_ = new QComboBox;
        for (const char* d : kDivinities) craftDivinity_->addItem(QString("Divinity: %1").arg(d), d);
        craftEffect_ = new QComboBox;
        const nlohmann::json effects = data_.value("banishment_effects", nlohmann::json::object());
        for (auto it = effects.begin(); it != effects.end(); ++it) {
            QStringList lines;
            for (const auto& l : it.value()) lines << qs(l.get<std::string>());
            craftEffect_->addItem("Banishment: " + qs(it.key()), qs(it.key()));
            craftEffect_->setItemData(craftEffect_->count() - 1, lines.join("\n"), Qt::ToolTipRole);
        }
        craftCores_ = new QComboBox;
        craftCores_->addItem("1 core talent", 1);
        craftCores_->addItem("2 core talents", 2);
        for (QComboBox* box : {craftDivinity_, craftEffect_, craftCores_}) choices->addWidget(box, 1);
        left->addLayout(choices);
        // A new Divinity drops the talents only another Divinity rolls (Brands up to the first dropped).
        connect(craftDivinity_, &QComboBox::currentIndexChanged, this, [this] {
            if (updating_) return;
            const std::string divinity = craftDivinity_->currentData().toString().toStdString();
            editSlate(selected_, [divinity](nlohmann::json& t) {
                if (t.value("divinity", "Judgment") == divinity) return;
                t["divinity"] = divinity;
                t["rotation"] = 0;
                auto keep = [&](const nlohmann::json& text) {
                    const std::string need = requiredDivinity(text.get<std::string>());
                    return need.empty() || need == divinity;
                };
                nlohmann::json fixed = nlohmann::json::array(), branded = nlohmann::json::array();
                for (const auto& f : t.value("fixed", nlohmann::json::array()))
                    if (keep(f)) fixed.push_back(f);
                for (const auto& b : t.value("branded", nlohmann::json::array())) {
                    if (!keep(b)) break;
                    branded.push_back(b);
                }
                t["fixed"] = fixed;
                t["branded"] = branded;
            }, true);
            refreshCrafter();
        });
        connect(craftEffect_, &QComboBox::currentIndexChanged, this, [this] {
            if (updating_) return;
            const std::string effect = craftEffect_->currentData().toString().toStdString();
            editSlate(selected_, [effect](nlohmann::json& t) { t["effect"] = effect; });
            refreshCrafter();
        });
        // Choosing 2 leaves room for fewer other talents: refused while more are inscribed.
        connect(craftCores_, &QComboBox::currentIndexChanged, this, [this] {
            nlohmann::json* s = selected();
            if (updating_ || !s) return;
            const int count = craftCores_->currentData().toInt();
            if (static_cast<int>(s->value("mods", nlohmann::json::array()).size()) > modLimit("Pedigree of Gods", count)) {
                notify(QString("Pedigree of Gods has %1 talents; remove one before choosing 2 core talents").arg(s->value("mods", nlohmann::json::array()).size()));
                const QString why = notice_->text();
                refreshCrafter();
                craftNote_->setText(checkcolour::span(why.toHtmlEscaped()));
                return;
            }
            editSlate(selected_, [count](nlohmann::json& t) {
                t["core_count"] = count;
                nlohmann::json cores = t.value("core_talents", nlohmann::json::array());
                while (static_cast<int>(cores.size()) > count) cores.erase(cores.end() - 1);
                t["core_talents"] = cores;
            });
            refreshCrafter();
        });
        auto* slotsHost = new QWidget;
        craftSlotsBox_ = new QVBoxLayout(slotsHost);
        craftSlotsBox_->setContentsMargins(0, 6, 0, 0);
        craftSlotsBox_->setSpacing(6);
        auto* slotsScroll = new QScrollArea;
        slotsScroll->setWidgetResizable(true);
        slotsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        slotsScroll->setWidget(slotsHost);
        left->addWidget(slotsScroll, 1);
        auto* leftButtons = new QHBoxLayout;
        craftClear_ = new QPushButton("Remove talent");
        connect(craftClear_, &QPushButton::clicked, this, [this] { craftRemove(); });
        leftButtons->addWidget(craftClear_);
        leftButtons->addStretch(1);
        left->addLayout(leftButtons);
        auto* leftHost = new QWidget;
        leftHost->setLayout(left);
        leftHost->setFixedWidth(440);
        outer->addWidget(leftHost);

        // Right: what the selected slot can hold.
        auto* right = new QVBoxLayout;
        right->setSpacing(8);
        auto* heading = new QLabel("Inscribe Divinity");
        heading->setObjectName("section");
        right->addWidget(heading);
        craftSearch_ = new QLineEdit;
        craftSearch_->setPlaceholderText("Search talents");
        craftSearch_->setClearButtonEnabled(true);
        connect(craftSearch_, &QLineEdit::textChanged, this, [this] { showCraftOptions(); });
        right->addWidget(craftSearch_);
        auto* filters = new QHBoxLayout;
        filters->setSpacing(6);
        for (const auto& [label, cls] : craftFilterClasses()) {
            auto* b = new QPushButton(label);
            b->setCheckable(true);
            b->setToolTip(QString("Show only %1 talents (with other filters on: any of them)").arg(label));
            QPalette pal = b->palette();
            b->setStyleSheet(QString("QPushButton { color: %1; }").arg(talentColour(cls).lighter(130).name()));
            connect(b, &QPushButton::toggled, this, [this] { showCraftOptions(); });
            craftFilters_[label] = b;
            filters->addWidget(b);
        }
        filters->addStretch(1);
        right->addLayout(filters);
        craftNote_ = new QLabel;
        craftNote_->setWordWrap(true);
        right->addWidget(craftNote_);
        craftRowsHost_ = new QWidget;
        craftRows_ = new QVBoxLayout(craftRowsHost_);
        craftRows_->setContentsMargins(0, 0, 6, 0);
        craftRows_->setSpacing(5);
        auto* rowsScroll = new QScrollArea;
        rowsScroll->setWidgetResizable(true);
        rowsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        rowsScroll->setWidget(craftRowsHost_);
        right->addWidget(rowsScroll, 1);
        auto* close = new QPushButton("Close");
        connect(close, &QPushButton::clicked, crafter_, &QDialog::accept);
        auto* bottom = new QHBoxLayout;
        bottom->addWidget(makeCraftUndo());
        bottom->addStretch(1);
        bottom->addWidget(close);
        right->addLayout(bottom);
        outer->addLayout(right, 1);
    }
    // Start on the first empty slot that can take a talent, else the first.
    const auto nodes = craftSlots();
    craftSlot_ = 0;
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].open && nodes[i].text.isEmpty()) {
            craftSlot_ = static_cast<int>(i);
            break;
        }
    craftSearch_->clear();
    for (auto& [label, b] : craftFilters_) {
        const QSignalBlocker block(b);
        b->setChecked(false);
    }
    refreshCrafter();
    craftUndo_->reset();   // a history per opening
    crafter_->show();
    crafter_->raise();
    crafter_->activateWindow();
}

namespace {
// What the crafting window changes on a slate; the rest (where it sits, its turn, shape and side) is the board's.
constexpr const char* kCraftedKeys[] = {"fixed", "branded", "mods", "core_talents", "core_count", "divinity", "effect"};
} // namespace

// The crafting window's own Undo / Redo (CraftUndo, owner 2026-11-23): its steps are the selected slate's talents (and
// a Nether King slate's Divinity and effect), put back through editSlate as any change is, so the board, the window
// and its DPS strip follow.
QWidget* SlateEditor::makeCraftUndo() {
    craftUndo_ = new CraftUndo(
        crafter_,
        [this]() -> nlohmann::json {
            const nlohmann::json* s = selected();
            if (!s) return nullptr;
            nlohmann::json state = {{"at", selected_}, {"uid", s->value("uid", nlohmann::json())}};
            for (const char* key : kCraftedKeys)
                if (s->contains(key)) state["slate"][key] = (*s)[key];
            return state;
        },
        [this](const nlohmann::json& state) {
            const nlohmann::json* s = selected();
            if (!s || !state.is_object() || state.value("at", -1) != selected_ || s->value("uid", nlohmann::json()) != state["uid"])
                return;
            const nlohmann::json slate = state.value("slate", nlohmann::json::object());
            editSlate(selected_, [&slate](nlohmann::json& t) {
                for (const char* key : kCraftedKeys) {
                    if (slate.contains(key)) t[key] = slate[key];
                    else t.erase(key);
                }
            }, isNetherKing(*s));   // a Nether King's Brands are cells: where they land decides whether it counts
            refreshCrafter();
        });
    return craftUndo_->buttons();
}

void SlateEditor::refreshCrafter() {
    if (!crafter_) return;
    nlohmann::json* s = selected();
    while (QLayoutItem* item = craftSlotsBox_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    if (!s) {
        crafter_->hide();
        return;
    }
    const std::string kind = s->value("kind", "custom");
    const bool netherKing = kind == "netherking";
    const QPixmap pic = slatePicture(*s);
    craftPicture_->setPixmap(pic.isNull() ? QPixmap() : pic.scaled(QSize(150, 110), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    const QString title = netherKing ? qs("Nether King's Divinity: " + s->value("divinity", std::string("Judgment"))) : qs(s->value("name", ""));
    const QColor titleColour = netherKing ? QColor("#f4a6e4") : kind == "god" ? QColor("#b49cff") : QColor("#f2a24a");
    craftTitle_->setText(title.toHtmlEscaped());
    craftTitle_->setStyleSheet(QString("color: %1;").arg(titleColour.name()));
    if (netherKing) {
        const bool active = s->value("branded", nlohmann::json::array()).size() >= 3;
        QString divinity = qs(s->value("divinity", std::string("Judgment")));
        if (divinity == "Banishment" && !s->value("effect", "").empty()) divinity += ": " + qs(s->value("effect", ""));
        craftKind_->setText(QString("Nether King's Authority: %1  ·  <span style='color:%2'>%3</span>")
                                .arg(divinity.toHtmlEscaped(), active ? "#74d874" : "#9a948a", active ? "Activated" : "Not activated"));
    } else {
        craftKind_->setText(kind == "god" ? "Divinity Slate  ·  " + qs(s->value("god", "")).toHtmlEscaped() : QString("Divinity Slate"));
    }
    crafter_->setWindowTitle("Slate crafting: " + title);
    {
        const QSignalBlocker a(craftDivinity_), b(craftEffect_), c(craftCores_);
        const std::string divinity = s->value("divinity", "Judgment");
        craftDivinity_->setVisible(netherKing);
        craftDivinity_->setCurrentIndex(std::max(0, craftDivinity_->findData(qs(divinity))));
        craftEffect_->setVisible(netherKing && divinity == "Banishment");
        craftEffect_->setCurrentIndex(std::max(0, craftEffect_->findData(qs(s->value("effect", "")))));
        craftCores_->setVisible(slateType(*s) == "Pedigree of Gods");
        craftCores_->setCurrentIndex(s->value("core_count", 1) == 2 ? 1 : 0);
    }
    // The Fixed nodes' diamonds and the board's values come from the slate's card.
    const auto nodes = craftSlots();
    if (craftSlot_ >= static_cast<int>(nodes.size())) craftSlot_ = 0;
    QString section;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const CraftSlot& slot = nodes[i];
        if (slot.section != section) {
            section = slot.section;
            auto* head = new QLabel(section);
            head->setObjectName("section");
            craftSlotsBox_->addWidget(head);
        }
        auto* box = new BoardSlot;
        const bool empty = slot.text.isEmpty();
        const QColor colour = talentColour(slot.cls);
        QString shown = empty ? (slot.open ? QString("Empty Talent Node") : QString("Inscribe the Brand before it first")) : slot.text;
        // A Nether King's Brands sit on its cells: the Source, then an Offspring for each further one (owner's screenshot).
        if (netherKing && slot.group == 1) shown = (slot.index == 0 ? "Source  |  " : "Offspring  |  ") + shown;
        box->setContent(shown, {},
                        colour.darker(150), craftDiamond(colour, slot.group == 1, empty), empty);
        box->setSelected(static_cast<int>(i) == craftSlot_);
        box->setEnabled(slot.open);
        connect(box, &BoardSlot::clicked, this, [this, i] {
            craftSlot_ = static_cast<int>(i);
            refreshCrafter();
        });
        craftSlotsBox_->addWidget(box);
    }
    craftSlotsBox_->addStretch(1);
    craftFilters_["Ultimate"]->setVisible(netherKing);
    craftFilters_["Core"]->setVisible(!nodes.empty() && nodes[craftSlot_].group == 3);
    craftClear_->setEnabled(!nodes.empty() && !nodes[craftSlot_].text.isEmpty() && nodes[craftSlot_].group != 3);
    showCraftOptions();
    if (craftUndo_) craftUndo_->note();   // after each of the window's edits (no step when nothing changed)
}

void SlateEditor::showCraftOptions() {
    if (!crafter_) return;
    while (QLayoutItem* item = craftRows_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    craftShown_.clear();
    const auto nodes = craftSlots();
    if (nodes.empty()) return;
    const CraftSlot& slot = nodes[craftSlot_];
    if (!slot.open) {
        craftNote_->setText("Brands are inscribed in order: fill the one before this first.");
        craftRows_->addStretch(1);
        craftRowsHost_->setMinimumHeight(0);
        return;
    }
    std::set<std::string> keep;
    for (const auto& [label, cls] : craftFilterClasses())
        if (craftFilters_[label]->isVisible() && craftFilters_[label]->isChecked()) keep.insert(cls);
    const QStringList words = craftSearch_->text().split(' ', Qt::SkipEmptyParts);
    int total = 0, height = 0;
    for (const CraftOption& o : craftOptions(slot)) {
        ++total;
        if (!keep.empty() && !keep.contains(o.cls)) continue;
        const QString haystack = o.text + " " + o.pool;
        if (!std::all_of(words.begin(), words.end(), [&](const QString& w) { return haystack.contains(w, Qt::CaseInsensitive); }))
            continue;
        if (craftShown_.size() >= 400) continue;   // a long list is narrowed by searching
        craftShown_.push_back(o);
        auto* row = new PickRow;
        QString shown = QString(o.text).replace(" | ", "\n");
        if (!o.pool.isEmpty() && slot.group == 2) shown += "   (" + o.pool + ")";
        row->setContent(shown, tierLabelOf(o.cls), talentColour(o.cls), o.enabled, o.why);
        row->setSelected(o.text == slot.text);
        // At least its text's height: a long list scrolls rather than squeezing its rows into the window.
        row->setMinimumHeight(row->heightForWidth(std::max(400, craftRowsHost_->width() - 12)));
        height += row->minimumHeight() + craftRows_->spacing();
        const CraftOption option = o;
        connect(row, &PickRow::clicked, this, [this, option] { craftPick(option); });
        craftRows_->addWidget(row);
    }
    craftRows_->addStretch(1);
    // Rows whose height follows their width do not make the list taller by themselves: it is set from them, so the
    // list scrolls.
    craftRowsHost_->setMinimumHeight(height);
    craftNote_->setText(QString("%1 of %2 talents%3. Click one to inscribe it in the selected slot.")
                            .arg(craftShown_.size())
                            .arg(total)
                            .arg(craftShown_.size() >= 400 ? " (the first 400: search to narrow them)" : ""));
}

// Puts a talent in the selected slot, then moves to the next empty slot.
void SlateEditor::craftPick(const CraftOption& option) {
    nlohmann::json* s = selected();
    const auto nodes = craftSlots();
    if (!s || nodes.empty() || !option.enabled) return;
    const CraftSlot slot = nodes[craftSlot_];
    if (!slot.open) return;
    // Into the slot's list: in its place, or after the last one.
    auto put = [index = slot.index](nlohmann::json& list, const nlohmann::json& value) {
        if (!list.is_array()) list = nlohmann::json::array();
        if (index < static_cast<int>(list.size())) list[index] = value;
        else list.push_back(value);
    };
    bool ok = true;
    if (slot.group == 3) {
        const std::string core = option.data.toString().toStdString();
        const auto chosen = s->value("core_talents", nlohmann::json::array());
        for (int k = 0; k < static_cast<int>(chosen.size()); ++k)
            if (k != slot.index && chosen[k] == core) ok = false;
        if (ok) editSlate(selected_, [&](nlohmann::json& t) { put(t["core_talents"], core); });
        else notify("The same core talent cannot be chosen twice");
    } else if (slot.group == 2) {
        const nlohmann::json mod = {{"god", option.pool.toStdString()}, {"kind", option.kind}, {"text", option.text.toStdString()},
                                    {"name", option.name.toStdString()}};
        editSlate(selected_, [&](nlohmann::json& t) { put(t["mods"], mod); });
    } else {
        // A Nether King Brand adds an Offspring cell: where it lands decides whether the slate still counts.
        const char* key = slot.group == 0 ? "fixed" : "branded";
        ok = editSlate(selected_, [&](nlohmann::json& t) { put(t[key], option.text.toStdString()); }, isNetherKing(*s) && slot.group == 1);
    }
    // The next empty slot that can take one, if the pick went in.
    const auto after = craftSlots();
    if (craftSlot_ < static_cast<int>(after.size()) && !after[craftSlot_].text.isEmpty() && slot.text.isEmpty())
        for (std::size_t i = craftSlot_ + 1; i < after.size(); ++i)
            if (after[i].open && after[i].text.isEmpty()) {
                craftSlot_ = static_cast<int>(i);
                break;
            }
    refreshCrafter();
    if (!ok) {
        nlohmann::json* now = selected();
        const QString why = now && now->contains("unsettled") ? "Inscribed, but the slate is not counted: " + qs(now->value("unsettled", "")) + "."
                                                              : notice_->text();
        craftNote_->setText(checkcolour::span(why.toHtmlEscaped()));
    }
}

void SlateEditor::craftRemove() {
    nlohmann::json* s = selected();
    const auto nodes = craftSlots();
    if (!s || nodes.empty()) return;
    const CraftSlot slot = nodes[craftSlot_];
    if (slot.text.isEmpty() || slot.group == 3) return;
    const bool brands = isNetherKing(*s) && slot.group == 1;   // a Nether King's Brands go in order: the later ones go too
    const char* key = slot.group == 0 ? "fixed" : slot.group == 1 ? "branded" : "mods";
    editSlate(selected_, [&](nlohmann::json& t) {
        nlohmann::json& list = t[key];
        if (!list.is_array() || slot.index >= static_cast<int>(list.size())) return;
        if (brands) list.erase(list.begin() + slot.index, list.end());
        else list.erase(list.begin() + slot.index);
    }, brands);
    refreshCrafter();
}

QStringList SlateEditor::craftSlotsForTest() {
    QStringList out;
    for (const CraftSlot& slot : craftSlots()) out << slot.section + "|" + slot.text;
    return out;
}

void SlateEditor::craftSelectForTest(int slot) {
    craftSlot_ = slot;
    refreshCrafter();
}

QStringList SlateEditor::craftOptionsForTest() const {
    QStringList out;
    for (const CraftOption& o : craftShown_) out << o.text;
    return out;
}

void SlateEditor::craftFilterForTest(const QString& filter, bool on) {
    if (const auto b = craftFilters_.find(filter); b != craftFilters_.end()) b->second->setChecked(on);
}

void SlateEditor::craftSearchForTest(const QString& text) { craftSearch_->setText(text); }

void SlateEditor::craftPickForTest(const QString& text) {
    for (const CraftOption& o : craftShown_)
        if (o.text == text) {
            craftPick(o);
            return;
        }
}

void SlateEditor::craftRemoveForTest() { craftRemove(); }

void SlateEditor::selectSlateForTest(int index) { select(index); }

SlateEditor::OptimizeResult SlateEditor::optimizeBoard(bool interactive) {
    OptimizeResult result;
    if (!dpsOf_ || !build_ || slates().empty()) return result;
    hideSlateCard();
    stopDpsSearch();
    // The search moves slates on a copy (the boards it tries are made from build_); the result goes in as one change.
    nlohmann::json* real = build_;
    nlohmann::json work = *real;
    build_ = &work;
    std::unique_ptr<QProgressDialog> progress;
    if (interactive) {
        progress = std::make_unique<QProgressDialog>("Optimizing the slate board...", "Stop", 0, 0, this);
        progress->setWindowTitle("Optimize board");
        progress->setWindowModality(Qt::WindowModal);
        progress->setMinimumDuration(0);
        progress->setMinimumWidth(420);
        progress->show();
        QApplication::processEvents();
    }
    const auto dps = dpsOf_;
    double current = dps(work);
    result.from = current;
    for (int round = 0; round < 30; ++round) {
        struct Try {
            int index;
            Placement placement;
            nlohmann::json board;
            double dps = 0.0;
        };
        std::vector<Try> tries;
        for (int i = 0; i < static_cast<int>(work["slates"].size()); ++i)
            for (const Placement& p : candidatePlacements(i))
                if (p.text != "Where it is now") tries.push_back({i, p, withPlacement(i, p)});
        if (tries.empty()) break;
        result.tried += static_cast<int>(tries.size());
        // Their DPS on other threads; the progress window stays live and Stop is heard.
        std::atomic<bool> cancel = false;
        std::atomic<int> done = 0;
        auto all = std::async(std::launch::async, [&] {
            const unsigned workers = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), 16u));
            std::vector<std::future<void>> jobs;
            for (unsigned w = 0; w < workers; ++w)
                jobs.push_back(std::async(std::launch::async, [&, w] {
                    for (std::size_t k = w; k < tries.size() && !cancel; k += workers) {
                        try {
                            tries[k].dps = dps(tries[k].board);
                        } catch (...) {
                            tries[k].dps = 0.0;
                        }
                        ++done;
                    }
                }));
            for (auto& j : jobs) j.get();
        });
        while (all.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready) {
            if (!progress) continue;
            progress->setLabelText(QString("Round %1: trying %2 moves and swaps (DPS %3 so far, %4 moves made)")
                                       .arg(round + 1)
                                       .arg(tries.size())
                                       .arg(dpsText(current))
                                       .arg(result.moves));
            progress->setMaximum(static_cast<int>(tries.size()));
            progress->setValue(done);
            QApplication::processEvents();
            if (progress->wasCanceled()) cancel = true;
        }
        all.get();
        if (cancel) {
            result.stopped = true;
            break;
        }
        const auto best = std::max_element(tries.begin(), tries.end(), [](const Try& a, const Try& b) { return a.dps < b.dps; });
        if (best->dps <= current * (1.0 + 1e-6)) break;
        result.steps << QString("%1: %2 (%3)")
                            .arg(qs(work["slates"][best->index].value("name", "")), best->placement.text,
                                 changeText(current, best->dps));
        work["slates"] = best->board["slates"];
        current = best->dps;
        ++result.moves;
    }
    build_ = real;
    progress.reset();
    result.to = current;
    if (result.moves > 0) {
        (*build_)["slates"] = work["slates"];
        commit();
    }
    if (interactive) {
        const QString text =
            result.moves > 0
                ? QString("%1 move%2 made: %3 -> %4 (%5).%6\n\n%7")
                      .arg(result.moves)
                      .arg(result.moves == 1 ? "" : "s")
                      .arg(dpsText(result.from), dpsText(result.to), changeText(result.from, result.to))
                      .arg(result.stopped ? " Stopped before the end." : " No further move raises the DPS.")
                      .arg(result.steps.join("\n"))
                : result.stopped ? QString("Stopped: no move made.")
                                 : QString("No move or swap raises the DPS (%1 tried): the board is at its best for one move "
                                           "at a time.")
                                       .arg(result.tried);
        QMessageBox::information(this, "Optimize board", text);
    }
    return result;
}
