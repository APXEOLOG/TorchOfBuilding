#include "ConfigPage.h"

#include "tob/Build.h"
#include "tob/ModParser.h"

#include <QApplication>
#include <QEnterEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStyle>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <future>

using tob::BuildState;
using tob::Condition;
using tob::Mod;

// The boxes in as many columns of kColumnWidth as fit, each box going to the shortest column (Path of Building).
class ConfigColumns : public QWidget {
public:
    static constexpr int kColumnWidth = 450;
    static constexpr int kGap = 12;

    ConfigColumns() {
        setObjectName("configColumns");
        row_ = new QHBoxLayout(this);
        row_->setContentsMargins(12, 8, 12, 12);
        row_->setSpacing(kGap);
    }
    void setBoxes(std::vector<QWidget*> boxes) {
        boxes_ = std::move(boxes);
        for (QWidget* box : boxes_) box->setFixedWidth(kColumnWidth);
        relayout();
    }
    void relayout() {
        columns_ = columnsFor(width());
        while (QLayoutItem* item = row_->takeAt(0)) {
            if (QLayout* column = item->layout())
                while (QLayoutItem* inner = column->takeAt(0)) delete inner;   // the boxes stay
            delete item;   // a column, or the stretch
        }
        std::vector<QVBoxLayout*> columns;
        std::vector<int> heights(columns_, 0);
        for (int i = 0; i < columns_; ++i) {
            columns.push_back(new QVBoxLayout);
            columns.back()->setSpacing(kGap);
            row_->addLayout(columns.back());
        }
        for (QWidget* box : boxes_) {
            if (box->isHidden()) continue;
            const auto shortest = std::ranges::min_element(heights) - heights.begin();
            columns[shortest]->addWidget(box);
            heights[shortest] += box->sizeHint().height() + kGap;
        }
        for (QVBoxLayout* column : columns) column->addStretch(1);
        row_->addStretch(1);
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        if (columnsFor(width()) != columns_) relayout();
    }

private:
    static int columnsFor(int width) { return std::max(1, (width - 24 + kGap) / (kColumnWidth + kGap)); }

    QHBoxLayout* row_;
    std::vector<QWidget*> boxes_;
    int columns_ = 0;
};

namespace {

// The enemy's resistance and armor mitigation (build "config"."enemy"), as rows of the Enemy box.
struct EnemySetting {
    const char* name;   // the row's name ("enemy:" + the build file's key)
    const char* key;
    const char* label;
};
constexpr EnemySetting kEnemySettings[] = {
    {"enemy:resistance", "resistance", "Enemy Elemental and Erosion Resistance (%)"},
    {"enemy:armor_physical", "armor_physical", "Enemy Armor mitigation, Physical (%)"},
    {"enemy:armor_non_physical", "armor_non_physical", "Enemy Armor mitigation, non-Physical (%)"},
};

const EnemySetting* enemySetting(const std::string& name) {
    for (const EnemySetting& e : kEnemySettings)
        if (name == e.name) return &e;
    return nullptr;
}

// Values the engine reads that no modifier line names.
const char* kEngineVars[] = {
    "fight duration", "affliction", "focus blessing", "agility blessing", "tenacity blessing",
    "fervor rating", "blur rating", "beam reaps per second", "character level", "numbed stacks", "cast spread frames",
    "projectiles hitting the dummy", "ring of blades hits per blade", "terra recast interval",
    "icy blades hitting the dummy", "mobility cast time", "metres moved per second", "spirit magus growth",
    "metres from the dummy", "laceration stacks", "evasions in the last 10 s", "troop life lost", "life consumed recently",
    "tenacity blessing on enemy", "mana consumed recently", "breeze stacks", "reconjuring life restoration",
    "merged magus life regeneration", "two attributes equal",
};

// The switches and values this build's lines and the engine's mechanics can read (the old Config tab's lists).
void candidateNames(const BuildState& base, std::set<std::string>& flags, std::set<std::string>& vars) {
    vars.insert(std::begin(kEngineVars), std::end(kEngineVars));
    for (const auto& [name, on] : base.config.flags) flags.insert(name);
    for (const auto& [name, v] : base.config.vars) vars.insert(name);
    for (const Mod& m : base.mods.mods()) {
        for (const Condition& c : m.conditions) {
            if (!c.flag.empty()) flags.insert(c.flag);
            if (!c.var.empty()) vars.insert(c.var);
        }
        if (m.per) vars.insert(m.per->var);
    }
    for (const auto& part : base.main.attackComponents) flags.insert("exclude " + part.name);
    static const std::map<std::string_view, std::vector<const char*>> kByStat = {
        {"DivineRealm", {"inside divine realm"}}, {"DanceStep", {"eternal sleep"}}, {"IllOmen", {"ill omen"}},
        {"DepravityTrueDamage", {"onset of depravity"}}, {"SacrificialPawn", {"sacrificial pawn"}},
        {"BerserkSource", {"always berserk"}}, {"SpacetimeDictator", {"stasis vault active"}}, {"BardSong", {"loud song"}},
        {"TideSource", {"on the tide", "enemy on the tide"}},
        {"HolyDomainSource", {"inside the holy domain", "entered or left the holy domain recently"}},
        {"SpacetimeConqueror", {"chains of enslavement linked"}},
    };
    static const std::map<std::string_view, std::vector<const char*>> kVarsByStat = {
        {"InflictDesecration", {"desecration stacks"}}, {"PurgatorySource", {"purgatory uptime"}},
        {"FrostfireCasts", {"frostfire rampage uptime"}}, {"ElectrifySource", {"electrify stacks"}},
        {"DesperationStacks", {"no guard stacks lost"}}, {"HolyDomainSource", {"murderous intent", "improvision stacks"}},
        {"SpacetimeConqueror", {"chains linked enemies"}}, {"MysticMercurySource", {"realm of mercury uptime", "max mercury pts"}},
    };
    for (const Mod& m : base.mods.mods()) {
        if (const auto f = kByStat.find(m.stat); f != kByStat.end()) flags.insert(f->second.begin(), f->second.end());
        if (const auto v = kVarsByStat.find(m.stat); v != kVarsByStat.end()) vars.insert(v->second.begin(), v->second.end());
    }
    flags.insert({"damage cap", "damage cap per window", "not nearby the enemy", "not in proximity of the enemy"});
    if (base.mobility) flags.insert("used mobility skill recently");
}

bool listHas(const nlohmann::json& list, const std::string& name) {
    return list.is_array() && std::ranges::any_of(list, [&](const nlohmann::json& v) { return v.is_string() && v == name; });
}

void listErase(nlohmann::json& cfg, const char* key, const std::string& name) {
    if (!cfg.contains(key) || !cfg[key].is_array()) return;
    nlohmann::json& list = cfg[key];
    for (auto it = list.begin(); it != list.end();)
        it = it->is_string() && *it == name ? list.erase(it) : it + 1;
    if (list.empty()) cfg.erase(key);
}

QString number(double v) {
    if (!std::isfinite(v) || std::abs(v) > 1e15) return QString::fromUtf8("∞");
    QString s = QString::number(v, 'f', std::abs(v - std::round(v)) < 1e-9 ? 0 : 2);
    if (s.contains('.')) {
        while (s.endsWith('0')) s.chop(1);
        if (s.endsWith('.')) s.chop(1);
    }
    return s;
}

// 7.941e12 -> "7.941T".
QString shortDps(double v) {
    static const char* kSuffix[] = {"", "K", "M", "B", "T", "Qa", "Qi"};
    int i = 0;
    while (std::abs(v) >= 1000.0 && i < 6) {
        v /= 1000.0;
        ++i;
    }
    return QString::number(v, 'f', i == 0 ? 1 : 3) + kSuffix[i];
}

// "+4.6%", "no change" or "-"; `change` is the share (0.046), NaN when it could not be worked out.
QString changeText(double change) {
    if (!std::isfinite(change)) return QString::fromUtf8("–");
    if (std::abs(change) < 0.0005) return "no change";
    return QString("%1%2%").arg(change > 0 ? "+" : "−").arg(std::abs(change) * 100.0, 0, 'f', std::abs(change) < 0.1 ? 1 : 0);
}

QString changeColour(double change) {
    if (!std::isfinite(change) || std::abs(change) < 0.0005) return "#8e9ab0";
    return change > 0 ? "#7ad37a" : "#e46a6a";
}

void repolish(QWidget* w) {
    w->style()->unpolish(w);
    w->style()->polish(w);
}

const char* kStyle = R"(
QScrollArea#configScroll, QWidget#configViewport, QWidget#configColumns { background: transparent; border: none; }
QFrame#configBox { background: rgba(8, 14, 28, 150); border: 1px solid rgba(160, 180, 210, 38); }
QLabel#configBoxTitle { color: #f1e8cf; font-weight: 600; padding: 6px 10px; border-left: 3px solid #d6a21e;
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 rgba(214, 162, 30, 80), stop:1 rgba(214, 162, 30, 0)); }
QFrame#configRow { border: none; border-top: 1px solid rgba(160, 180, 210, 26); background: transparent; }
QFrame#configRow[highlight="true"] { background: rgba(214, 162, 30, 34); }
QLabel#configLabel { color: #c9d0da; background: transparent; }
QPushButton#segment { color: #8995a8; background: rgba(0, 0, 0, 70); border: 1px solid rgba(160, 180, 210, 40);
    padding: 2px 0; min-height: 18px; }
