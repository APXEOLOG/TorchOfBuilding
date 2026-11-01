#include "PactEditor.h"
#include "Searchable.h"

#include "CraftDialog.h"
#include "GameImages.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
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
constexpr const char* kDefaultUndetermined = "+6% damage";   // the slot's effect without an Undetermined Fate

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
        const nlohmann::json fates = p.value("fates", nlohmann::json::object());   // items() needs a living object
        for (const auto& [k, f] : fates.items()) ++counts[f.value("name", "")];
        for (const auto& f : p.value("undetermined", nlohmann::json::object()).value("slots", nlohmann::json::array()))
            if (f.is_object()) ++counts[f.value("name", "")];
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

void PactEditor::writeLines(nlohmann::json& build, const nlohmann::json& pacts, const nlohmann::json& fates) {
    const auto counts = fateCounts(build);
    std::map<std::string, int> seen;
    auto active = [&](const nlohmann::json& chosen) {
        const std::string name = chosen.value("name", "");
        const nlohmann::json* f = fateNamed(fates, name);
        // A Dual Kismet needs a second copy on the page, and a pair gives its effect once (owner): it is written
        // with the second copy of each pair.
        return f && (f->value("kind", "") != "Dual Kismet" || (counts.at(name) >= 2 && ++seen[name] % 2 == 0));
    };
    for (auto& p : build["pactspirits"]) {
        if (p.value("kind", "") != "pact" || !pacts.contains(p.value("name", ""))) continue;
        const auto& pact = pacts[p.value("name", "")];
        QStringList lines;
        // Major node at the Pactspirit's level.
        const std::string level = std::to_string(std::clamp(p.value("level", 6), 1, 6));
        addLines(lines, pact["levels"].value(level, nlohmann::json::array()));
        const auto nodes = branchNodes(pact);
        const auto chosen = p.value("fates", nlohmann::json::object());
        // The Undetermined Fate's slots are part of the branch (owner, 2026-11-01).
        const auto und = p.value("undetermined", nlohmann::json::object());
        const bool undetermined = variantNamed(und.value("variant", "")) != nullptr;
        std::vector<nlohmann::json> branchFates;
        for (const auto& [k, f] : chosen.items()) branchFates.push_back(f);
        if (undetermined)
            for (const auto& f : und.value("slots", nlohmann::json::array()))
                if (f.is_object()) branchFates.push_back(f);
        double microBoost = 0.0;
        for (const auto& f : branchFates)
            for (const QString& l : fateLines(fates, f))
                if (const auto m = microFateBoostPattern().match(l); m.hasMatch()) microBoost += m.captured(1).toDouble();
        auto addFate = [&](const nlohmann::json& f) {
            if (!active(f)) return;
            const nlohmann::json* fate = fateNamed(fates, f.value("name", ""));
            const bool micro = fate && fate->value("slot", "") == "micro";
            for (const QString& l : fateLines(fates, f)) {
                if (microFateBoostPattern().match(l).hasMatch()) continue;   // applied to the Micro Fates
                lines << (micro && microBoost > 0.0 ? scaleNumbers(l, 1.0 + microBoost / 100.0) : l);
            }
        };
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const std::string key = std::to_string(i);
            if (chosen.contains(key)) addFate(chosen[key]);
            else addLines(lines, (*nodes[i])["lines"]);
        }
        if (!undetermined) lines << kDefaultUndetermined;
        else
            for (const auto& f : und.value("slots", nlohmann::json::array()))
                if (f.is_object()) addFate(f);
        nlohmann::json out = nlohmann::json::array();
        for (const QString& l : lines) out.push_back(l.toStdString());
        p["lines"] = out;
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
constexpr int kPathOrder[9] = {0, 1, 6, 2, 3, 7, 4, 5, 8};   // in-game order along the branch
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
const QColor kSelected(79, 195, 247);

struct NodeView {
    PactEditor::Pick pick;
    QPointF at;      // board units
    double radius;
    QColor fill;
    QColor ring;
    bool dashed = false;   // an empty slot, or a Dual Kismet without its pair
    QString tip;
    QString label;   // portraits only
    QString badge;   // the portrait's level
    QPixmap picture;   // the Pactspirit's portrait or the Fate's picture, inside the circle
};

QString tipLines(const QString& title, const QStringList& lines) {
    QString out = "<b>" + title.toHtmlEscaped() + "</b>";
    for (const QString& l : lines) out += "<br>" + l.toHtmlEscaped();
    return out;
}

QStringList jsonLines(const nlohmann::json& lines) {
    QStringList out;
    for (const auto& l : lines) out << qs(l.get<std::string>());
    return out;
}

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
        p->setPen(QPen(selected ? QColor("#c99a4a") : hovered ? QColor("#888888") : QColor("#3a3a3a"), 1.0));
        p->setBrush(selected ? QColor("#5a4a2a") : QColor("#26262a"));
        p->drawRoundedRect(box, 3, 3);
        const int icon = 36;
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
        p->setPen(index.data(Qt::ForegroundRole).value<QBrush>().color());
        p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, text);
        p->restore();
    }

