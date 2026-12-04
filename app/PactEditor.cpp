#include "PactEditor.h"
#include "Searchable.h"

#include "CraftDialog.h"
#include "GameImages.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QComboBox>
#include <QCursor>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QGuiApplication>
#include <QPushButton>
#include <QScreen>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <tuple>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

// Undetermined Fate variants: extra Medium and Micro Fate slots (owner).
struct Variant {
    const char* name;
    int medium;
    int micro;
};
constexpr Variant kVariants[] = {{"1 Micro", 0, 1},  {"2 Micro", 0, 2},           {"3 Micro", 0, 3},  {"4 Micro", 0, 4},
                                 {"5 Micro", 0, 5},  {"1 Medium", 1, 0},          {"1 Medium + 1 Micro", 1, 1},
                                 {"2 Medium", 2, 0}, {"3 Medium", 3, 0},          {"1 Medium + 2 Micro", 1, 2}};
// The slot's effect without an Undetermined Fate: one game stat with both lines (owner, 2026-12-03, from tli-dps-calc's
// Pactspirit table, every Pactspirit with the slot: +6% damage and +6% Minion Damage; tlidb's template has both).
const QStringList& defaultUndetermined() {
    static const QStringList lines{"+6% damage", "+6% Minion Damage"};
    return lines;
}

const Variant* variantNamed(const std::string& name) {
    for (const Variant& v : kVariants)
        if (name == v.name) return &v;
    return nullptr;
}

// tlidb joins some node effects with "; ": one line each for the engine.
void addLines(QStringList& out, const nlohmann::json& lines) {
    for (const auto& l : lines)
        for (const QString& part : qs(l.get<std::string>()).split("; "))
            if (!part.trimmed().isEmpty()) out << part.trimmed();
}

const nlohmann::json* fateNamed(const nlohmann::json& fates, const std::string& name) {
    for (const auto& f : fates)
        if (f.value("name", "") == name) return &f;
    return nullptr;
}

// The 9 branch nodes in tlidb order: 6 Micro (inner ring), then 3 Medium (mid ring).
std::vector<const nlohmann::json*> branchNodes(const nlohmann::json& pact) {
    std::vector<const nlohmann::json*> out;
    for (const char* ring : {"Inner ring", "Mid ring"})
        for (const auto& n : pact["nodes"])
            if (n.value("ring", "") == ring) out.push_back(&n);
    return out;
}

// The chain: the branch nodes (tlidb index) in the game's order from the portrait, then the major node (step 9).
constexpr int kPathOrder[9] = {0, 1, 6, 2, 3, 7, 4, 5, 8};
constexpr int kChainSteps = 10;
constexpr int kMajorStep = 9;
int chainStep(int node) { return static_cast<int>(std::find(kPathOrder, kPathOrder + 9, node) - kPathOrder); }
// How many nodes along the chain are active (the first ones; owner, 2026-11-07, from the game's page).
int activeSteps(const nlohmann::json& p) { return std::clamp(p.value("active", kChainSteps), 0, kChainSteps); }
// "alone_step" (the hover's variants only, never in a saved build): one step switched by itself, so a hover can show
// what that node alone gives (owner, 2026-12-02: each node's own DPS, not the chain's).
int aloneStep(const nlohmann::json& p) { return p.value("alone_step", -1); }
bool nodeActive(const nlohmann::json& p, int node) { return (chainStep(node) < activeSteps(p)) != (aloneStep(p) == chainStep(node)); }
// The Undetermined slot hangs off the major node: off with it.
bool majorActive(const nlohmann::json& p) { return kMajorStep < activeSteps(p); }
// The Undetermined Fate's nodes switched off by themselves while the major node is on (owner, 2026-12-02):
// "undetermined_off" holds 0-4 for an extra Fate slot and -1 for the empty slot's own effect (+6% damage). An
// Undetermined Fate itself has no effect of its own (it opens the slots), so only its slots switch.
bool undeterminedOff(const nlohmann::json& p, int node) {
    for (const auto& n : p.value("undetermined_off", nlohmann::json::array()))
        if (n.is_number_integer() && n.get<int>() == node) return true;
    return false;
}
bool undeterminedActive(const nlohmann::json& p, int node) { return majorActive(p) && !undeterminedOff(p, node); }
void switchUndetermined(nlohmann::json& p, int node) {
    nlohmann::json off = nlohmann::json::array();
    for (const auto& n : p.value("undetermined_off", nlohmann::json::array()))
        if (n.is_number_integer() && n.get<int>() != node) off.push_back(n);
    if (!undeterminedOff(p, node)) off.push_back(node);
    if (off.empty()) p.erase("undetermined_off");
    else p["undetermined_off"] = off;
}
// A new Undetermined Fate (or none): its slots start on; the empty slot's switch stays.
void setVariant(nlohmann::json& p, const QString& variant) {
    if (variant.isEmpty()) p.erase("undetermined");
    else p["undetermined"] = {{"variant", variant.toStdString()}, {"slots", nlohmann::json::array()}};
    const bool emptyOff = undeterminedOff(p, -1);
    p.erase("undetermined_off");
    if (emptyOff) p["undetermined_off"] = nlohmann::json::array({-1});
}

// Sums lines that differ only in their numbers ("+12% Attack Damage" twice is "+24% Attack Damage"); a line with no
// number that comes more than once is shown once with its count. "additional" lines are separate multipliers
// (owner, 2026-11-07): they are never summed, only the same line twice shown once with its count.
QStringList consolidated(const QStringList& lines) {
    static const QRegularExpression number(R"(\d+(?:\.\d+)?)");
    QStringList order;
    std::map<QString, std::vector<double>> sums;
    std::map<QString, int> counts;
    for (const QString& l : lines) {
        const bool multiplier = l.contains("additional", Qt::CaseInsensitive);
        QString key = l;
        std::vector<double> values;
        if (!multiplier) {
            key.replace(number, "#");
            for (auto it = number.globalMatch(l); it.hasNext();) values.push_back(it.next().captured(0).toDouble());
        }
        auto found = sums.find(key);
        if (found == sums.end()) {
            order << key;
            sums[key] = values;
        } else if (found->second.size() == values.size()) {
            for (std::size_t k = 0; k < values.size(); ++k) found->second[k] += values[k];
        }
        ++counts[key];
    }
    QStringList out;
    for (const QString& key : order) {
        const auto& values = sums[key];
        if (values.empty()) {
            out << (counts[key] > 1 ? QString("%1  (x%2)").arg(key).arg(counts[key]) : key);
            continue;
        }
        QString line;
        std::size_t k = 0;
        for (const QString& part : key.split('#')) {
            if (k > 0) line += QString::number(std::round(values[k - 1] * 1e4) / 1e4, 'g', 10);
            line += part;
            ++k;
        }
        out << line;
    }
    return out;
}

// A fate's lines with its chosen rolls.
QStringList fateLines(const nlohmann::json& fates, const nlohmann::json& chosen) {
    const nlohmann::json* f = fateNamed(fates, chosen.value("name", ""));
    if (!f) return {};
    RollEditor roll;
    QStringList texts;
    for (const auto& l : (*f)["lines"]) texts << qs(l.get<std::string>());
    std::vector<double> values;
    for (const auto& v : chosen.value("values", nlohmann::json::array())) values.push_back(v.get<double>());
    roll.setText(texts.join(" | "), values);
    QStringList out;
    // A Dual Kismet's "when there are 2 of this Kismet on the same pact page" header is checked by the editor.
    for (const QString& l : roll.resolved().split(" | "))
        if (!l.trimmed().isEmpty() && !l.contains("of this Kismet on the same pact page")) out << l.trimmed();
    return out;
}

// Kismet: Star Trail (tlidb: "+45% for the effects of Micro Fates in the same Pact Branch"): the Micro Fates on its
// Pactspirit's branch nodes and Undetermined slots take every number x (1 + 45%). Several on one branch add, and
// the Undetermined slots are on the branch (owner, 2026-11-01: 3 are x2.35). ASSUMED: not rounded.
const QRegularExpression& microFateBoostPattern() {
    static const QRegularExpression re(R"(^\+?(\d+(?:\.\d+)?)% for the effects of Micro Fates in the same Pact Branch$)");
    return re;
}
QString scaleNumbers(const QString& line, double factor) {
    static const QRegularExpression number(R"(\d+(?:\.\d+)?)");
    QString out;
    qsizetype last = 0;
    auto it = number.globalMatch(line);
    while (it.hasNext()) {
        const auto m = it.next();
        out += line.mid(last, m.capturedStart() - last);
        out += QString::number(std::round(m.captured(0).toDouble() * factor * 1e4) / 1e4, 'g', 10);
        last = m.capturedEnd();
    }
    return out + line.mid(last);
}

// Every fate placed on the page (branch nodes and Undetermined slots), by name.
std::map<std::string, int> fateCounts(const nlohmann::json& build) {
    std::map<std::string, int> counts;
    for (const auto& p : build.value("pactspirits", nlohmann::json::array())) {
        if (p.value("kind", "") != "pact") continue;
        // Fates on deactivated nodes give nothing, so they do not pair a Dual Kismet either. ASSUMED.
        const nlohmann::json fates = p.value("fates", nlohmann::json::object());   // items() needs a living object
        for (const auto& [k, f] : fates.items())
            if (nodeActive(p, std::stoi(k))) ++counts[f.value("name", "")];
        const nlohmann::json openSlots = p.value("undetermined", nlohmann::json::object()).value("slots", nlohmann::json::array());
        for (std::size_t e = 0; e < openSlots.size(); ++e)
            if (openSlots[e].is_object() && undeterminedActive(p, static_cast<int>(e))) ++counts[openSlots[e].value("name", "")];
    }
    return counts;
}

// Fates installed in branch nodes, as the game's Installation Limit counts them: {Micro, Medium}. The extra
// slots an Undetermined Fate opens do not count (owner).
std::pair<int, int> installed(const nlohmann::json& build, const nlohmann::json& fates) {
    int micro = 0, medium = 0;
    for (const auto& p : build.value("pactspirits", nlohmann::json::array())) {
        if (!p.is_object() || p.value("name", "").empty()) continue;
        const nlohmann::json chosen = p.value("fates", nlohmann::json::object());
        for (const auto& [k, f] : chosen.items())
            if (const nlohmann::json* fate = fateNamed(fates, f.value("name", "")))
                (fate->value("slot", "") == "micro" ? micro : medium)++;
    }
    return {micro, medium};
}
constexpr int kMicroLimit = 9, kMediumLimit = 4;

} // namespace

void PactEditor::writeLines(nlohmann::json& build, const nlohmann::json& pacts, const nlohmann::json& fates,
                            std::vector<Groups>* groups) {
    const auto counts = fateCounts(build);
    std::map<std::string, int> seen;
    auto active = [&](const nlohmann::json& chosen) {
        const std::string name = chosen.value("name", "");
        const nlohmann::json* f = fateNamed(fates, name);
        // A Dual Kismet needs a second copy on the page, and a pair gives its effect once (owner): it is written
        // with the second copy of each pair.
        return f && (f->value("kind", "") != "Dual Kismet" ||
                     (counts.count(name) && counts.at(name) >= 2 && ++seen[name] % 2 == 0));
    };
    if (groups) groups->clear();
    for (auto& p : build["pactspirits"]) {
        Groups parts = {{"Major node", {}}, {"Medium nodes", {}}, {"Micro nodes", {}}, {"Undetermined slot", {}}};
        auto& [majorName, major] = parts[0];
        auto& [mediumName, medium] = parts[1];
        auto& [microName, micro] = parts[2];
        auto& [undName, undLines] = parts[3];
        if (p.value("kind", "") != "pact" || !pacts.contains(p.value("name", ""))) {
            if (groups) groups->push_back({});
            continue;
        }
        const auto& pact = pacts[p.value("name", "")];
        // Major node at the Pactspirit's level.
        const std::string level = std::to_string(std::clamp(p.value("level", 6), 1, 6));
        if (majorActive(p) != (aloneStep(p) == kMajorStep)) addLines(major, pact["levels"].value(level, nlohmann::json::array()));
        const auto nodes = branchNodes(pact);
        const auto chosen = p.value("fates", nlohmann::json::object());
        // The Undetermined Fate's slots are part of the branch (owner, 2026-11-01), and off with the major node.
        const auto und = p.value("undetermined", nlohmann::json::object());
        const bool undetermined = majorActive(p) && variantNamed(und.value("variant", "")) != nullptr;
        std::vector<nlohmann::json> branchFates;
        for (const auto& [k, f] : chosen.items())
            if (nodeActive(p, std::stoi(k))) branchFates.push_back(f);
        const nlohmann::json openSlots = und.value("slots", nlohmann::json::array());
        if (undetermined)
            for (std::size_t e = 0; e < openSlots.size(); ++e)
                if (openSlots[e].is_object() && undeterminedActive(p, static_cast<int>(e))) branchFates.push_back(openSlots[e]);
        double microBoost = 0.0;
        for (const auto& f : branchFates)
            for (const QString& l : fateLines(fates, f))
                if (const auto m = microFateBoostPattern().match(l); m.hasMatch()) microBoost += m.captured(1).toDouble();
        auto addFate = [&](const nlohmann::json& f, QStringList& to) {
            if (!active(f)) return;
            const nlohmann::json* fate = fateNamed(fates, f.value("name", ""));
            const bool isMicro = fate && fate->value("slot", "") == "micro";
            for (const QString& l : fateLines(fates, f)) {
                if (microFateBoostPattern().match(l).hasMatch()) continue;   // applied to the Micro Fates
                to << (isMicro && microBoost > 0.0 ? scaleNumbers(l, 1.0 + microBoost / 100.0) : l);
            }
        };
        std::vector<QStringList> nodeLines(nodes.size());   // each once: a Dual Kismet's pair is counted as it is read
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (!nodeActive(p, static_cast<int>(i))) continue;
            const std::string key = std::to_string(i);
            if (chosen.contains(key)) addFate(chosen[key], nodeLines[i]);
            else addLines(nodeLines[i], (*nodes[i])["lines"]);
            (i >= 6 ? medium : micro) << nodeLines[i];
        }
        if (majorActive(p)) {
            if (!undetermined) {
                if (undeterminedActive(p, -1)) undLines << defaultUndetermined();
            } else {
                for (std::size_t e = 0; e < openSlots.size(); ++e)
                    if (openSlots[e].is_object() && undeterminedActive(p, static_cast<int>(e))) addFate(openSlots[e], undLines);
            }
        }
        // The engine's order, as before: major node, the branch in tlidb order, the Undetermined slot.
        QStringList lines = major;
        for (const QStringList& l : nodeLines) lines << l;
        lines << undLines;
        nlohmann::json out = nlohmann::json::array();
        for (const QString& l : lines) out.push_back(l.toStdString());
        p["lines"] = out;
        if (groups) groups->push_back(parts);
    }
}