QPushButton#segment:hover { color: #dfe4ec; border-color: rgba(214, 162, 30, 150); }
QPushButton#segment:checked { color: #141c2b; font-weight: 600; border: 1px solid #c7ced8;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #d6dbe2, stop:1 #8a929e); }
QLineEdit#configValue { color: #ffffff; background: #0b1424; border: 1px solid #56627a; padding: 1px 4px; min-height: 18px; }
QLineEdit#configValue:focus { border-color: #d6a21e; }
QLineEdit#configValue[engine="true"] { color: #8e9ab0; font-style: italic; }
QToolButton#step { color: #e8ecf2; background: #1e2c45; border: 1px solid #56627a; min-width: 18px; max-width: 18px;
    min-height: 18px; max-height: 18px; font-weight: 600; }
QToolButton#step:hover { border-color: #d6a21e; }
QToolButton#reset { color: #d6a21e; background: transparent; border: none; font-size: 13px; }
QToolButton#reset:hover { color: #ffd35a; }
QLabel#delta { background: transparent; }
QLineEdit#configSearch { color: #ffffff; background: #0b1424; border: 1px solid #56627a; padding: 4px 8px; min-width: 260px; }
QLineEdit#configSearch:focus { border-color: #d6a21e; }
QPushButton#showAll { color: #c9d0da; background: rgba(0, 0, 0, 70); border: 1px solid rgba(160, 180, 210, 60); padding: 4px 14px; }
QPushButton#showAll:hover { border-color: #d6a21e; }
QPushButton#showAll:checked { color: #2a1d02; font-weight: 600; border: 1px solid #f3c64a;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #f6cf55, stop:1 #c48d12); }
QLabel#hoverLine { color: #e8e3d3; background: rgba(8, 14, 28, 170); border: 1px solid rgba(160, 180, 210, 38); padding: 5px 10px; }
QPlainTextEdit#extraLines { color: #ffffff; background: #0b1424; border: 1px solid #56627a; }
QLabel#configHint { color: #8e9ab0; background: transparent; }
QWidget#configContent { background: transparent; }
QLabel#parsedLine { color: #e8ecf2; background: transparent; }
QLabel#parsedWhat { color: #8e9ab0; background: transparent; }
QLabel#parsedBad { color: #e46a6a; background: transparent; }
QLabel#parsedDps { background: transparent; font-weight: 600; }
)";

constexpr const char* kHoverHint = "Hover an option to see what changing it does to the DPS.";

} // namespace

// --- ConfigRow ---------------------------------------------------------------------------------------------------

