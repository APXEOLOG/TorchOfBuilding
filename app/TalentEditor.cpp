#include "TalentEditor.h"
#include "GameImages.h"
#include "GearView.h"
#include "Effects.h"
#include "HoverStyle.h"
#include "Searchable.h"

#include "PrismDialog.h"
#include "SlateEditor.h"

#include "tob/Talents.h"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHash>
#include <QIcon>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QPainterPath>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTextDocumentFragment>
#include <QTimer>
#include <QElapsedTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <cmath>
#include <numbers>
#include <map>
#include <set>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

// --- The hover card, as the game's talent cards (owner, 2026-11-08) -------------------------------------------
// A dark card: the talent's kind in tan with its points ("3/3") on the right, a thin rule with a diamond, then its
// lines at the allocated points and, below "Next level", at one more point (the game shows a line times its points:
// Goddess of Hunting's +3% Attack and Cast Speed reads +9% at 3/3). The app's own notes (reflection, prism area,
// DPS change) follow in small grey text; prerequisites are left out (owner, 2026-11-08: the board shows them). Prisms, Inverse Images, core talents and the placement preview use
// the same card, made from their tooltip text.
struct TalentCard {
    struct Block {
        QString label;   // "Next level", or empty
        QStringList lines;
        QStringList prism;   // what an Ethereal Prism's area adds, after the lines in the game's blue-violet
    };
    QString title, counter;
    QPixmap picture;   // top right, as a core talent's card in game
    int pictureSize = 56;
    std::vector<Block> blocks;
    QStringList notes;   // rich text, each its own paragraph
};

// The card from a tooltip's text: "<b>Title</b><br>line<br>line<br><br>note<br>note": the first paragraph's lines are
// the card's lines, the later paragraphs its notes.
TalentCard cardFromTip(const QString& tip) {
    TalentCard card;
    const QStringList paragraphs = tip.split("<br><br>");
    QStringList first = paragraphs.value(0).split("<br>");
    if (!first.isEmpty() && first.front().startsWith("<b>")) card.title = QTextDocumentFragment::fromHtml(first.takeFirst()).toPlainText();
    TalentCard::Block block;
    for (const QString& l : first)
        if (!l.trimmed().isEmpty()) block.lines << QTextDocumentFragment::fromHtml(l).toPlainText();
    if (!block.lines.isEmpty()) card.blocks.push_back(block);
    for (qsizetype i = 1; i < paragraphs.size(); ++i)
        if (!paragraphs[i].trimmed().isEmpty()) card.notes << paragraphs[i];
    return card;
}

// The thin rule under the title, with a small diamond at its left end.
class CardRule : public QWidget {
public:
    CardRule() { setFixedHeight(7); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const double y = height() / 2.0;
        QLinearGradient fade(0, 0, width(), 0);
        fade.setColorAt(0, QColor(150, 150, 156, 170));
        fade.setColorAt(1, QColor(150, 150, 156, 30));
        p.setPen(QPen(QBrush(fade), 1));
        p.drawLine(QPointF(5, y), QPointF(width(), y));
        QPolygonF diamond{{0.5, y}, {3, y - 2.5}, {5.5, y}, {3, y + 2.5}};
        p.setPen(QPen(QColor(190, 190, 196), 1));
        p.setBrush(QColor(30, 31, 35));
        p.drawPolygon(diamond);
    }
};

class TalentCardWindow : public QFrame {
public:
    static TalentCardWindow* instance() {
        static TalentCardWindow* card = new TalentCardWindow;
        return card;
    }

