#include "TalentEditor.h"
#include "GameImages.h"
#include "Searchable.h"

#include "PrismDialog.h"
#include "SlateEditor.h"

#include "tob/Talents.h"

#include <QComboBox>
#include <QCursor>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHash>
#include <QIcon>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QRegularExpression>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

constexpr int kCols = 7;
constexpr int kRows = 5;
constexpr int kPageLevel[4] = {1, 26, 50, 70};   // character level each Talent Page opens at (owner)
constexpr int kDefaultLevel = 100;
constexpr int kMaxPoints = 115;
constexpr int kExtraPoints = 16;   // Treasure Troves, Path of Progression and the like: always counted (owner)

// Talent points at a character level: one per level from level 2, plus the extra points, 115 at most (owner).
int pointsAtLevel(int level) { return std::min(kMaxPoints, std::max(0, level - 1) + kExtraPoints); }

const char* kSlots[] = {"main", "sub", "advanced", "advanced"};

// Each god's four professions, in tlidb's Talent page order (owner).
const std::map<std::string, std::vector<std::string>>& professions() {
    static const std::map<std::string, std::vector<std::string>> k = {
        {"God_of_Might", {"The_Brave", "Onslaughter", "Warlord", "Warrior"}},
        {"Goddess_of_Hunting", {"Marksman", "Bladerunner", "Druid", "Assassin"}},
        {"Goddess_of_Knowledge", {"Magister", "Arcanist", "Elementalist", "Prophet"}},
        {"God_of_War", {"Shadowdancer", "Ronin", "Ranger", "Sentinel"}},
        {"Goddess_of_Deception", {"Shadowmaster", "Psychic", "Warlock", "Lich"}},
        {"God_of_Machines", {"Machinist", "Steel_Vanguard", "Alchemist", "Artisan"}},
    };
    return k;
}

bool isGod(const std::string& slug) { return professions().contains(slug); }

const nlohmann::json* findBoard(const nlohmann::json& boards, const std::string& slug) {
    for (const auto& b : boards)
        if (b.value("slug", "") == slug) return &b;
    return nullptr;
}

const nlohmann::json* nodeAt(const nlohmann::json& board, int col, int row) {
    for (const auto& n : board["nodes"])
        if (n.value("col", -1) == col && n.value("row", -1) == row) return &n;
    return nullptr;
}

// Points per grid cell of a panel; the prism slot counts as a fully allocated node that needs nothing.
std::map<std::pair<int, int>, int> allocation(const nlohmann::json& panel) {
    std::map<std::pair<int, int>, int> out;
    for (const auto& n : panel.value("nodes", nlohmann::json::array())) out[{n[0].get<int>(), n[1].get<int>()}] += n[2].get<int>();
    return out;
}

std::pair<int, int> slotOr(std::optional<tob::Cell> cell) { return cell ? *cell : std::pair{-1, -1}; }
std::pair<int, int> prismSlot(const nlohmann::json& panel) { return slotOr(tob::prismSlot(panel)); }
std::pair<int, int> inverseSlot(const nlohmann::json& panel) { return slotOr(tob::inverseSlot(panel)); }

// The talent a cell shows: its own, or in an Inverse Image's mirrored area the mirrored source's (owner: the
// reflection replaces whatever the page has there, and an empty source leaves the cell empty).
const nlohmann::json* shownNode(const nlohmann::json& board, const nlohmann::json& panel, int col, int row) {
    if (const auto source = tob::inverseSource(panel, {col, row})) return nodeAt(board, source->first, source->second);
    return nodeAt(board, col, row);
}

// Maximum points, raised by a prism's slot 3 extra allocation.
int effectiveMax(const nlohmann::json& panel, const nlohmann::json& node, int col, int row) {
    return node.value("max_points", 3) + tob::prismExtraPoints(panel, node, {col, row});
}

// Points the columns to the left must hold for a talent: a reflected talent takes the column it is shown in,
// not its source's (owner: column requirements still apply).
int requiredPoints(const nlohmann::json& panel, const nlohmann::json& node, int col, int row) {
    return tob::inverseSource(panel, {col, row}) ? 3 * col : node.value("required_points", 0);
}

const QColor kPrismFrame(190, 110, 255);       // a rare prism's area
const QColor kLegendaryFrame(235, 180, 60);   // a legendary one's, gold like the prism
QColor prismFrame(const nlohmann::json& prism) {
    return prism.value("rarity", "legendary") == "rare" ? kPrismFrame : kLegendaryFrame;
}
const QColor kInverseFrame(230, 70, 70);

// The Inverse Image's two 3x3 areas: round its slot, and that area turned half a turn about the page's centre.
std::vector<tob::Cell> inverseSourceArea(tob::Cell slot) { return tob::prismAreaCells(slot, "3x3"); }
std::vector<tob::Cell> inverseTargetArea(tob::Cell slot) {
    std::vector<tob::Cell> out;
    for (const auto& [c, r] : inverseSourceArea(slot)) out.push_back({kCols - 1 - c, kRows - 1 - r});
    return out;
}

// Reflected talents and (with the slot 3 effect) Legendary Medium talents in a prism's area need no
// linked prerequisite; column requirements still apply (owner).
bool noPrerequisites(const nlohmann::json& panel, const nlohmann::json& node, int col, int row) {
    return tob::inverseSource(panel, {col, row}).has_value() || tob::prismIgnoresPrerequisites(panel, node, {col, row});
}

int panelTotal(const nlohmann::json& panel) {
    int total = 0;
    for (const auto& [cell, points] : allocation(panel)) total += points;
    return total;
}

// The points a core talent needs (24 when the board does not say).
int coreNeed(const nlohmann::json& board, const std::string& name) {
    for (const auto& option : board["core_talents"])
        if (option.value("name", "") == name) return option.value("required_points", 24);
    return 24;
}

// As in game, a page that drops below a core talent's points loses that core talent (owner): removes them and
// says which.
QStringList dropUnreachableCores(nlohmann::json& panel, const nlohmann::json& board) {
    QStringList removed;
    nlohmann::json kept = nlohmann::json::array();
    const int total = panelTotal(panel);
    for (const auto& c : panel.value("core", nlohmann::json::array())) {
        const int need = coreNeed(board, c.get<std::string>());
        if (total < need) removed << QString("%1 (needs %2 points)").arg(qs(c.get<std::string>())).arg(need);
        else kept.push_back(c);
    }
    panel["core"] = kept;
    return removed;
}

// Core talent tiers a page has the points for but no core talent in (the main god has a 12- and a 24-point
// tier, other pages one).
QStringList missingCores(const nlohmann::json& panel, const nlohmann::json& board, bool mainGod) {
    QStringList out;
    const int total = panelTotal(panel);
    std::set<int> tiers, chosen;
    for (const auto& option : board["core_talents"]) tiers.insert(option.value("required_points", 24));
    for (const auto& c : panel.value("core", nlohmann::json::array())) chosen.insert(coreNeed(board, c.get<std::string>()));
    if (!mainGod && !tiers.empty()) tiers = {*tiers.begin()};
    for (int need : tiers)
        if (total >= need && (mainGod ? !chosen.contains(need) : chosen.empty()))
            out << QString("Core talent in %1 not selected (%2-point tier)").arg(qs(board.value("name", ""))).arg(need);
    return out;
}

// Rule breaks inside one panel: node points, column requirements (points in the columns to the left),
// linked prerequisites (fully allocated), core talents.
QStringList panelProblems(const nlohmann::json& board, const nlohmann::json& panel, bool mainGod) {
    QStringList out;
    const QString name = qs(board.value("name", ""));
    const auto alloc = allocation(panel);
    const auto prism = prismSlot(panel);
    const auto inverse = inverseSlot(panel);
    int byCol[kCols] = {};
    for (const auto& [cell, points] : alloc)
        if (cell.first >= 0 && cell.first < kCols) byCol[cell.first] += points;
    auto full = [&](int col, int row) {
        if (std::pair{col, row} == prism) return true;
        const nlohmann::json* n = shownNode(board, panel, col, row);
        auto it = alloc.find({col, row});
        return n && it != alloc.end() && it->second >= effectiveMax(panel, *n, col, row);
    };
    for (const auto& [cell, points] : alloc) {
        if (points <= 0) continue;
        const auto [col, row] = cell;
        if (cell == prism || cell == inverse) {
            out << QString("%1: points in the %2 slot (column %3, row %4)")
                       .arg(name, cell == prism ? "prism" : "Inverse Image").arg(col + 1).arg(row + 1);
            continue;
        }
        const nlohmann::json* n = shownNode(board, panel, col, row);
        if (!n) {
            out << QString("%1: no talent at column %2, row %3").arg(name).arg(col + 1).arg(row + 1);
            continue;
        }
        const QString talent = QString("column %1, row %2").arg(col + 1).arg(row + 1);
        const int max = effectiveMax(panel, *n, col, row);
        if (points > max) out << QString("%1: too many points in %2 (%3 of %4)").arg(name, talent).arg(points).arg(max);
        int left = 0;
        for (int c = 0; c < col; ++c) left += byCol[c];
        if (left < requiredPoints(panel, *n, col, row))
            out << QString("%1: not enough points for column %2 (needs %3 in earlier columns, has %4)")
                       .arg(name).arg(col + 1).arg(requiredPoints(panel, *n, col, row)).arg(left);
        if (noPrerequisites(panel, *n, col, row)) continue;
        for (const auto& link : board.value("links", nlohmann::json::array()))
            if (link["to"][0] == col && link["to"][1] == row &&
                std::pair{link["from"][0].get<int>(), link["from"][1].get<int>()} != inverse &&
                !full(link["from"][0], link["from"][1]))
                out << QString("%1: %2 needs column %3, row %4 fully allocated")
                           .arg(name, talent).arg(link["from"][0].get<int>() + 1).arg(link["from"][1].get<int>() + 1);
    }
    const int total = panelTotal(panel);
    const auto cores = panel.value("core", nlohmann::json::array());
    if (cores.size() > (mainGod ? 2u : 1u)) out << QString("%1: too many core talents").arg(name);
    std::set<int> thresholds;
    for (const auto& c : cores)
        for (const auto& option : board["core_talents"])
            if (option.value("name", "") == c.get<std::string>()) {
                const int need = option.value("required_points", 24);
                if (total < need)
                    out << QString("%1: not enough points for core talent %2 (needs %3, has %4)")
                               .arg(name, qs(c.get<std::string>())).arg(need).arg(total);
                if (mainGod && !thresholds.insert(need).second)
                    out << QString("%1: two core talents from the %2-point tier (pick one at 12 and one at 24)").arg(name).arg(need);
            }
    return out;
}

} // namespace