ConfigRow::ConfigRow(std::string name, ConfigEntry entry, QWidget* parent)
    : QFrame(parent), name_(std::move(name)), entry_(std::move(entry)) {
    setObjectName("configRow");
    setProperty("configName", QString::fromStdString(name_));
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 3, 6, 3);
    layout->setSpacing(5);
    label_ = new QLabel(entry_.label);
    label_->setObjectName("configLabel");
    label_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    label_->setWordWrap(true);
    layout->addWidget(label_, 1);
    auto* control = new QWidget;
    control->setFixedWidth(110);
    auto* controlLayout = new QHBoxLayout(control);
    controlLayout->setContentsMargins(0, 0, 0, 0);
    controlLayout->setSpacing(0);
    if (entry_.kind == ConfigKind::Flag) {
        off_ = new QPushButton("Off");
        on_ = new QPushButton("On");
        for (QPushButton* b : {off_, on_}) {
            b->setObjectName("segment");
            b->setCheckable(true);
            b->setCursor(Qt::PointingHandCursor);
            controlLayout->addWidget(b, 1);
        }
        // The click shows at once (owner, 2026-11-11: the other half stayed lit until the recalculation came back).
        auto pick = [this](bool on) {
            off_->setChecked(!on);
            on_->setChecked(on);
            value_ = on ? 1.0 : 0.0;
            overridden_ = true;
            reset_->show();
            emit edited(this, value_);
        };
        connect(off_, &QPushButton::clicked, this, [pick] { pick(false); });
        connect(on_, &QPushButton::clicked, this, [pick] { pick(true); });
    } else {
        auto step = [this](const QString& text, double sign) {
            auto* b = new QToolButton;
            b->setObjectName("step");
            b->setText(text);
            b->setAutoRepeat(true);
            connect(b, &QToolButton::clicked, this, [this, sign] {
                double next = value_.value_or(0.0) + sign * entry_.step;
                if (!name_.starts_with("enemy:")) next = std::max(0.0, next);
                setValue(next, true);   // shows at once, before the recalculation
                emit edited(this, next);
            });
            return b;
        };
        edit_ = new QLineEdit;
        edit_->setObjectName("configValue");
        edit_->setAlignment(Qt::AlignCenter);
        controlLayout->addWidget(step(QString::fromUtf8("−"), -1.0));
        controlLayout->addWidget(edit_, 1);
        controlLayout->addWidget(step("+", 1.0));
        connect(edit_, &QLineEdit::editingFinished, this, &ConfigRow::commitText);
    }
    layout->addWidget(control);
    reset_ = new QToolButton;
    reset_->setObjectName("reset");
    reset_->setText(QString::fromUtf8("↺"));
    reset_->setFixedWidth(18);
    reset_->setCursor(Qt::PointingHandCursor);
    // Kept in the layout when hidden, so the columns stay lined up.
    QSizePolicy keep = reset_->sizePolicy();
    keep.setRetainSizeWhenHidden(true);
    reset_->setSizePolicy(keep);
    reset_->hide();
    connect(reset_, &QToolButton::clicked, this, [this] { emit edited(this, std::nullopt); });
    layout->addWidget(reset_);
    delta_ = new QLabel;
    delta_->setObjectName("delta");
    delta_->setFixedWidth(56);
    delta_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    layout->addWidget(delta_);
}

void ConfigRow::setValue(std::optional<double> value, bool overridden) {
    value_ = value;
    overridden_ = overridden;
    reset_->setVisible(overridden);
    if (off_) {
        const bool on = value.value_or(0.0) > 0.5;
        off_->setChecked(!on);
        on_->setChecked(on);
        return;
    }
    if (!edit_->hasFocus()) edit_->setText(value ? number(*value) : QString());
    edit_->setPlaceholderText(value ? QString() : QString::fromUtf8("–"));
    if (edit_->property("engine").toBool() == overridden) {
        edit_->setProperty("engine", !overridden);
        repolish(edit_);
    }
}

void ConfigRow::commitText() {
    const QString text = edit_->text().trimmed();
    if (text.isEmpty()) {
        if (overridden_) emit edited(this, std::nullopt);
        return;
    }
    if (value_ && text == number(*value_)) return;   // left as shown
    bool ok = false;
    const double v = text.toDouble(&ok);
    if (!ok || (v < 0.0 && !name_.starts_with("enemy:"))) {
        setValue(value_, overridden_);
        return;
    }
    emit edited(this, v);
}

void ConfigRow::setDelta(const QString& text, double change) {
    delta_->setText(text.isEmpty() ? QString() : QString("<span style='color:%1'>%2</span>").arg(changeColour(change), text));
}

void ConfigRow::setHighlighted(bool on) {
    if (property("highlight").toBool() == on) return;
    setProperty("highlight", on);
    repolish(this);
}

void ConfigRow::enterEvent(QEnterEvent* event) {
    QFrame::enterEvent(event);
    emit hovered(this, true);
}

void ConfigRow::leaveEvent(QEvent* event) {
    QFrame::leaveEvent(event);
    emit hovered(this, false);
}

// --- ConfigPage --------------------------------------------------------------------------------------------------