private:
    QListView* view_;
};

// The inventory's list: as many tiles to a row as fit at their narrowest, then each widened to share the row. The
// scroll bar stays, so the width does not change as it comes and goes, and a few pixels are left spare: a row that
// exactly fills the width wraps its last tile, which left a gap down the right side.
class FateList : public QListWidget {
public:
    FateList() { setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn); }

protected:
    void resizeEvent(QResizeEvent* e) override {
        const int width = viewport()->width() - 4;
        const int columns = std::max(1, width / FateTileDelegate::kTile.width());
        setGridSize(QSize(std::max(FateTileDelegate::kTile.width(), width / columns), FateTileDelegate::kTile.height()));
        QListWidget::resizeEvent(e);
    }
};

} // namespace

// The painted page. It asks the editor what each place holds and reports clicks back.
class PactBoard : public QWidget {
public:
    explicit PactBoard(PactEditor* editor) : editor_(editor) {
        setMouseTracking(true);
        setMinimumSize(420, 420);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    std::vector<NodeView> views() const;
    std::vector<std::pair<QPolygonF, bool>> lines() const;   // with whether the Pactspirit is chosen

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;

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
};

std::vector<std::pair<QPolygonF, bool>> PactBoard::lines() const {
    std::vector<std::pair<QPolygonF, bool>> out;
    if (!editor_->build_) return out;
    for (int i = 0; i < 3; ++i) {
        const nlohmann::json& p = editor_->entry(i);
        const bool chosen = p.value("kind", "") == "pact";
        QPolygonF branch;
        branch << turned(kPortrait, i);
        for (int step = 0; step <= 9; ++step) {
            const int node = step < 9 ? kPathOrder[step] : 9;
            for (const auto& [to, corners] : kCorners)
                if (to == node)
                    for (const QPointF& c : corners) branch << turned(c, i);
            branch << turned(node < 9 ? kNodes[node] : kMajor, i);
        }
        out.push_back({branch, chosen});
        if (!chosen) continue;
        QPolygonF extra;
        extra << turned(kMajor, i) << turned(kUndetermined, i);
        const nlohmann::json und = p.value("undetermined", nlohmann::json::object());
        if (const Variant* v = variantNamed(und.value("variant", "")))
            for (int e = 0; e < v->medium + v->micro; ++e) extra << turned(kExtras[e], i);
        out.push_back({extra, true});
    }
    return out;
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
        v.tip = tipLines(slotName + ": " + qs(name), fateLines(editor_->fates_, chosen)) +
                (v.dashed ? "<br><i>Needs a second copy on the pact page</i>" : "");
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
        portrait.tip = tipLines(QString("Pactspirit %1").arg(i + 1), {portrait.label});
        if (chosen) portrait.picture = pactspiritImage(name);
        out.push_back(portrait);
        if (!chosen) continue;
        const nlohmann::json& pact = editor_->pacts_[name];
        const std::string level = std::to_string(std::clamp(p.value("level", 6), 1, 6));
        NodeView major{{i, PactEditor::Part::Major, 0}, turned(kMajor, i), 66, QColor(58, 66, 92), QColor(235, 238, 245)};
        major.tip = tipLines(QString("Major node (level %1)").arg(qs(level)), jsonLines(pact["levels"].value(level, nlohmann::json::array())));
        major.picture = pactNodeImage(name, 10);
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
                v.tip = tipLines(slotName + ": " + qs(nodes[n]->value("name", "")), jsonLines((*nodes[n])["lines"]));
                v.picture = pactNodeImage(name, nodes[n]->value("order", n + 1));
            }
            out.push_back(v);
        }
        const nlohmann::json und = p.value("undetermined", nlohmann::json::object());
        const Variant* var = variantNamed(und.value("variant", ""));
        NodeView slot{{i, PactEditor::Part::Undetermined, 0}, turned(kUndetermined, i), 25,
                      var ? kUndeterminedColour : QColor(70, 72, 84), QColor(200, 205, 215)};
        slot.tip = var ? tipLines(QString("Undetermined Fate: %1").arg(var->name), {"Opens extra Fate slots"})
                       : tipLines("Undetermined slot (empty)", {kDefaultUndetermined});
        slot.picture = pactNodeImage(name, 11);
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
                v.tip = tipLines(slotName + " (empty)", {});
                v.picture = pactNodeImage(name, 12 + e);
            }
            out.push_back(v);
        }
    }
    return out;
}