    void showAt(const TalentCard& card, const QPoint& global) {
        // Built aside, then swapped in and painted at once: a click recalculates DPS right after, and Qt would
        // otherwise show the new lines (and paint the card) only once that is done, leaving it blank meanwhile.
        auto* fresh = new QWidget;
        fresh->setAttribute(Qt::WA_TranslucentBackground);
        auto* v = new QVBoxLayout(fresh);
        v->setContentsMargins(16, 10, 16, 12);
        v->setSpacing(4);
        // As wide as the longest line wants (up to 340), so short cards stay small.
        QFont body = font();
        body.setPixelSize(14);
        QFont head = body;
        head.setPixelSize(16);
        int want = QFontMetrics(head).horizontalAdvance(card.title + "    " + card.counter);
        for (const auto& b : card.blocks)
            for (const QStringList* list : {&b.lines, &b.prism})
                for (const QString& l : *list) want = std::max(want, QFontMetrics(body).horizontalAdvance(l));
        const int inner = std::clamp(want + 4, 190, 340);
        setFixedWidth(inner + 32);
        auto label = [&](const QString& text, const QString& style, int px, Qt::TextFormat format = Qt::PlainText) {
            auto* l = new QLabel(text);
            l->setTextFormat(format);
            l->setWordWrap(true);
            l->setStyleSheet(style + QString(" font-size: %1px; background: transparent;").arg(px));
            return l;
        };
        auto* top = new QHBoxLayout;
        top->setSpacing(12);
        top->addWidget(label(card.title, "color: #c9a57c;", 16), 1, Qt::AlignVCenter);
        if (!card.counter.isEmpty()) {
            QLabel* counter = label(card.counter, "color: #f2f2f2;", 16);
            counter->setWordWrap(false);
            top->addWidget(counter, 0, Qt::AlignTop);
        }
        if (!card.picture.isNull()) {
            auto* picture = new QLabel;
            picture->setStyleSheet("background: transparent;");
            picture->setPixmap(card.picture.scaled(card.pictureSize, card.pictureSize, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            top->addWidget(picture, 0, Qt::AlignTop);
        }
        v->addLayout(top);
        v->addWidget(new CardRule);
        for (std::size_t i = 0; i < card.blocks.size(); ++i) {
            if (i > 0) v->addSpacing(4);
            if (!card.blocks[i].label.isEmpty()) v->addWidget(label(card.blocks[i].label, "color: #8c8d92;", 13));
            for (const QString& l : card.blocks[i].lines) v->addWidget(label(l, "color: #ececec;", 14));
            for (const QString& l : card.blocks[i].prism) v->addWidget(label(l, "color: #9ea8f4;", 14));
        }
        if (!card.notes.isEmpty()) {
            v->addSpacing(2);
            v->addWidget(new CardRule);
            for (const QString& n : card.notes) v->addWidget(label(n, "color: #9a9ba0;", 11, Qt::RichText));
        }
        setUpdatesEnabled(false);
        delete content_;
        content_ = fresh;
        layout()->addWidget(content_);
        content_->show();
        layout()->activate();
        // The height its wrapped lines take at this width (a wrapped label's own size hint guesses a narrower one).
        const int h = heightForWidth(width());
        resize(width(), h > 0 ? h : sizeHint().height());
        // Below and right of the pointer, kept on its screen.
        QRect at(global + QPoint(18, 18), size());
        if (const QScreen* screen = QGuiApplication::screenAt(global)) {
            const QRect area = screen->availableGeometry();
            if (at.right() > area.right()) at.moveRight(global.x() - 12);
            if (at.bottom() > area.bottom()) at.moveBottom(global.y() - 12);
            at.moveLeft(std::max(at.left(), area.left()));
            at.moveTop(std::max(at.top(), area.top()));
        }
        move(at.topLeft());
        setUpdatesEnabled(true);
        show();
        raise();
        repaint();
    }

private:
    TalentCardWindow()
        : QFrame(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput) {
        setObjectName("talentCard");
        setAttribute(Qt::WA_ShowWithoutActivating);
        roundHoverCard(this);
        setStyleSheet("#talentCard { border-radius: 6px; border: 1px solid #44454b; background: qlineargradient(x1:0, y1:0, x2:0, "
                      "y2:1, stop:0 #232428, stop:1 #1c1d21); }");
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
    }

    QWidget* content_ = nullptr;
};

void hideTalentCard() { TalentCardWindow::instance()->hide(); }

constexpr int kCols = 7;
constexpr int kRows = 5;
constexpr int kPageLevel[4] = {1, 26, 50, 70};   // character level each Talent Page opens at (owner)
constexpr int kDefaultLevel = 100;
constexpr int kMaxPoints = 115;
constexpr int kExtraPoints = 16;
// The board's proportions, as in game (owner, 2026-11-08: ours were too big). A talent's disc is kDisc of its button
// (the rest is room for the hover halo); the game's columns are 2.77 discs apart and its rows 1.23, and the ruler runs
// 1.17 discs above the first row. In buttons: the gaps between them, the ruler's height over the first row's centre,
// and the space above the grid for it.
constexpr double kDisc = 0.8;
constexpr double kGapX = 2.77 * kDisc - 1, kGapY = std::max(0.0, 1.23 * kDisc - 1) + 0.02, kRuler = 1.17 * kDisc;
constexpr double kTop = 1.25;   // with a strip between the header and the ruler for the warnings box
// Dark glass, as the game's Reselect and Reset buttons.
const char* const kGlassButton = "QPushButton { color: #eef0f4; font-size: 15px; border: 1px solid rgba(255,255,255,80); border-radius: 2px;"
                                 " padding: 6px 30px; background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 rgba(96,98,106,215),"
                                 " stop:0.55 rgba(52,54,60,215), stop:1 rgba(30,31,36,215)); } QPushButton:hover { border-color: "
                                 "rgba(255,255,255,170); } QPushButton:pressed { background: rgba(20,21,24,230); } QPushButton:disabled {"
                                 " color: rgba(238,240,244,90); border-color: rgba(255,255,255,30); }";   // Treasure Troves, Path of Progression and the like: always counted (owner)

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

// A page's god: a profession's, or the page itself.
std::string godOf(const std::string& slug) {
    for (const auto& [g, list] : professions())
        if (std::ranges::find(list, slug) != list.end()) return g;
    return slug;
}

// A page's colour, as in game: a profession takes its god's. Might is brownish gold, War red (owner, 2026-11-08).
QColor godColour(const std::string& slug) {
    const std::string god = godOf(slug);
    static const std::map<std::string, QColor> k = {
        {"God_of_Might", QColor(200, 152, 82)},        {"Goddess_of_Hunting", QColor(86, 180, 96)},
        {"Goddess_of_Knowledge", QColor(110, 140, 255)}, {"God_of_War", QColor(214, 72, 58)},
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

// One talent, drawn round as in game (owner, 2026-11-08): white once allocated, grey when it can take points, dark
// when locked, with no ring for its type (the game tells Micro, Medium and Legendary Medium apart by the picture
// only), its points in a badge, and under the pointer a soft white halo with a small pointer on its left. The disc
// fills kDisc of the button, leaving room for the halo. The button's text is the talent's first line.
class TalentNode : public QToolButton {
public:
    TalentCard card;   // its hover card; empty title: made from the tooltip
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
        const double r = std::min(width(), height()) / 2.0 * kDisc;
        const QPointF c(width() / 2.0, height() / 2.0);
        if (underMouse() && isEnabled()) {   // the hover halo, as in game
            QRadialGradient halo(c, r * 1.22);
            halo.setColorAt(0.78, QColor(255, 255, 255, 150));
            halo.setColorAt(1.0, QColor(255, 255, 255, 0));
            g.setPen(Qt::NoPen);
            g.setBrush(halo);
            g.drawEllipse(c, r * 1.22, r * 1.22);
            const double t = std::max(4.0, r * 0.16);   // the pointer on the left
            const QPointF tip(c.x() - r * 1.02, c.y());
            g.setBrush(QColor(255, 255, 255, 235));
            g.drawPolygon(QPolygonF{tip, tip + QPointF(-t * 1.3, -t * 0.8), tip + QPointF(-t * 1.3, t * 0.8)});
        }
        // An installed prism or Inverse Image shows its own framed orb, as in game, in place of a disc.
        if ((look == Look::Prism || look == Look::Inverse) && !icon.isNull()) {
            g.setRenderHint(QPainter::SmoothPixmapTransform);
            const double s = 2 * r * 1.12;
            g.drawPixmap(QRectF(c.x() - s / 2, c.y() - s / 2, s, s), icon, QRectF(icon.rect()));
            return;
        }
        // As in game: a white disc with a black picture once allocated, grey with a light picture while it can
        // take points, dark with a dim picture while locked.
        QColor top, bottom, ink;
        switch (look) {
        case Look::Allocated: top = QColor(255, 255, 255), bottom = QColor(200, 202, 208), ink = QColor(14, 15, 18); break;
        case Look::Open: top = QColor(168, 170, 176), bottom = QColor(72, 74, 80), ink = QColor(236, 237, 240); break;
        case Look::Locked: top = QColor(66, 67, 72), bottom = QColor(24, 25, 28), ink = QColor(118, 120, 126); break;
        case Look::Prism:
            top = legendaryPrism ? QColor(250, 215, 120) : QColor(205, 160, 245);
            bottom = legendaryPrism ? QColor(130, 85, 20) : QColor(90, 50, 140);
            ink = QColor(255, 255, 255);
            break;
        case Look::Inverse: top = QColor(240, 120, 110), bottom = QColor(120, 25, 30), ink = QColor(255, 255, 255); break;
        case Look::Empty: top = QColor(50, 52, 58), bottom = QColor(30, 32, 36), ink = QColor(140, 140, 140); break;
        }
        // A thin edge a shade off the disc, the same for every type.
        QColor ring = look == Look::Allocated ? QColor(232, 233, 236) : look == Look::Open ? QColor(150, 152, 158) : QColor(58, 59, 64);
        if (look == Look::Inverse) ring = QColor(230, 70, 70);   // red as in game, like its area frames
        if (look == Look::Prism) ring = legendaryPrism ? QColor(240, 190, 70) : QColor(190, 130, 250);
        QRadialGradient fill(c - QPointF(r / 3, r / 3), r * 1.5);
        fill.setColorAt(0, top);
        fill.setColorAt(1, bottom);
        g.setBrush(fill);
        g.setPen(QPen(ring, std::max(1.0, r * 0.03), reflected || look == Look::Empty ? Qt::DotLine : Qt::SolidLine));
        g.drawEllipse(c, r, r);
        g.save();
        QPainterPath clip;
        clip.addEllipse(c, r * 0.97, r * 0.97);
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
            const double s = r * 1.86;   // as in game, the picture fills nearly the whole disc
            const bool tint = look == Look::Allocated || look == Look::Open || look == Look::Locked;
            g.drawPixmap(QRectF(c.x() - s / 2, c.y() - s / 2, s, s), tint ? tinted(icon, ink) : icon, QRectF(icon.rect()));
            if (text().contains(QChar(0x25C6))) {
                g.setPen(QColor(255, 200, 60));
                g.drawText(QRectF(c.x() - r, c.y() - r * 0.95, 2 * r, r * 0.6), Qt::AlignHCenter | Qt::AlignTop, QString(QChar(0x25C6)));
            }
        }
        g.restore();
        if (look == Look::Locked || look == Look::Open || look == Look::Allocated) {
            const double br = std::max(7.0, r * 0.27);
            const QPointF at = c + QPointF(r * 0.74, r * 0.74);
            g.setBrush(QColor(10, 11, 14));
            g.setPen(QPen(QColor(150, 152, 158), 1));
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

// The grid's background, as in game (owner, 2026-11-08): the points ruler over the columns (0, 3, ... 18), lit up
// to the furthest column the page's points reach, its number boxes grey (light once reached, the furthest white and
// glowing) with a glowing line down that column; and a thin line from each prerequisite to the talent it unlocks, in
// the page's colour once the prerequisite is fully allocated, black before. The talents are children, drawn on top.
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
    int rulerY = 30;              // where the ruler runs (set with the talents' size)

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        auto* grid = static_cast<QGridLayout*>(layout());
        const int y = rulerY;
        const double n = 96 * scale;   // the talents' size
        std::vector<int> xs;
        for (int c = 0; c < kCols; ++c) xs.push_back(grid->cellRect(0, c).center().x());
        const int furthest = std::max(0, reached - 1);
        const QColor lit = mix(accent, Qt::white, 0.55);
        if (xs.front() < xs.back()) {
            painter.setPen(QPen(QColor(10, 11, 14, 220), std::max(1.5, 0.03 * n)));
            painter.drawLine(xs.front(), y, xs.back(), y);
            if (furthest > 0) {
                QLinearGradient line(xs.front(), 0, xs[furthest], 0);   // white, warming to the page's colour
                line.setColorAt(0, QColor(236, 237, 240));
                line.setColorAt(1, lit);
                painter.setPen(QPen(QBrush(line), std::max(1.5, 0.035 * n)));
                painter.drawLine(xs.front(), y, xs[furthest], y);
                // A faint thin line down the furthest column, always to the last row (owner, 2026-11-08).
                const int bottom = grid->cellRect(kRows - 1, furthest).center().y();
                QColor faint = lit;
                faint.setAlpha(95);
                painter.setPen(QPen(faint, std::max(1.0, 0.016 * n), Qt::SolidLine, Qt::FlatCap));
                painter.drawLine(xs[furthest], y, xs[furthest], bottom);
            }
            QFont f = font();
            f.setPixelSize(std::max(10, int(0.2 * n)));
            f.setBold(true);
            painter.setFont(f);
            const double side = std::max(18.0, 0.3 * n);
            for (int c = 0; c < kCols; ++c) {
                const QRectF box(xs[c] - side / 2, y - side / 2, side, side);
                if (c == furthest) {   // the furthest: white, glowing
                    QRadialGradient glow(box.center(), side * 1.1);
                    glow.setColorAt(0.4, QColor(255, 255, 255, 140));
                    glow.setColorAt(1, QColor(255, 255, 255, 0));
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(glow);
                    painter.drawEllipse(box.center(), side * 1.1, side * 1.1);
                }
                QLinearGradient bevel(box.topLeft(), box.bottomLeft());
                if (c == furthest) bevel.setColorAt(0, QColor(255, 255, 255)), bevel.setColorAt(1, QColor(226, 227, 232));
                else if (c < reached) bevel.setColorAt(0, QColor(214, 215, 220)), bevel.setColorAt(1, QColor(150, 152, 158));
                else bevel.setColorAt(0, QColor(52, 54, 60)), bevel.setColorAt(1, QColor(20, 21, 24));
                painter.setPen(QPen(c < reached ? QColor(250, 250, 252, 200) : QColor(96, 98, 104), 1));
                painter.setBrush(bevel);
                painter.drawRoundedRect(box, 2, 2);
                painter.setPen(c < reached ? QColor(20, 22, 28) : QColor(226, 228, 232));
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
        // As in game, a met link is a thin line in the page's colour, the others thin and black.
        for (const Link& l : links) {
            if (!l.from->isVisible() || !l.to->isVisible()) continue;
            const QRect a = l.from->geometry(), b = l.to->geometry();
            painter.setPen(QPen(l.met ? lit : QColor(8, 9, 11), std::max(1.5, 0.04 * n)));
            painter.drawLine(a.center(), b.center());
        }
    }
};

// One talent page's widgets (header and board); the screen behind it draws its art.
class TalentPage : public QWidget {
public:
    LinkCanvas* canvas = nullptr;
    QWidget* firstCore = nullptr;
    std::string slug;
    QColor accent = QColor(140, 140, 150);
};

// Floating shards over the Talents screen, as in game (owner's clip, 2026-11-08): a few small, sharp triangular
// slivers in a vivid shade of the page's colour (about 5 at a time, about 20 px long on a 1080p screen) drifting slowly
// across the whole screen, mostly from lower left to upper right, spinning and flipping as they go, in front of the
// talents, fading in and out over a few seconds. A see-through layer that repaints only its shards' spots, about 30
// times a second, and only while the screen shows a page, its window is not minimised and Settings > "Talent page
// effects" is on.
class SparkLayer : public QWidget {
public:
    std::function<QColor()> colour;   // the shown page's colour; invalid on the selection page
    static constexpr int kSparks = 6;

    explicit SparkLayer(QWidget* parent) : QWidget(parent) {
        setObjectName("talentSparks");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        clock_.start();
        timer_ = new QTimer(this);
        timer_->setInterval(33);
        connect(timer_, &QTimer::timeout, this, [this] { step(); });
        timer_->start();
    }

    // One frame (the timer's).
    void step() {
        const QColor c = colour ? colour() : QColor();
        const bool run = effects::talentPage() && parentWidget() && parentWidget()->isVisible() && !window()->isMinimized() &&
                         c.isValid() && width() > 0;
        QRegion dirty;
        for (const Shard& s : shards_) dirty += s.drawn;
        if (!run) {
            shards_.clear();
            setProperty("sparks", 0);
            last_ = -1;
            if (!dirty.isEmpty()) update(dirty);
            return;
        }
        // A vivid, light shade of the page's hue, as the game's shards.
        const int hue = c.hsvHue() < 0 ? 0 : c.hsvHue();
        fill_ = mix(QColor::fromHsv(hue, std::min(255, std::max(150, int(c.hsvSaturation() * 1.4))), 255), Qt::white, 0.18);
        const double now = clock_.elapsed() / 1000.0;
        const double dt = last_ < 0 ? 0.0 : std::min(0.1, now - last_);
        last_ = now;
        const double scale = std::max(0.6, height() / 1000.0);   // the game's sizes and speeds are for a 1080p screen
        std::erase_if(shards_, [&](const Shard& s) { return now - s.born > s.life; });
        auto* random = QRandomGenerator::global();
        // Spread out in time: a new shard now and then until there are enough.
        if (int(shards_.size()) < kSparks && now >= nextBirth_) {
            Shard s;
            s.x = width() * (0.03 + 0.94 * random->generateDouble());
            s.y = height() * (0.25 + 0.75 * random->generateDouble());
            const double heading = (-35 + 50 * (random->generateDouble() - 0.5)) * std::numbers::pi / 180;   // up and right
            const double speed = (28 + 26 * random->generateDouble()) * scale;
            s.vx = speed * std::cos(heading);
            s.vy = speed * std::sin(heading);
            s.angle = 360 * random->generateDouble();
            s.spin = (60 + 120 * random->generateDouble()) * (random->bounded(2) ? 1 : -1);
            s.flip = 6.283 * random->generateDouble();
            s.flipSpeed = 1.5 + 2.5 * random->generateDouble();
            s.length = (16 + 8 * random->generateDouble()) * scale;
            s.width = s.length * (0.32 + 0.14 * random->generateDouble());
            s.born = now;
            s.life = 3 + 3 * random->generateDouble();
            shards_.push_back(s);
            nextBirth_ = now + 0.3 + 0.9 * random->generateDouble();
        }
        for (Shard& s : shards_) {
            s.x += s.vx * dt;
            s.y += s.vy * dt;
            s.angle += s.spin * dt;
            const int reach = int(std::ceil(s.length * 0.6)) + 3;
            s.drawn = QRect(int(s.x) - reach, int(s.y) - reach, 2 * reach, 2 * reach);
            const double age = now - s.born, left = s.life - age;
            s.alpha = std::clamp(std::min(age / 0.6, left / 0.8), 0.0, 1.0);
            s.squash = 0.25 + 0.75 * std::abs(std::cos(s.flip + now * s.flipSpeed));   // turning over in the air
            dirty += s.drawn;
        }
        setProperty("sparks", int(shards_.size()));   // for checks
        if (!dirty.isEmpty()) update(dirty);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (shards_.empty()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor glow = fill_;
        glow.setAlpha(70);
        for (const Shard& s : shards_) {
            if (s.alpha <= 0) continue;
            p.save();
            p.translate(s.x, s.y);
            p.rotate(s.angle);
            p.scale(1.0, s.squash);
            p.setOpacity(s.alpha);
            // A sliver: a long thin triangle, its point ahead.
            const double l = s.length, w = s.width;
            const QPolygonF shard{{l * 0.55, 0}, {-l * 0.45, -w / 2}, {-l * 0.3, w / 2}};
            p.setPen(QPen(glow, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));   // a faint glow round its edge
            p.setBrush(fill_);
            p.drawPolygon(shard);
            p.restore();
        }
    }

private:
    struct Shard {
        double x = 0, y = 0, vx = 0, vy = 0, angle = 0, spin = 0, flip = 0, flipSpeed = 0, squash = 1;
        double length = 0, width = 0, born = 0, life = 0, alpha = 0;
        QRect drawn;
    };

    std::vector<Shard> shards_;
    QColor fill_;
    QTimer* timer_ = nullptr;
    QElapsedTimer clock_;
    double last_ = -1, nextBirth_ = 0;
};

// The Talents screen's background, as in game (owner, 2026-11-08): behind the page list and the shown page, its god's
// splash art (a profession shows its god's) lined up with the board's grid as the game places it, fading into the
// page's colour at its edges, and the page's emblem faint behind its core talents; the panel selection page's deep
// blue. It also holds the warnings box, which floats at the top over the board so that warnings coming and going never
// move the board.
class TalentScreen : public QWidget {
public:
    std::function<TalentPage*()> current;   // the page shown; null on the selection page
    QFrame* messages = nullptr;
    SparkLayer* sparks = nullptr;   // over everything but the warnings box

    void placeMessages() {
        if (!messages || messages->isHidden()) return;
        TalentPage* page = current ? current() : nullptr;
        // At the top of the screen, centred over the board, as the game shows its notices (owner, 2026-11-08).
        int width = 460, centre = this->width() / 2;
        if (page && page->canvas && page->canvas->layout()) {
            auto* grid = static_cast<QGridLayout*>(page->canvas->layout());
            const QPoint at = page->canvas->mapTo(this, grid->cellRect(0, 3).center());
            const int dx = grid->cellRect(0, 1).center().x() - grid->cellRect(0, 0).center().x();
            width = std::clamp(int(dx * 3.2), 300, 560);
            centre = at.x();
        }
        messages->setFixedWidth(width);
        const int height = messages->hasHeightForWidth() ? messages->heightForWidth(width) : messages->sizeHint().height();
        messages->setFixedHeight(height);
        messages->move(std::clamp(centre - width / 2, 4, std::max(4, this->width() - width - 4)), 10);
        messages->raise();
    }

protected:
    void resizeEvent(QResizeEvent*) override {
        if (sparks) {
            sparks->setGeometry(rect());
            sparks->raise();
        }
        placeMessages();
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        TalentPage* page = current ? current() : nullptr;
        if (!page) {   // the selection page: deep blue, lighter at the bottom
            QLinearGradient blue(0, 0, 0, height());
            blue.setColorAt(0, QColor(22, 27, 38));
            blue.setColorAt(0.6, QColor(24, 44, 70));
            blue.setColorAt(1, QColor(34, 86, 140));
            p.fillRect(rect(), blue);
            return;
        }
        const TalentArt& art = talentArt(godOf(page->slug));
        // The page's colour behind everything: the art's own corners when there is art, so its edges blend in. Worked
        // out once per page: each repaint (the sparks' too) would otherwise copy the whole picture.
        if (cornersFor_ != page->slug) {
            cornersFor_ = page->slug;
            topLeft_ = QColor(21, 23, 29);
            bottomRight_ = page->accent.darker(330);
            if (!art.picture.isNull()) {
                const QImage small = art.picture.toImage().scaled(8, 8, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                topLeft_ = small.pixelColor(0, 0);
                bottomRight_ = small.pixelColor(7, 7);
            }
        }
        const QColor topLeft = topLeft_, bottomRight = bottomRight_;
        QLinearGradient base(0, 0, width(), height());
        base.setColorAt(0, topLeft);
        base.setColorAt(0.55, mix(topLeft, bottomRight, 0.35));
        base.setColorAt(1, bottomRight);
        p.fillRect(rect(), base);
        if (!art.picture.isNull() && page->canvas && page->canvas->layout()) {
            auto* grid = static_cast<QGridLayout*>(page->canvas->layout());
            const QPointF c0 = page->canvas->mapTo(this, grid->cellRect(0, 0).center());
            const double dx = grid->cellRect(0, 1).center().x() - grid->cellRect(0, 0).center().x();
            if (dx > 0) {
                const double s = dx / art.dx;
                const QRect target(int(c0.x() - art.x0 * s), int(c0.y() - art.y0 * s), int(art.picture.width() * s),
                                   int(art.picture.height() * s));
                const std::string key = godOf(page->slug);
                if (scaled_.size() != target.size() || scaledFor_ != key) {
                    scaled_ = faded(art.picture, target.size());
                    scaledFor_ = key;
                }
                p.drawPixmap(target.topLeft(), scaled_);
            }
        }
        // The page's emblem, faint, behind and left of its first core talent.
        if (page->firstCore && page->firstCore->isVisible()) {
            const QRect core(page->firstCore->mapTo(this, QPoint(0, 0)), page->firstCore->size());
            const int side = int(core.height() * 1.05);
            if (emblemFor_ != page->slug || emblemSide_ != side) {   // scaled once per page and size
                emblemFor_ = page->slug;
                emblemSide_ = side;
                const QPixmap emblem = boardImage(page->slug);
                emblem_ = emblem.isNull() ? QPixmap() : emblem.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
            if (!emblem_.isNull()) {
                p.setOpacity(0.2);
                p.drawPixmap(core.center().x() - side / 2 - core.width() / 2, core.center().y() - side / 2, emblem_);
                p.setOpacity(1);
            }
        }
    }

private:
    // The art at this size, fading out over its left third and its other edges.
    static QPixmap faded(const QPixmap& picture, const QSize& size) {
        QPixmap out(size);
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawPixmap(out.rect(), picture);
        p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        QLinearGradient across(0, 0, size.width(), 0);
        across.setColorAt(0, QColor(0, 0, 0, 0));
        across.setColorAt(0.3, QColor(0, 0, 0, 255));
        across.setColorAt(0.97, QColor(0, 0, 0, 255));
        across.setColorAt(1, QColor(0, 0, 0, 0));
        p.fillRect(out.rect(), across);
        QLinearGradient down(0, 0, 0, size.height());
        down.setColorAt(0, QColor(0, 0, 0, 0));
        down.setColorAt(0.04, QColor(0, 0, 0, 255));
        down.setColorAt(0.96, QColor(0, 0, 0, 255));
        down.setColorAt(1, QColor(0, 0, 0, 0));
        p.fillRect(out.rect(), down);
        // And towards the top-left corner, over the header: every page covers the art there, so it is only filled in.
        QLinearGradient corner(0, 0, size.width() * 0.66, size.height() * 0.52);
        corner.setColorAt(0.5, QColor(0, 0, 0, 0));
        corner.setColorAt(1, QColor(0, 0, 0, 255));
        p.fillRect(out.rect(), corner);
        return out;
    }

    QPixmap scaled_;
    std::string scaledFor_;
    std::string cornersFor_, emblemFor_;
    int emblemSide_ = 0;
    QColor topLeft_, bottomRight_;
    QPixmap emblem_;
};

// One god's banner on the panel selection page, as in game: a column in the god's colour ending in a point, its round
// portrait at the top, its name, and below them the pages a click picks (the god itself on the first page, its
// professions after). A banner with nothing to pick is dimmed.
class PanelBanner : public QWidget {
public:
    std::string god;
    QColor accent;
    bool active = true;
    std::function<void()> portraitClicked;   // the first page: the portrait picks the god

    explicit PanelBanner(int width) { setFixedWidth(width); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter g(this);
        g.setRenderHint(QPainter::Antialiasing);
        g.setRenderHint(QPainter::SmoothPixmapTransform);
        g.setOpacity(active ? 1.0 : 0.35);
        const double w = width(), h = height(), r = w * 0.42;
        const double top = r * 0.9;
        QPainterPath column;
        column.moveTo(w * 0.08, top);
        column.lineTo(w * 0.92, top);
        column.lineTo(w * 0.92, h - w * 0.32);
        column.lineTo(w / 2, h - 2);
        column.lineTo(w * 0.08, h - w * 0.32);
        column.closeSubpath();
        QLinearGradient fill(0, top, 0, h);
        QColor a = accent.darker(150), b = accent.darker(420);
        a.setAlpha(230);
        b.setAlpha(150);
        fill.setColorAt(0, a);
        fill.setColorAt(1, b);
        g.setPen(QPen(mix(accent, Qt::black, 0.55), 2));
        g.setBrush(fill);
        g.drawPath(column);
        // The portrait in a ring with four points, as the game frames it.
        const QPointF c(w / 2, r + 4);
        QColor ring = accent;
        g.setPen(Qt::NoPen);
        g.setBrush(ring.darker(120));
        g.drawEllipse(c, r + 4, r + 4);
        for (int k = 0; k < 4; ++k) {
            const double ang = k * std::numbers::pi / 2;
            const QPointF dir(std::sin(ang), -std::cos(ang)), side(std::cos(ang), std::sin(ang));
            g.drawPolygon(QPolygonF{c + dir * (r + 14), c + dir * r + side * 9, c + dir * r - side * 9});
        }
        const QPixmap portrait = godPortrait(god);
        if (!portrait.isNull()) {
            g.drawPixmap(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), portrait, QRectF(portrait.rect()));
        } else {
            g.setBrush(accent.darker(200));
            g.drawEllipse(c, r, r);
        }
    }

    void mousePressEvent(QMouseEvent* e) override {
        const double r = width() * 0.42;
        if (portraitClicked && QLineF(e->position(), QPointF(width() / 2.0, r + 4)).length() <= r + 4) portraitClicked();
    }
};

// The panel selection page, as in game (owner's screenshots, 2026-11-08): the six gods' banners. The first page picks
// a god (its portrait or emblem); the second a profession of the first page's god (the other banners dimmed); the
// third and fourth any profession. Pages used elsewhere are ticked and cannot be picked again. Cancel goes back to a
// page that already has a panel.
class PanelPicker : public QWidget {
public:
    std::function<void(const std::string&)> picked;
    std::function<void()> cancelled;

    void showFor(int row, const nlohmann::json& boards, const QComboBox* allowed, const std::set<std::string>& used,
                 const std::string& current) {
        delete layout();
        // The old banners leave at once (hidden and taken out), deleted later: this can run from one of their buttons.
        for (QWidget* w : findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(10, 24, 10, 16);
        auto* banners = new QHBoxLayout;
        banners->setSpacing(26);
        banners->addStretch(1);
        auto badge = [](const QPixmap& emblem, const QColor& accent, bool tick) {
            QPixmap out(56, 56);
            out.fill(Qt::transparent);
            QPainter g(&out);
            g.setRenderHint(QPainter::Antialiasing);
            g.setRenderHint(QPainter::SmoothPixmapTransform);
            g.setBrush(accent.darker(300));
            g.setPen(QPen(mix(accent, Qt::white, 0.3), 2));
            g.drawEllipse(QRectF(3, 3, 50, 50));
            if (!emblem.isNull()) g.drawPixmap(QRect(10, 10, 36, 36), emblem.scaled(36, 36, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            if (tick) {   // used on another page
                g.setBrush(QColor(30, 31, 35));
                g.setPen(QPen(QColor(230, 230, 232), 1.5));
                g.drawEllipse(QPointF(44, 44), 8, 8);
                g.drawPolyline(QPolygonF{{40, 44}, {43, 47.5}, {48.5, 41}});
            }
            return out;
        };
        cards_.clear();
        hideTalentCard();
        std::vector<PanelBanner*> all;
        static const char* kGodOrder[] = {"God_of_Might", "Goddess_of_Hunting", "Goddess_of_Knowledge", "God_of_War",
                                          "Goddess_of_Deception", "God_of_Machines"};
        for (const char* godName : kGodOrder) {
            const std::string god = godName;
            const QColor accent = godColour(god);
            std::vector<std::string> choices;
            if (row == 0) choices = {god};
            else {
                if (used.contains(god)) choices.push_back(god);   // the first page's god, ticked
                if (professions().contains(god))
                    for (const std::string& p : professions().at(god)) choices.push_back(p);
            }
            auto* banner = new PanelBanner(150);
            banner->god = god;
            banner->accent = accent;
            auto* column = new QVBoxLayout(banner);
            column->setContentsMargins(0, int(150 * 0.42 * 2) + 14, 0, int(150 * 0.32) + 14);
            column->setSpacing(10);
            QString name;
            for (const auto& b : boards)
                if (b.value("slug", "") == god) name = QString::fromStdString(b.value("name", god));
            auto* title = new QLabel(name);
            title->setAlignment(Qt::AlignHCenter);
            title->setWordWrap(true);
            title->setStyleSheet("QLabel { color: #eef0f4; font-size: 15px; background: transparent; }");
            column->addWidget(title);
            bool any = false;
            for (const std::string& slug : choices) {
                const bool usedHere = used.contains(slug);
                const bool can = !usedHere && (allowed->findData(QString::fromStdString(slug)) >= 0 || slug == current);
                const bool show = row != 1 || god == godOf(current.empty() ? std::string() : current) || can || usedHere;
                if (!show) continue;
                any |= can;
                auto* b = new QToolButton;
                b->setObjectName(QString::fromStdString("pick_" + slug));
                b->setIcon(QIcon(badge(boardImage(slug), accent, usedHere)));
                b->setIconSize(QSize(56, 56));
                b->setAutoRaise(true);
                b->setEnabled(can);
                b->setCursor(Qt::PointingHandCursor);
                QString boardName = QString::fromStdString(slug);
                for (const auto& bd : boards)
                    if (bd.value("slug", "") == slug) boardName = QString::fromStdString(bd.value("name", slug));
                // Its hover: the panel's name and emblem, what kind of panel it is and its core talents.
                TalentCard card;
                card.title = boardName;
                card.picture = boardImage(slug);
                card.pictureSize = 72;
                TalentCard::Block kind;
                kind.lines << (slug == god ? QString("Base Talent Panel") : "Advanced Talent Panel of " + name);
                card.blocks.push_back(kind);
                if (const nlohmann::json* bd = findBoard(boards, slug); bd && bd->contains("core_talents")) {
                    TalentCard::Block cores;
                    cores.label = "Core Talents";
                    for (const auto& c : (*bd)["core_talents"]) cores.lines << QString::fromStdString(c.value("name", ""));
                    if (!cores.lines.isEmpty()) card.blocks.push_back(cores);
                }
                if (usedHere) card.notes << "On another Talent Page";
                else if (!can) card.notes << "Not available on this Talent Page";
                cards_[b] = card;
                b->installEventFilter(this);
                b->setStyleSheet("QToolButton { border: none; background: transparent; } QToolButton:hover { background: "
                                 "rgba(255,255,255,40); border-radius: 28px; }");
                connect(b, &QToolButton::clicked, this, [this, slug] {
                    if (picked) picked(slug);
                });
                column->addWidget(b, 0, Qt::AlignHCenter);
            }
            column->addStretch(1);   // a shorter banner's emblems stay under its name
            banner->active = any;
            if (row == 0 && any)
                banner->portraitClicked = [this, god] {
                    if (picked) picked(god);
                };
            if (!any) title->setStyleSheet("QLabel { color: rgba(238,240,244,110); font-size: 15px; background: transparent; }");
            all.push_back(banner);
            banners->addWidget(banner, 0, Qt::AlignVCenter);
        }
        // Every banner as tall as the tallest one's content needs (as in game, not the page's height), and the row of
        // them centred on the page.
        // Room for five emblems (a god and its four professions) on every page's selection, so the base panel's
        // banners, with one emblem each, are as long as the others (owner, 2026-11-08).
        int tallest = 0;
        for (PanelBanner* banner : all) {
            const auto buttons = banner->findChildren<QToolButton*>();
            const int step = (buttons.isEmpty() ? 56 : buttons.front()->sizeHint().height()) + banner->layout()->spacing();
            tallest = std::max(tallest, banner->layout()->sizeHint().height() + std::max(0, 5 - int(buttons.size())) * step);
        }
        for (PanelBanner* banner : all) banner->setFixedHeight(tallest);
        banners->addStretch(1);
        v->addStretch(1);
        v->addLayout(banners);
        v->addStretch(1);
        auto* foot = new QHBoxLayout;
        foot->addStretch(1);
        auto* caption = new QLabel(row == 0 ? "Select a Base Talent Panel" : row == 1 ? "Select an Advanced Talent Panel" : "Select any Talent Panel");
        caption->setStyleSheet("QLabel { color: #d8dce4; font-size: 16px; padding: 6px 60px; background: qlineargradient(x1:0, y1:0, "
                               "x2:1, y2:0, stop:0 rgba(10,14,22,0), stop:0.2 rgba(10,14,22,170), stop:0.8 rgba(10,14,22,170), "
                               "stop:1 rgba(10,14,22,0)); }");
        foot->addWidget(caption);
        if (!current.empty()) {
            auto* cancel = new QPushButton("Cancel");
            cancel->setObjectName("pickCancel");
            cancel->setStyleSheet(kGlassButton);
            connect(cancel, &QPushButton::clicked, this, [this] {
                if (cancelled) cancelled();
            });
            foot->addSpacing(16);
            foot->addWidget(cancel);
        }
        foot->addStretch(1);
        v->addLayout(foot);
    }

protected:
    void hideEvent(QHideEvent*) override { hideTalentCard(); }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (auto it = cards_.find(watched); it != cards_.end()) {
            if (event->type() == QEvent::Enter) TalentCardWindow::instance()->showAt(it->second, QCursor::pos());
            else if (event->type() == QEvent::Leave || event->type() == QEvent::Hide || event->type() == QEvent::MouseButtonPress)
                hideTalentCard();
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    std::map<QObject*, TalentCard> cards_;   // each emblem's hover
};

// A core talent slot, as in game (owner, 2026-11-08): a round frame with four points, glowing in the page's colour,
// the chosen core talent's picture inside (or the page's points over what it needs, "0/12"), and the points it needs
// in a small round badge at its lower left. Its text (the name, for checks) is not drawn.
class CoreOrb : public QPushButton {
public:
    QColor accent = QColor(140, 140, 150);
    QPixmap picture;
    int need = 24, points = 0;

    CoreOrb() { setAttribute(Qt::WA_Hover); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter g(this);
        g.setRenderHint(QPainter::Antialiasing);
        g.setRenderHint(QPainter::SmoothPixmapTransform);
        const QPointF c(width() / 2.0, height() / 2.0);
        const double r = std::min(width(), height()) / 2.0 * 0.72;
        const bool chosen = !picture.isNull();
        // The frame: a circle with four short points (top, right, bottom, left).
        QPainterPath frame;
        frame.addEllipse(c, r, r);
        const double t = r * 0.28;
        for (int k = 0; k < 4; ++k) {
            const double a = k * std::numbers::pi / 2;
            const QPointF dir(std::sin(a), -std::cos(a)), side(std::cos(a), std::sin(a));
            QPainterPath tip;
            tip.addPolygon(QPolygonF{c + dir * (r + t), c + dir * (r * 0.8) + side * t, c + dir * (r * 0.8) - side * t});
            frame = frame.united(tip);
        }
        if (chosen || underMouse()) {   // the glow in the page's colour
            QColor glow = accent;
            glow.setAlpha(chosen ? 150 : 80);
            g.setPen(QPen(glow, r * 0.16));
            g.setBrush(Qt::NoBrush);
            g.drawPath(frame);
        }
        g.setPen(QPen(chosen ? mix(accent, Qt::white, 0.6) : QColor(150, 152, 158), std::max(1.5, r * 0.04)));
        g.setBrush(QColor(22, 23, 27));
        g.drawPath(frame);
        if (chosen) {
            g.save();
            QPainterPath inside;
            inside.addEllipse(c, r * 0.94, r * 0.94);
            g.setClipPath(inside);
            const double side = r * 2;
            g.drawPixmap(QRectF(c.x() - side / 2, c.y() - side / 2, side, side), picture, QRectF(picture.rect()));
            g.restore();
        } else {
            QFont f = font();
            f.setPixelSize(std::max(11, int(r * 0.36)));
            g.setFont(f);
            g.setPen(QColor(232, 233, 236));
            g.drawText(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), Qt::AlignCenter,
                       isEnabled() ? QString("%1/%2").arg(std::min(points, need)).arg(need) : QString("Core"));
        }
        // The badge with the points it needs, at the lower left.
        const double br = std::max(9.0, r * 0.3);
        const QPointF at = c + QPointF(-r * 0.78, r * 0.78);
        g.setPen(QPen(QColor(170, 172, 178), 1));
        g.setBrush(QColor(28, 29, 33));
        g.drawEllipse(at, br, br);
        QFont b = font();
        b.setPixelSize(int(br * 1.15));
        g.setFont(b);
        g.setPen(QColor(236, 237, 240));
        g.drawText(QRectF(at.x() - br, at.y() - br, 2 * br, 2 * br), Qt::AlignCenter, QString::number(need));
    }
};

// The core talent choice as in game: one card per core talent of the tier, with its lines and Select (green
// and "Selected" for the chosen one; locked until the page has its points).
class CoreDialog : public QDialog {
public:
    // dpsLine: the card's DPS line (rich text) for a core talent, or empty.
    CoreDialog(const std::vector<const nlohmann::json*>& options, const QString& current, int pagePoints, const QColor& accent,
               const std::string& board, const std::function<QString(const QString&)>& dpsLine, QWidget* parent)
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
            if (const QString dps = dpsLine ? dpsLine(name) : QString(); !dps.isEmpty()) {
                auto* change = new QLabel(dps);
                change->setObjectName("coreDps");
                change->setTextFormat(Qt::RichText);
                change->setWordWrap(true);
                change->setStyleSheet("QLabel { color: #9a9ba0; font-size: 13px; margin-top: 6px; }");
                v->addWidget(change);
            }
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
    // One screen, as in game: the page list on the left, centred, and the chosen page beside it, over the page's art.
    screen_ = new TalentScreen;
    screen_->current = [this]() -> TalentPage* {
        const int i = pages_ ? pages_->currentIndex() : -1;
        return i >= 0 && i < 4 ? static_cast<TalentPage*>(rows_[i].box) : nullptr;
    };
    auto* body = new QHBoxLayout(screen_);
    body->setContentsMargins(18, 0, 0, 0);
    auto* list = new QVBoxLayout;
    list->setSpacing(8);
    list->addStretch(2);
    pages_ = new QStackedWidget;
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(pages_);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setStyleSheet("QScrollArea { background: transparent; }");
    pages_->setAutoFillBackground(false);
    scroll_ = scroll;
    scroll->viewport()->installEventFilter(this);   // the board follows the space it is given
    // The warnings box: floats at the top over the board (TalentScreen places it), so warnings never move the board.
    auto* messages = new QFrame(screen_);
    messages->setObjectName("talentMessages");
    messages->setStyleSheet("#talentMessages { background: rgba(14,15,19,228); border: 1px solid rgba(224,160,48,170); border-radius: 6px; }");
    auto* messageLayout = new QVBoxLayout(messages);
    messageLayout->setContentsMargins(12, 8, 12, 8);
    messageLayout->setSpacing(4);
    warnings_ = new QLabel;
    warnings_->setWordWrap(true);
    warnings_->setStyleSheet("QLabel { color: #f07070; font-size: 13px; background: transparent; }");
    messageLayout->addWidget(warnings_);
    notice_ = new QLabel;
    notice_->setWordWrap(true);
    notice_->setStyleSheet("QLabel { color: #f0b040; font-size: 13px; background: transparent; }");
    notice_->setVisible(false);
    updateMessages();
    messageLayout->addWidget(notice_);
    cancelPlace_ = new QPushButton("Cancel placing");
    cancelPlace_->setStyleSheet(kGlassButton);
    cancelPlace_->setVisible(false);
    updateMessages();
    connect(cancelPlace_, &QPushButton::clicked, this, [this] { stopPlacing(); });
    messageLayout->addWidget(cancelPlace_, 0, Qt::AlignRight);
    messages->hide();
    screen_->messages = messages;
    screen_->sparks = new SparkLayer(screen_);
    screen_->sparks->colour = [this]() -> QColor {
        TalentPage* page = screen_->current ? screen_->current() : nullptr;
        return page && !page->slug.empty() ? page->accent : QColor();
    };
    picker_ = new PanelPicker;
    picker_->picked = [this](const std::string& slug) {
        const int r = pickerRow_;
        if (r < 0) return;
        if (slug != panel(r).value("board", "")) {
            const int i = rows_[r].board->findData(QString::fromStdString(slug));
            if (i >= 0) rows_[r].board->setCurrentIndex(i);   // as choosing it from the list: a fresh page
        }
        pickerRow_ = -1;
        if (!panel(r).value("board", "").empty()) showPage(r);
    };
    picker_->cancelled = [this] {
        const int r = pickerRow_;
        pickerRow_ = -1;
        if (r >= 0) showPage(r);
    };
    for (int r = 0; r < 4; ++r) {
        Row& row = rows_[r];
        row.tab = new QPushButton;
        row.tab->setCheckable(true);
        row.tab->setAutoExclusive(true);
        row.tab->setFixedSize(300, 78);
        auto* tabGlow = new QGraphicsDropShadowEffect(row.tab);   // the chosen page's white glow (as in game)
        tabGlow->setColor(QColor(255, 255, 255, 200));
        tabGlow->setBlurRadius(18);
        tabGlow->setOffset(0, 0);
        tabGlow->setEnabled(false);
        row.tab->setGraphicsEffect(tabGlow);
        connect(row.tab, &QPushButton::toggled, tabGlow, &QGraphicsEffect::setEnabled);
        list->addWidget(row.tab);
        connect(row.tab, &QPushButton::clicked, this, [this, r] {
            // An empty page opens the panel selection page, as in game.
            if (build_ && panel(r).value("board", "").empty() && build_->value("character_level", kDefaultLevel) >= kPageLevel[r])
                showSelection(r);
            else
                showPage(r);
        });

        auto* page = new TalentPage;
        row.box = page;
        row.box->setObjectName("talentPage");
        auto* v = new QVBoxLayout(row.box);
        v->setContentsMargins(18, 14, 18, 14);
        auto* top = new QHBoxLayout;
        top->setSpacing(14);
        for (int k = 0; k < 2; ++k) {
            row.core[k] = new CoreOrb;
            row.core[k]->setObjectName(QString("core%1_%2").arg(r).arg(k));
            row.core[k]->setFixedSize(150, 150);
            row.core[k]->setCursor(Qt::PointingHandCursor);
            row.core[k]->installEventFilter(this);   // its hover card
            top->addWidget(row.core[k]);
            row.core[k]->setVisible(r == 0 || k == 0);   // two core talents on the main god, one elsewhere
            connect(row.core[k], &QPushButton::clicked, this, [this, r, k] { pickCore(r, k); });
        }
        auto* middle = new QVBoxLayout;
        row.points = new QLabel;
        row.points->setStyleSheet("QLabel { color: #e6e8ec; font-size: 17px; background: transparent; }");
        middle->addWidget(row.points);
        // Reselect (the panel selection page) and Reset (every point off), as in game. The page's panel list stays
        // as a hidden list: what the selection page offers, and how a pick is applied.
        auto* pick = new QHBoxLayout;
        pick->setSpacing(14);
        row.reselect = new QPushButton("Reselect");
        row.reset = new QPushButton("Reset");
        row.reselect->setObjectName(QString("reselect%1").arg(r));
        row.reset->setObjectName(QString("reset%1").arg(r));
        for (QPushButton* b : {row.reselect, row.reset}) {
            b->setStyleSheet(kGlassButton);
            b->setMinimumWidth(150);
            pick->addWidget(b);
        }
        pick->addStretch(1);
        connect(row.reselect, &QPushButton::clicked, this, [this, r] { showSelection(r); });
        connect(row.reset, &QPushButton::clicked, this, [this, r] { resetPage(r); });
        row.board = new QComboBox(row.box);
        row.board->setObjectName(QString("panel%1").arg(r));
        row.board->hide();
        middle->addLayout(pick);
        top->addLayout(middle, 1);
        auto* install = new QVBoxLayout;
        row.prism = new QPushButton("Install Prism");
        row.inverse = new QPushButton("Inverse Image");
        for (QPushButton* b : {row.prism, row.inverse}) {
            b->setMinimumSize(170, 34);
            // As in game: a pale button with a thin light edge (Install Prism), dark glass when it cannot be used.
            b->setStyleSheet("QPushButton { color: #15171c; font-size: 14px; border: 1px solid rgba(255,255,255,170); border-radius: 2px;"
                             " padding: 4px 14px; background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #f2f3f5, stop:0.6 #d4d6db,"
                             " stop:1 #aeb1b8); } QPushButton:hover { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #ffffff,"
                             " stop:1 #cfd2d8); border-color: #ffffff; } QPushButton:pressed { background: #a4a8b2; }"
                             " QPushButton:disabled { color: #8a8d94; border-color: rgba(255,255,255,40); background: qlineargradient("
                             "x1:0, y1:0, x2:1, y2:1, stop:0 rgba(70,72,78,200), stop:1 rgba(34,35,39,200)); }");
            install->addWidget(b);
        }
        top->addLayout(install);
        row.prism->setEnabled(r > 0);     // profession pages only (owner)
        row.inverse->setEnabled(r > 0);
        connect(row.prism, &QPushButton::clicked, this, [this, r] { editPrism(r, false); });
        connect(row.inverse, &QPushButton::clicked, this, [this, r] { editPrism(r, true); });
        v->addLayout(top);
        row.canvas = new LinkCanvas;
        page->canvas = row.canvas;
        page->firstCore = row.core[0];
        row.grid = new QGridLayout(row.canvas);
        row.grid->setContentsMargins(16, int(kTop * 96), 16, 12);   // the ruler above the columns
        row.grid->setHorizontalSpacing(int(kGapX * 96));
        row.grid->setVerticalSpacing(int(kGapY * 96));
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
    list->addStretch(3);
    pages_->addWidget(picker_);   // index 4
    body->addLayout(list);
    body->addWidget(scroll, 1);
    outer->addWidget(screen_, 1);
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
    screen_->update();
    updateMessages();
}

void TalentEditor::showSelection(int row) {
    if (!build_) return;
    std::set<std::string> used;
    for (int o = 0; o < 4; ++o)
        if (o != row && !panel(o).value("board", "").empty()) used.insert(panel(o).value("board", ""));
    pickerRow_ = row;
    rows_[row].tab->setChecked(true);
    picker_->showFor(row, boards_, rows_[row].board, used, panel(row).value("board", ""));
    pages_->setCurrentWidget(picker_);
    screen_->update();
    updateMessages();
}

void TalentEditor::resetPage(int row) {
    if (!build_ || panel(row).value("board", "").empty()) return;
    panel(row)["nodes"] = nlohmann::json::array();
    panel(row)["core"] = nlohmann::json::array();   // a core talent needs the page's points
    refreshRow(row);
    refreshWarnings();
    emit changed();
}

void TalentEditor::updateMessages() {
    if (!screen_ || !screen_->messages) return;
    const bool any = !warnings_->isHidden() || !notice_->isHidden() || !cancelPlace_->isHidden();
    screen_->messages->setVisible(any);
    screen_->placeMessages();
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
    // The shown page, when empty and open, is its panel selection (a new build opens on "Select a Base Talent
    // Panel", owner 2026-11-09), as clicking its tab shows it; one that has a panel now shows it.
    int row = 0;
    for (int r = 0; r < 4; ++r)
        if (rows_[r].tab->isChecked()) row = r;
    if (panel(row).value("board", "").empty() && build_->value("character_level", kDefaultLevel) >= kPageLevel[row])
        showSelection(row);
    else if (pickerRow_ >= 0) {
        pickerRow_ = -1;
        showPage(row);
    }
}

nlohmann::json& TalentEditor::panel(int row) { return (*build_)["talents"][row]; }

const nlohmann::json* TalentEditor::boardData(const std::string& slug) const { return findBoard(boards_, slug); }

// Thea's Prophecy of Revelation swaps the 4th page's Legendary Medium talents for their alternates where they have one
// (owner, 2026-11-10; load/Talents.cpp): that page shows its board with them in place.
const nlohmann::json* TalentEditor::pageBoard(int page) const {
    if (!build_) return nullptr;
    const nlohmann::json* board = boardData((*build_)["talents"][page].value("board", ""));
    if (!board || page != 3) return board;
    bool revelation = false;
    for (const auto& n : build_->value("traits", nlohmann::json::object()).value("nodes", nlohmann::json::array()))
        revelation = revelation || n.value("name", "") == "Prophecy of Revelation";
    if (!revelation) return board;
    revelationBoard_ = *board;
    for (auto& n : revelationBoard_["nodes"])
        if (n.contains("prophecy_mods")) n["mods"] = n["prophecy_mods"];
    return &revelationBoard_;
}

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
    updateMessages();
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
        updateMessages();
    }
    refreshRow(row);
    refreshWarnings();
    rows_[row].canvas->repaint();   // the new points show now, not after the DPS recalculation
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
constexpr int kMinNode = 40, kMaxNode = 200;
void TalentEditor::fitBoard() {
    if (!scroll_) return;
    // The space without scroll bars, so a scroll bar coming or going cannot feed back into the size.
    const QSize space = scroll_->maximumViewportSize();
    auto apply = [this](int n) {
        nodeSize_ = n;
        const double s = n / 96.0;
        for (Row& row : rows_) {
            row.grid->setContentsMargins(16, int(kTop * n), 16, 12);
            row.grid->setHorizontalSpacing(int(kGapX * n));
            row.grid->setVerticalSpacing(int(kGapY * n));
            for (auto& column : row.nodes)
                for (TalentNode* b : column) b->setFixedSize(n, n);
            row.canvas->scale = s;
            row.canvas->rulerY = int(kTop * n + n / 2.0 - kRuler * n);
            // Core talents about 1.45 times a talent's disc, as in game, with room on their left for the emblem.
            const int core = std::max(64, int(1.4 * n));
            for (QPushButton* c : row.core) c->setFixedSize(core, core);
            if (auto* head = static_cast<QBoxLayout*>(row.box->layout())->itemAt(0)->layout())
                head->setContentsMargins(int(core * 0.55), 0, 0, 0);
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
    // A first guess from the proportions (width 7n + 6 gaps, height 5n + the gaps and the ruler above, plus the
    // header), then the real layout decides: smaller until it fits, larger while it still does.
    int header = 0;
    for (const Row& row : rows_)
        header = std::max(header, row.box->layout()->itemAt(0)->sizeHint().height());
    const double byWidth = (space.width() - 36 - 32) / (7 + 6 * kGapX);
    const double byHeight = (space.height() - 28 - header - 24) / (5 + 4 * kGapY + kTop);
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
    // The page a little below the top, as in game: part of the height left over goes above the header.
    for (Row& row : rows_) {
        auto* page = static_cast<QBoxLayout*>(row.box->layout());
        page->setContentsMargins(18, 14, 18, 14);
        row.grid->invalidate();
        const int used = page->itemAt(0)->sizeHint().height() + page->spacing() + row.grid->sizeHint().height() + 28;
        page->setContentsMargins(18, 14 + std::max(0, int((space.height() - used) * 0.42)), 18, 14);
    }
    // Hidden pages never act on a layout request, so they would keep their old (larger) size and the stack the
    // scroll area holds would ask for it.
    for (Row& row : rows_) {
        row.grid->activate();
        row.box->layout()->invalidate();
        row.box->layout()->activate();
    }
    pages_->updateGeometry();
    if (screen_) {
        screen_->update();
        updateMessages();
    }
}

bool TalentEditor::eventFilter(QObject* watched, QEvent* event) {
    if (scroll_ && watched == scroll_->viewport() && event->type() == QEvent::Resize) fitBoard();
    // Show the talent's details at once and keep them while the pointer is over it (Qt's own tooltip
    // would wait, then hide on the next mouse move).
    auto* b = qobject_cast<QAbstractButton*>(watched);
    if (b && placingPage_ >= 0 && b->property("page").isValid() && b->property("page").toInt() == placingPage_) {   // where it would go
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
            TalentCardWindow::instance()->showAt(cardFromTip(placementPreview(placingPage_, at.first, at.second)), QCursor::pos());
            return false;
        }
        if (event->type() == QEvent::Leave) {
            canvas->preview.clear();
            canvas->update();
            hideTalentCard();
        }
        if (event->type() == QEvent::ToolTip) return true;
    }
    if (b && !b->toolTip().isEmpty()) {
        if (event->type() == QEvent::Enter || event->type() == QEvent::ToolTip) {
            showCard(b);
            return event->type() == QEvent::ToolTip;   // handled: no second, delayed tooltip
        }
        if (event->type() == QEvent::Leave || event->type() == QEvent::Hide) {
            hideTalentCard();
            if (prismCard_) prismCard_->hide();
        }
    }
    return QWidget::eventFilter(watched, event);
}

namespace {

// "3x4" -> "3x4 Rectangle", as the game names an area.
QString areaName(const std::string& area) { return QString::fromStdString(area.empty() ? "1x1" : area) + " Rectangle"; }

// An installed Ethereal Prism's card, as the game's (owner's screenshots, 2026-11-08) in the Gear tab's card: orange
// for a legendary prism, purple for a rare one; its Effect Area, its Base Affix (red) and its Random Affixes: the
// area's expansion and slots 2 and 3 (a legendary prism rolls 3, a rare one 2), empty ones as "Empty affix".
ItemCard prismItemCard(const nlohmann::json& prism) {
    ItemCard card;
    card.name = prismName(prism);
    const bool legendary = prism.value("rarity", "legendary") != "rare";
    card.rarity = legendary ? "legendary" : "rare";
    card.typeLine = "Prism";
    card.picture = prismImage(prismName(prism).toStdString());
    card.bands = true;
    card.rows.push_back({"Effect Area: " + areaName(prism.value("area", "")), QColor(), false, 0});
    card.headings[1] = "Base Affix";
    for (const QString& line : QString::fromStdString(prism.value("base_text", "")).split(" | "))
        if (!line.trimmed().isEmpty()) card.rows.push_back({line.trimmed(), tierColor(0), false, 1});
    std::vector<std::pair<QString, QColor>> random;
    if (prism.contains("area") && prism.value("area", "") != "1x1")
        random.push_back({"The area of effect expands to " + areaName(prism.value("area", "")), tierColor(2)});
    for (const char* key : {"slot2", "slot3"})
        if (prism.contains(key))
            for (const QString& line : QString::fromStdString(prism.value(key, "")).split(" | "))
                if (!line.trimmed().isEmpty()) random.push_back({line.trimmed(), std::string(key) == "slot3" ? tierColor(1) : tierColor(2)});
    const int most = legendary ? 3 : 2;
    card.headings[2] = QString("Random Affix (%1/%2)").arg(std::min<int>(int(random.size()), most)).arg(most);
    for (const auto& [line, colour] : random) card.rows.push_back({line, colour, false, 2});
    for (int k = int(random.size()); k < most; ++k) {
        ItemCard::Row empty{"Empty affix", tierColor(1), false, 2};
        empty.textColor = QColor("#8a847c");
        card.rows.push_back(empty);
    }
    return card;
}

// An installed Inverse Image's card, as the game's: red, its 3x3 area and its three tempered effects.
ItemCard inverseItemCard(const nlohmann::json& inverse) {
    ItemCard card;
    card.name = "Inverse Image";
    card.rarity = "vorax";
    card.typeLine = "Prism";
    card.picture = prismImage("Inverse Image");
    card.bands = true;
    card.rows.push_back({"Effect Area: 3x3 Rectangle", QColor(), false, 0});
    card.headings[1] = "Fixed Affix";
    auto value = [](double v) { return (v >= 0 ? "+" : "") + QString::number(v, 'g', 6) + "%"; };
    card.rows.push_back({value(inverse.value("micro", -100.0)) + " all reflected Micro Talent Effects", tierColor(1), false, 1});
    card.rows.push_back({value(inverse.value("medium", -100.0)) + " all reflected Medium Talent Effects", tierColor(1), false, 1});
    card.rows.push_back({value(inverse.value("legendary", -100.0)) + " all reflected Legendary Medium Talent Effects", tierColor(0), false, 1});
    return card;
}

}  // namespace

void TalentEditor::showCard(QAbstractButton* b, bool dps) {
    // An installed prism or Inverse Image: the Gear tab's item card (owner, 2026-11-08).
    if (auto* slot = dynamic_cast<TalentNode*>(b); slot && build_ && b->property("page").isValid() &&
                                                 (slot->look == TalentNode::Look::Prism || slot->look == TalentNode::Look::Inverse)) {
        const nlohmann::json& p = panel(b->property("page").toInt());
        const bool prism = slot->look == TalentNode::Look::Prism;
        if (!p.contains(prism ? "prism" : "inverse")) return;
        ItemCard card = prism ? prismItemCard(p["prism"]) : inverseItemCard(p["inverse"]);
        card.notes << (prism ? "Replaces the talent in this slot. Click for its menu." : "Reflects the 3x3 around this slot. Click for its menu.");
        hideTalentCard();
        if (!prismCard_) {
            prismCard_ = new ItemCardPopup(this);
            prismCard_->setObjectName("prismCard");
            // The mouse goes through it, as through the talent card: under the pointer it would take the hover away.
            prismCard_->setWindowFlag(Qt::WindowTransparentForInput);
            prismCard_->setWindowFlag(Qt::WindowDoesNotAcceptFocus);
        }
        prismCard_->showCard(card, QRect(b->mapToGlobal(QPoint(0, 0)), b->size()));
        return;
    }
    if (prismCard_) prismCard_->hide();
    auto* node = dynamic_cast<TalentNode*>(b);
    TalentCard card = node && !node->card.title.isEmpty() ? node->card : cardFromTip(b->toolTip());
    if (card.picture.isNull()) card.picture = b->property("cardPicture").value<QPixmap>();
    // Its DPS lines when worked out; else the card shows now and again with them (owner, 2026-11-11: the hover
    // stuttered while they were worked out).
    if (dps && b->property("page").isValid())
        if (const std::optional<QString> text =
                askNodeDps(b, b->property("page").toInt(), b->property("col").toInt(), b->property("row").toInt());
            text && !text->isEmpty())
            card.notes << *text;
    TalentCardWindow::instance()->showAt(card, QCursor::pos());
}

void TalentEditor::refreshCard() {
    if (!TalentCardWindow::instance()->isVisible()) return;
    // The card lets the mouse through, so the widget under the pointer is the talent itself.
    for (QWidget* w = QApplication::widgetAt(QCursor::pos()); w; w = w->parentWidget())
        if (auto* b = qobject_cast<QAbstractButton*>(w); b && isAncestorOf(b) && !b->toolTip().isEmpty() && placingPage_ < 0) {
            // The page and the card's new lines at once, then its DPS line once worked out.
            if (QWidget* page = b->parentWidget()) page->repaint();
            showCard(b, false);
            showCard(b);
            return;
        }
}

// "Allocating <b>one</b> point: +1.10% DPS<br>Allocating <b>all</b> points: +3.40% DPS" / "Unallocating <b>one</b>
// point: ...": the DPS change of one more or one fewer point, and of filling or emptying the talent.
// A what-if: it ignores whether the talent can be reached yet.
QString TalentEditor::nodeDpsText(int page, int col, int row) const {
    const NodeDpsAsk ask = nodeDpsAsk(page, col, row);
    std::vector<double> dps;
    for (const nlohmann::json& b : ask.builds) dps.push_back(dpsOf_(b));
    return formatNodeDps(ask, dps);
}

// The builds those lines compare, worked out on the main thread: the build itself first, then one per line.
TalentEditor::NodeDpsAsk TalentEditor::nodeDpsAsk(int page, int col, int row) const {
    NodeDpsAsk ask;
    if (!dpsOf_ || !build_ || !build_->contains("talents") || page >= static_cast<int>((*build_)["talents"].size())) return ask;
    const nlohmann::json& p = (*build_)["talents"][page];
    const nlohmann::json* board = boardData(p.value("board", ""));
    const nlohmann::json* node = board ? shownNode(*board, p, col, row) : nullptr;
    if (!node || prismSlot(p) == std::pair{col, row} || inverseSlot(p) == std::pair{col, row}) return ask;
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
        return after;
    };
    // One point either way, and all of them (to full or empty) when that is more than one point; each on its own
    // line, "one" and "all" in bold (owner, 2026-11-08).
    auto add = [&](const QString& label, int points) {
        ask.labels << label;
        ask.builds.push_back(withPoints(points));
    };
    ask.builds.push_back(*build_);
    if (current < max) {
        add("Allocating <b>one</b> point: %1 DPS", current + 1);
        if (max - current > 1) add("Allocating <b>all</b> points: %1 DPS", max);
    }
    if (current > 0) {
        add("Unallocating <b>one</b> point: %1 DPS", current - 1);
        if (current > 1) add("Unallocating <b>all</b> points: %1 DPS", 0);
    }
    if (ask.labels.isEmpty()) ask.builds.clear();
    return ask;
}

QString TalentEditor::formatNodeDps(const NodeDpsAsk& ask, const std::vector<double>& dps) {
    if (dps.size() != ask.builds.size() || dps.empty() || !(dps[0] > 0.0)) return {};
    const double base = dps[0];
    QStringList parts;
    for (int i = 0; i < ask.labels.size(); ++i) {
        const double c = dps[static_cast<std::size_t>(i) + 1] / base - 1.0;
        const QString text = (c >= 0 ? "+" : "") + QString::number(c * 100.0, 'f', 2) + "%";
        const QString color = c > 1e-9 ? "#3aa655" : c < -1e-9 ? "#e05555" : "";
        parts << ask.labels[i].arg(color.isEmpty() ? text : "<span style='color:" + color + "'>" + text + "</span>");
    }
    return parts.join("<br>");
}

std::optional<QString> TalentEditor::askNodeDps(QAbstractButton* b, int page, int col, int row) {
    if (!dpsOf_ || !build_) return QString();
    const std::size_t hash = std::hash<std::string>{}(build_->dump());
    if (hash != dpsBuild_) {   // the build changed: earlier lines no longer hold
        dpsLines_.clear();
        dpsBuild_ = hash;
    }
    const DpsKey key{page, col, row};
    dpsHover_ = b;
    if (auto it = dpsLines_.find(key); it != dpsLines_.end()) return it->second;
    if (dpsRunning_) {   // one at a time: the latest hover waits for it
        dpsPending_ = true;
        dpsPendingKey_ = key;
        return std::nullopt;
    }
    NodeDpsAsk ask = nodeDpsAsk(page, col, row);
    if (ask.builds.empty()) return dpsLines_[key] = QString();
    dpsRunning_ = true;
    if (dpsJob_.valid()) dpsJob_.wait();
    dpsJob_ = std::async(std::launch::async, [this, dps = dpsOf_, ask = std::move(ask), key, hash] {
        // The variants side by side (the editors' DPS function is safe on worker threads).
        std::vector<double> out(ask.builds.size());
        std::vector<std::future<void>> jobs;
        for (std::size_t i = 1; i < ask.builds.size(); ++i)
            jobs.push_back(std::async(std::launch::async, [&, i] { out[i] = dps(ask.builds[i]); }));
        out[0] = dps(ask.builds[0]);
        for (auto& j : jobs) j.wait();
        const QString text = formatNodeDps(ask, out);
        // Back on the main thread (dropped if the page is gone; its destructor waits for this job first).
        QMetaObject::invokeMethod(this, [this, key, hash, text] {
            dpsRunning_ = false;
            if (hash == dpsBuild_) dpsLines_[key] = text;
            QAbstractButton* hovered = dpsHover_;
            const bool shown = hovered && TalentCardWindow::instance()->isVisible() && hovered->underMouse();
            if (dpsPending_) {
                dpsPending_ = false;
                if (shown) askNodeDps(hovered, std::get<0>(dpsPendingKey_), std::get<1>(dpsPendingKey_), std::get<2>(dpsPendingKey_));
            }
            if (shown && hovered->property("page").isValid() &&
                DpsKey{hovered->property("page").toInt(), hovered->property("col").toInt(), hovered->property("row").toInt()} == key)
                showCard(hovered);
        }, Qt::QueuedConnection);
    });
    return std::nullopt;
}

void TalentEditor::waitForDps() {
    if (dpsJob_.valid()) dpsJob_.wait();
}

TalentEditor::~TalentEditor() { waitForDps(); }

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

QString TalentEditor::coreDpsText(int page, int tier, const QString& name) const {
    if (!dpsOf_ || !build_ || !build_->contains("talents") || page >= static_cast<int>((*build_)["talents"].size())) return {};
    const nlohmann::json& p = (*build_)["talents"][page];
    const nlohmann::json* board = boardData(p.value("board", ""));
    if (!board) return {};
    const bool chosen = coreIn(*board, p, page, tier) == name;
    // The page's core list with this slot's talent swapped in (or taken out), as setCore writes it.
    nlohmann::json cores = nlohmann::json::array();
    for (int k = 0; k < (page == 0 ? 2 : 1); ++k) {
        const std::string core = k == tier ? (chosen ? std::string() : name.toStdString()) : coreIn(*board, p, page, k).toStdString();
        if (!core.empty()) cores.push_back(core);
    }
    const double base = dpsOf_(*build_);
    if (base <= 0.0) return {};
    nlohmann::json after = *build_;
    after["talents"][page]["core"] = cores;
    const double c = dpsOf_(after) / base - 1.0;
    const QString text = (c >= 0 ? "+" : "") + QString::number(c * 100.0, 'f', 2) + "%";
    const QString colour = c > 1e-9 ? "#3aa655" : c < -1e-9 ? "#e05555" : "";
    return QString(chosen ? "Removing this core talent: %1 DPS" : "Selecting this core talent: %1 DPS")
        .arg(colour.isEmpty() ? text : "<span style='color:" + colour + "'>" + text + "</span>");
}

void TalentEditor::pickCore(int row, int tier) {
    const nlohmann::json* board = build_ ? boardData(panel(row).value("board", "")) : nullptr;
    if (!board) return;
    std::vector<nlohmann::json> storage;
    CoreDialog dialog(coreCards(*board, panel(row), row, tier, storage), coreIn(*board, panel(row), row, tier), panelPoints(row),
                      godColour(panel(row).value("board", "")), panel(row).value("board", ""),
                      [this, row, tier](const QString& name) { return coreDpsText(row, tier, name); }, this);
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
    updateMessages();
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
    // The page's entry as in game: its emblem in a ringed circle, on a gradient from its god's colour to dark; the
    // chosen page has a white edge and glow. An empty page is grey.
    const QPixmap emblem = boardImage(slug);
    QPixmap badge(60, 60);
    badge.fill(Qt::transparent);
    {
        QPainter g(&badge);
        g.setRenderHint(QPainter::Antialiasing);
        g.setRenderHint(QPainter::SmoothPixmapTransform);
        g.setBrush(board ? accent.darker(260) : QColor(40, 42, 48));
        g.setPen(QPen(board ? mix(accent, Qt::white, 0.35) : QColor(110, 112, 118), 2));
        g.drawEllipse(QRectF(2, 2, 56, 56));
        if (!emblem.isNull()) g.drawPixmap(QRect(9, 9, 42, 42), emblem.scaled(42, 42, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    row.tab->setIcon(QIcon(badge));
    row.tab->setIconSize(QSize(60, 60));
    const QColor from = board ? accent.darker(115) : QColor(70, 72, 80), to = board ? accent.darker(420) : QColor(30, 31, 36);
    row.tab->setStyleSheet(QString("QPushButton { text-align: left; padding-left: 8px; color: #f4f4f6; font-size: 16px; border: 1px solid "
                                   "rgba(255,255,255,50); background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2); }"
                                   " QPushButton:hover { border: 1px solid rgba(255,255,255,150); } QPushButton:checked { border: 2px solid "
                                   "#ffffff; }")
                               .arg(from.name(), to.name()));
    auto* page = static_cast<TalentPage*>(row.box);
    page->slug = slug;
    page->accent = accent;
    row.reset->setEnabled(board != nullptr);
    if (screen_) screen_->update();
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
        row.core[k]->setProperty("cardPicture", pic);
        auto* orb = static_cast<CoreOrb*>(row.core[k]);
        orb->accent = accent;
        orb->picture = pic;
        orb->need = need;
        orb->points = panelPoints(r);
        orb->update();
    }
    refreshNodes(r);
}

// The talents of one page: look by allocation and reach, rich tooltip; the ruler and links behind them.
void TalentEditor::refreshNodes(int r) {
    Row& row = rows_[r];
    const nlohmann::json& p = panel(r);
    const nlohmann::json* board = pageBoard(r);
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
            b->card = {};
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
            // The card: its lines at its points, and at one more point below "Next level".
            TalentCard card;
            card.title = qs(n->value("name", ""));
            card.counter = QString("%1/%2").arg(points).arg(max);
            auto linesAt = [&](int k) {
                QStringList out;
                for (const auto& m : n->value("mods", nlohmann::json::array())) out << scaleLine(qs(m.get<std::string>()), effect * k);
                return out;
            };
            if (points > 0) card.blocks.push_back({{}, linesAt(points)});
            if (points < max) card.blocks.push_back({"Next level", linesAt(points + 1)});
            QStringList notes;
            if (requiredPoints(p, *n, c, rr) > 0) {
                tip += QString("<br>Needs %1 points in earlier columns").arg(requiredPoints(p, *n, c, rr));
            }
            if (source) {
                tip += QString("<br><br>Reflected from column %1, row %2 at %3% effect; no prerequisites")
                           .arg(source->first + 1).arg(source->second + 1)
                           .arg((effect - 1.0) * 100.0);
                notes << QString("Reflected from column %1, row %2 at %3% effect; no prerequisites")
                             .arg(source->first + 1).arg(source->second + 1).arg((effect - 1.0) * 100.0);
            }
            // A prism's "All <type> Talent within the area also gain: X" (owner): shown on each talent of that type in
            // its area, per allocated point (an amplified prism's values are already boosted, owner).
            QString gained;
            if (inArea) {
                tip += "<br><br>In the prism's area";
                QString areaNote = "In the prism's area";
                static const QRegularExpression withinArea(R"(^All (Micro|Medium|Legendary Medium) Talent within the area also gain: (.*)$)");
                const auto m = withinArea.match(qs(p["prism"].value("slot2", "")));
                const int kind = !m.hasMatch() ? 0 : m.captured(1) == "Micro" ? 1 : m.captured(1) == "Medium" ? 3 : 4;
                if (kind == tob::talentType(*n)) {
                    const double scale = 1.0;
                    QStringList lines;
                    for (const QString& l : m.captured(2).split(" | ")) lines << scaleLine(l, scale);
                    gained = lines.join(", ");
                    tip += "; per allocated point it also gains:<br>" + lines.join("<br>").toHtmlEscaped();
                    // On the card, as in game: with the talent's own lines, in blue-violet, at the block's points.
                    for (TalentCard::Block& block : card.blocks) {
                        const int at = block.label.isEmpty() ? points : points + 1;
                        for (const QString& l : m.captured(2).split(" | ")) block.prism << scaleLine(l, scale * at);
                    }
                    if (points > 0) {
                        QStringList total;
                        for (const QString& l : m.captured(2).split(" | ")) total << scaleLine(l, scale * points);
                        tip += QString("<br>With %1 point(s): %2").arg(points).arg(total.join(", ").toHtmlEscaped());
                    }
                }
                notes << areaNote;
            }
            for (const auto& link : board->value("links", nlohmann::json::array()))
                if (!noPrerequisites(p, *n, c, rr) && link["to"][0] == c && link["to"][1] == rr &&
                    std::pair{link["from"][0].get<int>(), link["from"][1].get<int>()} != prism &&
                    std::pair{link["from"][0].get<int>(), link["from"][1].get<int>()} != inverse)
                {
                    tip += QString("<br>Needs column %1, row %2 fully allocated")
                               .arg(link["from"][0].get<int>() + 1).arg(link["from"][1].get<int>() + 1);
                }
            if (std::pair{c, rr} == prism) {
                b->look = TalentNode::Look::Prism;
                b->legendaryPrism = p["prism"].value("rarity", "legendary") != "rare";
                b->setText("Prism " + prismName(p["prism"]).remove("Ethereal Prism: ").remove("Ethereal Prism"));
                b->icon = prismImage(prismName(p["prism"]).toStdString());
                QString prismTip = "<b>" + prismName(p["prism"]).toHtmlEscaped() + "</b>";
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
            if (!notes.isEmpty()) card.notes << notes.join("<br>");
            b->card = card;
            b->update();
        }
    refreshCard();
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
    updateMessages();
    cancelPlace_->setVisible(true);
    updateMessages();
}

void TalentEditor::stopPlacing() {
    if (placingPage_ >= 0) {
        rows_[placingPage_].canvas->preview.clear();
        rows_[placingPage_].canvas->update();
    }
    placingPage_ = placingIndex_ = -1;
    cancelPlace_->setVisible(false);
    updateMessages();
    refuse({});
}

// What a prism or Inverse Image placed on (col, row) would replace and reach, for the hover preview.
QString TalentEditor::placementPreview(int page, int col, int row) const {
    const nlohmann::json& p = (*build_)["talents"][page];
    const nlohmann::json* board = pageBoard(page);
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
    updateMessages();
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