ConfigPage::ConfigPage(QWidget* parent) : QWidget(parent) {
    setObjectName("configPage");
    setStyleSheet(kStyle);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* top = new QWidget;
    auto* topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(12, 10, 12, 4);
    topLayout->setSpacing(10);
    search_ = new QLineEdit;
    search_->setObjectName("configSearch");
    search_->setPlaceholderText("Search configurations");
    search_->setClearButtonEnabled(true);
    topLayout->addWidget(search_);
    showAllButton_ = new QPushButton("Show all configurations");
    showAllButton_->setObjectName("showAll");
    showAllButton_->setCheckable(true);
    showAllButton_->setCursor(Qt::PointingHandCursor);
    topLayout->addWidget(showAllButton_);
    topLayout->addStretch(1);
    layout->addWidget(top);
    hoverLine_ = new QLabel(kHoverHint);
    hoverLine_->setObjectName("hoverLine");
    hoverLine_->setTextFormat(Qt::RichText);
    hoverLine_->setWordWrap(true);
    auto* hoverHolder = new QWidget;
    auto* hoverLayout = new QHBoxLayout(hoverHolder);
    hoverLayout->setContentsMargins(12, 2, 12, 2);
    hoverLayout->addWidget(hoverLine_);
    layout->addWidget(hoverHolder);

    columns_ = new ConfigColumns;
    auto* scroll = new QScrollArea;
    scroll->setObjectName("configScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->viewport()->setObjectName("configViewport");
    scroll->viewport()->setAutoFillBackground(false);
    // The columns, and under them Custom modifiers with the Parsed lines column to its right (owner, 2026-11-22).
    auto* content = new QWidget;
    content->setObjectName("configContent");
    auto* contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);
    contentLayout->addWidget(columns_);
    auto* band = new QHBoxLayout;
    band->setContentsMargins(12, 0, 12, 12);
    band->setSpacing(ConfigColumns::kGap);
    contentLayout->addLayout(band);
    contentLayout->addStretch(1);
    scroll->setWidget(content);
    columns_->setAutoFillBackground(false);
    layout->addWidget(scroll, 1);

    for (ConfigGroup g : {ConfigGroup::General, ConfigGroup::Combat, ConfigGroup::Enemy, ConfigGroup::Debuffs,
                          ConfigGroup::Skills, ConfigGroup::Values}) {
        auto* box = new QFrame(columns_);   // parented now: shown or hidden before the columns take it
        box->setObjectName("configBox");
        auto* boxLayout = new QVBoxLayout(box);
        boxLayout->setContentsMargins(0, 0, 0, 4);
        boxLayout->setSpacing(0);
        auto* title = new QLabel(configGroupTitle(g));
        title->setObjectName("configBoxTitle");
        boxLayout->addWidget(title);
        boxes_[g] = box;
    }
    // Modifier lines no editor produces yet (a buff from an unmodelled mechanic, a line to try out).
    // One box (owner, 2026-11-22): the lines typed on the left, and beside them what each reads as and the DPS it gives.
    extraBox_ = new QFrame(content);
    extraBox_->setObjectName("configBox");
    extraBox_->setFixedWidth(2 * ConfigColumns::kColumnWidth + ConfigColumns::kGap);
    auto* extraLayout = new QVBoxLayout(extraBox_);
    extraLayout->setContentsMargins(0, 0, 0, 8);
    extraLayout->setSpacing(0);
    auto* extraTitle = new QLabel("Custom modifiers");
    extraTitle->setObjectName("configBoxTitle");
    extraLayout->addWidget(extraTitle);
    auto* hint = new QLabel("One affix per row, as shown in game; they count like any other source. Beside each line: "
                            "the DPS it gives (the build with it against without it).");
    hint->setObjectName("configHint");
    hint->setWordWrap(true);
    hint->setContentsMargins(10, 4, 10, 4);
    extraLayout->addWidget(hint);
    auto* extraBody = new QHBoxLayout;
    extraBody->setContentsMargins(10, 2, 2, 0);
    extraBody->setSpacing(10);
    extraLines_ = new QPlainTextEdit;
    extraLines_->setObjectName("extraLines");
    // One row per line, no wrapping, as tall as its lines: each line's % sits level with it (owner, 2026-11-22).
    extraLines_->setLineWrapMode(QPlainTextEdit::NoWrap);
    extraLines_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    extraLines_->setMinimumHeight(140);
    extraBody->addWidget(extraLines_, 1, Qt::AlignTop);
    auto* parsedColumn = new QVBoxLayout;
    parsedColumn->setSpacing(0);
    parsedColumn->setContentsMargins(0, 0, 0, 0);
    parsedRows_ = new QVBoxLayout;
    parsedRows_->setSpacing(0);
    parsedColumn->addLayout(parsedRows_);
    parsedColumn->addStretch(1);
    auto* parsedHolder = new QWidget;
    parsedHolder->setFixedWidth(84);
    parsedHolder->setLayout(parsedColumn);
    extraBody->addWidget(parsedHolder, 0, Qt::AlignTop);
    extraLayout->addLayout(extraBody);
    band->addWidget(extraBox_, 0, Qt::AlignTop);
    band->addStretch(1);
    connect(extraLines_, &QPlainTextEdit::textChanged, this, [this] {
        if (updating_ || !build_) return;
        nlohmann::json lines = nlohmann::json::array();
        for (const QString& l : extraLines_->toPlainText().split('\n'))
            if (!l.trimmed().isEmpty()) lines.push_back(l.trimmed().toStdString());
        if (lines.empty()) build_->erase("extra_lines");
        else (*build_)["extra_lines"] = lines;
        showParsedLines();   // the rows follow the box's lines at once; their % once worked out
        emit changed(true);
    });

    connect(search_, &QLineEdit::textChanged, this, &ConfigPage::applyFilter);
    connect(showAllButton_, &QPushButton::toggled, this, [this](bool on) {
        showAll_ = on;
        if (state_) rebuildRows(shownOptions(options(*state_, reads_, used_)));
    });
    hoverTimer_ = new QTimer(this);
    hoverTimer_->setSingleShot(true);
    hoverTimer_->setInterval(120);   // passing over rows starts nothing
    connect(hoverTimer_, &QTimer::timeout, this, &ConfigPage::startHoverJob);
    relevanceTimer_ = new QTimer(this);
    relevanceTimer_->setSingleShot(true);
    relevanceTimer_->setInterval(400);
    connect(relevanceTimer_, &QTimer::timeout, this, &ConfigPage::applyRelevance);
}

ConfigPage::~ConfigPage() {
    stopLinesJob();
    stopRelevancePass();
    stopJobs(true);
}

// The navy of the game's Settings menu: a gradient, lighter at the top left.
void ConfigPage::paintEvent(QPaintEvent*) {
    QPainter p(this);
    QLinearGradient g(0, 0, 0, height());
    g.setColorAt(0.0, QColor(0x22, 0x33, 0x52));
    g.setColorAt(0.55, QColor(0x17, 0x24, 0x3d));
    g.setColorAt(1.0, QColor(0x0e, 0x17, 0x2b));
    p.fillRect(rect(), g);
    QRadialGradient glow(QPointF(width() * 0.2, 0), std::max(width(), height()) * 0.7);
    glow.setColorAt(0.0, QColor(90, 130, 190, 46));
    glow.setColorAt(1.0, QColor(90, 130, 190, 0));
    p.fillRect(rect(), glow);
}