QStringList PactEditor::problems(const nlohmann::json& build, const nlohmann::json& fates) {
    QStringList out;
    std::map<std::string, int> names;
    for (const auto& p : build.value("pactspirits", nlohmann::json::array()))
        if (p.is_object() && !p.value("name", "").empty()) ++names[p.value("name", "")];
    const auto [micro, medium] = installed(build, fates);
    if (micro > kMicroLimit) out << QString("%1 Micro Destinies installed (%2 allowed)").arg(micro).arg(kMicroLimit);
    if (medium > kMediumLimit) out << QString("%1 Medium Destinies installed (%2 allowed)").arg(medium).arg(kMediumLimit);
    for (const auto& [name, count] : names)
        if (count > 1) out << QString("%1 is equipped %2 times").arg(qs(name)).arg(count);
    for (const auto& [name, count] : fateCounts(build))
        if (const nlohmann::json* f = fateNamed(fates, name); f && f->value("kind", "") == "Dual Kismet" && count < 2)
            out << QString("%1 needs a second copy on the pact page to work").arg(qs(name));
    return out;
}

// The hover card, as the game's tooltips but without their empty space: the name in its rarity's colour with the
// picture beside it, a thin rule, the lines (a Fate's marked with a diamond, as in game), its DPS lines and short
// notes. Themes from the game: original nodes charcoal with a tan name, Magic teal, Rare purple, Legendary orange,
// Ultimate red.
struct PactCard {
    QString title;
    QString subtitle;   // where it is: "Micro 3", "Major node  |  Level 6"
    QString rarity;     // "", "Magic", "Rare", "Legendary", "Ultimate"
    QPixmap picture;
    QStringList lines;
    bool marked = false;   // a Fate's lines, with a diamond before each
    std::vector<std::pair<QString, QColor>> notes;
    std::vector<std::pair<QString, QColor>> dps;   // the hover's DPS lines, once worked out
};

namespace {

// Board geometry, in board units round the page centre (y down), for the top-left Pactspirit; the top-right and
// bottom ones are the same branch turned by 120 and 240 degrees, as in game. The branch runs from the portrait
// through Micro, Micro, Medium three times to the major node; the Undetermined slot sits beside the major node
// and its extra Fate slots run off it into the middle of the branch.
constexpr double kBoardRadius = 950;
const QPointF kPortrait(-125, -95);
const QPointF kMajor(-380, -270);
const QPointF kUndetermined(-440, -135);
const QPointF kNodes[9] = {{-470, 90}, {-645, 140}, {-765, -30}, {-755, -210}, {-545, -570},
                           {-385, -680}, {-815, 190}, {-735, -450}, {-245, -830}};   // tlidb order: Micro 1-6, Medium 1-3
const QPointF kExtras[5] = {{-555, -170}, {-560, -55}, {-665, -15}, {-680, -125}, {-670, -235}};
// The branch line: corners between the nodes, by the node it leads to (-1: the portrait, 9: the major node).
const std::vector<std::pair<int, std::vector<QPointF>>> kCorners = {
    {0, {{-275, -170}, {-305, 50}}}, {2, {{-865, -30}}}, {7, {{-830, -240}}}, {4, {{-610, -620}}},
    {8, {{-440, -770}}},             {9, {{-130, -460}, {-235, -375}}}};

QPointF turned(QPointF p, int pact) {
    const double a = pact * 2.0943951023931953;   // 120 degrees
    return {p.x() * std::cos(a) - p.y() * std::sin(a), p.x() * std::sin(a) + p.y() * std::cos(a)};
}

// Original nodes take their group's colour (each Micro pair and its Medium node), Fates their kind's.
const QColor kGroup[3] = {QColor(196, 106, 43), QColor(142, 63, 192), QColor(178, 58, 58)};
QColor fateColour(const std::string& kind) {
    if (kind == "Micro Fate") return QColor(61, 155, 224);
    if (kind == "Medium Fate") return QColor(224, 176, 64);
    if (kind == "Kismet") return QColor(112, 196, 120);
    if (kind == "Dual Kismet") return QColor(240, 96, 176);
    return QColor(110, 110, 120);
}
const QColor kUndeterminedColour(106, 79, 216);
const QColor kSelected(246, 214, 136);   // gold, as the game marks a chosen node

using Card = PactCard;

struct CardTheme {
    QColor top, bottom, border, title, mark;
};
CardTheme cardTheme(const QString& rarity) {
    if (rarity == "Magic") return {QColor("#1f4a52"), QColor("#14272b"), QColor("#3f8e98"), QColor("#86dce6"), QColor("#4fc3d0")};
    if (rarity == "Rare") return {QColor("#3f2c66"), QColor("#1d1630"), QColor("#7c5cc0"), QColor("#cfb0ff"), QColor("#b07cff")};
    if (rarity == "Legendary") return {QColor("#4d321e"), QColor("#21160e"), QColor("#b87634"), QColor("#ffa252"), QColor("#f0902c")};
    if (rarity == "Ultimate") return {QColor("#561e1e"), QColor("#241010"), QColor("#bb4444"), QColor("#ff7a6e"), QColor("#ff5a4a")};
    return {QColor("#2a2c32"), QColor("#18191d"), QColor("#4a4c55"), QColor("#d6b68a"), QColor("#d6b68a")};
}

class HoverCard : public QWidget {
public:
    static HoverCard& instance() {
        static HoverCard* card = new HoverCard;
        return *card;
    }
    static void showAt(const Card& card, QPoint global) { instance().place(card, global); }
    static void hideCard() { instance().hide(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter g(this);
        g.setRenderHint(QPainter::Antialiasing);
        g.setRenderHint(QPainter::SmoothPixmapTransform);
        const CardTheme t = cardTheme(card_.rarity);
        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QLinearGradient fill(0, 0, width() * 0.35, height());
        fill.setColorAt(0, t.top);
        fill.setColorAt(1, t.bottom);
        g.setPen(QPen(t.border, 1));
        g.setBrush(fill);
        g.drawRoundedRect(box, 6, 6);
        for (const Piece& piece : pieces_) {
            if (piece.rule) {
                QLinearGradient rule(piece.rect.topLeft(), piece.rect.topRight());
                rule.setColorAt(0, t.border);
                rule.setColorAt(1, QColor(t.border.red(), t.border.green(), t.border.blue(), 0));
                g.fillRect(piece.rect, rule);
            } else if (!piece.picture.isNull()) {   // kept to its shape, centred in its square
                const QSizeF size = QSizeF(piece.picture.size()).scaled(piece.rect.size(), Qt::KeepAspectRatio);
                const QRectF at(piece.rect.center() - QPointF(size.width() / 2, size.height() / 2), size);
                g.drawPixmap(at, piece.picture, QRectF(piece.picture.rect()));
            } else {
                g.setFont(piece.font);
                g.setPen(piece.colour);
                g.drawText(piece.rect, Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, piece.text);
            }
        }
    }

private:
    struct Piece {
        QRectF rect;
        QString text;
        QFont font;
        QColor colour;
        QPixmap picture;
        bool rule = false;
    };
    static constexpr int kPad = 10, kIcon = 44, kWidth = 320;

    HoverCard()
        : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput) {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setObjectName("pactCard");
    }

    // Lays the card out for its text (as wide as its longest line, at most kWidth), then shows it beside the cursor.
    void place(const Card& card, QPoint global) {
        card_ = card;
        pieces_.clear();
        const CardTheme t = cardTheme(card.rarity);
        QFont titleFont = font(), subFont = font(), lineFont = font(), noteFont = font(), dpsFont = font();
        titleFont.setPixelSize(16);
        subFont.setPixelSize(11);
        lineFont.setPixelSize(13);
        noteFont.setPixelSize(11);
        noteFont.setItalic(true);
        dpsFont.setPixelSize(12);
        dpsFont.setBold(true);
        const bool icon = !card.picture.isNull();
        const QString mark = QString(QChar(0x25C6)) + "  ";
        const double markWidth = card.marked ? QFontMetrics(lineFont).horizontalAdvance(mark) : 0.0;
        int inner = 150;
        auto widen = [&](const QFont& f, const QString& text, double extra) {
            inner = std::max(inner, int(QFontMetrics(f).horizontalAdvance(text) + extra + 2));
        };
        widen(titleFont, card.title, icon ? kIcon + 8 : 0);
        widen(subFont, card.subtitle, icon ? kIcon + 8 : 0);
        for (const QString& l : card.lines) widen(lineFont, l, markWidth);
        for (const auto& [n, c] : card.notes) widen(noteFont, n, 0);
        for (const auto& [n, c] : card.dps) widen(dpsFont, n, 0);
        inner = std::min(inner, kWidth - 2 * kPad);
        auto block = [&](const QFont& f, const QString& text, QColor colour, double x, double y, double w) {
            const QRect r = QFontMetrics(f).boundingRect(QRect(0, 0, int(w), 4000), Qt::TextWordWrap, text);
            pieces_.push_back({QRectF(x, y, w, r.height()), text, f, colour});
            return double(r.height());
        };
        double y = kPad;
        const double titleWidth = inner - (icon ? kIcon + 8 : 0);
        double head = block(titleFont, card.title, t.title, kPad, y, titleWidth);
        if (!card.subtitle.isEmpty()) head += 2 + block(subFont, card.subtitle, QColor(170, 172, 182), kPad, y + head + 2, titleWidth);
        if (icon) {
            pieces_.push_back({QRectF(kPad + inner - kIcon, y, kIcon, kIcon), {}, {}, {}, card.picture});
            head = std::max<double>(head, kIcon);
        }
        y += head + 7;
        if (!card.lines.isEmpty() || !card.notes.empty() || !card.dps.empty()) {
            pieces_.push_back({QRectF(kPad, y, inner, 1), {}, {}, {}, {}, true});
            y += 7;
        }
        for (const QString& l : card.lines) {
            if (card.marked) block(lineFont, mark, t.mark, kPad, y, markWidth + 4);
            y += block(lineFont, l, QColor(238, 240, 244), kPad + markWidth, y, inner - markWidth) + 3;
        }
        if (!card.dps.empty() && !card.lines.isEmpty()) y += 3;
        QStringList dpsText;   // also kept as a property, for checks
        for (const auto& [n, c] : card.dps) {
            y += block(dpsFont, n, c, kPad, y, inner) + 2;
            dpsText << n;
        }
        setProperty("dps", dpsText.join(QChar(0x0a)));
        setProperty("title", card.title);
        if (!card.notes.empty() && (!card.lines.isEmpty() || !card.dps.empty())) y += 3;
        for (const auto& [n, c] : card.notes) y += block(noteFont, n, c, kPad, y, inner) + 2;
        resize(inner + 2 * kPad, int(y + kPad - 2));
        // Beside the cursor, kept on its screen.
        QRect area(global - QPoint(2000, 2000), QSize(4000, 4000));
        if (QScreen* screen = QGuiApplication::screenAt(global)) area = screen->availableGeometry();
        QPoint at = global + QPoint(18, 18);
        if (at.x() + width() > area.right()) at.setX(global.x() - width() - 12);
        if (at.y() + height() > area.bottom()) at.setY(std::max(area.top(), area.bottom() - height()));
        move(at);
        update();
        show();
        raise();
    }