void PactBoard::paintEvent(QPaintEvent*) {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    // A dark blue page in either theme, as in game.
    QLinearGradient sky(0, 0, width(), height());
    sky.setColorAt(0, QColor(28, 44, 86));
    sky.setColorAt(1, QColor(22, 32, 64));
    g.fillRect(rect(), sky);
    const QTransform t = toWidget();
    const double s = t.m11();
    g.save();
    g.setTransform(t);
    // The central triangle.
    QPolygonF triangle;
    for (int k = 0; k < 3; ++k) triangle << turned(QPointF(0, -235), k);
    g.setPen(Qt::NoPen);
    g.setBrush(QColor(10, 14, 26));
    g.drawPolygon(triangle);
    g.setPen(QPen(QColor(60, 90, 150), 8));
    g.setBrush(Qt::NoBrush);
    g.drawEllipse(QPointF(0, 0), 150, 150);
    for (const auto& [line, chosen] : lines()) {
        g.setPen(QPen(chosen ? QColor(235, 240, 250) : QColor(235, 240, 250, 60), 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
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
        if (!v.badge.isEmpty()) {   // the level, or "+" on an empty portrait
            small.setPixelSize(std::max(13, int(r * (v.badge == "+" ? 0.9 : 0.75))));
            small.setBold(true);
            g.setFont(small);
            g.setPen(v.badge == "+" ? QColor(235, 240, 250) : QColor(255, 220, 60));
            const QRectF box = v.badge == "+" ? QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r)
                                              : QRectF(c.x() - r * 1.3, c.y() - r * 1.35, r, r);
            g.drawText(box, Qt::AlignCenter, v.badge);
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

void PactBoard::mouseMoveEvent(QMouseEvent* e) {
    const auto all = views();
    const NodeView* v = at(e->position(), all);
    setCursor(v ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (v) QToolTip::showText(e->globalPosition().toPoint(), v->tip, this);
    else QToolTip::hideText();
}

void PactBoard::mousePressEvent(QMouseEvent* e) {
    const auto all = views();
    if (const NodeView* v = at(e->position(), all)) editor_->select(v->pick);
}

PactEditor::PactEditor(const nlohmann::json& pacts, const nlohmann::json& fates, QWidget* parent)
    : QWidget(parent), pacts_(pacts), fates_(fates) {
    auto* outer = new QHBoxLayout(this);
    board_ = new PactBoard(this);
    outer->addWidget(board_, 3);

    auto* side = new QVBoxLayout;
    title_ = new QLabel;
    title_->setWordWrap(true);
    title_->setStyleSheet("font-weight: bold; font-size: 14px");
    side->addWidget(title_);

    QStringList battle;
    for (auto it = pacts_.begin(); it != pacts_.end(); ++it)
        if (it->value("type", "") != "Drop") battle << qs(it.key());
    battle.sort();

    pactPage_ = new QWidget;
    auto* pactForm = new QFormLayout(pactPage_);
    pactForm->setContentsMargins(0, 0, 0, 0);
    pactForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    pact_ = new QComboBox;
    pact_->setObjectName("pactChoice");
    makeSearchable(pact_);
    pact_->addItem("(none)", QString());
    pact_->addItem("(custom affixes)", "custom");
    pact_->setIconSize(QSize(24, 24));
    for (const QString& b : battle) pact_->addItem(QIcon(pactspiritImage(b.toStdString())), b, b);
    level_ = new QSpinBox;
    level_->setRange(1, 6);
    major_ = new QLabel;
    major_->setWordWrap(true);
    pactForm->addRow("Pactspirit", pact_);
    pactForm->addRow("Level (major node only)", level_);
    pactForm->addRow("Major node", major_);
    side->addWidget(pactPage_);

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
    undetermined_->addItem(QString("(none: %1)").arg(kDefaultUndetermined), QString());
    for (const Variant& var : kVariants) undetermined_->addItem(QString("Undetermined Fate: %1").arg(var.name), var.name);
    auto* undHint = new QLabel("An Undetermined Fate opens extra Fate slots, drawn next to it on the board. They do not "
                               "count toward the 9 Micro and 4 Medium Fates.");
    undHint->setWordWrap(true);
    undLayout->addWidget(undetermined_);
    undLayout->addWidget(undHint);
    side->addWidget(undPage_);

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
    auto* invTitle = new QLabel("Fate inventory");
    invTitle->setStyleSheet("font-weight: bold");
    invHead->addWidget(invTitle);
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
    fateList_->setStyleSheet("QListWidget { background: #1c1c20; border: 1px solid #3a3a3a; }");
    invLayout->addWidget(fateList_, 1);
    side->addWidget(inventory_, 10);

    connect(fateSearch_, &QLineEdit::textChanged, this, [this] { filterInventory(); });
    connect(fateKinds_, &QTabBar::currentChanged, this, [this] { filterInventory(); });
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

    for (QComboBox* box : {pact_, undetermined_})
        connect(box, &QComboBox::currentIndexChanged, this, [this, box] {
            if (!updating_) detailsEdited(box);
        });
    connect(level_, &QSpinBox::valueChanged, this, [this] {
        if (!updating_) detailsEdited(level_);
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

    pact_->setCurrentIndex(chosen ? std::max(0, pact_->findData(qs(name))) : custom ? 1 : 0);
    level_->setEnabled(chosen);
    level_->setValue(std::clamp(p.value("level", 6), 1, 6));
    major_->setText(chosen ? jsonLines(pacts_[name]["levels"].value(std::to_string(level_->value()), nlohmann::json::array())).join("\n")
                           : QString());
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
    title_->setText(where);
    const QStringList lines = jsonLines(p.value("lines", nlohmann::json::array()));
    lines_->setText(lines.isEmpty() ? QString()
                                    : "<b>Affixes from this Pactspirit</b><br>" + lines.join("\n").toHtmlEscaped().replace("\n", "<br>"));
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
            item->setToolTip(tipLines(qs(name), lines));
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

void PactEditor::detailsEdited(QObject* from) {
    if (!build_) return;
    nlohmann::json& p = entry(pick_.pact);
    if (from == pact_ || from == level_ || from == customLines_) {
        const QString chosenPact = pact_->currentData().toString();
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
            // A newly chosen Pactspirit starts with its own nodes at level 6.
            p = {{"name", chosenPact.toStdString()}, {"kind", "pact"}, {"level", 6}, {"fates", nlohmann::json::object()}};
        } else {
            p["level"] = level_->value();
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
    } else if (from == undetermined_) {
        const QString variant = undetermined_->currentData().toString();
        if (variant.isEmpty()) p.erase("undetermined");
        else if (p.value("undetermined", nlohmann::json::object()).value("variant", "") != variant.toStdString())
            p["undetermined"] = {{"variant", variant.toStdString()}, {"slots", nlohmann::json::array()}};
    }
    finish();
    select(pick_);
    emit changed();
}

// Recomputes lines for the whole page (Dual Kismets depend on all three) and the warnings.
void PactEditor::finish() {
    writeLines(*build_, pacts_, fates_);
    const QStringList issues = problems(*build_, fates_);
    warnings_->setText(issues.join("\n"));
    warnings_->setVisible(!issues.isEmpty());
    board_->update();
}