namespace {

// A page's colour, as in game: a profession takes its god's.
QColor godColour(const std::string& slug) {
    std::string god = slug;
    for (const auto& [g, list] : professions())
        if (std::ranges::find(list, slug) != list.end()) god = g;
    static const std::map<std::string, QColor> k = {
        {"God_of_Might", QColor(214, 92, 60)},         {"Goddess_of_Hunting", QColor(86, 180, 96)},
        {"Goddess_of_Knowledge", QColor(110, 140, 255)}, {"God_of_War", QColor(224, 150, 60)},
        {"Goddess_of_Deception", QColor(200, 90, 220)},  {"God_of_Machines", QColor(70, 190, 200)}};
    const auto it = k.find(god);
    return it == k.end() ? QColor(140, 140, 150) : it->second;
}

// A core talent's name on two lines for its round button.
QString twoLines(const QString& name) {
    const int mid = name.size() / 2;
    int best = -1;
    for (int i = 0; i < name.size(); ++i)
        if (name[i] == ' ' && (best < 0 || std::abs(i - mid) < std::abs(best - mid))) best = i;
    return best < 0 ? name : name.left(best) + "\n" + name.mid(best + 1);
}

// A white glyph recoloured, kept per picture and colour (the board repaints often).
QPixmap tinted(const QPixmap& glyph, const QColor& colour) {
    static QHash<QPair<qint64, QRgb>, QPixmap> cache;
    const auto key = qMakePair(glyph.cacheKey(), colour.rgba());
    auto it = cache.find(key);
    if (it == cache.end()) {
        QPixmap out(glyph.size());
        out.setDevicePixelRatio(glyph.devicePixelRatio());
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.drawPixmap(0, 0, glyph);
        p.setCompositionMode(QPainter::CompositionMode_SourceIn);
        p.fillRect(out.rect(), colour);
        p.end();
        it = cache.insert(key, out);
    }
    return *it;
}

// A colour part way to another (t = 0 keeps a, 1 gives b).
QColor mix(const QColor& a, const QColor& b, double t) {
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}

} // namespace

// One talent, drawn round as in game: white once allocated, grey when it can take points, dark when locked,
// ringed by its type (Micro silver, Medium in the page's colour, Legendary Medium gold), with its points in a
// badge. The button's text is the talent's first line.
class TalentNode : public QToolButton {
public:
    enum class Look { Locked, Open, Allocated, Prism, Inverse, Empty };
    Look look = Look::Locked;
    int points = 0;
    int type = 1;   // tlidb: 1 Micro, 3 Medium, 4 Legendary Medium
    QColor accent;
    bool reflected = false;   // mirrored by the Inverse Image
    bool legendaryPrism = false;   // a legendary prism is gold, a rare one purple (as in game)
    bool inArea = false;      // in the prism's area (framed by the canvas)
    QPixmap icon;             // the talent's picture from tlidb; without one the button shows its text

    TalentNode() {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter g(this);
        g.setRenderHint(QPainter::Antialiasing);
        const double r = std::min(width(), height()) / 2.0 - 4;
        const QPointF c(width() / 2.0, height() / 2.0);
        // An installed prism or Inverse Image shows its own framed orb, as in game, in place of a disc.
        if ((look == Look::Prism || look == Look::Inverse) && !icon.isNull()) {
            g.setRenderHint(QPainter::SmoothPixmapTransform);
            const double s = 2 * r + 8;
            g.drawPixmap(QRectF(c.x() - s / 2, c.y() - s / 2, s, s), icon, QRectF(icon.rect()));
            if (underMouse()) {
                g.setBrush(Qt::NoBrush);
                g.setPen(QPen(QColor(255, 255, 255, 160), 2));
                g.drawEllipse(c, r - 2, r - 2);
            }
            return;
        }
        // As in game: a white disc with a black picture once allocated, grey with a light picture while it can
        // take points, dark with a dim picture while locked.
        QColor top, bottom, ink;
        switch (look) {
        case Look::Allocated: top = QColor(255, 255, 255), bottom = QColor(206, 209, 216), ink = QColor(16, 17, 22); break;
        case Look::Open: top = QColor(178, 181, 188), bottom = QColor(92, 96, 104), ink = QColor(240, 241, 244); break;
        case Look::Locked: top = QColor(76, 80, 88), bottom = QColor(34, 36, 42), ink = QColor(112, 116, 124); break;
        case Look::Prism:
            top = legendaryPrism ? QColor(250, 215, 120) : QColor(205, 160, 245);
            bottom = legendaryPrism ? QColor(130, 85, 20) : QColor(90, 50, 140);
            ink = QColor(255, 255, 255);
            break;
        case Look::Inverse: top = QColor(240, 120, 110), bottom = QColor(120, 25, 30), ink = QColor(255, 255, 255); break;
        case Look::Empty: top = QColor(50, 52, 58), bottom = QColor(30, 32, 36), ink = QColor(140, 140, 140); break;
        }
        // The edge follows the disc; Medium talents keep a thin ring in the page's colour and Legendary Medium
        // ones a gold one.
        QColor ring = type == 4 ? QColor(224, 176, 64) : type == 3 ? accent : bottom.lighter(look == Look::Locked ? 120 : 150);
        if (look == Look::Locked) ring = ring.darker(type == 1 ? 100 : 170);
        if (look == Look::Inverse) ring = QColor(230, 70, 70);   // red as in game, like its area frames
        if (look == Look::Prism) ring = legendaryPrism ? QColor(240, 190, 70) : QColor(190, 130, 250);
        QRadialGradient fill(c - QPointF(r / 3, r / 3), r * 1.5);
        fill.setColorAt(0, top);
        fill.setColorAt(1, bottom);
        g.setBrush(fill);
        g.setPen(QPen(ring, type == 1 ? 1.5 : 2.5, reflected || look == Look::Empty ? Qt::DotLine : Qt::SolidLine));
        g.drawEllipse(c, r, r);
        if (underMouse()) {
            g.setBrush(Qt::NoBrush);
            g.setPen(QPen(accent.lighter(140), 2));
            g.drawEllipse(c, r - 4, r - 4);
        }
        g.save();
        QPainterPath clip;
        clip.addEllipse(c, r - 3, r - 3);
        g.setClipPath(clip);
        QFont f = font();
        f.setPixelSize(std::max(9, int(r / 4.2)));
        f.setBold(look == Look::Allocated);
        g.setFont(f);
        g.setPen(ink);
        const double w = r * 1.5;
        if (icon.isNull()) {
            g.drawText(QRectF(c.x() - w / 2, c.y() - w / 2, w, w), Qt::AlignCenter | Qt::TextWordWrap, text());
        } else {
            // tlidb's talent pictures are white glyphs: recoloured to the state's ink, as the game does. The line it
            // gives is in the tooltip. A prism's bonus still shows as a gold diamond.
            const double s = r * 1.35;
            const bool tint = look == Look::Allocated || look == Look::Open || look == Look::Locked;
            g.drawPixmap(QRectF(c.x() - s / 2, c.y() - s / 2, s, s), tint ? tinted(icon, ink) : icon, QRectF(icon.rect()));
            if (text().contains(QChar(0x25C6))) {
                g.setPen(QColor(255, 200, 60));
                g.drawText(QRectF(c.x() - r, c.y() - r * 0.95, 2 * r, r * 0.6), Qt::AlignHCenter | Qt::AlignTop, QString(QChar(0x25C6)));
            }
        }
        g.restore();
        if (look == Look::Locked || look == Look::Open || look == Look::Allocated) {
            const double br = std::max(9.0, r / 4.5);
            const QPointF at = c + QPointF(r * 0.72, r * 0.72);
            g.setBrush(QColor(10, 11, 14));
            g.setPen(QPen(QColor(220, 220, 220), 1));
            g.drawEllipse(at, br, br);
            QFont b = font();
            b.setPixelSize(int(br * 1.3));
            b.setBold(true);
            g.setFont(b);
            g.setPen(points > 0 ? QColor(255, 176, 48) : QColor(240, 240, 240));
            g.drawText(QRectF(at.x() - br, at.y() - br, 2 * br, 2 * br), Qt::AlignCenter, QString::number(points));
        }
    }
};