std::vector<ConfigPage::Option> ConfigPage::options(const BuildState& state, const std::set<std::string>& reads,
                                                    const std::map<std::string, double>& used) const {
    std::set<std::string> flagNames, varNames;
    candidateNames(state, flagNames, varNames);
    for (const std::string& name : reads) {   // the table's other names the calculation read (its worked-out values)
        if (flagNames.contains(name) || varNames.contains(name)) continue;
        const ConfigEntry e = describeConfig(name, false);
        if (e.known) (e.kind == ConfigKind::Flag ? flagNames : varNames).insert(name);
    }
    const nlohmann::json cfg = build_ ? build_->value("config", nlohmann::json::object()) : nlohmann::json::object();
    const nlohmann::json vars = cfg.value("vars", nlohmann::json::object());
    std::vector<Option> out;
    auto add = [&](const std::string& name, bool isFlag) {
        if (configNameIsInternal(name, isFlag) || name.find(" + ") != std::string::npos || !reads.contains(name)) return;
        Option o{name, describeConfig(name, isFlag), std::nullopt, false};
        if (isFlag) o.entry.kind = ConfigKind::Flag;
        else if (o.entry.kind == ConfigKind::Flag) o.entry.kind = ConfigKind::Count;
        const auto seen = used.find(name);
        if (isFlag) {
            const bool on = listHas(cfg.value("flags", nlohmann::json()), name);
            o.overridden = on || listHas(cfg.value("flags_off", nlohmann::json()), name);
            o.value = o.overridden ? (on ? 1.0 : 0.0) : seen != used.end() ? seen->second : (state.config.flag(name) ? 1.0 : 0.0);
        } else {
            o.overridden = vars.contains(name) && vars[name].is_number();
            if (o.overridden) o.value = vars[name].get<double>();
            else if (seen != used.end()) o.value = seen->second;
            else o.value = state.config.var(name);
        }
        out.push_back(std::move(o));
    };
    for (const std::string& name : flagNames) add(name, true);
    for (const std::string& name : varNames)
        if (!flagNames.contains(name)) add(name, false);
    const nlohmann::json enemy = cfg.value("enemy", nlohmann::json::object());
    const double enemyValues[] = {state.enemy.resistance, state.enemy.armorPhysical, state.enemy.armorNonPhysical};
    for (std::size_t i = 0; i < std::size(kEnemySettings); ++i) {
        const EnemySetting& e = kEnemySettings[i];
        ConfigEntry entry{e.label, ConfigGroup::Enemy, ConfigKind::Percent, false, 1.0, true, static_cast<int>(i) - 3};   // first, in order
        out.push_back({e.name, entry, enemyValues[i], enemy.contains(e.key)});
    }
    std::ranges::sort(out, [](const Option& a, const Option& b) {
        if (a.entry.group != b.entry.group) return a.entry.group < b.entry.group;
        if (a.entry.order != b.entry.order) return a.entry.order < b.entry.order;
        return a.entry.label.compare(b.entry.label, Qt::CaseInsensitive) < 0;
    });
    return out;
}

// What shows: everything with "Show all configurations"; else no worked-out stats, and of the rest the rows that
// change the DPS (owner, 2026-11-11), the ones the build sets itself, the enemy's resistance and armor, and the rows
// not tested yet. A row that comes to matter after an edit shows again once the next pass finds it.
std::vector<ConfigPage::Option> ConfigPage::shownOptions(std::vector<Option> all) const {
    if (showAll_) return all;
    std::erase_if(all, [this](const Option& o) {
        if (o.entry.advanced) return true;
        if (o.overridden || enemySetting(o.name)) return false;
        const auto tested = matters_.find(o.name);
        return tested != matters_.end() && !tested->second;
    });
    return all;
}

void ConfigPage::showOptions(const std::vector<Option>& list) {
    std::vector<std::string> names;
    for (const Option& o : list) names.push_back(o.name);
    if (names != rowNames_) {
        rebuildRows(list);
    } else {
        for (std::size_t i = 0; i < list.size(); ++i) rows_[i]->setValue(list[i].value, list[i].overridden);
    }
}

void ConfigPage::refresh(const BuildState& state, const std::set<std::string>& reads, const std::map<std::string, double>& used) {
    state_ = &state;
    reads_ = reads;
    used_ = used;
    updating_ = true;
    QStringList extra, shown;
    if (build_)
        for (const auto& l : build_->value("extra_lines", nlohmann::json::array())) extra << QString::fromStdString(l.get<std::string>());
    for (const QString& l : extraLines_->toPlainText().split('\n'))
        if (!l.trimmed().isEmpty()) shown << l.trimmed();
    if (shown != extra) extraLines_->setPlainText(extra.join('\n'));   // leaves the box alone while typing
    updating_ = false;

    const std::vector<Option> all = options(state, reads, used);
    bool changedBuild = false;
    if (build_) {
        const std::size_t key = std::hash<std::string>{}(build_->dump());
        if (key != buildKey_ && dpsCache_.size() > 4000) dpsCache_.clear();
        changedBuild = key != buildKey_;
        buildKey_ = key;
    }
    showOptions(shownOptions(all));
    if (hoverRow_) showHover();
    if (changedBuild || (!relevanceBusy_ && matters_.empty())) startRelevancePass(all);
    if (changedBuild || lineGain_.empty()) startLinesJob();
}

void ConfigPage::rebuildRows(const std::vector<Option>& shown) {
    hoverRow_ = nullptr;
    hoverLine_->setText(kHoverHint);
    for (ConfigRow* row : rows_) {
        row->hide();
        row->deleteLater();
    }
    rows_.clear();
    rowNames_.clear();
    for (const Option& o : shown) {
        auto* row = new ConfigRow(o.name, o.entry);
        row->setValue(o.value, o.overridden);
        boxes_[o.entry.group]->layout()->addWidget(row);
        connect(row, &ConfigRow::hovered, this, &ConfigPage::rowHovered);
        connect(row, &ConfigRow::edited, this,
                [this](ConfigRow* r, std::optional<double> v) { setOption(r->name(), r->entry(), v); });
        rows_.push_back(row);
        rowNames_.push_back(o.name);
    }
    applyFilter();
}

void ConfigPage::applyFilter() {
    const QString text = search_->text().trimmed();
    std::map<ConfigGroup, int> visible;
    for (ConfigRow* row : rows_) {
        const bool match = text.isEmpty() || row->entry().label.contains(text, Qt::CaseInsensitive) ||
                           QString::fromStdString(row->name()).contains(text, Qt::CaseInsensitive);
        row->setVisible(match);
        visible[row->entry().group] += match ? 1 : 0;
    }
    std::vector<QWidget*> boxes;
    for (const auto& [group, box] : boxes_) {
        box->setVisible(visible[group] > 0);
        boxes.push_back(box);
    }
    const bool extra = text.isEmpty() || QString("custom modifiers").contains(text, Qt::CaseInsensitive);
    extraBox_->setVisible(extra);
    columns_->setBoxes(std::move(boxes));
}