    Card card_;
    std::vector<Piece> pieces_;
};

// The notes a card ends with.
const QColor kNoteHint(150, 154, 166);
const QColor kNoteOff(255, 120, 110);
const QColor kNoteWarn(255, 190, 90);

// Shows the hover card of the tile (an inventory's, or a dropdown's entry) under the mouse, at once, and hides it off
// the tiles.
class TileCards : public QObject {
public:
    TileCards(QAbstractItemView* view, std::function<Card(const QModelIndex&)> make)
        : QObject(view), view_(view), make_(std::move(make)) {
        view->viewport()->installEventFilter(this);
        view->viewport()->setMouseTracking(true);
    }
    // The card again for the tile under the pointer (its DPS lines came), if the pointer is still on the list.
    bool rehover() {
        if (!view_->viewport()->underMouse() || !HoverCard::instance().isVisible()) return false;
        show(last_);
        return true;
    }

protected:
    bool eventFilter(QObject*, QEvent* e) override {
        if (e->type() == QEvent::MouseMove || e->type() == QEvent::ToolTip) {
            last_ = e->type() == QEvent::MouseMove ? static_cast<QMouseEvent*>(e)->position().toPoint()
                                                   : static_cast<QHelpEvent*>(e)->pos();
            show(last_);
            return e->type() == QEvent::ToolTip;
        }
        if (e->type() == QEvent::Leave || e->type() == QEvent::Hide || e->type() == QEvent::Wheel) HoverCard::hideCard();
        return false;
    }

private:
    void show(QPoint at) {
        const QModelIndex index = view_->indexAt(at);
        const auto* list = qobject_cast<QListView*>(view_);
        if (index.isValid() && !(list && list->isRowHidden(index.row())))
            HoverCard::showAt(make_(index), view_->viewport()->mapToGlobal(at));
        else HoverCard::hideCard();
    }

    QAbstractItemView* view_;
    std::function<Card(const QModelIndex&)> make_;
    QPoint last_;
};

// The same for a button (a level, Remove): its card while the pointer is on it, when make() gives one.
class WidgetCard : public QObject {
public:
    WidgetCard(QWidget* widget, std::function<std::optional<Card>()> make) : QObject(widget), widget_(widget), make_(std::move(make)) {
        widget->installEventFilter(this);
    }
    bool rehover() {
        if (!widget_->underMouse() || !HoverCard::instance().isVisible()) return false;
        show();
        return true;
    }

protected:
    bool eventFilter(QObject*, QEvent* e) override {
        if (e->type() == QEvent::Enter || e->type() == QEvent::ToolTip) {
            show();
            return e->type() == QEvent::ToolTip;
        }
        if (e->type() == QEvent::Leave || e->type() == QEvent::Hide) HoverCard::hideCard();
        return false;
    }

private:
    void show() {
        if (const std::optional<Card> card = make_()) HoverCard::showAt(*card, QCursor::pos());
        else HoverCard::hideCard();
    }

    QWidget* widget_;
    std::function<std::optional<Card>()> make_;
};

struct NodeView {
    PactEditor::Pick pick;
    QPointF at;      // board units
    double radius;
    QColor fill;
    QColor ring;
    bool dashed = false;   // an empty slot, or a Dual Kismet without its pair
    Card card;       // its hover card
    QString label;   // portraits only
    QString badge;   // the portrait's level
    QPixmap picture;   // the Pactspirit's portrait or the Fate's picture, inside the circle
};

QStringList jsonLines(const nlohmann::json& lines) {
    QStringList out;
    for (const auto& l : lines) out << qs(l.get<std::string>());
    return out;
}

// A Pactspirit's rarity colour, as the Follower tab's (owner, 2026-10-31): Magic teal, Rare purple, Legendary gold.
QColor rarityColour(const std::string& rarity) {
    if (rarity == "Magic") return QColor("#6fd3e0");
    if (rarity == "Rare") return QColor("#c3a2f0");
    if (rarity == "Legendary") return QColor("#f0c060");
    return QColor("#d7deef");
}
int rarityRank(const std::string& rarity) { return rarity == "Legendary" ? 0 : rarity == "Rare" ? 1 : rarity == "Magic" ? 2 : 3; }

// The Pactspirit inventory's tabs: tlidb's types, the five with three Pactspirits each under Other.
const std::pair<const char*, const char*> kPactKinds[] = {{"All", ""},           {"Attack", "Attack"},
                                                          {"Spell", "Spell"},     {"Summon", "Summon"},
                                                          {"Survival", "Survival"}, {"Persistent", "Persistent"},
                                                          {"Other", "other"}};

// The level buttons: the chosen one gold, as the game marks a chosen level.
constexpr const char* kLevelStyle = R"(
QPushButton { min-width: 30px; max-width: 44px; padding: 5px 0; font-weight: bold; }
QPushButton:checked { color: #1c1404; border: 1px solid #ffe3a0; border-radius: 3px;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #f6d688, stop:1 #c8963a); }
)";

// A Fate inventory tile: the Fate's picture on the left and its whole name beside it, wrapped over up to three lines
// (the names run to 32 characters; under the picture they were cut to "Critical Strik...").
class FateTileDelegate : public QStyledItemDelegate {
public:
    static constexpr QSize kTile{176, 54};   // the narrowest tile; FateList widens them to fill each row
    explicit FateTileDelegate(QListView* view) : QStyledItemDelegate(view), view_(view) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return view_->gridSize(); }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRectF box = QRectF(option.rect).adjusted(2.5, 2.5, -2.5, -2.5);
        const bool selected = option.state & QStyle::State_Selected;
        const bool hovered = option.state & QStyle::State_MouseOver;
        const QColor colour = index.data(Qt::ForegroundRole).value<QBrush>().color();   // the kind's or rarity's
        // Dark tiles, gold when chosen; a stripe of the tile's colour (kind or rarity) down the left.
        p->setPen(QPen(selected ? QColor("#c99a4a") : hovered ? QColor("#888888") : QColor("#3a3a3a"), 1.0));
        p->setBrush(selected ? QColor("#5a4a2a") : QColor("#26262a"));
        p->drawRoundedRect(box, 3, 3);
        p->setPen(Qt::NoPen);
        p->setBrush(colour);
        p->drawRoundedRect(QRectF(box.left() + 1, box.top() + 4, 3, box.height() - 8), 1.5, 1.5);
        const int icon = std::min(64, option.rect.height() - 16);   // 36 on a Fate tile, bigger on a Pactspirit's
        const QRect iconRect(option.rect.left() + 8, option.rect.center().y() - icon / 2, icon, icon);
        index.data(Qt::DecorationRole).value<QIcon>().paint(p, iconRect);
        const QRect textRect = option.rect.adjusted(icon + 14, 4, -6, -4);
        QFont font = option.font;
        const QFontMetrics fm(font);
        // Wrapped at word breaks; a fourth line would be cut, so the last shown line ends in "..." then.
        QString text = index.data(Qt::DisplayRole).toString();
        const QRect needed = fm.boundingRect(textRect, Qt::TextWordWrap, text);
        if (needed.height() > textRect.height())
            while (text.size() > 1 && fm.boundingRect(textRect, Qt::TextWordWrap, text + "...").height() > textRect.height())
                text.chop(1);
        if (text != index.data(Qt::DisplayRole).toString()) text = text.trimmed() + "...";
        p->setFont(font);
        p->setPen(colour);
        p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, text);
        p->restore();
    }

private:
    QListView* view_;
};

// The inventory's list: as many tiles to a row as fit at their narrowest, then each widened to share the row. The
// scroll bar stays, so the width does not change as it comes and goes, and a few pixels are left spare: a row that
// exactly fills the width wraps its last tile, which left a gap down the right side.
constexpr QSize kPactTile{150, 80};   // a Pactspirit inventory tile: its portrait 64 px

class FateList : public QListWidget {
public:
    // The narrowest tile, and at most this many to a row (0: as many as fit).
    explicit FateList(QSize tile = FateTileDelegate::kTile, int maxColumns = 0) : tile_(tile), maxColumns_(maxColumns) {
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        setStyleSheet("QListWidget { background: #1c1c20; border: 1px solid #3a3a3a; }");
    }

protected:
    void resizeEvent(QResizeEvent* e) override {
        const int width = viewport()->width() - 4;
        int columns = std::max(1, width / tile_.width());
        if (maxColumns_ > 0) columns = std::min(columns, maxColumns_);
        setGridSize(QSize(std::max(tile_.width(), width / columns), tile_.height()));
        QListWidget::resizeEvent(e);
    }

private:
    QSize tile_;
    int maxColumns_;
};

} // namespace

// A board place's key in the hover DPS cache.
static QString placeKey(const PactEditor::Pick& pick) {
    return QString("place:%1:%2:%3").arg(pick.pact).arg(static_cast<int>(pick.part)).arg(pick.index);
}

// The painted page. It asks the editor what each place holds and reports clicks back.
class PactBoard : public QWidget {
public:
    explicit PactBoard(PactEditor* editor) : editor_(editor) {
        setMouseTracking(true);
        setMinimumSize(420, 420);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    std::vector<NodeView> views() const;
    enum class Line { Unchosen, Active, Off };
    std::vector<std::pair<QPolygonF, Line>> lines() const;
    QPoint pointOf(const PactEditor::Pick& pick) const;
    // The card for the place at pos (widget) beside global, with its DPS lines once worked out; again where the
    // pointer last was, if it is still on the board.
    void hover(QPoint pos, QPoint global);
    bool rehover() {
        if (!underMouse() || !HoverCard::instance().isVisible()) return false;
        hover(lastPos_, lastGlobal_);
        return true;
    }

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override { HoverCard::hideCard(); }
    void hideEvent(QHideEvent*) override { HoverCard::hideCard(); }

private:
    QTransform toWidget() const {
        const double s = std::min(width(), height() - 40) / (2 * kBoardRadius);
        QTransform t;
        t.translate(width() / 2.0, (height() - 40) / 2.0);
        t.scale(s, s);
        return t;
    }
    const NodeView* at(QPointF widgetPos, const std::vector<NodeView>& all) const {
        const QPointF p = toWidget().inverted().map(widgetPos);
        for (const NodeView& v : all)
            if (QLineF(p, v.at).length() <= v.radius + 8) return &v;
        return nullptr;
    }

    PactEditor* editor_;
    QPoint lastPos_, lastGlobal_;
};

// Each branch as two lines: the active part from the portrait to the last active node, and the rest (drawn black,
// as in game); an unchosen Pactspirit's branch dimmed. The Undetermined slot's line goes with the major node.
std::vector<std::pair<QPolygonF, PactBoard::Line>> PactBoard::lines() const {
    std::vector<std::pair<QPolygonF, Line>> out;
    if (!editor_->build_) return out;
    for (int i = 0; i < 3; ++i) {
        const nlohmann::json& p = editor_->entry(i);
        const bool chosen = p.value("kind", "") == "pact";
        const int active = chosen ? activeSteps(p) : kChainSteps;
        QPolygonF branch;
        branch << turned(kPortrait, i);
        int split = active == 0 ? 0 : -1;
        for (int step = 0; step < kChainSteps; ++step) {
            const int node = step < 9 ? kPathOrder[step] : 9;
            for (const auto& [to, corners] : kCorners)
                if (to == node)
                    for (const QPointF& c : corners) branch << turned(c, i);
            branch << turned(node < 9 ? kNodes[node] : kMajor, i);
            if (step == active - 1) split = static_cast<int>(branch.size()) - 1;
        }
        if (!chosen) {
            out.push_back({branch, Line::Unchosen});
            continue;
        }
        if (split < 0) split = static_cast<int>(branch.size()) - 1;
        if (split > 0) out.push_back({branch.mid(0, split + 1), Line::Active});
        if (split < branch.size() - 1) out.push_back({branch.mid(split), Line::Off});
        // The Undetermined slot's line, then one to each extra slot, each lit while its node is on.
        const nlohmann::json und = p.value("undetermined", nlohmann::json::object());
        const Variant* v = variantNamed(und.value("variant", ""));
        const bool slotOn = v ? majorActive(p) : undeterminedActive(p, -1);
        out.push_back({QPolygonF{turned(kMajor, i), turned(kUndetermined, i)}, slotOn ? Line::Active : Line::Off});
        if (v)
            for (int e = 0; e < v->medium + v->micro; ++e)
                out.push_back({QPolygonF{e == 0 ? turned(kUndetermined, i) : turned(kExtras[e - 1], i), turned(kExtras[e], i)},
                               undeterminedActive(p, e) ? Line::Active : Line::Off});
    }
    return out;
}

// A deactivated node's picture: grey and darker, as the game shows it.
static QPixmap greyed(const QPixmap& picture) {
    if (picture.isNull()) return picture;
    QImage img = picture.toImage().convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < img.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int g = qGray(line[x]) * 7 / 10;
            line[x] = qRgba(g, g, g, qAlpha(line[x]));
        }
    }
    return QPixmap::fromImage(img);
}