// The grid's background: the points ruler over the columns (0, 3, ... 18; white up to the last column the
// page's points reach) and a line from each prerequisite to the talent it unlocks, in the page's colour once
// the prerequisite is fully allocated. The talents are children, drawn on top.
class LinkCanvas : public QWidget {
public:
    struct Link {
        QWidget* from;
        QWidget* to;
        bool met;
    };
    std::vector<Link> links;
    QColor accent;
    int reached = 0;   // columns whose point requirement is met
    struct Frame {
        std::vector<tob::Cell> cells;
        QColor colour;   // prisms purple, the Inverse Image's two areas red (as in game)
        bool dashed;     // a placement preview
    };
    std::vector<Frame> frames;    // the installed prism's and Inverse Image's areas
    std::vector<Frame> preview;   // where a prism or Inverse Image being placed would reach
    double scale = 1.0;           // the talents' size over the 96 px they were drawn for: the ruler and lines follow

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        auto* grid = static_cast<QGridLayout*>(layout());
        const int y = grid->contentsMargins().top() / 2;
        std::vector<int> xs;
        for (int c = 0; c < kCols; ++c) xs.push_back(grid->cellRect(0, c).center().x());
        if (xs.front() < xs.back()) {
            painter.setPen(QPen(QColor(90, 95, 105), 3 * scale));
            painter.drawLine(xs.front(), y, xs.back(), y);
            if (reached > 1) {
                painter.setPen(QPen(QColor(240, 242, 246), 3 * scale));
                painter.drawLine(xs.front(), y, xs[reached - 1], y);
            }
            QFont f = font();
            f.setPixelSize(std::max(11, int(15 * scale)));
            f.setBold(true);
            painter.setFont(f);
            for (int c = 0; c < kCols; ++c) {
                const QRectF box(xs[c] - 14 * scale, y - 13 * scale, 28 * scale, 26 * scale);
                painter.setPen(Qt::NoPen);
                painter.setBrush(c < reached ? QColor(240, 242, 246) : QColor(70, 74, 82));
                painter.drawRect(box);
                painter.setPen(c < reached ? QColor(20, 22, 28) : QColor(200, 204, 210));
                painter.drawText(box, Qt::AlignCenter, QString::number(3 * c));
            }
        }
        // Prism and Inverse Image areas: a glowing frame round the cells (dashed while placing).
        for (const auto* list : {&frames, &preview})
            for (const Frame& f : *list) {
                if (f.cells.empty()) continue;
                QRect box;
                for (const auto& [c, r] : f.cells) box = box.united(grid->cellRect(r, c));
                box.adjust(int(-10 * scale), int(-8 * scale), int(10 * scale), int(8 * scale));
                QColor fill = f.colour;
                fill.setAlpha(f.dashed ? 45 : 35);
                painter.setBrush(fill);
                painter.setPen(QPen(f.colour.lighter(130), 3 * scale, f.dashed ? Qt::DashLine : Qt::SolidLine));
                painter.drawRoundedRect(box, 6, 6);
            }
        // As in game, a met link is a pale line with a soft glow in the page's colour; the others stay dark.
        const QColor pale = mix(accent, Qt::white, 0.7);
        for (const Link& l : links) {
            if (!l.from->isVisible() || !l.to->isVisible()) continue;
            const QRect a = l.from->geometry(), b = l.to->geometry();
            if (l.met) {
                QColor halo = accent;
                halo.setAlpha(90);
                painter.setPen(QPen(halo, 8 * scale, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(a.center(), b.center());
            }
            painter.setPen(QPen(l.met ? pale : QColor(14, 15, 18), (l.met ? 2.5 : 3) * scale));
            painter.drawLine(a.center(), b.center());
        }
    }
};

// The core talent choice as in game: one card per core talent of the tier, with its lines and Select (green
// and "Selected" for the chosen one; locked until the page has its points).
class CoreDialog : public QDialog {
public:
    CoreDialog(const std::vector<const nlohmann::json*>& options, const QString& current, int pagePoints, const QColor& accent,
               const std::string& board, QWidget* parent)
        : QDialog(parent) {
        setWindowTitle("Core talent");
        setStyleSheet("QDialog { background: #14161b; } QLabel { color: #e8e8e8; }");
        auto* outer = new QVBoxLayout(this);
        auto* cards = new QHBoxLayout;
        cards->setSpacing(18);
        for (const nlohmann::json* option : options) {
            const QString name = qs(option->value("name", ""));
            const int need = option->value("required_points", 24);
            const bool chosen = name == current;
            auto* card = new QFrame;
            card->setObjectName("card");
            card->setFixedWidth(260);
            card->setMinimumHeight(360);
            card->setStyleSheet(QString("#card { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #2b2d33, stop:1 "
                                        "%1); border: 2px solid %2; border-radius: 6px; }")
                                    .arg(chosen ? "#25361f" : "#1b1d22", chosen ? "#6cf04a" : "#8a7440"));
            auto* v = new QVBoxLayout(card);
            auto* orb = new QLabel(name.left(1));
            orb->setFixedSize(64, 64);
            orb->setAlignment(Qt::AlignCenter);
            orb->setStyleSheet(QString("QLabel { border-radius: 32px; border: 3px solid #c9ced6; color: white; font-size: 26px;"
                                       " font-weight: bold; background: qradialgradient(cx:0.35, cy:0.35, radius:0.8, fx:0.35, "
                                       "fy:0.35, stop:0 %1, stop:1 %2); }")
                                   .arg(accent.lighter(150).name(), accent.darker(200).name()));
            if (const QPixmap pic = coreTalentImage(board, name.toStdString()); !pic.isNull()) {
                orb->setText(QString());
                orb->setPixmap(pic.scaled(orb->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
                orb->setStyleSheet("QLabel { border: none; background: transparent; }");
            }
            v->addWidget(orb, 0, Qt::AlignHCenter);
            auto* title = new QLabel(name);
            title->setStyleSheet("QLabel { font-size: 17px; font-weight: bold; }");
            v->addWidget(title);
            auto* rule = new QFrame;
            rule->setFrameShape(QFrame::HLine);
            rule->setStyleSheet("color: #55585f");
            v->addWidget(rule);
            QStringList mods;
            for (const auto& m : option->value("mods", nlohmann::json::array())) mods << qs(m.get<std::string>());
            auto* text = new QLabel(mods.join("\n"));
            text->setWordWrap(true);
            text->setStyleSheet("QLabel { color: #c8ccd4; font-size: 14px; }");
            v->addWidget(text);
            v->addStretch(1);
            if (chosen) {
                auto* done = new QLabel("Selected");
                done->setStyleSheet("QLabel { color: #8cf06a; font-size: 16px; }");
                v->addWidget(done, 0, Qt::AlignHCenter);
            } else if (pagePoints < need) {
                auto* locked = new QLabel(QString("Needs %1 points on this page").arg(need));
                locked->setStyleSheet("QLabel { color: #8a8e96; }");
                v->addWidget(locked, 0, Qt::AlignHCenter);
            } else {
                auto* select = new QPushButton("Select");
                select->setObjectName(name);
                select->setStyleSheet("QPushButton { color: #15171c; font-size: 16px; font-weight: bold; padding: 6px 30px; border: none;"
                                      " background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #c9b6e4, stop:1 #e6d9c0); }"
                                      " QPushButton:hover { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #dccbf4,"
                                      " stop:1 #f6ead2); } QPushButton:pressed { background: #b3a0cf; }");
                select->setCursor(Qt::PointingHandCursor);
                connect(select, &QPushButton::clicked, this, [this, name] {
                    chosen_ = name;
                    accept();
                });
                v->addWidget(select, 0, Qt::AlignHCenter);
            }
            cards->addWidget(card);
        }
        outer->addLayout(cards);
        auto* buttons = new QHBoxLayout;
        buttons->addStretch(1);
        if (!current.isEmpty()) {
            auto* remove = new QPushButton("Remove core talent");
            connect(remove, &QPushButton::clicked, this, [this] {
                chosen_.clear();
                accept();
            });
            buttons->addWidget(remove);
        }
        auto* cancel = new QPushButton("Cancel");
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        buttons->addWidget(cancel);
        outer->addLayout(buttons);
    }
    QString chosen() const { return chosen_; }

private:
    QString chosen_;
};

QStringList TalentEditor::problems(const nlohmann::json& build, const nlohmann::json& boards) {
    QStringList out;
    const auto talents = build.value("talents", nlohmann::json::array());
    int total = 0;
    std::set<std::string> used;
    std::string god;
    const int level = build.value("character_level", kDefaultLevel);
    for (int r = 0; r < 4; ++r) {
        const nlohmann::json panel = r < static_cast<int>(talents.size()) ? talents[r] : nlohmann::json::object();
        const std::string slug = panel.value("board", "");
        const int points = slug.empty() ? 0 : panelTotal(panel);
        if (slug.empty()) continue;
        const nlohmann::json* board = findBoard(boards, slug);
        if (!board) {
            out << QString("Row %1: unknown panel %2").arg(r + 1).arg(qs(slug));
            continue;
        }
        const QString page = QString("Talent Page %1").arg(r + 1);
        if (r == 0 && !isGod(slug)) out << page + " must be a god";
        if (r == 0) god = slug;
        if (r == 1 && (!professions().contains(god) ||
                       std::ranges::find(professions().at(god), slug) == professions().at(god).end()))
            out << page + " must be one of the main god's professions";
        if (r >= 2 && isGod(slug)) out << page + " must be a profession";
        if (!used.insert(slug).second) out << QString("%1 is used twice").arg(qs(board->value("name", "")));
        if (level < kPageLevel[r]) out << QString("%1 opens at character level %2 (level %3)").arg(page).arg(kPageLevel[r]).arg(level);
        if (r == 0 && panel.contains("prism")) out << "Prisms only go in profession pages";
        out << panelProblems(*board, panel, r == 0);
        total += points;
    }
    int prisms = 0, inverses = 0;
    for (int r = 0; r < static_cast<int>(talents.size()); ++r) {
        prisms += talents[r].contains("prism");
        inverses += talents[r].contains("inverse");
        if (r == 0 && talents[r].contains("inverse")) out << "An Inverse Image only goes in a profession page";
    }
    if (prisms > 1) out << QString("%1 Ethereal Prisms installed (one allowed)").arg(prisms);
    if (inverses > 1) out << QString("%1 Inverse Images installed (one allowed)").arg(inverses);
    // More than 115 is never allowed; more than the level gives is a reminder that a higher level is needed.
    if (total > kMaxPoints) out << QString("Too many points: %1 spent, %2 at most").arg(total).arg(kMaxPoints);
    else if (total > pointsAtLevel(level))
        out << QString("Level required: %1 talent points need character level %2 (level %3 gives %4)")
                   .arg(total).arg(total - kExtraPoints + 1).arg(level).arg(pointsAtLevel(level));
    return out;
}

TalentEditor::TalentEditor(const nlohmann::json& boards, const nlohmann::json& prisms, QWidget* parent)
    : QWidget(parent), boards_(boards), prisms_(prisms) {
    auto* outer = new QVBoxLayout(this);
    auto* head = new QHBoxLayout;
    head->addWidget(new QLabel("Character level"));
    level_ = new QSpinBox;
    level_->setRange(1, 100);
    level_->setToolTip(QString("Talent Pages open at levels %1, %2, %3 and %4").arg(kPageLevel[0]).arg(kPageLevel[1]).arg(kPageLevel[2]).arg(kPageLevel[3]));
    head->addWidget(level_);
    head->addSpacing(16);
    spent_ = new QLabel;
    head->addWidget(spent_);
    auto* hint = new QLabel("Left-click a talent to add a point, right-click to remove one. Hover for details.");
    head->addSpacing(20);
    head->addWidget(hint, 1);
    outer->addLayout(head);
    warnings_ = new QLabel;
    warnings_->setWordWrap(true);
    warnings_->setStyleSheet("color: #e05555");
    outer->addWidget(warnings_);
    auto* noticeRow = new QHBoxLayout;
    notice_ = new QLabel;
    notice_->setWordWrap(true);
    notice_->setStyleSheet("color: #e0a030");
    notice_->setVisible(false);
    noticeRow->addWidget(notice_, 1);
    cancelPlace_ = new QPushButton("Cancel placing");
    cancelPlace_->setVisible(false);
    connect(cancelPlace_, &QPushButton::clicked, this, [this] { stopPlacing(); });
    noticeRow->addWidget(cancelPlace_);
    outer->addLayout(noticeRow);

    // The page list on the left, the chosen page beside it.
    auto* body = new QHBoxLayout;
    auto* list = new QVBoxLayout;
    list->setSpacing(8);
    pages_ = new QStackedWidget;
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setWidget(pages_);
    scroll_ = scroll;
    scroll->viewport()->installEventFilter(this);   // the board follows the space it is given
    for (int r = 0; r < 4; ++r) {
        Row& row = rows_[r];
        row.tab = new QPushButton;
        row.tab->setCheckable(true);
        row.tab->setAutoExclusive(true);
        row.tab->setFixedSize(230, 58);
        list->addWidget(row.tab);
        connect(row.tab, &QPushButton::clicked, this, [this, r] { showPage(r); });

        row.box = new QWidget;
        row.box->setObjectName("talentPage");
        row.box->setAttribute(Qt::WA_StyledBackground);
        auto* v = new QVBoxLayout(row.box);
        v->setContentsMargins(18, 14, 18, 14);
        auto* top = new QHBoxLayout;
        top->setSpacing(14);
        for (int k = 0; k < 2; ++k) {
            row.core[k] = new QPushButton;
            row.core[k]->setObjectName(QString("core%1_%2").arg(r).arg(k));
            row.core[k]->setFixedSize(92, 92);
            row.core[k]->setCursor(Qt::PointingHandCursor);
            top->addWidget(row.core[k]);
            row.core[k]->setVisible(r == 0 || k == 0);   // two core talents on the main god, one elsewhere
            connect(row.core[k], &QPushButton::clicked, this, [this, r, k] { pickCore(r, k); });
        }
        auto* middle = new QVBoxLayout;
        row.points = new QLabel;
        row.points->setStyleSheet("QLabel { color: #e6e8ec; font-size: 17px; }");
        middle->addWidget(row.points);
        auto* pick = new QHBoxLayout;
        auto* panelLabel = new QLabel("Panel");
        panelLabel->setStyleSheet("QLabel { color: #c8ccd4; }");
        pick->addWidget(panelLabel);
        row.board = new QComboBox;
        makeSearchable(row.board);
        row.board->setMinimumWidth(260);
        pick->addWidget(row.board);
        pick->addStretch(1);
        middle->addLayout(pick);
        top->addLayout(middle, 1);
        auto* install = new QVBoxLayout;
        row.prism = new QPushButton("Install Prism");
        row.inverse = new QPushButton("Inverse Image");
        for (QPushButton* b : {row.prism, row.inverse}) {
            b->setMinimumSize(170, 34);
            b->setStyleSheet("QPushButton { color: #15171c; font-weight: bold; border: none; background: qlineargradient(x1:0, y1:0, "
                             "x2:1, y2:1, stop:0 #f0f1f4, stop:1 #b9bdc6); } QPushButton:hover { background: qlineargradient("
                             "x1:0, y1:0, x2:1, y2:1, stop:0 #ffffff, stop:1 #d6dae2); border: 1px solid #ffffff; } "
                             "QPushButton:pressed { background: #a4a8b2; } QPushButton:disabled { color: #6a6e76; background: "
                             "#3a3d44; }");
            install->addWidget(b);
        }
        top->addLayout(install);
        row.prism->setEnabled(r > 0);     // profession pages only (owner)
        row.inverse->setEnabled(r > 0);
        connect(row.prism, &QPushButton::clicked, this, [this, r] { editPrism(r, false); });
        connect(row.inverse, &QPushButton::clicked, this, [this, r] { editPrism(r, true); });
        v->addLayout(top);
        row.canvas = new LinkCanvas;
        row.grid = new QGridLayout(row.canvas);
        row.grid->setContentsMargins(16, 56, 16, 12);   // the ruler above the columns, room for a prism's area frame
        row.grid->setHorizontalSpacing(42);          // room to see the links
        row.grid->setVerticalSpacing(10);
        for (int c = 0; c < kCols; ++c)
            for (int rr = 0; rr < kRows; ++rr) {
                auto* b = new TalentNode;
                b->setFixedSize(96, 96);
                b->installEventFilter(this);   // tooltip as soon as the mouse is over it
                b->setContextMenuPolicy(Qt::CustomContextMenu);
                row.grid->addWidget(b, rr, c);
                row.nodes[c][rr] = b;
                b->setProperty("page", r);
                b->setProperty("col", c);
                b->setProperty("row", rr);
                // Placing a prism: a left click installs it, a right click stops. The installed prism opens its menu.
                connect(b, &QToolButton::clicked, this, [this, r, c, rr] {
                    if (placingPage_ >= 0) {
                        if (placingPage_ == r) this->install(r, placingInverse_, placingIndex_, c, rr);
                    } else if (build_ && prismSlot(panel(r)) == std::pair{c, rr}) {
                        slotMenu(r, false);
                    } else if (build_ && inverseSlot(panel(r)) == std::pair{c, rr}) {
                        slotMenu(r, true);
                    } else {
                        click(r, c, rr, +1);
                    }
                });
                connect(b, &QToolButton::customContextMenuRequested, this, [this, r, c, rr] {
                    if (placingPage_ >= 0) stopPlacing();
                    else if (build_ && prismSlot(panel(r)) == std::pair{c, rr}) slotMenu(r, false);
                    else if (build_ && inverseSlot(panel(r)) == std::pair{c, rr}) slotMenu(r, true);
                    else click(r, c, rr, -1);
                });
            }
        v->addWidget(row.canvas, 0, Qt::AlignHCenter);
        v->addStretch(1);
        pages_->addWidget(row.box);

        connect(row.board, &QComboBox::currentIndexChanged, this, [this, r] {
            if (updating_ || !build_) return;
            const int level = build_->value("character_level", kDefaultLevel);
            if (level < kPageLevel[r] && !rows_[r].board->currentData().toString().isEmpty()) {   // closed at this level
                refuse({QString("Talent Page %1 opens at character level %2 (level %3)").arg(r + 1).arg(kPageLevel[r]).arg(level)});
                refreshRow(r);
                return;
            }
            nlohmann::json& p = panel(r);
            p = {{"board", rows_[r].board->currentData().toString().toStdString()}, {"slot", kSlots[r]},
                 {"core", nlohmann::json::array()}, {"nodes", nlohmann::json::array()}};
            // A new main god invalidates row 2's profession.
            if (r == 0) panel(1) = {{"board", ""}, {"slot", "sub"}, {"core", nlohmann::json::array()}, {"nodes", nlohmann::json::array()}};
            refresh();
            emit changed();
        });
    }
    list->addStretch(1);
    body->addLayout(list);
    body->addWidget(scroll, 1);
    outer->addLayout(body, 1);
    rows_[0].tab->setChecked(true);
    connect(level_, &QSpinBox::valueChanged, this, [this](int v) {
        if (updating_ || !build_) return;
        (*build_)["character_level"] = v;   // lowering it leaves the pages it closes as warnings
        refresh();
        emit changed();
    });
}

void TalentEditor::showPage(int page) {
    rows_[page].tab->setChecked(true);
    pages_->setCurrentIndex(page);
}

void TalentEditor::setBuild(nlohmann::json* build) {
    build_ = build;
    if (!build_) return;
    nlohmann::json& talents = (*build_)["talents"];
    if (!talents.is_array()) talents = nlohmann::json::array();
    while (talents.size() < 4)
        talents.push_back({{"board", ""}, {"slot", kSlots[talents.size()]}, {"core", nlohmann::json::array()},
                           {"nodes", nlohmann::json::array()}});
    refresh();
}

nlohmann::json& TalentEditor::panel(int row) { return (*build_)["talents"][row]; }

const nlohmann::json* TalentEditor::boardData(const std::string& slug) const { return findBoard(boards_, slug); }

int TalentEditor::panelPoints(int row) { return panel(row).value("board", "").empty() ? 0 : panelTotal(panel(row)); }

int TalentEditor::spent() {
    int total = 0;
    for (int r = 0; r < 4; ++r) total += panelPoints(r);
    return total;
}

// Rule breaks a change would add; empty when it is allowed. The game's rules are enforced (owner); what a loaded
// build or a lower character level already breaks stays a warning, so it can still be edited.
QStringList TalentEditor::newProblems(const nlohmann::json& after) const {
    const QStringList before = problems(*build_, boards_);
    QStringList added;
    for (const QString& p : problems(after, boards_))   // spending past the level's points is allowed, with a reminder
        if (!before.contains(p) && !p.startsWith("Level required")) added << p;
    return added;
}

// Shows why the last change was refused (cleared by the next allowed one).
void TalentEditor::refuse(const QStringList& reasons) {
    notice_->setText(reasons.isEmpty() ? QString() : "Not allowed: " + reasons.join("; "));
    notice_->setVisible(!reasons.isEmpty());
}

// Adds or removes one point (within 0..max), unless that breaks a rule: a column requirement, a linked
// prerequisite (also when removing a point something else depends on), a core talent's points or the budget.
void TalentEditor::click(int row, int col, int r, int delta) {
    if (!build_) return;
    const nlohmann::json* board = boardData(panel(row).value("board", ""));
    const nlohmann::json* node = board ? shownNode(*board, panel(row), col, r) : nullptr;
    if (!node || prismSlot(panel(row)) == std::pair{col, r} || inverseSlot(panel(row)) == std::pair{col, r}) return;
    nlohmann::json after = *build_;
    nlohmann::json& nodes = after["talents"][row]["nodes"];
    if (!nodes.is_array()) nodes = nlohmann::json::array();
    auto it = std::find_if(nodes.begin(), nodes.end(), [&](const nlohmann::json& n) { return n[0] == col && n[1] == r; });
    const int current = it == nodes.end() ? 0 : (*it)[2].get<int>();
    const int next = std::clamp(current + delta, 0, effectiveMax(panel(row), *node, col, r));
    if (next == current) return;
    if (it == nodes.end()) nodes.push_back({col, r, next});
    else if (next == 0) nodes.erase(it);
    else (*it)[2] = next;
    const QStringList dropped = dropUnreachableCores(after["talents"][row], *board);
    const QStringList broken = newProblems(after);
    refuse(broken);
    if (!broken.isEmpty()) return;
    panel(row)["nodes"] = nodes;
    panel(row)["core"] = after["talents"][row]["core"];
    if (!dropped.isEmpty()) {
        notice_->setText(QString("Core talent removed from Talent Page %1: %2").arg(row + 1).arg(dropped.join(", ")));
        notice_->setVisible(true);
    }
    refreshRow(row);
    refreshWarnings();
    emit changed();
}

// Install Prism / Inverse Image (owner): the crafted ones as cards; Install picks one, a click on a talent places it.
void TalentEditor::editPrism(int row, bool inverse) {
    if (!build_ || !boardData(panel(row).value("board", ""))) return;
    nlohmann::json& inventory = (*build_)[inventory_key(inverse)];
    if (!inventory.is_array()) inventory = nlohmann::json::array();
    const nlohmann::json before = inventory;
    const char* key = inverse ? "inverse" : "prism";
    int installedOn = -1;
    for (int r = 0; r < 4; ++r)
        if (panel(r).contains(key)) installedOn = r;
    const QString what = inverse ? QString("An Inverse Image") : prismName(installedOn < 0 ? nlohmann::json::object() : panel(installedOn)["prism"]);
    const QString note = installedOn < 0 ? QString()
                                         : QString("%1 is installed on Talent Page %2; one is installed at a time. "
                                                   "Click it on the tree to edit it or take it off.")
                                               .arg(what).arg(installedOn + 1);
    PrismInventoryDialog dialog(prisms_, inventory, inverse, note, installedOn < 0, this);
    dialog.exec();
    if (inventory != before) emit changed();
    if (dialog.chosen() >= 0) startPlacing(row, inverse, dialog.chosen());
}

// The board scales with the window (owner): talents as large as the space beside the page list allows, keeping
// the game's proportions (gaps, ruler and frames in step), between 56 px (scroll bars below that) and 220 px.
constexpr int kMinNode = 56, kMaxNode = 220;
void TalentEditor::fitBoard() {
    if (!scroll_) return;
    // The space without scroll bars, so a scroll bar coming or going cannot feed back into the size.
    const QSize space = scroll_->maximumViewportSize();
    auto apply = [this](int n) {
        nodeSize_ = n;
        const double s = n / 96.0;
        for (Row& row : rows_) {
            row.grid->setContentsMargins(16, int(56 * s), 16, 12);
            row.grid->setHorizontalSpacing(int(42 * s));
            row.grid->setVerticalSpacing(int(10 * s));
            for (auto& column : row.nodes)
                for (TalentNode* b : column) b->setFixedSize(n, n);
            row.canvas->scale = s;
            row.canvas->update();
        }
    };
    // Whether every page, header included, fits as laid out (fonts and spacing differ between screens). Measured
    // from the grids themselves: the page layouts only learn the new talent size after a posted layout request.
    auto fits = [&] {
        for (const Row& row : rows_) {
            row.grid->invalidate();
            auto* page = static_cast<QBoxLayout*>(row.box->layout());
            const QSize board = row.grid->sizeHint(), top = page->itemAt(0)->sizeHint();
            const QMargins m = page->contentsMargins();
            const int width = std::max(board.width(), top.width()) + m.left() + m.right();
            const int height = top.height() + page->spacing() + board.height() + m.top() + m.bottom();
            if (width > space.width() || height > space.height()) return false;
        }
        return true;
    };
    // A first guess from the proportions (width 7n + 6 gaps of 0.4375n, height about 6n plus the header), then
    // the real layout decides: smaller until it fits, larger while it still does.
    int header = 0;
    for (const Row& row : rows_)
        header = std::max(header, row.box->layout()->itemAt(0)->sizeHint().height());
    const double byWidth = (space.width() - 36 - 32) / 9.625;
    const double byHeight = (space.height() - 28 - header - 24) / 6.0;
    int n = std::clamp(int(std::min(byWidth, byHeight)), kMinNode, kMaxNode);
    apply(n);
    while (n > kMinNode && !fits()) apply(n = std::max(kMinNode, n - 2));
    while (n < kMaxNode) {
        apply(n + 1);
        if (!fits()) {
            apply(n);
            break;
        }
        ++n;
    }
    // Hidden pages never act on a layout request, so they would keep their old (larger) size and the stack the
    // scroll area holds would ask for it.
    for (Row& row : rows_) {
        row.grid->activate();
        row.box->layout()->invalidate();
        row.box->layout()->activate();
    }
    pages_->updateGeometry();
}

bool TalentEditor::eventFilter(QObject* watched, QEvent* event) {
    if (scroll_ && watched == scroll_->viewport() && event->type() == QEvent::Resize) fitBoard();
    // Show the talent's details at once and keep them while the pointer is over it (Qt's own tooltip
    // would wait, then hide on the next mouse move).
    auto* b = qobject_cast<QToolButton*>(watched);
    if (b && placingPage_ >= 0 && b->property("page").toInt() == placingPage_) {   // where it would go
        LinkCanvas* canvas = rows_[placingPage_].canvas;
        if (event->type() == QEvent::Enter) {
            const auto& item = (*build_)[inventory_key(placingInverse_)][placingIndex_];
            const tob::Cell at{b->property("col").toInt(), b->property("row").toInt()};
            canvas->preview.clear();
            if (placingInverse_) {
                canvas->preview.push_back({inverseSourceArea(at), kInverseFrame, true});
                canvas->preview.push_back({inverseTargetArea(at), kInverseFrame, true});
            } else {
                canvas->preview.push_back({item.contains("area") ? tob::prismAreaCells(at, item.value("area", "")) : std::vector<tob::Cell>{at},
                                           prismFrame(item), true});
            }
            canvas->update();
            QToolTip::showText(QCursor::pos(), placementPreview(placingPage_, at.first, at.second), b, b->rect(), 60000);
            return false;
        }
        if (event->type() == QEvent::Leave) {
            canvas->preview.clear();
            canvas->update();
            QToolTip::hideText();
        }
        if (event->type() == QEvent::ToolTip) return true;
    }
    if (b && !b->toolTip().isEmpty()) {
        if (event->type() == QEvent::Enter || event->type() == QEvent::ToolTip) {
            QString tip = b->toolTip();
            if (b->property("page").isValid())
                if (const QString dps = nodeDpsText(b->property("page").toInt(), b->property("col").toInt(), b->property("row").toInt());
                    !dps.isEmpty())
                    tip += "<br><br>" + dps;
            QToolTip::showText(QCursor::pos(), tip, b, b->rect(), 60000);
            return event->type() == QEvent::ToolTip;   // handled: no second, delayed tooltip
        }
        if (event->type() == QEvent::Leave) QToolTip::hideText();
    }
    return QWidget::eventFilter(watched, event);
}

// "Allocating this point: +1.10% DPS, +3.40% DPS when full (3/3)" / "Unallocating this point: ...": the DPS change
// of one more or one fewer point, and of filling or emptying the talent.
// A what-if: it ignores whether the talent can be reached yet.
QString TalentEditor::nodeDpsText(int page, int col, int row) const {
    if (!dpsOf_ || !build_ || !build_->contains("talents") || page >= static_cast<int>((*build_)["talents"].size())) return {};
    const nlohmann::json& p = (*build_)["talents"][page];
    const nlohmann::json* board = boardData(p.value("board", ""));
    const nlohmann::json* node = board ? shownNode(*board, p, col, row) : nullptr;
    if (!node || prismSlot(p) == std::pair{col, row} || inverseSlot(p) == std::pair{col, row}) return {};
    const int max = effectiveMax(p, *node, col, row);
    int current = 0;
    for (const auto& n : p.value("nodes", nlohmann::json::array()))
        if (n[0] == col && n[1] == row) current = n[2].get<int>();
    auto withPoints = [&](int points) {
        nlohmann::json after = *build_;
        nlohmann::json& nodes = after["talents"][page]["nodes"];
        if (!nodes.is_array()) nodes = nlohmann::json::array();
        auto it = std::find_if(nodes.begin(), nodes.end(), [&](const nlohmann::json& n) { return n[0] == col && n[1] == row; });
        if (it != nodes.end()) nodes.erase(it);
        if (points > 0) nodes.push_back({col, row, points});
        return dpsOf_(after);
    };
    const double base = dpsOf_(*build_);
    if (base <= 0.0) return {};
    auto change = [base](double now) {
        const double c = now / base - 1.0;
        const QString text = (c >= 0 ? "+" : "") + QString::number(c * 100.0, 'f', 2) + "%";
        const QString color = c > 1e-9 ? "#3aa655" : c < -1e-9 ? "#e05555" : "";
        return color.isEmpty() ? text : "<span style='color:" + color + "'>" + text + "</span>";
    };
    // One point either way, and the whole way (full or empty) when that is more than one point.
    QStringList parts;
    if (current < max) {
        QString text = QString("Allocating this point: %1 DPS").arg(change(withPoints(current + 1)));
        if (max - current > 1) text += QString(", %1 DPS when full (%2/%2)").arg(change(withPoints(max))).arg(max);
        parts << text;
    }
    if (current > 0) {
        QString text = QString("Unallocating this point: %1 DPS").arg(change(withPoints(current - 1)));
        if (current > 1) text += QString(", %1 DPS when empty").arg(change(withPoints(0)));
        parts << text;
    }
    return parts.join("<br>");
}

// The core talents a page's picker offers: the main god's first picker the 12-point tier, its second the
// 24-point tier; other pages all of theirs.
static std::vector<const nlohmann::json*> coreOptions(const nlohmann::json& board, int row, int tier) {
    std::vector<const nlohmann::json*> out;
    for (const auto& c : board["core_talents"])
        if (row != 0 || (tier == 0) == (c.value("required_points", 24) < 24)) out.push_back(&c);
    return out;
}

// A page's saved core talent for a picker.
static QString coreIn(const nlohmann::json& board, const nlohmann::json& panel, int row, int tier) {
    const auto cores = panel.value("core", nlohmann::json::array());
    if (row != 0) return tier == 0 && !cores.empty() ? qs(cores[0].get<std::string>()) : QString();
    for (const auto* option : coreOptions(board, row, tier))
        for (const auto& c : cores)
            if (c == option->value("name", "")) return qs(c.get<std::string>());
    return {};
}

// An Ethereal Prism's replacement core talent (owner): without a mutation it overwrites the page's core talent
// options, so the picker offers only it; "" when the prism has none. Older prisms only name it in theirs.
static std::string replacementCore(const nlohmann::json& panel) {
    const nlohmann::json p = panel.value("prism", nlohmann::json::object());
    if (!p.contains("core_replace")) return {};
    if (p.contains("core")) return p.value("core", "");
    const std::string name = p.value("name", "");
    const std::string prefix = "Ethereal Prism: ";
    return name.rfind(prefix, 0) == 0 ? name.substr(prefix.size()) : std::string("Replacement core talent");
}

// The cards a core picker shows: the replacement alone, or the board's options with a mutation's lines added
// to each (owner). `storage` holds the cards made here.
static std::vector<const nlohmann::json*> coreCards(const nlohmann::json& board, const nlohmann::json& panel, int row, int tier,
                                                    std::vector<nlohmann::json>& storage) {
    const nlohmann::json prism = panel.value("prism", nlohmann::json::object());
    const std::string replacement = replacementCore(panel);
    const nlohmann::json added = prism.value("core_add", nlohmann::json::array());
    std::vector<const nlohmann::json*> options = coreOptions(board, row, tier);
    if (replacement.empty() && added.empty()) return options;
    storage.clear();
    if (!replacement.empty()) {
        storage.push_back({{"name", replacement}, {"mods", prism["core_replace"]}, {"required_points", 24}});
    } else {
        for (const auto* o : options) {
            nlohmann::json card = *o;
            for (const auto& l : added) card["mods"].push_back("Prism: " + l.get<std::string>());
            storage.push_back(card);
        }
    }
    std::vector<const nlohmann::json*> out;
    for (const auto& c : storage) out.push_back(&c);
    return out;
}

bool TalentEditor::setCore(int page, int tier, const std::string& name) {
    if (!build_) return false;
    const nlohmann::json* board = boardData(panel(page).value("board", ""));
    if (!board) return false;
    nlohmann::json cores = nlohmann::json::array();
    for (int k = 0; k < (page == 0 ? 2 : 1); ++k) {
        const std::string core = k == tier ? name : coreIn(*board, panel(page), page, k).toStdString();
        if (!core.empty()) cores.push_back(core);
    }
    nlohmann::json after = *build_;
    after["talents"][page]["core"] = cores;
    const QStringList broken = newProblems(after);
    refuse(broken);
    if (!broken.isEmpty()) return false;   // e.g. not enough points on the page yet
    panel(page)["core"] = cores;
    refreshRow(page);
    refreshWarnings();
    emit changed();
    return true;
}

void TalentEditor::pickCore(int row, int tier) {
    const nlohmann::json* board = build_ ? boardData(panel(row).value("board", "")) : nullptr;
    if (!board) return;
    std::vector<nlohmann::json> storage;
    CoreDialog dialog(coreCards(*board, panel(row), row, tier, storage), coreIn(*board, panel(row), row, tier), panelPoints(row),
                      godColour(panel(row).value("board", "")), panel(row).value("board", ""), this);
    if (dialog.exec() == QDialog::Accepted) setCore(row, tier, dialog.chosen().toStdString());
}

void TalentEditor::refreshWarnings() {
    const QStringList issues = problems(*build_, boards_);
    QStringList missing;   // a reminder, not a rule break
    for (int r = 0; r < 4; ++r)
        if (const nlohmann::json* board = boardData(panel(r).value("board", ""))) missing << missingCores(panel(r), *board, r == 0);
    const int available = pointsAtLevel(build_->value("character_level", kDefaultLevel));
    spent_->setText(QString("Talent points: %1 spent of %2 (level %3 + %4)")
                        .arg(spent()).arg(available).arg(build_->value("character_level", kDefaultLevel) - 1).arg(kExtraPoints));
    QStringList shown;
    for (const QString& i : issues)   // "Level required" is a reminder, the rest rule breaks
        shown << QString("<span style=\"color:%1\">").arg(i.startsWith("Level required") ? "#e0a030" : "#e05555") +
                     i.toHtmlEscaped() + "</span>";
    for (const QString& m : missing) shown << "<span style=\"color:#e0a030\">" + m.toHtmlEscaped() + "</span>";
    warnings_->setText(shown.join("<br>"));
    warnings_->setVisible(!shown.isEmpty());
    for (int r = 0; r < 4; ++r) rows_[r].points->setText(QString("%1 Talent Points spent in current panel").arg(panelPoints(r)));
}

void TalentEditor::refresh() {
    if (!build_) return;
    const bool wasUpdating = updating_;
    updating_ = true;
    level_->setValue(build_->value("character_level", kDefaultLevel));
    for (int r = 0; r < 4; ++r) refreshRow(r);
    refreshWarnings();
    updating_ = wasUpdating;
}

void TalentEditor::refreshRow(int r) {
    Row& row = rows_[r];
    const nlohmann::json& p = panel(r);
    const std::string slug = p.value("board", "");

    // Panel choices for this row.
    std::set<std::string> elsewhere;
    for (int o = 0; o < 4; ++o)
        if (o != r) elsewhere.insert(panel(o).value("board", ""));
    const bool wasUpdating = updating_;
    updating_ = true;
    row.board->clear();
    row.board->addItem("(none)", QString());
    for (const auto& b : boards_) {
        const std::string s = b.value("slug", "");
        bool allowed = false;
        if (r == 0) allowed = isGod(s);
        else if (r == 1) {
            const std::string god = panel(0).value("board", "");
            allowed = professions().contains(god) && std::ranges::find(professions().at(god), s) != professions().at(god).end();
        } else allowed = !isGod(s);
        if (allowed && (!elsewhere.contains(s) || s == slug)) row.board->addItem(QIcon(boardImage(s)), qs(b.value("name", s)), qs(s));
    }
    if (row.board->findData(qs(slug)) < 0 && !slug.empty()) row.board->addItem(qs(slug), qs(slug));
    row.board->setCurrentIndex(std::max(0, row.board->findData(qs(slug))));
    updating_ = wasUpdating;

    const nlohmann::json* board = boardData(slug);
    const QColor accent = godColour(slug);
    const QString name = board ? qs(board->value("name", slug)) : QString(r == 0 ? "Choose a god" : "Choose a profession");
    const bool locked = build_->value("character_level", kDefaultLevel) < kPageLevel[r];
    row.tab->setText(QString("  Talent Page %1%2\n  %3").arg(r + 1).arg(locked ? QString("  (opens at level %1)").arg(kPageLevel[r]) : QString()).arg(name));
    const QPixmap emblem = boardImage(slug);   // the page's emblem, as on the in-game page list
    row.tab->setIcon(emblem.isNull() ? QIcon() : QIcon(emblem));
    row.tab->setIconSize(QSize(40, 40));
    row.tab->setStyleSheet(QString("QPushButton { text-align: left; color: #f2f2f2; font-size: 13px; border: 1px solid #50545c; background: "
                                   "qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2); } QPushButton:hover { border: 1px solid "
                                   "#c8ccd4; } QPushButton:checked { border: 2px solid #ffffff; }")
                               .arg(accent.darker(320).name(), accent.darker(160).name()));
    row.box->setStyleSheet(QString("#talentPage { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #15171d, stop:0.55 "
                                   "#1b1e26, stop:1 %1); }")
                               .arg(accent.darker(330).name()));
    for (int k = 0; k < 2; ++k) {
        const QString chosen = board ? coreIn(*board, p, r, k) : QString();
        int need = r == 0 ? (k == 0 ? 12 : 24) : 24;
        QString tip = "<b>Core talent</b>";
        std::vector<nlohmann::json> storage;
        if (board)
            for (const auto* option : coreCards(*board, p, r, k, storage))
                if (qs(option->value("name", "")) == chosen) {
                    need = option->value("required_points", need);
                    tip = "<b>" + chosen.toHtmlEscaped() + "</b>";
                    for (const auto& m : option->value("mods", nlohmann::json::array())) tip += "<br>" + qs(m.get<std::string>()).toHtmlEscaped();
                }
        row.core[k]->setEnabled(board != nullptr);
        // The chosen core talent's picture fills the round button (its name is in the tooltip); without one, its name.
        const QPixmap pic = chosen.isEmpty() ? QPixmap() : coreTalentImage(slug, chosen.toStdString());
        row.core[k]->setIcon(pic.isNull() ? QIcon() : QIcon(pic));
        row.core[k]->setIconSize(QSize(80, 80));
        row.core[k]->setText(chosen.isEmpty() ? QString("Core\n%1").arg(need)
                             : pic.isNull()   ? twoLines(chosen) + QString("\n%1").arg(need)
                                              : QString());
        row.core[k]->setToolTip(tip + "<br><br>Click to choose the core talent.");
        row.core[k]->setStyleSheet(
            chosen.isEmpty()
                ? QString("QPushButton { border-radius: 46px; border: 2px dashed #6a6e76; color: #b8bcc4; background: #23262d; }"
                          " QPushButton:hover { border-color: #c8ccd4; color: #e6e8ec; background: #2e323a; }")
                : QString("QPushButton { border-radius: 46px; border: 3px solid #e6e8ec; color: white; font-weight: bold; background: "
                          "qradialgradient(cx:0.35, cy:0.35, radius:0.8, fx:0.35, fy:0.35, stop:0 %1, stop:1 %2); }"
                          " QPushButton:hover { border-color: #ffffff; }")
                      .arg(accent.lighter(130).name(), accent.darker(220).name()));
    }
    refreshNodes(r);
}

// The talents of one page: look by allocation and reach, rich tooltip; the ruler and links behind them.
void TalentEditor::refreshNodes(int r) {
    Row& row = rows_[r];
    const nlohmann::json& p = panel(r);
    const nlohmann::json* board = boardData(p.value("board", ""));
    const QColor accent = godColour(p.value("board", ""));

    const auto alloc = allocation(p);
    const auto prism = prismSlot(p);
    const auto inverse = inverseSlot(p);
    std::vector<tob::Cell> area;
    if (p.contains("prism") && p["prism"].contains("area"))
        area = tob::prismAreaCells(prism, p["prism"].value("area", ""));
    // Column c opens at 3c points in the columns to its left.
    int byCol[kCols] = {};
    for (const auto& [cell, points] : alloc)
        if (cell.first >= 0 && cell.first < kCols) byCol[cell.first] += points;
    int reached = 0;
    for (int c = 0, left = 0; c < kCols; left += byCol[c], ++c)
        if (left >= 3 * c) reached = c + 1;
    row.canvas->accent = accent;
    row.canvas->reached = board ? reached : 0;
    row.canvas->frames.clear();
    if (!area.empty()) row.canvas->frames.push_back({area, prismFrame(p["prism"]), false});
    if (inverse.first >= 0) {
        row.canvas->frames.push_back({inverseSourceArea(inverse), kInverseFrame, false});
        row.canvas->frames.push_back({inverseTargetArea(inverse), kInverseFrame, false});
    }
    auto full = [&](int col, int rr) {
        if (std::pair{col, rr} == prism) return true;
        const nlohmann::json* n = shownNode(*board, p, col, rr);
        const auto it = alloc.find({col, rr});
        return n && it != alloc.end() && it->second >= effectiveMax(p, *n, col, rr);
    };
    // Links, met when the prerequisite is fully allocated. Prism and Inverse Image slots drop their links,
    // and talents that need no prerequisite show none.
    row.canvas->links.clear();
    std::map<std::pair<int, int>, bool> prerequisitesMet;
    if (board)
        for (const auto& link : board->value("links", nlohmann::json::array())) {
            const int fc = link["from"][0], fr = link["from"][1], tc = link["to"][0], tr = link["to"][1];
            if (fc < 0 || fc >= kCols || tc < 0 || tc >= kCols || fr < 0 || fr >= kRows || tr < 0 || tr >= kRows) continue;
            // A Prism removes its slot's links: nothing leads to it and nothing needs it (owner).
            if (std::pair{fc, fr} == prism || std::pair{tc, tr} == prism) continue;
            if (std::pair{fc, fr} == inverse || std::pair{tc, tr} == inverse) continue;
            const nlohmann::json* to = shownNode(*board, p, tc, tr);
            if (to && noPrerequisites(p, *to, tc, tr)) continue;
            const bool met = full(fc, fr);
            if (!met) prerequisitesMet[{tc, tr}] = false;
            row.canvas->links.push_back({row.nodes[fc][fr], row.nodes[tc][tr], met});
        }
    row.canvas->update();
    for (int c = 0; c < kCols; ++c)
        for (int rr = 0; rr < kRows; ++rr) {
            TalentNode* b = row.nodes[c][rr];
            // Shown where the page has a talent or a reflection brings one; a reflection of an empty spot is empty.
            const nlohmann::json* n = board ? shownNode(*board, p, c, rr) : nullptr;
            b->setVisible(n != nullptr);
            if (!n) continue;
            b->accent = accent;
            b->reflected = false;
            b->inArea = false;
            b->type = 1;
            b->icon = QPixmap();
            const auto it = alloc.find({c, rr});
            const int points = it == alloc.end() ? 0 : it->second;
            const int max = effectiveMax(p, *n, c, rr);
            const auto source = tob::inverseSource(p, {c, rr});
            const bool inArea = std::find(area.begin(), area.end(), tob::Cell{c, rr}) != area.end();
            b->points = points;
            b->type = n->value("type", 1);
            b->reflected = source.has_value();
            b->inArea = inArea;
            if (std::pair{c, rr} == inverse) {
                const auto& inv = p["inverse"];
                b->look = TalentNode::Look::Inverse;
                b->setText("Inverse Image");
                b->icon = prismImage("Inverse Image");
                b->setToolTip(QString("<b>Inverse Image</b><br>Mirrors the 3x3 around this slot to the opposite corner."
                                      "<br>Micro %1%, Medium %2%, Legendary Medium %3% effect")
                                  .arg(inv.value("micro", -100.0)).arg(inv.value("medium", -100.0)).arg(inv.value("legendary", -100.0)));
                b->update();
                continue;
            }
            // A reflected talent shows its values at the Inverse Image's effect (owner): "+10% additional ..." at
            // +50% reads "+15% ...", and an untempered line (-100%) reads 0.
            const double effect = source ? tob::inverseEffect(p, tob::talentType(*n)) : 1.0;
            QString first = n->value("mods", nlohmann::json::array()).empty() ? qs(n->value("name", ""))
                                                                              : scaleLine(qs((*n)["mods"][0].get<std::string>()), effect);
            QString tip = "<b>" + qs(n->value("name", "")).toHtmlEscaped() + "</b>";
            for (const auto& m : n->value("mods", nlohmann::json::array()))
                tip += "<br>" + scaleLine(qs(m.get<std::string>()), effect).toHtmlEscaped();
            tip += QString("<br><br>Points: %1 / %2").arg(points).arg(max);
            if (requiredPoints(p, *n, c, rr) > 0)
                tip += QString("<br>Needs %1 points in earlier columns").arg(requiredPoints(p, *n, c, rr));
            if (source)
                tip += QString("<br><br>Reflected from column %1, row %2 at %3% effect; no prerequisites")
                           .arg(source->first + 1).arg(source->second + 1)
                           .arg((effect - 1.0) * 100.0);
            // A prism's "All <type> Talent within the area also gain: X" (owner): shown on each talent of that type in
            // its area, per allocated point (x1.75 with the "+75% to the effects of Random Affixes" base).
            QString gained;
            if (inArea) {
                tip += "<br><br>In the prism's area";
                static const QRegularExpression withinArea(R"(^All (Micro|Medium|Legendary Medium) Talent within the area also gain: (.*)$)");
                const auto m = withinArea.match(qs(p["prism"].value("slot2", "")));
                const int kind = !m.hasMatch() ? 0 : m.captured(1) == "Micro" ? 1 : m.captured(1) == "Medium" ? 3 : 4;
                if (kind == tob::talentType(*n)) {
                    const double scale = p["prism"].value("amplify", false) ? 1.75 : 1.0;
                    QStringList lines;
                    for (const QString& l : m.captured(2).split(" | ")) lines << scaleLine(l, scale);
                    gained = lines.join(", ");
                    tip += "; per allocated point it also gains:<br>" + lines.join("<br>").toHtmlEscaped();
                    if (points > 0) {
                        QStringList total;
                        for (const QString& l : m.captured(2).split(" | ")) total << scaleLine(l, scale * points);
                        tip += QString("<br>With %1 point(s): %2").arg(points).arg(total.join(", ").toHtmlEscaped());
                    }
                }
            }
            for (const auto& link : board->value("links", nlohmann::json::array()))
                if (!noPrerequisites(p, *n, c, rr) && link["to"][0] == c && link["to"][1] == rr &&
                    std::pair{link["from"][0].get<int>(), link["from"][1].get<int>()} != prism &&
                    std::pair{link["from"][0].get<int>(), link["from"][1].get<int>()} != inverse)
                    tip += QString("<br>Needs column %1, row %2 fully allocated")
                               .arg(link["from"][0].get<int>() + 1).arg(link["from"][1].get<int>() + 1);
            if (std::pair{c, rr} == prism) {
                b->look = TalentNode::Look::Prism;
                b->legendaryPrism = p["prism"].value("rarity", "legendary") != "rare";
                b->setText("Prism " + qs(p["prism"].value("name", "")).remove("Ethereal Prism: ").remove("Ethereal Prism"));
                b->icon = prismImage(p["prism"].value("name", ""));
                QString prismTip = "<b>" + qs(p["prism"].value("name", "Ethereal Prism")).toHtmlEscaped() + "</b>";
                for (const char* key : {"core_replace", "core_add", "lines"})
                    for (const auto& l : p["prism"].value(key, nlohmann::json::array()))
                        prismTip += "<br>" + qs(l.get<std::string>()).toHtmlEscaped();
                if (p["prism"].contains("area")) prismTip += "<br>Area " + qs(p["prism"].value("area", ""));
                for (const char* key : {"slot2", "slot3"})
                    if (p["prism"].contains(key)) prismTip += "<br>" + qs(p["prism"].value(key, "")).toHtmlEscaped();
                b->setToolTip(prismTip + "<br><br>Replaces the talent in this slot");
                b->update();
                continue;
            }
            // Open: its column is reached and its prerequisites are met, so it can take points.
            const bool open = c < reached && (noPrerequisites(p, *n, c, rr) || !prerequisitesMet.contains({c, rr}));
            b->look = points > 0 ? TalentNode::Look::Allocated : open ? TalentNode::Look::Open : TalentNode::Look::Locked;
            // A reflected talent shows the picture of the talent it mirrors.
            const tob::Cell from = source ? *source : tob::Cell{c, rr};
            b->icon = talentImage(p.value("board", ""), from.first, from.second);
            b->setText((source ? "⇄ " : "") + first + (gained.isEmpty() ? QString() : "\n◆ " + gained));
            b->setToolTip(tip);
            b->update();
        }
}

// --- Prisms and Inverse Images: placing, editing, taking off --------------------------------------------------

const char* TalentEditor::inventory_key(bool inverse) { return inverse ? "inverse_inventory" : "prism_inventory"; }

void TalentEditor::startPlacing(int page, bool inverse, int index) {
    placingPage_ = page;
    placingInverse_ = inverse;
    placingIndex_ = index;
    showPage(page);
    const QString what = inverse ? QString("the Inverse Image") : prismName((*build_)["prism_inventory"][index]);
    notice_->setText(QString("Click a talent on Talent Page %1 to install %2 there (hover to see %3). Right-click or Cancel to stop.")
                         .arg(page + 1).arg(what, inverse ? "what it reflects; installing resets the page" : "its area"));
    notice_->setVisible(true);
    cancelPlace_->setVisible(true);
}

void TalentEditor::stopPlacing() {
    if (placingPage_ >= 0) {
        rows_[placingPage_].canvas->preview.clear();
        rows_[placingPage_].canvas->update();
    }
    placingPage_ = placingIndex_ = -1;
    cancelPlace_->setVisible(false);
    refuse({});
}

// What a prism or Inverse Image placed on (col, row) would replace and reach, for the hover preview.
QString TalentEditor::placementPreview(int page, int col, int row) const {
    const nlohmann::json& p = (*build_)["talents"][page];
    const nlohmann::json* board = findBoard(boards_, p.value("board", ""));
    if (!board) return {};
    const nlohmann::json& item = (*build_)[inventory_key(placingInverse_)][placingIndex_];
    auto label = [&](const nlohmann::json* n) {
        return !n ? QString("(empty)")
                  : n->value("mods", nlohmann::json::array()).empty() ? qs(n->value("name", "")) : qs((*n)["mods"][0].get<std::string>());
    };
    const auto alloc = allocation(p);
    const QString name = placingInverse_ ? QString("the Inverse Image") : prismName(item);
    QString out = "<b>Install " + name.toHtmlEscaped() + " here</b><br>Replaces: " + label(nodeAt(*board, col, row)).toHtmlEscaped();
    if (const auto it = alloc.find({col, row}); it != alloc.end() && it->second > 0)
        out += QString(" (its %1 points come back)").arg(it->second);
    if (placingInverse_) {   // reflected half a turn about the page's centre, replacing what is there
        out += "<br><br>Reflects, row by row:";
        const auto target = inverseTargetArea({col, row});
        for (int r = 0; r < kRows; ++r) {
            QStringList cells;
            for (int c = 0; c < kCols; ++c)
                if (std::find(target.begin(), target.end(), tob::Cell{c, r}) != target.end())
                    cells << label(nodeAt(*board, kCols - 1 - c, kRows - 1 - r));
            if (!cells.isEmpty()) out += QString("<br>Row %1: %2").arg(r + 1).arg(cells.join(" | ").toHtmlEscaped());
        }
        out += "<br><br>Installing resets this page (all its points come back).";
    } else if (item.contains("area")) {
        out += "<br><br>Effect Area " + qs(item.value("area", "")).toHtmlEscaped() + " covers:";
        for (const auto& [c, r] : tob::prismAreaCells({col, row}, item.value("area", "")))
            if (std::pair{c, r} != std::pair{col, row}) {
                const nlohmann::json* n = shownNode(*board, p, c, r);
                if (!n) continue;
                const auto it = alloc.find({c, r});
                out += QString("<br>%1 %2").arg(it != alloc.end() && it->second > 0 ? "●" : "○", label(n).toHtmlEscaped());
            }
        if (item.contains("slot2")) out += "<br><br>Allocated (●) talents there gain: " + qs(item.value("slot2", "")).toHtmlEscaped();
    }
    return out;
}

bool TalentEditor::installPrism(int page, int index, int col, int row) { return install(page, false, index, col, row); }
bool TalentEditor::installInverse(int page, int index, int col, int row) { return install(page, true, index, col, row); }
bool TalentEditor::removePrism(int page) { return takeOff(page, false); }
bool TalentEditor::removeInverse(int page) { return takeOff(page, true); }

// Points taking an Inverse Image off gives back: its slot's and the reflected area's, whose talents change under
// them (owner; installing one resets the whole page instead).
static void refundInverseArea(nlohmann::json& page, tob::Cell slot) {
    const auto target = inverseTargetArea(slot);
    nlohmann::json& nodes = page["nodes"];
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                               [&](const nlohmann::json& n) {
                                   const tob::Cell cell{n[0].get<int>(), n[1].get<int>()};
                                   return cell == slot || std::find(target.begin(), target.end(), cell) != target.end();
                               }),
                nodes.end());
}

bool TalentEditor::install(int page, bool inverse, int index, int col, int row) {
    const nlohmann::json* board = build_ ? boardData(panel(page).value("board", "")) : nullptr;
    const char* key = inverse ? "inverse" : "prism";
    if (!board || !shownNode(*board, panel(page), col, row) || index < 0 ||
        index >= static_cast<int>((*build_)[inventory_key(inverse)].size()))
        return false;
    if ((inverse ? prismSlot(panel(page)) : inverseSlot(panel(page))) == std::pair{col, row}) {
        refuse({QString("the %1 is in that slot").arg(inverse ? "Ethereal Prism" : "Inverse Image")});
        return false;
    }
    nlohmann::json after = *build_;
    nlohmann::json item = after[inventory_key(inverse)][index];
    item["slot"] = {col, row};
    after[inventory_key(inverse)].erase(after[inventory_key(inverse)].begin() + index);
    nlohmann::json& p = after["talents"][page];
    p[key] = item;
    // A replacement core talent takes the place of the page's chosen one (its only option now).
    if (const std::string core = replacementCore(p); !core.empty() && !p.value("core", nlohmann::json::array()).empty())
        p["core"] = {core};
    // The talent it replaces no longer takes points; a core talent the page then lacks the points for goes too. An
    // Inverse Image resets the whole page, as in game (owner), since its reflection breaks so many requirements.
    if (inverse) p["nodes"] = nlohmann::json::array();
    nlohmann::json& nodes = p["nodes"];
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](const nlohmann::json& n) { return n[0] == col && n[1] == row; }),
                nodes.end());
    const QStringList dropped = dropUnreachableCores(p, *board);
    const QStringList broken = newProblems(after);
    if (!broken.isEmpty()) {
        refuse(broken);
        return false;
    }
    *build_ = std::move(after);
    stopPlacing();
    notice_->setText(inverse ? QString("Inverse Image installed on Talent Page %1; the page was reset.").arg(page + 1)
                             : QString("%1 installed on Talent Page %2.").arg(prismName(item)).arg(page + 1) +
                                   (dropped.isEmpty() ? QString() : " Core talent removed: " + dropped.join(", ")));
    notice_->setVisible(true);
    refreshRow(page);
    refreshWarnings();
    emit changed();
    return true;
}