namespace {

// The build with one option set (nullopt: the build's own setting dropped, the engine's value back).
nlohmann::json applyOption(nlohmann::json build, const std::string& name, const ConfigEntry& entry, std::optional<double> value) {
    nlohmann::json& cfg = build["config"];
    if (!cfg.is_object()) cfg = nlohmann::json::object();
    if (const EnemySetting* e = enemySetting(name)) {
        if (value) cfg["enemy"][e->key] = *value;
        else if (cfg.contains("enemy")) {
            cfg["enemy"].erase(e->key);
            if (cfg["enemy"].empty()) cfg.erase("enemy");
        }
    } else if (entry.kind == ConfigKind::Flag) {
        listErase(cfg, "flags", name);
        listErase(cfg, "flags_off", name);
        if (value) cfg[*value > 0.5 ? "flags" : "flags_off"].push_back(name);
        if (!cfg.contains("flags")) cfg["flags"] = nlohmann::json::array();
    } else {
        if (value) cfg["vars"][name] = *value;
        else if (cfg.contains("vars")) cfg["vars"].erase(name);
    }
    return build;
}

} // namespace

nlohmann::json ConfigPage::withOption(const std::string& name, const ConfigEntry& entry, std::optional<double> value) const {
    return applyOption(*build_, name, entry, value);
}

void ConfigPage::setOption(const std::string& name, const ConfigEntry& entry, std::optional<double> value) {
    if (!build_) return;
    *build_ = withOption(name, entry, value);
    emit changed(false);
}

void ConfigPage::rowHovered(ConfigRow* row, bool in) {
    if (in) {
        if (hoverRow_ && hoverRow_ != row) {
            hoverRow_->setHighlighted(false);
            hoverRow_->setDelta({}, 0.0);
        }
        hoverRow_ = row;
        row->setHighlighted(true);
        showHover();
        hoverTimer_->start();
    } else if (row == hoverRow_) {
        row->setHighlighted(false);
        row->setDelta({}, 0.0);
        hoverRow_ = nullptr;
        hoverTimer_->stop();
        hoverLine_->setText(kHoverHint);
    }
}

namespace {

// The what-ifs a hovered row is worked out for: a switch flipped; a value one step up and down, and back to the
// engine's own when the build sets it.
struct Variant {
    QString what;
    std::optional<double> value;
};

// `wide` (the pass that finds which rows matter) adds 0 and a high value, so a line that needs "at least 5 stacks"
// counts when one step either way would not reach it.
std::vector<Variant> variantsFor(const std::string& name, const ConfigEntry& e, std::optional<double> value, bool overridden,
                                 bool wide = false) {
    std::vector<Variant> out;
    if (e.kind == ConfigKind::Flag) {
        const bool on = value.value_or(0.0) > 0.5;
        out.push_back({on ? "On → Off" : "Off → On", on ? 0.0 : 1.0});
        return out;
    }
    const auto v = value && std::isfinite(*value) && std::abs(*value) < 1e15 ? value : std::nullopt;
    if (v) {
        out.push_back({QString("%1 → %2").arg(number(*v), number(*v + e.step)), *v + e.step});
        if (*v - e.step >= 0.0 || name.starts_with("enemy:"))
            out.push_back({QString("%1 → %2").arg(number(*v), number(*v - e.step)), *v - e.step});
    }
    if (overridden) out.push_back({"engine's value", std::nullopt});
    if (wide) {
        const double base = v.value_or(0.0);
        if (base != 0.0 && base - e.step > 0.0) out.push_back({{}, 0.0});
        const double high = e.kind == ConfigKind::Percent ? 100.0 : std::max(10.0, 2.0 * base + 10.0 * e.step);
        if (high > base + e.step) out.push_back({{}, high});
    }
    return out;
}

std::vector<Variant> variantsOf(const ConfigRow& row) {
    return variantsFor(row.name(), row.entry(), row.value(), row.overridden());
}

} // namespace

void ConfigPage::startHoverJob() {
    if (!hoverRow_ || !build_ || !dpsOf_) return;
    std::vector<nlohmann::json> todo;
    std::vector<std::size_t> keys;
    auto need = [&](nlohmann::json build) {
        const std::size_t key = std::hash<std::string>{}(build.dump());
        if (dpsCache_.contains(key) || std::ranges::find(keys, key) != keys.end()) return;
        keys.push_back(key);
        todo.push_back(std::move(build));
    };
    need(*build_);
    for (const Variant& v : variantsOf(*hoverRow_)) need(withOption(hoverRow_->name(), hoverRow_->entry(), v.value));
    if (todo.empty()) return showHover();
    stopJobs();
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);
    jobCancel_ = cancel;
    jobDone_ = done;
    job_ = std::thread([this, dps = dpsOf_, todo = std::move(todo), keys = std::move(keys), cancel, done] {
        struct Done {
            std::atomic<bool>& flag;
            ~Done() { flag = true; }
        } finished{*done};
        std::vector<std::future<double>> runs;
        for (const nlohmann::json& b : todo) runs.push_back(std::async(std::launch::async, [&dps, &b] { return dps(b); }));
        std::vector<double> results;
        for (auto& r : runs) {
            try {
                results.push_back(r.get());
            } catch (...) {
                results.push_back(std::numeric_limits<double>::quiet_NaN());
            }
        }
        if (*cancel) return;
        // Back on the window's thread (the page's destructor stops and joins every job first).
        QMetaObject::invokeMethod(this, [this, keys, results] {
            for (std::size_t i = 0; i < keys.size(); ++i) dpsCache_[keys[i]] = results[i];
            showHover();
        }, Qt::QueuedConnection);
    });
}

void ConfigPage::stopJobs(bool waitAll) {
    if (jobCancel_) *jobCancel_ = true;
    if (job_.joinable()) oldJobs_.emplace_back(std::move(job_), jobDone_);
    std::erase_if(oldJobs_, [waitAll](auto& job) {
        if (!waitAll && !*job.second) return false;
        job.first.join();
        return true;
    });
}