std::vector<NodeView> PactBoard::views() const {
    std::vector<NodeView> out;
    if (!editor_->build_) return out;
    const auto counts = fateCounts(*editor_->build_);
    // A Fate in a slot: its kind's colour, gold-ringed; a lone Dual Kismet is dashed.
    auto withFate = [&](NodeView& v, const nlohmann::json& chosen, const QString& slotName) {
        const std::string name = chosen.value("name", "");
        const nlohmann::json* f = fateNamed(editor_->fates_, name);
        const std::string kind = f ? f->value("kind", "") : "";
        v.fill = fateColour(kind);
        v.picture = fateImage(name);
        v.ring = v.picture.isNull() ? QColor(240, 214, 140) : fateColour(kind).lighter(130);   // the picture hides the fill
        v.dashed = kind == "Dual Kismet" && counts.count(name) && counts.at(name) < 2;
        v.card = {qs(name), slotName, f ? qs(f->value("rarity", "")) : QString(), v.picture, fateLines(editor_->fates_, chosen), true};
        if (v.dashed) v.card.notes.push_back({"Needs a second copy on the pact page", kNoteWarn});
    };
    // A deactivated node: grey, its picture too, and said so on its card.
    auto off = [](NodeView& v) {
        v.fill = QColor(52, 54, 60);
        v.ring = QColor(120, 122, 130);
        v.picture = greyed(v.picture);
        v.card.notes.insert(v.card.notes.begin(), {"Deactivated: gives nothing", kNoteOff});
    };
    for (int i = 0; i < 3; ++i) {
        const nlohmann::json& p = editor_->entry(i);
        const std::string name = p.value("name", "");
        const bool chosen = p.value("kind", "") == "pact" && editor_->pacts_.contains(name);
        const bool custom = !chosen && (!name.empty() || !p.value("lines", nlohmann::json::array()).empty());
        NodeView portrait{{i, PactEditor::Part::Portrait, 0}, turned(kPortrait, i), 62, QColor(44, 48, 62), QColor(214, 150, 70)};
        portrait.label = chosen ? qs(name) : custom ? (name.empty() ? QString("Custom affixes") : qs(name) + " (custom)")
                                                    : QString("Choose a Pactspirit");
        portrait.badge = chosen ? QString::number(std::clamp(p.value("level", 6), 1, 6)) : custom ? QString() : QString("+");
        if (chosen) {
            const nlohmann::json& pact = editor_->pacts_[name];
            portrait.picture = pactspiritImage(name);
            portrait.card = {qs(name), QString("%1 %2  |  Level %3").arg(qs(pact.value("rarity", "")), qs(pact.value("type", "")), portrait.badge),
                             qs(pact.value("rarity", "")), portrait.picture,
                             jsonLines(pact["levels"].value(portrait.badge.toStdString(), nlohmann::json::array()))};
        } else {
            portrait.card = {QString("Pactspirit %1").arg(i + 1), {}, {}, {}, {portrait.label}};
        }
        portrait.card.notes.push_back({"Click to pick a Pactspirit and its level", kNoteHint});
        out.push_back(portrait);
        if (!chosen) continue;
        const nlohmann::json& pact = editor_->pacts_[name];
        const std::string level = std::to_string(std::clamp(p.value("level", 6), 1, 6));
        NodeView major{{i, PactEditor::Part::Major, 0}, turned(kMajor, i), 66, QColor(58, 66, 92), QColor(235, 238, 245)};
        major.picture = pactNodeImage(name, 10);
        major.card = {qs(name), QString("Major node  |  Level %1").arg(qs(level)), {}, major.picture,
                      jsonLines(pact["levels"].value(level, nlohmann::json::array()))};
        major.card.notes.push_back({QString("Right-click: ") + (majorActive(p) ? "deactivate it" : "activate the whole chain"), kNoteHint});
        if (!majorActive(p)) off(major);
        out.push_back(major);
        const auto nodes = branchNodes(pact);
        const auto fates = p.value("fates", nlohmann::json::object());
        for (int n = 0; n < 9 && n < static_cast<int>(nodes.size()); ++n) {
            const bool medium = n >= 6;
            const int group = medium ? n - 6 : n / 2;
            NodeView v{{i, PactEditor::Part::Node, n}, turned(kNodes[n], i), medium ? 42.0 : 27.0, kGroup[group], QColor(200, 205, 215)};
            const QString slotName = medium ? QString("Medium %1").arg(n - 5) : QString("Micro %1").arg(n + 1);
            if (const std::string key = std::to_string(n); fates.contains(key)) withFate(v, fates[key], slotName);
            else {   // the node's own picture, as in game
                v.picture = pactNodeImage(name, nodes[n]->value("order", n + 1));
                QStringList lines;
                addLines(lines, (*nodes[n])["lines"]);
                v.card = {qs(nodes[n]->value("name", "")), slotName, {}, v.picture, lines};
            }
            v.card.notes.push_back(
                {QString("Right-click: ") + (nodeActive(p, n) ? "deactivate it and the nodes after it" : "activate the chain up to it"),
                 kNoteHint});
            if (!nodeActive(p, n)) off(v);
            out.push_back(v);
        }
        const nlohmann::json und = p.value("undetermined", nlohmann::json::object());
        const Variant* var = variantNamed(und.value("variant", ""));
        NodeView slot{{i, PactEditor::Part::Undetermined, 0}, turned(kUndetermined, i), 25,
                      var ? kUndeterminedColour : QColor(70, 72, 84), QColor(200, 205, 215)};
        slot.picture = pactNodeImage(name, 11);
        if (var) {
            QStringList adds;
            if (var->medium) adds << QString("Adds %1 Medium Destiny Slot(s)").arg(var->medium);
            if (var->micro) adds << QString("Adds %1 Micro Destiny Slot(s)").arg(var->micro);
            const QPixmap fatePicture = fateImage("Undetermined Fate");
            slot.card = {"Undetermined Fate", "Undetermined slot", "Ultimate", fatePicture.isNull() ? slot.picture : fatePicture, adds, true};
        } else {
            slot.card = {"Undetermined slot", "Empty: its own effect", {}, slot.picture, defaultUndetermined()};
            if (majorActive(p))
                slot.card.notes.push_back({QString("Right-click: ") + (undeterminedOff(p, -1) ? "activate it" : "deactivate it"), kNoteHint});
        }
        if (var ? !majorActive(p) : !undeterminedActive(p, -1)) off(slot);
        out.push_back(slot);
        if (!var) continue;
        const auto saved = und.value("slots", nlohmann::json::array());
        for (int e = 0; e < var->medium + var->micro; ++e) {
            const bool medium = e < var->medium;
            NodeView v{{i, PactEditor::Part::Extra, e}, turned(kExtras[e], i), medium ? 34.0 : 23.0, QColor(36, 40, 52),
                       QColor(170, 150, 230)};
            const QString slotName = QString("Extra %1 Fate slot").arg(medium ? "Medium" : "Micro");
            if (e < static_cast<int>(saved.size()) && saved[e].is_object()) withFate(v, saved[e], slotName);
            else {
                v.dashed = true;
                v.card = {slotName, "Empty", {}, v.picture, {}};
                v.card.notes.push_back({"Click it, then pick a Fate", kNoteHint});
                v.picture = pactNodeImage(name, 12 + e);
            }
            if (majorActive(p))
                v.card.notes.push_back({QString("Right-click: ") + (undeterminedOff(p, e) ? "activate it" : "deactivate it"), kNoteHint});
            if (!undeterminedActive(p, e)) off(v);
            out.push_back(v);
        }
    }
    return out;
}