bool TalentEditor::takeOff(int page, bool inverse) {
    const char* key = inverse ? "inverse" : "prism";
    if (!build_ || !panel(page).contains(key)) return false;
    nlohmann::json after = *build_;
    nlohmann::json item = after["talents"][page][key];
    const auto slot = (inverse ? tob::inverseSlot(after["talents"][page]) : tob::prismSlot(after["talents"][page]));
    if (inverse && slot) refundInverseArea(after["talents"][page], *slot);
    // Its replacement core talent goes with it; the page's own options come back to be picked again.
    if (const std::string core = replacementCore(after["talents"][page]);
        !core.empty() && after["talents"][page].value("core", nlohmann::json::array()) == nlohmann::json{core})
        after["talents"][page]["core"] = nlohmann::json::array();
    item.erase("slot");
    after["talents"][page].erase(key);
    if (!after[inventory_key(inverse)].is_array()) after[inventory_key(inverse)] = nlohmann::json::array();
    after[inventory_key(inverse)].push_back(item);
    if (const nlohmann::json* board = boardData(after["talents"][page].value("board", "")))
        dropUnreachableCores(after["talents"][page], *board);
    // The talent comes back empty, so whatever it leads to must not need it yet (the game refuses too).
    const QStringList broken = newProblems(after);
    if (!broken.isEmpty()) {
        refuse(QStringList{QString("You can't remove the %1 until you've fully allocated the prerequisite Talent Nodes")
                               .arg(inverse ? "Inverse Image" : "Prism")} +
               broken);
        return false;
    }
    *build_ = std::move(after);
    refuse({});
    refreshRow(page);
    refreshWarnings();
    emit changed();
    return true;
}

void TalentEditor::slotMenu(int page, bool inverse) {
    QMenu menu(this);
    QAction* edit = menu.addAction("Edit affixes...");
    QAction* off = menu.addAction(QString("Remove (back to the %1 inventory)").arg(inverse ? "Inverse Image" : "prism"));
    QAction* picked = menu.exec(QCursor::pos());
    if (picked == off) takeOff(page, inverse);
    if (picked != edit) return;
    if (inverse) {
        InverseDialog dialog(panel(page)["inverse"], this);
        if (dialog.exec() != QDialog::Accepted) return;
        panel(page)["inverse"] = dialog.inverse();
    } else {
        PrismDialog dialog(prisms_, panel(page)["prism"], this);
        if (dialog.exec() != QDialog::Accepted) return;
        panel(page)["prism"] = dialog.prism();
    }
    refreshRow(page);
    refreshWarnings();
    emit changed();
}

int TalentEditor::availablePoints(int level) { return pointsAtLevel(level); }