// The hover line and the row's own figure: what each what-if does to the DPS, from the cache (or "working out").
void ConfigPage::showHover() {
    if (!hoverRow_ || !build_) return;
    const auto cached = [this](const nlohmann::json& b) -> std::optional<double> {
        const auto it = dpsCache_.find(std::hash<std::string>{}(b.dump()));
        return it == dpsCache_.end() ? std::nullopt : std::optional(it->second);
    };
    const QString title = "<b>" + hoverRow_->entry().label.toHtmlEscaped() + "</b>";
    const std::vector<Variant> variants = variantsOf(*hoverRow_);
    if (variants.empty()) {
        hoverLine_->setText(title + ": the calculation works this out itself; type a value to set it.");
        return;
    }
    const std::optional<double> base = cached(*build_);
    QStringList parts;
    bool pending = !base;
    double first = std::numeric_limits<double>::quiet_NaN();
    for (const Variant& v : variants) {
        const std::optional<double> dps = cached(withOption(hoverRow_->name(), hoverRow_->entry(), v.value));
        if (!dps || !base) {
            pending = true;
            parts << v.what.toHtmlEscaped() + ": …";
            continue;
        }
        const double change = *base > 0.0 && std::isfinite(*dps) ? *dps / *base - 1.0 : std::numeric_limits<double>::quiet_NaN();
        if (&v == &variants.front()) first = change;
        parts << QString("%1: %2 <span style='color:%3'>%4</span>")
                     .arg(v.what.toHtmlEscaped(), std::isfinite(*dps) ? shortDps(*dps) : QString("–"), changeColour(change),
                          changeText(change));
    }
    QString line = title + (base ? QString(" &nbsp;(now %1 DPS)").arg(shortDps(*base)) : QString()) + " &nbsp;•&nbsp; " +
                   parts.join(" &nbsp;•&nbsp; ");
    hoverLine_->setText(line);
    hoverRow_->setDelta(pending && !std::isfinite(first) ? QString::fromUtf8("…") : changeText(first), first);
}

std::vector<std::string> ConfigPage::shownNames() const {
    std::vector<std::string> out;
    for (const ConfigRow* row : rows_)
        if (!row->isHidden()) out.push_back(row->name());
    return out;
}

// The pass that finds which rows matter: every row the calculation reads (but the worked-out stats, the enemy's
// settings and what the build sets itself) tried with its what-ifs on worker threads. Its DPS figures fill the hover
// cache too. A new build cancels a pass still running.
void ConfigPage::startRelevancePass(const std::vector<Option>& all) {
    stopRelevancePass();
    // A finished pass still waiting for the pointer to leave is for the old build: the new pass replaces it.
    relevanceTimer_->stop();
    relevancePending_ = false;
    pendingMatters_.clear();
    if (!build_ || !dpsOf_) return;
    struct Test {
        std::string name;
        ConfigEntry entry;
        std::vector<std::optional<double>> values;
    };
    std::vector<Test> tests;
    for (const Option& o : all) {
        if (o.entry.advanced || o.overridden || enemySetting(o.name)) continue;
        Test t{o.name, o.entry, {}};
        for (const Variant& v : variantsFor(o.name, o.entry, o.value, false, true)) t.values.push_back(v.value);
        if (!t.values.empty()) tests.push_back(std::move(t));
    }
    relevanceBusy_ = true;
    const std::size_t key = buildKey_;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    relevanceCancel_ = cancel;
    relevanceJob_ = std::thread([this, dps = dpsOf_, build = *build_, tests = std::move(tests), cancel, key] {
        std::vector<nlohmann::json> builds{build};
        std::vector<std::size_t> owner{0};   // the test each build belongs to (+1; 0 is the build as it is)
        for (std::size_t t = 0; t < tests.size(); ++t)
            for (const auto& value : tests[t].values) {
                builds.push_back(applyOption(build, tests[t].name, tests[t].entry, value));
                owner.push_back(t + 1);
            }
        std::vector<double> results(builds.size(), std::numeric_limits<double>::quiet_NaN());
        std::atomic<std::size_t> next{0};
        auto work = [&] {
            for (std::size_t i = next++; i < builds.size() && !*cancel; i = next++) {
                try {
                    results[i] = dps(builds[i]);
                } catch (...) {
                }
            }
        };
        const unsigned workers = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), 16u));
        std::vector<std::thread> pool;
        for (unsigned w = 1; w < workers; ++w) pool.emplace_back(work);
        work();
        for (std::thread& t : pool) t.join();
        if (*cancel) return;
        std::map<std::string, bool> matters;
        for (const Test& t : tests) matters[t.name] = false;
        const double base = results[0];
        for (std::size_t i = 1; i < builds.size(); ++i) {
            const double r = results[i];
            const bool same = std::isfinite(base) && std::isfinite(r) && std::abs(r - base) <= std::abs(base) * 1e-9;
            if (!same) matters[tests[owner[i] - 1].name] = true;
        }
        std::vector<std::pair<std::size_t, double>> cached;
        for (std::size_t i = 0; i < builds.size(); ++i) cached.emplace_back(std::hash<std::string>{}(builds[i].dump()), results[i]);
        QMetaObject::invokeMethod(this, [this, matters = std::move(matters), cached = std::move(cached), key] {
            if (key != buildKey_) return;   // the build changed meanwhile: its own pass follows
            for (const auto& [k, v] : cached) dpsCache_[k] = v;
            pendingMatters_ = matters;
            relevancePending_ = true;
            applyRelevance();
        }, Qt::QueuedConnection);
    });
}

void ConfigPage::stopRelevancePass() {
    if (relevanceCancel_) *relevanceCancel_ = true;
    if (relevanceJob_.joinable()) relevanceJob_.join();
}

// A finished pass hides and shows rows only while the page is not in use (the pointer over it, or a value being
// typed), so nothing moves under the cursor.
void ConfigPage::applyRelevance() {
    // A deferred check can still fire after its pass was applied: with nothing pending it must not wipe what the rows
    // learnt (an empty map shows every row as untested).
    if (!relevancePending_) return;
    const QWidget* focus = QApplication::focusWidget();
    const bool typing = focus && isAncestorOf(focus) && focus->objectName() == "configValue";
    if ((isVisible() && underMouse()) || typing) {
        relevanceTimer_->start();
        return;
    }
    matters_ = std::move(pendingMatters_);
    pendingMatters_.clear();
    relevancePending_ = false;
    relevanceTimer_->stop();
    relevanceBusy_ = false;
    if (state_) showOptions(shownOptions(options(*state_, reads_, used_)));
    emit relevanceSettled();
}