void PactBoard::paintEvent(QPaintEvent*) {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    // A deep blue night sky in either theme, as in game: brighter round the centre, a few faint stars.
    const QTransform t = toWidget();
    const double s = t.m11();
    QRadialGradient sky(t.map(QPointF(0, 0)), std::max(width(), height()) * 0.75);
    sky.setColorAt(0, QColor(36, 62, 128));
    sky.setColorAt(0.45, QColor(22, 38, 84));
    sky.setColorAt(1, QColor(8, 14, 34));
    g.fillRect(rect(), sky);
    {
        quint32 seed = 7;   // the same stars every paint
        auto next = [&seed] { return (seed = seed * 1664525u + 1013904223u) >> 8; };
        g.setPen(Qt::NoPen);
        for (int k = 0; k < 140; ++k) {
            const double x = next() % 10000 / 10000.0 * width(), y = next() % 10000 / 10000.0 * height();
            const int alpha = 30 + next() % 90;
            const double r = 0.6 + (next() % 100) / 100.0;
            g.setBrush(QColor(200, 220, 255, alpha));
            g.drawEllipse(QPointF(x, y), r, r);
        }
    }
    g.save();
    g.setTransform(t);
    // The central triangle.
    QPolygonF triangle;
    for (int k = 0; k < 3; ++k) triangle << turned(QPointF(0, -235), k);
    g.setPen(Qt::NoPen);
    g.setBrush(QColor(8, 12, 26));
    g.drawPolygon(triangle);
    g.setPen(QPen(QColor(200, 160, 80, 120), 4));
    g.setBrush(Qt::NoBrush);
    g.drawPolygon(triangle);
    g.setPen(QPen(QColor(90, 140, 230), 8));
    g.drawEllipse(QPointF(0, 0), 150, 150);
    for (const auto& [line, state] : lines()) {   // a soft blue glow under each active line; deactivated ones black
        if (state == Line::Active) {
            g.setPen(QPen(QColor(110, 170, 255, 70), 26, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            g.drawPolyline(line);
        }
        const QColor colour = state == Line::Active ? QColor(235, 244, 255)
                              : state == Line::Off  ? QColor(14, 16, 24)
                                                    : QColor(235, 240, 250, 55);
        g.setPen(QPen(colour, 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        g.drawPolyline(line);
    }
    g.restore();
    const auto all = views();
    QFont small = font();
    for (const NodeView& v : all) {
        const QPointF c = t.map(v.at);
        const double r = v.radius * s;
        QRadialGradient fill(c - QPointF(r / 3, r / 3), r * 1.4);
        fill.setColorAt(0, v.fill.lighter(150));
        fill.setColorAt(1, v.fill.darker(130));
        g.setBrush(fill);
        g.setPen(QPen(v.ring, std::max(2.0, r / 7), v.dashed ? Qt::DashLine : Qt::SolidLine));
        g.drawEllipse(c, r, r);
        if (!v.picture.isNull()) {   // the picture fills the circle, the ring drawn again over its edge
            g.save();
            QPainterPath round;
            round.addEllipse(c, r, r);
            g.setClipPath(round);
            g.setRenderHint(QPainter::SmoothPixmapTransform);
            const double side = 2 * r * 1.08;
            g.drawPixmap(QRectF(c.x() - side / 2, c.y() - side / 2, side, side), v.picture, QRectF(v.picture.rect()));
            g.restore();
            g.setBrush(Qt::NoBrush);
            g.drawEllipse(c, r, r);
        }
        if (v.pick == editor_->pick_) {
            g.setBrush(Qt::NoBrush);
            g.setPen(QPen(kSelected, std::max(3.0, r / 5)));
            g.drawEllipse(c, r + std::max(4.0, r / 4), r + std::max(4.0, r / 4));
        }
        if (v.badge == "+") {   // an empty portrait
            small.setPixelSize(std::max(13, int(r * 0.9)));
            small.setBold(true);
            g.setFont(small);
            g.setPen(QColor(235, 240, 250));
            g.drawText(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), Qt::AlignCenter, v.badge);
        } else if (!v.badge.isEmpty()) {   // the level in a bubble at the top left, over the selection ring
            const double br = std::max(11.0, r * 0.36);
            const QPointF bc = c + QPointF(-r * 0.86, -r * 0.86);
            QRadialGradient bubble(bc - QPointF(br / 3, br / 3), br * 1.4);
            bubble.setColorAt(0, QColor(46, 58, 96));
            bubble.setColorAt(1, QColor(10, 14, 30));
            g.setBrush(bubble);
            g.setPen(QPen(QColor(246, 214, 136), std::max(1.5, br / 6)));
            g.drawEllipse(bc, br, br);
            small.setPixelSize(std::max(12, int(br * 1.25)));
            small.setBold(true);
            g.setFont(small);
            g.setPen(QColor(255, 222, 90));
            g.drawText(QRectF(bc.x() - br, bc.y() - br, 2 * br, 2 * br), Qt::AlignCenter, v.badge);
        }
        if (!v.label.isEmpty()) {   // the Pactspirit's name under its portrait
            small.setPixelSize(std::max(11, int(28 * s)));
            small.setBold(true);
            g.setFont(small);
            const QRectF text = g.fontMetrics().boundingRect(v.label).adjusted(-6, -2, 6, 2);
            const QRectF box(c.x() - text.width() / 2, c.y() + r + 4, text.width(), text.height());
            g.setPen(Qt::NoPen);
            g.setBrush(QColor(10, 14, 26, 210));
            g.drawRoundedRect(box, 4, 4);
            g.setPen(QColor(240, 240, 240));
            g.drawText(box, Qt::AlignCenter, v.label);
        }
    }
    // The Installation Limit, top right as in game: red once over.
    {
        const auto [micro, medium] = installed(*editor_->build_, editor_->fates_);
        const std::tuple<QString, int, int> rows[] = {{"Micro Destiny", micro, kMicroLimit}, {"Medium Destiny", medium, kMediumLimit}};
        QFont head = font();
        head.setPixelSize(12);
        g.setFont(head);
        g.setPen(QColor(170, 185, 215));
        g.drawText(QRectF(width() - 230, 10, 220, 18), Qt::AlignRight | Qt::AlignVCenter, "Installation Limit");
        double y = 34;
        for (const auto& [label, count, limit] : rows) {
            QLinearGradient band(width() - 240, 0, width() - 10, 0);
            band.setColorAt(0, QColor(10, 14, 26, 0));
            band.setColorAt(1, QColor(10, 14, 26, 220));
            g.setPen(Qt::NoPen);
            g.setBrush(band);
            g.drawRect(QRectF(width() - 240, y, 230, 30));
            head.setPixelSize(13);
            head.setBold(true);
            g.setFont(head);
            g.setPen(QColor(235, 240, 250));
            g.drawText(QRectF(width() - 240, y, 160, 30), Qt::AlignRight | Qt::AlignVCenter, label);
            head.setPixelSize(22);
            g.setFont(head);
            g.setPen(count > limit ? QColor(255, 90, 90) : QColor(235, 240, 250));
            g.drawText(QRectF(width() - 75, y, 62, 30), Qt::AlignRight | Qt::AlignVCenter, QString("%1/%2").arg(count).arg(limit));
            y += 36;
        }
    }
    // Legend along the bottom.
    small.setPixelSize(12);
    small.setBold(false);
    g.setFont(small);
    const std::pair<QColor, QString> legend[] = {{kGroup[0], "Original node"},       {fateColour("Micro Fate"), "Micro Fate"},
                                                 {fateColour("Medium Fate"), "Medium Fate"}, {fateColour("Kismet"), "Kismet"},
                                                 {fateColour("Dual Kismet"), "Dual Kismet"}, {kUndeterminedColour, "Undetermined Fate"}};
    double x = 10;
    for (const auto& [colour, text] : legend) {
        g.setPen(Qt::NoPen);
        g.setBrush(colour);
        g.drawEllipse(QPointF(x + 7, height() - 20), 7, 7);
        g.setPen(QColor(220, 225, 235));
        g.drawText(QPointF(x + 18, height() - 15), text);
        x += 28 + g.fontMetrics().horizontalAdvance(text);
    }
}

void PactBoard::mouseMoveEvent(QMouseEvent* e) { hover(e->position().toPoint(), e->globalPosition().toPoint()); }

void PactBoard::hover(QPoint pos, QPoint global) {
    lastPos_ = pos;
    lastGlobal_ = global;
    const auto all = views();
    const NodeView* v = at(pos, all);
    setCursor(v ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (!v) {
        HoverCard::hideCard();
        return;
    }
    Card card = v->card;
    const PactEditor::Pick pick = v->pick;
    editor_->addDps(card, placeKey(pick), [this, pick] { return editor_->placeAsk(pick); });
    HoverCard::showAt(card, global);
}

QPoint PactBoard::pointOf(const PactEditor::Pick& pick) const {
    for (const NodeView& v : views())
        if (v.pick == pick) return toWidget().map(v.at).toPoint();
    return {-1, -1};
}

// Left-click picks a place; right-click on a branch node or the major node switches the chain there: an active
// node is deactivated with the ones after it, an inactive one activated with the ones before it (owner, 2026-11-08);
// on one of the Undetermined Fate's nodes it switches that node alone (owner, 2026-12-02).
void PactBoard::mousePressEvent(QMouseEvent* e) {
    const auto all = views();
    const NodeView* v = at(e->position(), all);
    if (!v) return;
    if (e->button() == Qt::RightButton) editor_->toggleActive(v->pick);
    else editor_->select(v->pick);
}

namespace {

// An empty portrait, as Remove leaves it.
nlohmann::json emptyEntry() { return {{"name", ""}, {"kind", "custom"}, {"lines", nlohmann::json::array()}}; }

// A Pactspirit put on a portrait: at level 6 with its chain whole, keeping the Fates the slot had (its branch nodes'
// and its Undetermined Fate with the Fates in its slots; owner, 2026-11-22: changing the Pactspirit leaves the
// Fates). Every battle Pactspirit has the same 6 Micro and 3 Medium nodes and the Fates name none, so each fits.
void choosePact(nlohmann::json& p, const std::string& name) {
    const nlohmann::json old = p.value("kind", "") == "pact" ? p : nlohmann::json::object();
    p = {{"name", name}, {"kind", "pact"}, {"level", 6}, {"fates", old.value("fates", nlohmann::json::object())}};
    if (old.contains("undetermined")) p["undetermined"] = old["undetermined"];
    if (old.contains("undetermined_off")) p["undetermined_off"] = old["undetermined_off"];
}

// The chain switched at a step, as a right-click does: an active step deactivated with the ones after it, an inactive
// one activated with the ones before it.
void switchChain(nlohmann::json& p, int step) {
    const int active = step < activeSteps(p) ? step : step + 1;
    if (active == kChainSteps) p.erase("active");
    else p["active"] = active;
}

// The Fate in a branch node or an extra Fate slot, or empty.
QString fateIn(const nlohmann::json& p, const PactEditor::Pick& at) {
    if (at.part == PactEditor::Part::Node) {
        const nlohmann::json fates = p.value("fates", nlohmann::json::object());
        const std::string key = std::to_string(at.index);
        return fates.contains(key) && fates[key].is_object() ? qs(fates[key].value("name", "")) : QString();
    }
    if (at.part != PactEditor::Part::Extra) return {};
    const nlohmann::json openSlots = p.value("undetermined", nlohmann::json::object()).value("slots", nlohmann::json::array());
    return at.index < static_cast<int>(openSlots.size()) && openSlots[at.index].is_object() ? qs(openSlots[at.index].value("name", ""))
                                                                                     : QString();
}

// A Fate put there with its default rolls, as a click in the Fate inventory does; empty: the node's own effect back,
// or the slot emptied.
void putFate(nlohmann::json& p, const PactEditor::Pick& at, const QString& fate) {
    const nlohmann::json chosen =
        fate.isEmpty() ? nlohmann::json() : nlohmann::json{{"name", fate.toStdString()}, {"values", nlohmann::json::array()}};
    if (at.part == PactEditor::Part::Node) {
        if (!p["fates"].is_object()) p["fates"] = nlohmann::json::object();
        if (fate.isEmpty()) p["fates"].erase(std::to_string(at.index));
        else p["fates"][std::to_string(at.index)] = chosen;
        return;
    }
    nlohmann::json& openSlots = p["undetermined"]["slots"];
    if (!openSlots.is_array()) openSlots = nlohmann::json::array();
    while (static_cast<int>(openSlots.size()) <= at.index) openSlots.push_back(nullptr);
    openSlots[at.index] = chosen;
}

}  // namespace

PactEditor::PactEditor(const nlohmann::json& pacts, const nlohmann::json& fates, QWidget* parent)
    : QWidget(parent), pacts_(pacts), fates_(fates) {
    dpsAsker_ = new DpsAsker(this);
    dpsAsker_->done = [this] { rehover(); };
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);   // the board and the panel edge to edge, no light frame round them
    outer->setSpacing(0);
    board_ = new PactBoard(this);
    board_->setObjectName("pactBoard");
    rehovers_.push_back([this] { return board_->rehover(); });
    outer->addWidget(board_, 3);

    auto* side = new QVBoxLayout;
    side->setContentsMargins(12, 10, 12, 10);
    title_ = new QLabel;
    title_->setStyleSheet("font-weight: bold; font-size: 14px");
    title_->setWordWrap(true);
    side->addWidget(title_);
    auto head = [](const QString& text) {
        auto* l = new QLabel(text);
        l->setStyleSheet("font-weight: bold");
        return l;
    };

    // The chosen Pactspirit: its portrait, name in its rarity's colour, level buttons and major node; below, the
    // Pactspirit inventory.
    pactPage_ = new QWidget;
    auto* pactLayout = new QVBoxLayout(pactPage_);
    pactLayout->setContentsMargins(0, 0, 0, 0);
    auto* pactHead = new QHBoxLayout;
    pactPicture_ = new QLabel;
    pactPicture_->setFixedSize(64, 64);
    pactPicture_->setAlignment(Qt::AlignCenter);
    pactHead->addWidget(pactPicture_);
    auto* pactNames = new QVBoxLayout;
    pactName_ = new QLabel;
    pactName_->setWordWrap(true);
    pactInfo_ = new QLabel;
    pactNames->addStretch(1);
    pactNames->addWidget(pactName_);
    pactNames->addWidget(pactInfo_);
    pactNames->addStretch(1);
    pactHead->addLayout(pactNames, 1);
    pactLayout->addLayout(pactHead);
    levelRow_ = new QWidget;
    levelRow_->setStyleSheet(kLevelStyle);
    auto* levelLayout = new QHBoxLayout(levelRow_);
    levelLayout->setContentsMargins(0, 2, 0, 2);
    levelLayout->setSpacing(4);
    levelLayout->addWidget(head("Level"));
    levels_ = new QButtonGroup(this);
    levels_->setExclusive(true);
    for (int lv = 1; lv <= 6; ++lv) {
        auto* b = new QPushButton(QString::number(lv));
        b->setObjectName(QString("level%1").arg(lv));
        b->setCheckable(true);
        levels_->addButton(b, lv);
        auto* card = new WidgetCard(b, [this, lv]() -> std::optional<Card> {
            Card c;
            if (!levelCard(lv, c)) return std::nullopt;
            return c;
        });
        rehovers_.push_back([card] { return card->rehover(); });
        levelLayout->addWidget(b);
    }
    levelLayout->addStretch(1);
    pactLayout->addWidget(levelRow_);
    major_ = new QLabel;
    major_->setWordWrap(true);
    major_->setTextFormat(Qt::RichText);
    pactLayout->addWidget(major_);

    auto* pactInvHead = new QHBoxLayout;
    pactInvHead->setContentsMargins(0, 6, 0, 0);
    pactInvHead->addWidget(head("Pactspirit inventory"));
    pactInvHead->addStretch(1);
    pactRemove_ = new QPushButton("Remove");
    pactRemove_->setObjectName("pactRemove");
    pactInvHead->addWidget(pactRemove_);
    pactLayout->addLayout(pactInvHead);
    pactSearch_ = new QLineEdit;
    pactSearch_->setObjectName("pactSearch");
    pactSearch_->setPlaceholderText("Search Pactspirits by name or affix");
    pactSearch_->setClearButtonEnabled(true);
    pactLayout->addWidget(pactSearch_);
    pactKinds_ = new QTabBar;
    pactKinds_->setObjectName("pactKinds");
    pactKinds_->setExpanding(true);
    for (const auto& [tab, kind] : kPactKinds) pactKinds_->setTabData(pactKinds_->addTab(tab), QString(kind));
    pactLayout->addWidget(pactKinds_);
    pactList_ = new FateList(kPactTile, 3);   // bigger tiles than the Fates', 3 to a row at most
    pactList_->setObjectName("pactInventory");
    pactList_->setViewMode(QListView::ListMode);
    pactList_->setFlow(QListView::LeftToRight);
    pactList_->setWrapping(true);
    pactList_->setResizeMode(QListView::Adjust);
    pactList_->setMovement(QListView::Static);
    pactList_->setGridSize(kPactTile);
    pactList_->setUniformItemSizes(true);
    pactList_->setItemDelegate(new FateTileDelegate(pactList_));
    pactList_->setMouseTracking(true);
    pactList_->viewport()->setAttribute(Qt::WA_Hover);
    pactList_->setMinimumHeight(300);
    // Every battle Pactspirit (Drop ones go elsewhere), Legendary first as the game sorts them, then by name.
    std::vector<std::pair<std::string, const nlohmann::json*>> battle;
    for (auto it = pacts_.begin(); it != pacts_.end(); ++it)
        if (it->value("type", "") != "Drop") battle.push_back({it.key(), &*it});
    std::sort(battle.begin(), battle.end(), [](const auto& a, const auto& b) {
        return std::pair(rarityRank(a.second->value("rarity", "")), a.first) <
               std::pair(rarityRank(b.second->value("rarity", "")), b.first);
    });
    for (const auto& [name, pact] : battle) {
        const std::string rarity = pact->value("rarity", ""), type = pact->value("type", "");
        auto* item = new QListWidgetItem(QIcon(pactspiritImage(name)), qs(name), pactList_);
        QStringList text{qs(name)};
        for (const char* lv : {"6", "1"}) text << jsonLines((*pact)["levels"].value(lv, nlohmann::json::array()));
        for (const auto& n : (*pact)["nodes"]) text << jsonLines(n.value("lines", nlohmann::json::array()));
        item->setData(Qt::UserRole, qs(name));
        item->setData(Qt::UserRole + 1, qs(type));
        item->setData(Qt::UserRole + 2, text.join("\n").toLower());
        item->setForeground(rarityColour(rarity));
    }
    pactLayout->addWidget(pactList_, 1);
    auto* pactCards = new TileCards(pactList_, [this](const QModelIndex& item) {
        const QString shown = item.data(Qt::UserRole).toString();
        const std::string name = shown.toStdString();
        const nlohmann::json& pact = pacts_[name];
        Card card{qs(name), QString("%1 %2  |  Major node at level 6").arg(qs(pact.value("rarity", "")), qs(pact.value("type", ""))),
                  qs(pact.value("rarity", "")), pactspiritImage(name), jsonLines(pact["levels"].value("6", nlohmann::json::array()))};
        addDps(card, QString("pact:%1:%2").arg(pick_.pact).arg(shown), [this, shown] { return pactAsk(shown); });
        card.notes.push_back({"Click to put it on this portrait", kNoteHint});
        return card;
    });
    rehovers_.push_back([pactCards] { return pactCards->rehover(); });
    side->addWidget(pactPage_, 10);

    customPage_ = new QWidget;
    auto* customLayout = new QVBoxLayout(customPage_);
    customLayout->setContentsMargins(0, 0, 0, 0);
    customLayout->addWidget(new QLabel("Affixes, one per row, as shown in game"));
    customLines_ = new QPlainTextEdit;
    customLayout->addWidget(customLines_);
    side->addWidget(customPage_);

    nodePage_ = new QWidget;
    auto* nodeLayout = new QVBoxLayout(nodePage_);
    nodeLayout->setContentsMargins(0, 0, 0, 0);
    nodeText_ = new QLabel;
    nodeText_->setObjectName("nodeText");
    nodeText_->setWordWrap(true);
    nodeText_->setTextFormat(Qt::RichText);
    roll_ = new RollEditor;
    nodeLayout->addWidget(nodeText_);
    nodeLayout->addWidget(roll_);
    side->addWidget(nodePage_);

    undPage_ = new QWidget;
    auto* undLayout = new QVBoxLayout(undPage_);
    undLayout->setContentsMargins(0, 0, 0, 0);
    undetermined_ = new QComboBox;
    undetermined_->setObjectName("undetermined");
    undetermined_->addItem(QString("(none: %1)").arg(defaultUndetermined().join(", ")), QString());
    for (const Variant& var : kVariants) undetermined_->addItem(QString("Undetermined Fate: %1").arg(var.name), var.name);
    auto* undHint = new QLabel("An Undetermined Fate opens extra Fate slots, drawn next to it on the board. They do not "
                               "count toward the 9 Micro and 4 Medium Fates.");
    undHint->setWordWrap(true);
    undLayout->addWidget(undetermined_);
    undLayout->addWidget(undHint);
    side->addWidget(undPage_);
    auto* variantCards = new TileCards(undetermined_->view(), [this](const QModelIndex& item) {
        Card c;
        variantCard(item, c);
        return c;
    });
    rehovers_.push_back([variantCards] { return variantCards->rehover(); });

    extraPage_ = new QWidget;
    auto* extraLayout = new QVBoxLayout(extraPage_);
    extraLayout->setContentsMargins(0, 0, 0, 0);
    extraText_ = new QLabel;
    extraText_->setObjectName("extraText");
    extraText_->setWordWrap(true);
    extraText_->setTextFormat(Qt::RichText);
    extraRoll_ = new RollEditor;
    extraLayout->addWidget(extraText_);
    extraLayout->addWidget(extraRoll_);
    side->addWidget(extraPage_);

    // The Fate inventory: the slot's Fates as tiles in their kind's colour, a search over names and lines, and for
    // a Medium slot a tab per kind. Clicking a tile puts that Fate in the slot.
    inventory_ = new QWidget;
    auto* invLayout = new QVBoxLayout(inventory_);
    invLayout->setContentsMargins(0, 6, 0, 0);
    auto* invHead = new QHBoxLayout;
    invHead->addWidget(head("Fate inventory"));
    invHead->addStretch(1);
    fateRemove_ = new QPushButton;
    fateRemove_->setObjectName("fateRemove");
    invHead->addWidget(fateRemove_);
    invLayout->addLayout(invHead);
    fateSearch_ = new QLineEdit;
    fateSearch_->setObjectName("fateSearch");
    fateSearch_->setPlaceholderText("Search Fates by name or affix");
    fateSearch_->setClearButtonEnabled(true);
    invLayout->addWidget(fateSearch_);
    fateKinds_ = new QTabBar;
    fateKinds_->setObjectName("fateKinds");
    fateKinds_->setExpanding(true);
    for (const auto& [tab, kind] : {std::pair{"All", ""}, {"Medium", "Medium Fate"}, {"Kismet", "Kismet"}, {"Dual", "Dual Kismet"}})
        fateKinds_->setTabData(fateKinds_->addTab(tab), QString(kind));
    invLayout->addWidget(fateKinds_);
    fateList_ = new FateList;
    fateList_->setObjectName("fateInventory");
    // Tiles in rows, as many to a row as fit, each with its picture and whole name (FateTileDelegate).
    fateList_->setViewMode(QListView::ListMode);
    fateList_->setFlow(QListView::LeftToRight);
    fateList_->setWrapping(true);
    fateList_->setResizeMode(QListView::Adjust);
    fateList_->setMovement(QListView::Static);
    fateList_->setGridSize(FateTileDelegate::kTile);
    fateList_->setUniformItemSizes(true);
    fateList_->setItemDelegate(new FateTileDelegate(fateList_));
    fateList_->setMouseTracking(true);
    fateList_->viewport()->setAttribute(Qt::WA_Hover);
    fateList_->setMinimumHeight(300);
    invLayout->addWidget(fateList_, 1);
    auto* fateCards = new TileCards(fateList_, [this](const QModelIndex& item) {
        const QString shown = item.data(Qt::UserRole).toString();
        const std::string name = shown.toStdString();
        const nlohmann::json* f = fateNamed(fates_, name);
        QStringList lines;
        if (f)
            for (const QString& l : jsonLines((*f)["lines"]))
                for (const QString& part : l.split(" | "))
                    if (!part.trimmed().isEmpty()) lines << part.trimmed();
        Card card{qs(name), {}, f ? qs(f->value("rarity", "")) : QString(), fateImage(name), lines, true};
        addDps(card, fateKey(shown), [this, shown] { return fateAsk(shown); });
        card.notes.push_back({"Click to put it in this slot", kNoteHint});
        return card;
    });
    rehovers_.push_back([fateCards] { return fateCards->rehover(); });
    side->addWidget(inventory_, 10);

    connect(fateSearch_, &QLineEdit::textChanged, this, [this] { filterInventory(); });
    connect(fateKinds_, &QTabBar::currentChanged, this, [this] { filterInventory(); });
    for (QPushButton* remove : {pactRemove_, fateRemove_}) {
        auto* card = new WidgetCard(remove, [this, remove]() -> std::optional<Card> {
            Card c;
            if (!removeCard(remove, c)) return std::nullopt;
            return c;
        });
        rehovers_.push_back([card] { return card->rehover(); });
    }
    connect(fateList_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (updating_ || !item) return;
        pickedFate_ = item->data(Qt::UserRole).toString();
        detailsEdited(fateList_);
    });
    connect(fateRemove_, &QPushButton::clicked, this, [this] {
        if (updating_) return;
        pickedFate_.clear();
        detailsEdited(fateList_);
    });

    lines_ = new QLabel;
    lines_->setWordWrap(true);
    lines_->setTextFormat(Qt::RichText);
    side->addWidget(lines_);
    warnings_ = new QLabel;
    warnings_->setWordWrap(true);
    warnings_->setStyleSheet("color: #e05555");
    side->addWidget(warnings_);
    side->addStretch(1);
    auto* sideBox = new QWidget;
    sideBox->setLayout(side);
    sideBox->setMinimumWidth(320);
    outer->addWidget(sideBox, 2);

    connect(undetermined_, &QComboBox::currentIndexChanged, this, [this] {
        if (!updating_) detailsEdited(undetermined_);
    });
    connect(levels_, &QButtonGroup::idClicked, this, [this] {
        if (!updating_) detailsEdited(levels_);
    });
    connect(pactSearch_, &QLineEdit::textChanged, this, [this] { filterPacts(); });
    connect(pactKinds_, &QTabBar::currentChanged, this, [this] { filterPacts(); });
    connect(pactList_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (updating_ || !item) return;
        pickedPact_ = item->data(Qt::UserRole).toString();
        detailsEdited(pactList_);
    });
    connect(pactRemove_, &QPushButton::clicked, this, [this] {
        if (!updating_) detailsEdited(pactRemove_);
    });
    connect(customLines_, &QPlainTextEdit::textChanged, this, [this] {
        if (!updating_) detailsEdited(customLines_);
    });
    for (RollEditor* roll : {roll_, extraRoll_})
        connect(roll, &RollEditor::changed, this, [this, roll] {
            if (!updating_) detailsEdited(roll);
        });
}

void PactEditor::setBuild(nlohmann::json* build) {
    build_ = build;
    hoverKey_.clear();
    if (!build_) return;
    nlohmann::json& list = (*build_)["pactspirits"];
    if (!list.is_array()) list = nlohmann::json::array();
    // Older build files: entries with lines but no kind stay as written (custom lines).
    for (auto& p : list)
        if (!p.contains("kind")) p["kind"] = "custom";
    while (list.size() < 3) list.push_back({{"name", ""}, {"kind", "custom"}, {"lines", nlohmann::json::array()}});
    finish();
    select(pick_);
}

nlohmann::json& PactEditor::entry(int i) { return (*build_)["pactspirits"][i]; }
const nlohmann::json& PactEditor::entry(int i) const { return (*build_)["pactspirits"][i]; }

void PactEditor::toggleActive(const Pick& pick) {
    if (!build_ || pick.part == Part::Portrait) return;
    const nlohmann::json& p = entry(pick.pact);
    if (p.value("kind", "") != "pact" || !pacts_.contains(p.value("name", ""))) return;
    // The Undetermined Fate's nodes switch by themselves, while the major node is on; an Undetermined Fate has no
    // effect of its own to switch.
    const bool hasVariant = variantNamed(p.value("undetermined", nlohmann::json::object()).value("variant", "")) != nullptr;
    if ((pick.part == Part::Undetermined || pick.part == Part::Extra) &&
        (!majorActive(p) || (pick.part == Part::Undetermined) == hasVariant))
        return;
    select(pick);
    detailsEdited(board_);
}

void PactEditor::select(const Pick& pick) {
    pick_ = pick;
    // A place that no longer exists (another Pactspirit, a smaller Undetermined Fate) falls back to the portrait.
    if (build_) {
        const auto views = board_->views();
        if (std::none_of(views.begin(), views.end(), [&](const NodeView& v) { return v.pick == pick_; }))
            pick_ = {pick.pact, Part::Portrait, 0};
    }
    showDetails();
    board_->update();
}

void PactEditor::showDetails() {
    if (!build_) return;
    const bool wasUpdating = updating_;
    updating_ = true;
    const nlohmann::json& p = entry(pick_.pact);
    const std::string name = p.value("name", "");
    const bool chosen = p.value("kind", "") == "pact" && pacts_.contains(name);
    const bool custom = !chosen && (!name.empty() || !p.value("lines", nlohmann::json::array()).empty());
    const bool portrait = pick_.part == Part::Portrait || pick_.part == Part::Major;
    pactPage_->setVisible(portrait);
    customPage_->setVisible(portrait && custom);
    nodePage_->setVisible(pick_.part == Part::Node);
    undPage_->setVisible(pick_.part == Part::Undetermined);
    extraPage_->setVisible(pick_.part == Part::Extra);
    QString where = QString("Pactspirit %1").arg(pick_.pact + 1) + (name.empty() ? QString() : ": " + qs(name));

    // The chosen Pactspirit's head, level buttons and major node, and its tile marked in the inventory.
    const int lv = std::clamp(p.value("level", 6), 1, 6);
    const QPixmap face = chosen ? pactspiritImage(name) : QPixmap();
    pactPicture_->setPixmap(face.isNull() ? QPixmap()
                                          : face.scaled(pactPicture_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    pactPicture_->setText(face.isNull() ? (custom ? "?" : "+") : QString());
    pactPicture_->setStyleSheet(QString("QLabel { border: 2px solid %1; border-radius: 32px; color: #f0cf7a; font-size: 26px; "
                                        "background: qradialgradient(cx:0.5, cy:0.45, radius:0.7, stop:0 #2c3c6c, stop:1 #0e162e); }")
                                    .arg(chosen ? rarityColour(pacts_[name].value("rarity", "")).name() : QString("#46598f")));
    pactName_->setText(QString("<span style=\"font-size: 15px; font-weight: bold\">%1</span>")
                           .arg(chosen   ? qs(name).toHtmlEscaped()
                                                   : custom ? (name.empty() ? QString("Custom affixes") : qs(name).toHtmlEscaped())
                                                            : QString("No Pactspirit")));
    pactInfo_->setText(chosen   ? QString("%1  |  %2").arg(qs(pacts_[name].value("rarity", "")), qs(pacts_[name].value("type", "")))
                       : custom ? QString("Custom affixes from an older build file, typed below")
                                : QString("Pick one from the inventory below"));
    levelRow_->setEnabled(chosen);
    if (QAbstractButton* b = levels_->button(lv)) b->setChecked(true);
    major_->setText(chosen ? "<b>Major node</b><br>" +
                                 jsonLines(pacts_[name]["levels"].value(std::to_string(lv), nlohmann::json::array()))
                                     .join("\n")
                                     .toHtmlEscaped()
                                     .replace("\n", "<br>")
                           : QString());
    major_->setVisible(chosen);
    pactRemove_->setEnabled(chosen || custom);
    pactList_->clearSelection();
    for (int i = 0; i < pactList_->count(); ++i)
        if (chosen && pactList_->item(i)->data(Qt::UserRole).toString() == qs(name)) pactList_->item(i)->setSelected(true);
    customLines_->setPlainText(jsonLines(p.value("lines", nlohmann::json::array())).join('\n'));

    // The Fate in a slot: its name in its kind's colour and its rolls in the slot's editor (hidden when empty).
    auto showFate = [&](RollEditor* roll, const nlohmann::json& saved) -> QString {
        const QString fate = saved.is_object() ? qs(saved.value("name", "")) : QString();
        const nlohmann::json* f = fateNamed(fates_, fate.toStdString());
        QStringList texts;
        if (f) texts = jsonLines((*f)["lines"]);
        std::vector<double> values;
        if (saved.is_object())
            for (const auto& v : saved.value("values", nlohmann::json::array())) values.push_back(v.get<double>());
        roll->setText(texts.join(" | "), values);
        roll->setVisible(f != nullptr);
        return f ? QString("<b>Fate in this slot:</b> <span style=\"color: %1\">%2</span>")
                       .arg(fateColour(f->value("kind", "")).name(), fate.toHtmlEscaped())
                 : QString();
    };
    const bool fateSlot = (chosen && pick_.part == Part::Node) || pick_.part == Part::Extra;
    inventory_->setVisible(fateSlot);
    if (pick_.part == Part::Major) where += " - major node";
    if (chosen && pick_.part == Part::Node) {
        const auto nodes = branchNodes(pacts_[name]);
        const int n = pick_.index;
        const bool medium = n >= 6;
        where += medium ? QString(" - Medium node %1").arg(n - 5) : QString(" - Micro node %1").arg(n + 1);
        const auto fates = p.value("fates", nlohmann::json::object());
        const std::string key = std::to_string(n);
        const nlohmann::json saved = fates.contains(key) ? fates[key] : nlohmann::json();
        const QString fate = showFate(roll_, saved);
        // The slot shows what is in it: its Fate, or the original node while it has none.
        nodeText_->setText(!fate.isEmpty()
                               ? fate
                               : "<b>Original node:</b> " + qs(nodes[n]->value("name", "")).toHtmlEscaped() + "<br>" +
                                     jsonLines((*nodes[n])["lines"]).join("<br>").toHtmlEscaped().replace("&lt;br&gt;", "<br>") +
                                     QString("<br><i>Pick a %1 below to replace it.</i>")
                                         .arg(medium ? "Medium Fate, Kismet or Dual Kismet" : "Micro Fate"));
        fateRemove_->setText("Restore original node");
        fateRemove_->setEnabled(!fate.isEmpty());
        showInventory(medium ? "medium" : "micro", saved.is_object() ? qs(saved.value("name", "")) : QString());
    }
    const nlohmann::json und = p.value("undetermined", nlohmann::json::object());
    const Variant* var = variantNamed(und.value("variant", ""));
    if (pick_.part == Part::Undetermined) {
        where += " - Undetermined slot";
        undetermined_->setCurrentIndex(var ? std::max(0, undetermined_->findData(qs(var->name))) : 0);
    }
    if (var && pick_.part == Part::Extra) {
        const int e = pick_.index;
        const bool medium = e < var->medium;
        where += QString(" - extra %1 Fate slot").arg(medium ? "Medium" : "Micro");
        const auto openSlots = und.value("slots", nlohmann::json::array());
        const nlohmann::json saved = e < static_cast<int>(openSlots.size()) ? openSlots[e] : nlohmann::json();
        const QString fate = showFate(extraRoll_, saved);
        extraText_->setText(!fate.isEmpty() ? fate
                                            : QString("<i>Empty. Pick a %1 below to put it here.</i>")
                                                  .arg(medium ? "Medium Fate, Kismet or Dual Kismet" : "Micro Fate"));
        fateRemove_->setText("Empty the slot");
        fateRemove_->setEnabled(!fate.isEmpty());
        showInventory(medium ? "medium" : "micro", saved.is_object() ? qs(saved.value("name", "")) : QString());
    }
    if (chosen && (pick_.part == Part::Major || pick_.part == Part::Node) &&
        (pick_.part == Part::Major ? kMajorStep : chainStep(pick_.index)) >= activeSteps(p))
        where += " (deactivated)";
    if (chosen && ((pick_.part == Part::Extra && !undeterminedActive(p, pick_.index)) ||
                   (pick_.part == Part::Undetermined && !variantNamed(p.value("undetermined", nlohmann::json::object()).value("variant", "")) &&
                    !undeterminedActive(p, -1))))
        where += " (deactivated)";
    title_->setText(where);
    // The Pactspirit's lines by node kind, matching lines summed in each.
    QString text;
    auto section = [&](const QString& head, const QStringList& lines) {
        if (lines.isEmpty()) return;
        text += (text.isEmpty() ? "" : "<br>") + QString("<b>%1</b><br>").arg(head.toHtmlEscaped()) +
                consolidated(lines).join("\n").toHtmlEscaped().replace("\n", "<br>");
    };
    if (pick_.pact < static_cast<int>(groups_.size()) && !groups_[pick_.pact].empty()) {
        for (const auto& [head, lines] : groups_[pick_.pact]) section(head, lines);
    } else {
        section("Affixes from this Pactspirit", jsonLines(p.value("lines", nlohmann::json::array())));
    }
    lines_->setText(text);
    updating_ = wasUpdating;
}

// Fills the inventory with the Fates a slot takes (only when the slot kind changes, so the search stays) and marks
// the one in the slot.
void PactEditor::showInventory(const std::string& slot, const QString& current) {
    if (slot != inventorySlot_) {
        inventorySlot_ = slot;
        fateList_->clear();
        for (const auto& f : fates_) {
            if (f.value("slot", "") != slot) continue;
            const std::string name = f.value("name", "");
            const std::string kind = f.value("kind", "");
            // The tile shows the name without its kind ("Micro Fate: "); the kind is its colour.
            QString shown = qs(name);
            if (const qsizetype colon = shown.indexOf(": "); colon >= 0) shown = shown.mid(colon + 2);
            auto* item = new QListWidgetItem(QIcon(fateImage(name)), shown, fateList_);
            const QStringList lines = jsonLines(f["lines"]);
            item->setData(Qt::UserRole, qs(name));
            item->setData(Qt::UserRole + 1, qs(kind));
            item->setData(Qt::UserRole + 2, (qs(name) + "\n" + lines.join("\n")).toLower());
            item->setForeground(fateColour(kind));
            item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        }
        fateKinds_->setVisible(slot == "medium");
        fateKinds_->setCurrentIndex(0);
        filterInventory();
    }
    fateList_->clearSelection();
    for (int i = 0; i < fateList_->count(); ++i)
        if (fateList_->item(i)->data(Qt::UserRole).toString() == current) fateList_->item(i)->setSelected(true);
}

// Hides the tiles that miss the search (every word must be in the name or a line) or the chosen kind.
void PactEditor::filterInventory() {
    const QStringList words = fateSearch_->text().toLower().split(' ', Qt::SkipEmptyParts);
    const QString kind = inventorySlot_ == "medium" ? fateKinds_->tabData(fateKinds_->currentIndex()).toString() : QString();
    for (int i = 0; i < fateList_->count(); ++i) {
        QListWidgetItem* item = fateList_->item(i);
        const QString text = item->data(Qt::UserRole + 2).toString();
        bool shown = kind.isEmpty() || item->data(Qt::UserRole + 1).toString() == kind;
        for (const QString& w : words) shown = shown && text.contains(w);
        item->setHidden(!shown);
    }
}

// Hides the Pactspirits that miss the search (every word in the name or an affix) or the chosen type.
void PactEditor::filterPacts() {
    const QStringList words = pactSearch_->text().toLower().split(' ', Qt::SkipEmptyParts);
    const QString kind = pactKinds_->tabData(pactKinds_->currentIndex()).toString();
    for (int i = 0; i < pactList_->count(); ++i) {
        QListWidgetItem* item = pactList_->item(i);
        const QString type = item->data(Qt::UserRole + 1).toString();
        bool listed = true;
        for (const auto& [tab, k] : kPactKinds) listed = listed && (QString(k).isEmpty() || k == std::string("other") || type != k);
        bool shown = kind.isEmpty() || (kind == "other" ? listed : type == kind);
        const QString text = item->data(Qt::UserRole + 2).toString();
        for (const QString& w : words) shown = shown && text.contains(w);
        item->setHidden(!shown);
    }
}

int PactEditor::level() const { return std::max(1, levels_->checkedId()); }

void PactEditor::detailsEdited(QObject* from) {
    if (!build_) return;
    nlohmann::json& p = entry(pick_.pact);
    if (from == pactList_ || from == pactRemove_ || from == levels_ || from == customLines_) {
        // What the portrait now holds: an inventory pick, custom affixes, nothing, or (level, typed lines) the same.
        const bool isPact = p.value("kind", "") == "pact" && pacts_.contains(p.value("name", ""));
        const bool isCustom = !isPact && (!p.value("name", "").empty() || !p.value("lines", nlohmann::json::array()).empty());
        const QString chosenPact = from == pactList_     ? pickedPact_
                                   : from == pactRemove_ ? QString()
                                   : isPact              ? qs(p.value("name", ""))
                                   : isCustom            ? QString("custom")
                                                         : QString();
        if (chosenPact.isEmpty()) {
            p = {{"name", ""}, {"kind", "custom"}, {"lines", nlohmann::json::array()}};
        } else if (chosenPact == "custom") {
            if (p.value("kind", "") == "pact") p = {{"name", p.value("name", "")}, {"kind", "custom"}};
            nlohmann::json lines = nlohmann::json::array();
            if (from == customLines_)
                for (const QString& l : customLines_->toPlainText().split('\n'))
                    if (!l.trimmed().isEmpty()) lines.push_back(l.trimmed().toStdString());
            p["lines"] = lines;
        } else if (p.value("name", "") != chosenPact.toStdString() || p.value("kind", "") != "pact") {
            choosePact(p, chosenPact.toStdString());
        } else if (from == levels_) {
            p["level"] = level();
        }
    } else if (from == fateList_ || from == roll_ || from == extraRoll_) {
        // The slot being edited: a branch node's entry in "fates", or an extra slot of the Undetermined Fate.
        nlohmann::json* slot = nullptr;
        if (pick_.part == Part::Node) {
            if (!p.contains("fates")) p["fates"] = nlohmann::json::object();
            slot = &p["fates"][std::to_string(pick_.index)];
        } else {
            nlohmann::json& openSlots = p["undetermined"]["slots"];
            while (static_cast<int>(openSlots.size()) <= pick_.index) openSlots.push_back(nullptr);
            slot = &openSlots[pick_.index];
        }
        const QString current = slot->is_object() ? qs(slot->value("name", "")) : QString();
        if (from == fateList_ && pickedFate_ == current) {   // the Fate already there keeps its rolls
            if (pick_.part == Part::Node && current.isEmpty()) p["fates"].erase(std::to_string(pick_.index));
            return;
        }
        if (from != fateList_) {
            if (!current.isEmpty()) (*slot)["values"] = (from == roll_ ? roll_ : extraRoll_)->values();
        } else if (pickedFate_.isEmpty()) {
            if (pick_.part == Part::Node) p["fates"].erase(std::to_string(pick_.index));
            else *slot = nullptr;
        } else {   // a new Fate starts from its default rolls
            *slot = {{"name", pickedFate_.toStdString()}, {"values", nlohmann::json::array()}};
        }
        if (pick_.part == Part::Node && p["fates"].contains(std::to_string(pick_.index)) &&
            p["fates"][std::to_string(pick_.index)].is_null())
            p["fates"].erase(std::to_string(pick_.index));
    } else if (from == board_) {   // a right-click on the chain, or on one of the Undetermined Fate's nodes
        if (pick_.part == Part::Undetermined) switchUndetermined(p, -1);
        else if (pick_.part == Part::Extra) switchUndetermined(p, pick_.index);
        else switchChain(p, pick_.part == Part::Major ? kMajorStep : chainStep(pick_.index));
    } else if (from == undetermined_) {
        const QString variant = undetermined_->currentData().toString();
        if (p.value("undetermined", nlohmann::json::object()).value("variant", "") != variant.toStdString()) setVariant(p, variant);
    }
    finish();
    select(pick_);
    emit changed();
    rehover();   // the card under the pointer, for the build as it is now
}

// Recomputes lines for the whole page (Dual Kismets depend on all three) and the warnings.
void PactEditor::finish() {
    hoverKey_.clear();
    writeLines(*build_, pacts_, fates_, &groups_);
    const QStringList issues = problems(*build_, fates_);
    warnings_->setText(issues.join("\n"));
    warnings_->setVisible(!issues.isEmpty());
    board_->update();
}

// ---- Hover DPS (owner, 2026-11-22: as the Talent page's) ----

void PactEditor::setDpsFunction(std::function<double(const nlohmann::json&)> dps) {
    dpsOf_ = dps;
    dpsAsker_->setDps(std::move(dps));
    hoverKey_.clear();
}

void PactEditor::waitForDps() { dpsAsker_->wait(); }

PactEditor::~PactEditor() { waitForDps(); }

void PactEditor::leaveEvent(QEvent* e) {
    hoverKey_.clear();   // another tab may change the build before the pointer comes back
    QWidget::leaveEvent(e);
}

void PactEditor::hideEvent(QHideEvent* e) {
    hoverKey_.clear();
    HoverCard::hideCard();
    QWidget::hideEvent(e);
}

nlohmann::json PactEditor::withEntry(int pact, const std::function<void(nlohmann::json&)>& edit) const {
    nlohmann::json after = *build_;
    edit(after["pactspirits"][pact]);
    writeLines(after, pacts_, fates_);   // the engine reads the lines, and Dual Kismets need the whole page
    return after;
}

// The build first, then one variant per line; nothing when there is no line.
namespace {
struct AskBuilder {
    const nlohmann::json& build;
    int pact;
    DpsAsk ask;
    std::function<nlohmann::json(int, const std::function<void(nlohmann::json&)>&)> with;
    void add(const QString& label, const std::function<void(nlohmann::json&)>& edit) {
        if (ask.builds.empty()) ask.builds.push_back(build);
        ask.labels << label;
        ask.builds.push_back(with(pact, edit));
    }
};
}  // namespace

DpsAsk PactEditor::placeAsk(const Pick& pick) const {
    if (!build_ || pick.pact < 0 || pick.pact > 2) return {};
    AskBuilder a{*build_, pick.pact, {}, [this](int i, const auto& edit) { return withEntry(i, edit); }};
    const nlohmann::json& p = entry(pick.pact);
    const bool chosen = p.value("kind", "") == "pact" && pacts_.contains(p.value("name", ""));
    const auto empty = [](nlohmann::json& e) { e = emptyEntry(); };
    const auto restore = [pick](nlohmann::json& e) { putFate(e, pick, {}); };
    switch (pick.part) {
    case Part::Portrait:
        if (chosen) a.add("Removing this Pactspirit: %1 DPS", empty);
        else if (!p.value("lines", nlohmann::json::array()).empty()) a.add("Removing these affixes: %1 DPS", empty);
        break;
    case Part::Major:
        if (chosen)
            a.add(majorActive(p) ? "Deactivating this node alone: %1 DPS" : "Activating this node alone: %1 DPS",
                  [](nlohmann::json& e) { e["alone_step"] = kMajorStep; });
        break;
    case Part::Node:
        if (chosen) {
            const bool on = nodeActive(p, pick.index);
            a.add(on ? "Deactivating this node alone: %1 DPS" : "Activating this node alone: %1 DPS",
                  [pick](nlohmann::json& e) { e["alone_step"] = chainStep(pick.index); });
            if (on && !fateIn(p, pick).isEmpty()) a.add("Restoring the original node: %1 DPS", restore);
        }
        break;
    case Part::Undetermined:
        if (chosen && majorActive(p) && variantNamed(p.value("undetermined", nlohmann::json::object()).value("variant", "")))
            a.add("Removing the Undetermined Fate: %1 DPS", [](nlohmann::json& e) { setVariant(e, {}); });
        else if (chosen && majorActive(p))
            a.add(undeterminedOff(p, -1) ? "Activating this node alone: %1 DPS" : "Deactivating this node alone: %1 DPS",
                  [](nlohmann::json& e) { switchUndetermined(e, -1); });
        break;
    case Part::Extra:
        if (chosen && majorActive(p) && !fateIn(p, pick).isEmpty()) {
            a.add(undeterminedOff(p, pick.index) ? "Activating this node alone: %1 DPS" : "Deactivating this node alone: %1 DPS",
                  [pick](nlohmann::json& e) { switchUndetermined(e, pick.index); });
            if (!undeterminedOff(p, pick.index)) a.add("Emptying the slot: %1 DPS", restore);
        }
        break;
    }
    return a.ask;
}

// A Pactspirit put on the selected portrait, as a click in the Pactspirit inventory (choosePact).
DpsAsk PactEditor::pactAsk(const QString& name) const {
    if (!build_ || (pick_.part != Part::Portrait && pick_.part != Part::Major) || !pacts_.contains(name.toStdString())) return {};
    const nlohmann::json& p = entry(pick_.pact);
    if (p.value("kind", "") == "pact" && qs(p.value("name", "")) == name) return {};
    AskBuilder a{*build_, pick_.pact, {}, [this](int i, const auto& edit) { return withEntry(i, edit); }};
    a.add("Putting it on this portrait: %1 DPS", [name](nlohmann::json& e) { choosePact(e, name.toStdString()); });
    return a.ask;
}

// A Fate put in the selected slot (empty: the slot's own effect back, or the slot emptied).
DpsAsk PactEditor::fateAsk(const QString& fate) const {
    if (!build_) return {};
    const nlohmann::json& p = entry(pick_.pact);
    const bool chosen = p.value("kind", "") == "pact" && pacts_.contains(p.value("name", ""));
    const bool slot = chosen && (pick_.part == Part::Node ||
                                 (pick_.part == Part::Extra &&
                                  variantNamed(p.value("undetermined", nlohmann::json::object()).value("variant", ""))));
    if (!slot || fateIn(p, pick_) == fate) return {};
    AskBuilder a{*build_, pick_.pact, {}, [this](int i, const auto& edit) { return withEntry(i, edit); }};
    const Pick at = pick_;
    a.add(!fate.isEmpty()                ? "Putting it in this slot: %1 DPS"
          : at.part == Part::Node        ? "Restoring the original node: %1 DPS"
                                         : "Emptying the slot: %1 DPS",
          [at, fate](nlohmann::json& e) { putFate(e, at, fate); });
    return a.ask;
}

DpsAsk PactEditor::levelAsk(int lv) const {
    if (!build_ || lv < 1 || lv > 6) return {};
    const nlohmann::json& p = entry(pick_.pact);
    if (p.value("kind", "") != "pact" || !pacts_.contains(p.value("name", "")) || std::clamp(p.value("level", 6), 1, 6) == lv) return {};
    AskBuilder a{*build_, pick_.pact, {}, [this](int i, const auto& edit) { return withEntry(i, edit); }};
    a.add(QString("Setting it to level %1: ").arg(lv) + "%1 DPS", [lv](nlohmann::json& e) { e["level"] = lv; });
    return a.ask;
}

// An Undetermined Fate chosen in the selected Undetermined slot, its extra slots empty (empty: none, the +6% back).
DpsAsk PactEditor::variantAsk(const QString& variant) const {
    if (!build_ || pick_.part != Part::Undetermined) return {};
    const nlohmann::json& p = entry(pick_.pact);
    if (p.value("kind", "") != "pact" || !pacts_.contains(p.value("name", ""))) return {};
    const Variant* now = variantNamed(p.value("undetermined", nlohmann::json::object()).value("variant", ""));
    if ((now ? QString(now->name) : QString()) == variant) return {};
    AskBuilder a{*build_, pick_.pact, {}, [this](int i, const auto& edit) { return withEntry(i, edit); }};
    a.add("Choosing it: %1 DPS", [variant](nlohmann::json& e) { setVariant(e, variant); });
    return a.ask;
}

QString PactEditor::syncText(const DpsAsk& ask) const {
    return dpsOf_ ? dpsLinesText(dpsLines(ask, dpsOfAll(ask, dpsOf_))) : QString();
}
QString PactEditor::placeDpsText(const Pick& pick) const { return syncText(placeAsk(pick)); }
QString PactEditor::pactDpsText(const QString& name) const { return syncText(pactAsk(name)); }
QString PactEditor::fateDpsText(const QString& fate) const { return syncText(fateAsk(fate)); }
QString PactEditor::levelDpsText(int level) const { return syncText(levelAsk(level)); }
QString PactEditor::variantDpsText(const QString& variant) const { return syncText(variantAsk(variant)); }

std::optional<QString> PactEditor::askPlaceDps(const Pick& pick) {
    if (!dpsOf_ || !build_) return QString();
    const std::optional<DpsLines> lines = dpsAsker_->ask(*build_, placeKey(pick), [&] { return placeAsk(pick); });
    if (!lines) return std::nullopt;
    return dpsLinesText(*lines);
}

QPoint PactEditor::boardPoint(const Pick& pick) const { return board_->pointOf(pick); }

QString PactEditor::fateKey(const QString& fate) const {
    return QString("fate:%1:%2:%3:%4").arg(pick_.pact).arg(static_cast<int>(pick_.part)).arg(pick_.index).arg(fate);
}

void PactEditor::addDps(Card& card, const QString& key, const std::function<DpsAsk()>& make) {
    if (!dpsOf_ || !build_) return;
    // Asked once per hover: the pointer moving over the same place keeps its lines (or keeps waiting for them).
    if (key != hoverKey_) {
        hoverKey_ = key;
        hoverLines_ = dpsAsker_->ask(*build_, key, make);
    }
    if (!hoverLines_) return;
    for (const DpsLine& l : *hoverLines_) {
        const QString colour = dpsColourName(l.change);
        card.dps.push_back({l.text(), colour.isEmpty() ? QColor(200, 204, 214) : QColor(colour)});
    }
}

void PactEditor::rehover() {
    hoverKey_.clear();
    if (!HoverCard::instance().isVisible()) return;
    for (const auto& again : rehovers_)
        if (again()) return;
}

// A level button's card: the major node at that level, and the DPS change of setting it.
bool PactEditor::levelCard(int lv, Card& card) {
    if (!build_) return false;
    const nlohmann::json& p = entry(pick_.pact);
    const std::string name = p.value("name", "");
    if (p.value("kind", "") != "pact" || !pacts_.contains(name)) return false;
    card = {QString("Level %1").arg(lv), "Major node", {}, pactNodeImage(name, 10),
            jsonLines(pacts_[name]["levels"].value(std::to_string(lv), nlohmann::json::array()))};
    addDps(card, QString("level:%1:%2").arg(pick_.pact).arg(lv), [this, lv] { return levelAsk(lv); });
    card.notes.push_back({std::clamp(p.value("level", 6), 1, 6) == lv ? "Its level now" : "Click to set it", kNoteHint});
    return true;
}

// An Undetermined Fate's entry in its dropdown: the slots it opens, and the DPS change of choosing it.
void PactEditor::variantCard(const QModelIndex& item, Card& card) {
    const QString variant = item.data(Qt::UserRole).toString();
    const Variant* v = variantNamed(variant.toStdString());
    QStringList adds;
    if (v && v->medium) adds << QString("Adds %1 Medium Destiny Slot(s)").arg(v->medium);
    if (v && v->micro) adds << QString("Adds %1 Micro Destiny Slot(s)").arg(v->micro);
    card = v ? Card{"Undetermined Fate", qs(v->name), "Ultimate", fateImage("Undetermined Fate"), adds, true}
             : Card{"Undetermined slot", "Empty: its own effect", {}, {}, defaultUndetermined()};
    addDps(card, QString("variant:%1:%2").arg(pick_.pact).arg(variant), [this, variant] { return variantAsk(variant); });
}

// Remove (the Pactspirit) and the Fate inventory's Restore / Empty button: the DPS change of a click.
bool PactEditor::removeCard(QPushButton* remove, Card& card) {
    if (!build_ || !remove->isEnabled()) return false;
    if (remove == pactRemove_) {
        const Pick portrait{pick_.pact, Part::Portrait, 0};
        card = {"Remove", QString("Pactspirit %1").arg(pick_.pact + 1), {}, {}, {}};
        addDps(card, placeKey(portrait), [this, portrait] { return placeAsk(portrait); });
    } else {
        card = {remove->text(), fateIn(entry(pick_.pact), pick_), {}, {}, {}};
        addDps(card, fateKey(QString()), [this] { return fateAsk(QString()); });
    }
    return true;
}