// --- Parsed lines (owner, 2026-11-22: "a column to the right of the custom modifiers that show each parsed line and how
// much dps % it gives") ---------------------------------------------------------------------------------------------

namespace {

std::vector<std::string> extraLinesOf(const nlohmann::json& build) {
    std::vector<std::string> out;
    for (const auto& l : build.value("extra_lines", nlohmann::json::array()))
        if (l.is_string()) out.push_back(l.get<std::string>());
    return out;
}

} // namespace

// The lines' DPS: the build as it is and, for each line the engine uses, the build without that one line, on worker
// threads. Its figures go to the hover cache too. A new build cancels a run still going.
void ConfigPage::startLinesJob() {
    stopLinesJob();
    if (!build_ || !dpsOf_) return;
    const std::vector<std::string> lines = extraLinesOf(*build_);
    lineGain_.assign(lines.size(), std::numeric_limits<double>::quiet_NaN());
    std::vector<std::size_t> used;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const tob::ParseResult r = tob::parseModLine(lines[i]);
        if (r.ok && !r.inert && !r.mods.empty()) used.push_back(i);
        else if (r.ok) lineGain_[i] = 0.0;
    }
    linesBusy_ = !used.empty();
    showParsedLines();
    if (used.empty()) return;
    const std::size_t key = buildKey_;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    linesCancel_ = cancel;
    linesJob_ = std::thread([this, dps = dpsOf_, build = *build_, used, cancel, key] {
        std::vector<nlohmann::json> builds{build};
        for (std::size_t i : used) {
            nlohmann::json without = build;
            nlohmann::json& list = without["extra_lines"];
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            if (list.empty()) without.erase("extra_lines");
            builds.push_back(std::move(without));
        }
        std::vector<double> results(builds.size(), std::numeric_limits<double>::quiet_NaN());
        std::atomic<std::size_t> next{0};
        auto work = [&] {
            for (std::size_t i = next++; i < builds.size() && !*cancel; i = next++) {
                try {
                    results[i] = dps(builds[i]);
                } catch (...) {
                }
            }
        };
        const unsigned workers = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), 16u));
        std::vector<std::thread> pool;
        for (unsigned w = 1; w < std::min<unsigned>(workers, static_cast<unsigned>(builds.size())); ++w) pool.emplace_back(work);
        work();
        for (std::thread& t : pool) t.join();
        if (*cancel) return;
        std::vector<std::pair<std::size_t, double>> gains;
        for (std::size_t k = 0; k < used.size(); ++k) {
            const double with = results[0], without = results[k + 1];
            double gain = std::numeric_limits<double>::quiet_NaN();
            if (std::isfinite(with) && std::isfinite(without))
                gain = without > 0.0 ? with / without - 1.0 : (with > 0.0 ? std::numeric_limits<double>::infinity() : 0.0);
            gains.emplace_back(used[k], gain);
        }
        std::vector<std::pair<std::size_t, double>> cached;
        for (std::size_t i = 0; i < builds.size(); ++i) cached.emplace_back(std::hash<std::string>{}(builds[i].dump()), results[i]);
        QMetaObject::invokeMethod(this, [this, gains = std::move(gains), cached = std::move(cached), key] {
            if (key != buildKey_) return;   // the build changed meanwhile: its own run follows
            for (const auto& [k, v] : cached) dpsCache_[k] = v;
            for (const auto& [i, g] : gains)
                if (i < lineGain_.size()) lineGain_[i] = g;
            linesBusy_ = false;
            showParsedLines();
        }, Qt::QueuedConnection);
    });
}

void ConfigPage::stopLinesJob() {
    if (linesCancel_) *linesCancel_ = true;
    if (linesJob_.joinable()) linesJob_.join();
}

// The % beside each line of the box: one row per line of the box (a blank line keeps its row empty), each as tall
// as a line of text and starting where the text does, so it sits level with its line. "unsupported" in red when no
// rule reads the line.
void ConfigPage::showParsedLines() {
    while (QLayoutItem* item = parsedRows_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    const QStringList boxLines = extraLines_->toPlainText().split('\n');
    const int lineHeight = extraLines_->fontMetrics().lineSpacing();
    const int top = extraLines_->frameWidth() + static_cast<int>(extraLines_->document()->documentMargin());
    extraLines_->setFixedHeight(std::max(140, static_cast<int>(boxLines.size()) * lineHeight + 2 * top + 6));
    parsedRows_->setContentsMargins(0, top, 0, 0);
    const std::vector<std::string> lines = build_ ? extraLinesOf(*build_) : std::vector<std::string>{};
    std::size_t at = 0;   // the line's place in the build's list (blank lines are not in it)
    for (const QString& boxLine : boxLines) {
        auto* row = new QLabel;
        row->setObjectName("parsedDps");
        row->setFixedHeight(lineHeight);
        row->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        const std::string text = boxLine.trimmed().toStdString();
        if (!text.empty() && at < lines.size() && lines[at] == text) {
            row->setProperty("line", QString::fromStdString(text));
            const tob::ParseResult parsed = tob::parseModLine(text);
            const double gain = at < lineGain_.size() ? lineGain_[at] : std::numeric_limits<double>::quiet_NaN();
            QString shown, colour = changeColour(gain);
            if (!parsed.ok) {
                shown = "unsupported";
                colour = "#e46a6a";
            } else if (std::isinf(gain)) shown = "all of it";
            else if (std::isnan(gain)) shown = linesBusy_ ? QString::fromUtf8("…") : QString::fromUtf8("–");
            else shown = std::abs(gain) < 0.0005 ? QString("0%") : changeText(gain);
            row->setText(QString("<span style='color:%1'>%2</span>").arg(colour, shown));
            ++at;
        }
        parsedRows_->addWidget(row);
    }
}

QStringList ConfigPage::parsedLinesShown() const {
    QStringList out;
    for (int i = 0; i < parsedRows_->count(); ++i)
        if (const auto* row = qobject_cast<const QLabel*>(parsedRows_->itemAt(i)->widget()); row && row->property("line").isValid())
            out << row->property("line").toString() + " | " + QString(row->text()).remove(QRegularExpression("<[^>]*>"));
    return out;
}
