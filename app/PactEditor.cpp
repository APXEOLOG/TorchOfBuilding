#include "PactEditor.h"
#include "Searchable.h"

#include "CraftDialog.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <map>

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

} // namespace

void PactEditor::writeLines(nlohmann::json& build, const nlohmann::json& pacts, const nlohmann::json& fates) {
    const auto counts = fateCounts(build);
    auto active = [&](const nlohmann::json& chosen) {
        const nlohmann::json* f = fateNamed(fates, chosen.value("name", ""));
        // A Dual Kismet needs a second copy on the page (owner).
        return f && (f->value("kind", "") != "Dual Kismet" || counts.at(chosen.value("name", "")) >= 2);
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
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const std::string key = std::to_string(i);
            if (chosen.contains(key)) {
                if (active(chosen[key])) lines << fateLines(fates, chosen[key]);
            } else {
                addLines(lines, (*nodes[i])["lines"]);
            }
        }
        const auto und = p.value("undetermined", nlohmann::json::object());
        if (!variantNamed(und.value("variant", ""))) lines << kDefaultUndetermined;
        else
            for (const auto& f : und.value("slots", nlohmann::json::array()))
                if (f.is_object() && active(f)) lines << fateLines(fates, f);
        nlohmann::json out = nlohmann::json::array();
        for (const QString& l : lines) out.push_back(l.toStdString());
        p["lines"] = out;
    }
}

QStringList PactEditor::problems(const nlohmann::json& build, const nlohmann::json& fates) {
    QStringList out;
    int micro = 0, medium = 0;
    std::map<std::string, int> names;
    for (const auto& p : build.value("pactspirits", nlohmann::json::array())) {
        if (!p.is_object() || p.value("name", "").empty()) continue;
        ++names[p.value("name", "")];
        const nlohmann::json chosen = p.value("fates", nlohmann::json::object());
        for (const auto& [k, f] : chosen.items())
            if (const nlohmann::json* fate = fateNamed(fates, f.value("name", "")))
                (fate->value("slot", "") == "micro" ? micro : medium)++;
    }
    if (micro > 9) out << QString("%1 Micro Destinies installed (9 allowed)").arg(micro);
    if (medium > 4) out << QString("%1 Medium Destinies installed (4 allowed)").arg(medium);
    for (const auto& [name, count] : names)
        if (count > 1) out << QString("%1 is equipped %2 times").arg(qs(name)).arg(count);
    for (const auto& [name, count] : fateCounts(build))
        if (const nlohmann::json* f = fateNamed(fates, name); f && f->value("kind", "") == "Dual Kismet" && count < 2)
            out << QString("%1 needs a second copy on the pact page to work").arg(qs(name));
    return out;
}

PactEditor::PactEditor(const nlohmann::json& pacts, const nlohmann::json& fates, QWidget* parent)
    : QWidget(parent), pacts_(pacts), fates_(fates) {
    auto* outer = new QVBoxLayout(this);
    warnings_ = new QLabel;
    warnings_->setWordWrap(true);
    warnings_->setStyleSheet("color: #e05555");
    outer->addWidget(warnings_);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);   // three columns share the width
    auto* content = new QWidget;
    auto* columns = new QHBoxLayout(content);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    QStringList battle;
    for (auto it = pacts_.begin(); it != pacts_.end(); ++it)
        if (it->value("type", "") != "Drop") battle << qs(it.key());
    battle.sort();
    QStringList microFates, mediumFates;
    for (const auto& f : fates_) {
        if (f.value("slot", "") == "micro") microFates << qs(f.value("name", ""));
        if (f.value("slot", "") == "medium") mediumFates << qs(f.value("name", ""));
    }
    microFates.removeDuplicates();
    mediumFates.removeDuplicates();

    for (int i = 0; i < 3; ++i) {
        Slot& s = slots_[i];
        s.box = new QGroupBox(QString("Pactspirit %1").arg(i + 1));
        auto* v = new QVBoxLayout(s.box);
        auto* head = new QFormLayout;
        head->setRowWrapPolicy(QFormLayout::WrapLongRows);
        s.pact = new QComboBox;
        makeSearchable(s.pact);
        s.pact->addItem("(none)", QString());
        s.pact->addItem("(custom lines)", "custom");
        for (const QString& b : battle) s.pact->addItem(b, b);
        s.level = new QSpinBox;
        s.level->setRange(1, 6);
        s.major = new QLabel;
        s.major->setWordWrap(true);
        head->addRow("Pactspirit", s.pact);
        head->addRow("Level (major node only)", s.level);
        head->addRow("Major node", s.major);
        v->addLayout(head);

        s.branch = new QWidget;
        auto* branch = new QFormLayout(s.branch);
        branch->setContentsMargins(0, 0, 0, 0);
        branch->setRowWrapPolicy(QFormLayout::WrapAllRows);
        // Shown in the in-game order: two Micro nodes, then a Medium node, three times.
        for (int n : {0, 1, 6, 2, 3, 7, 4, 5, 8}) {
            s.nodeName[n] = new QLabel;
            s.nodeName[n]->setWordWrap(true);
            s.nodeFate[n] = new QComboBox;
            makeSearchable(s.nodeFate[n]);
            s.nodeFate[n]->addItem("(original node)", QString());
            for (const QString& f : n < 6 ? microFates : mediumFates) s.nodeFate[n]->addItem(f, f);
            s.nodeRoll[n] = new RollEditor;
            auto* box = new QVBoxLayout;
            box->addWidget(s.nodeName[n]);
            box->addWidget(s.nodeFate[n]);
            box->addWidget(s.nodeRoll[n]);
            branch->addRow(n < 6 ? QString("Micro %1").arg(n + 1) : QString("Medium %1").arg(n - 5), box);
            connect(s.nodeFate[n], &QComboBox::currentIndexChanged, this, [this, i] {
                if (!updating_) slotEdited(i);
            });
            connect(s.nodeRoll[n], &RollEditor::changed, this, [this, i] {
                if (!updating_) slotEdited(i);
            });
        }
        s.undetermined = new QComboBox;
        s.undetermined->addItem("(none: +6% damage)", QString());
        for (const Variant& var : kVariants) s.undetermined->addItem(QString("Undetermined Fate: %1").arg(var.name), var.name);
        branch->addRow("Undetermined slot", s.undetermined);
        for (int e = 0; e < 5; ++e) {
            s.extraFate[e] = new QComboBox;
            makeSearchable(s.extraFate[e]);
            s.extraRoll[e] = new RollEditor;
            auto* box = new QVBoxLayout;
            box->addWidget(s.extraFate[e]);
            box->addWidget(s.extraRoll[e]);
            branch->addRow(QString("Fate slot %1").arg(e + 1), box);
            connect(s.extraFate[e], &QComboBox::currentIndexChanged, this, [this, i] {
                if (!updating_) slotEdited(i);
            });
            connect(s.extraRoll[e], &RollEditor::changed, this, [this, i] {
                if (!updating_) slotEdited(i);
            });
        }
        connect(s.undetermined, &QComboBox::currentIndexChanged, this, [this, i] {
            if (!updating_) slotEdited(i);
        });
        v->addWidget(s.branch);

        s.custom = new QWidget;
        auto* customLayout = new QVBoxLayout(s.custom);
        customLayout->setContentsMargins(0, 0, 0, 0);
        customLayout->addWidget(new QLabel("Lines, one per line, as shown in game"));
        s.customLines = new QPlainTextEdit;
        customLayout->addWidget(s.customLines);
        v->addWidget(s.custom);
        v->addStretch(1);
        s.box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        columns->addWidget(s.box, 1);

        connect(s.pact, &QComboBox::currentIndexChanged, this, [this, i] {
            if (!updating_) slotEdited(i);
        });
        connect(s.level, &QSpinBox::valueChanged, this, [this, i] {
            if (!updating_) slotEdited(i);
        });
        connect(s.customLines, &QPlainTextEdit::textChanged, this, [this, i] {
            if (!updating_) slotEdited(i);
        });
    }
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
    for (int i = 0; i < 3; ++i) showSlot(i);
    finish();
}

nlohmann::json& PactEditor::entry(int i) { return (*build_)["pactspirits"][i]; }

void PactEditor::showSlot(int i) {
    const bool wasUpdating = updating_;
    updating_ = true;
    Slot& s = slots_[i];
    const nlohmann::json& p = entry(i);
    const std::string kind = p.value("kind", "custom");
    const std::string name = p.value("name", "");
    const bool pact = kind == "pact" && pacts_.contains(name);
    const bool custom = !pact && (!name.empty() || !p.value("lines", nlohmann::json::array()).empty());
    s.pact->setCurrentIndex(pact ? std::max(0, s.pact->findData(qs(name))) : custom ? 1 : 0);
    s.box->setTitle(QString("Pactspirit %1%2").arg(i + 1).arg(name.empty() ? QString() : ": " + qs(name)));
    s.branch->setVisible(pact);
    s.level->setEnabled(pact);
    s.custom->setVisible(custom);
    QStringList lines;
    for (const auto& l : p.value("lines", nlohmann::json::array())) lines << qs(l.get<std::string>());
    s.customLines->setPlainText(lines.join('\n'));
    s.major->clear();
    if (pact) {
        const auto& pactData = pacts_[name];
        s.level->setValue(std::clamp(p.value("level", 6), 1, 6));
        QStringList major;
        for (const auto& l : pactData["levels"].value(std::to_string(s.level->value()), nlohmann::json::array()))
            major << qs(l.get<std::string>());
        s.major->setText(major.join("\n"));
        const auto nodes = branchNodes(pactData);
        const auto chosen = p.value("fates", nlohmann::json::object());
        for (int n = 0; n < 9; ++n) {
            QStringList nodeLines;
            if (n < static_cast<int>(nodes.size()))
                for (const auto& l : (*nodes[n])["lines"]) nodeLines << qs(l.get<std::string>());
            s.nodeName[n]->setText(n < static_cast<int>(nodes.size()) ? "<b>" + qs((*nodes[n]).value("name", "")) + "</b>: " +
                                                                            nodeLines.join("; ")
                                                                      : QString());
            const std::string key = std::to_string(n);
            const QString fate = chosen.contains(key) ? qs(chosen[key].value("name", "")) : QString();
            s.nodeFate[n]->setCurrentIndex(std::max(0, s.nodeFate[n]->findData(fate)));
            QStringList texts;
            if (const nlohmann::json* f = fateNamed(fates_, fate.toStdString()))
                for (const auto& l : (*f)["lines"]) texts << qs(l.get<std::string>());
            std::vector<double> values;
            if (chosen.contains(key))
                for (const auto& v : chosen[key].value("values", nlohmann::json::array())) values.push_back(v.get<double>());
            s.nodeRoll[n]->setText(texts.join(" | "), values);
        }
        const auto und = p.value("undetermined", nlohmann::json::object());
        const Variant* var = variantNamed(und.value("variant", ""));
        s.undetermined->setCurrentIndex(var ? std::max(0, s.undetermined->findData(qs(var->name))) : 0);
        const auto slotsSaved = und.value("slots", nlohmann::json::array());
        for (int e = 0; e < 5; ++e) {
            const bool open = var && e < var->medium + var->micro;
            const bool mediumSlot = var && e < var->medium;
            QComboBox* box = s.extraFate[e];
            box->clear();
            box->addItem("(empty)", QString());
            for (const auto& f : fates_)
                if (f.value("slot", "") == (mediumSlot ? "medium" : "micro")) box->addItem(qs(f.value("name", "")), qs(f.value("name", "")));
            box->setVisible(open);
            s.extraRoll[e]->setVisible(open);
            const nlohmann::json saved = e < static_cast<int>(slotsSaved.size()) ? slotsSaved[e] : nlohmann::json();
            const QString fate = saved.is_object() ? qs(saved.value("name", "")) : QString();
            box->setCurrentIndex(std::max(0, box->findData(fate)));
            QStringList texts;
            if (const nlohmann::json* f = fateNamed(fates_, fate.toStdString()))
                for (const auto& l : (*f)["lines"]) texts << qs(l.get<std::string>());
            std::vector<double> values;
            if (saved.is_object())
                for (const auto& v : saved.value("values", nlohmann::json::array())) values.push_back(v.get<double>());
            s.extraRoll[e]->setText(texts.join(" | "), values);
        }
    }
    updating_ = wasUpdating;
}

void PactEditor::slotEdited(int i) {
    if (!build_) return;
    Slot& s = slots_[i];
    nlohmann::json& p = entry(i);
    const QString chosenPact = s.pact->currentData().toString();
    if (chosenPact.isEmpty()) {
        p = {{"name", ""}, {"kind", "custom"}, {"lines", nlohmann::json::array()}};
    } else if (chosenPact == "custom") {
        if (p.value("kind", "") == "pact") p = {{"name", p.value("name", "")}, {"kind", "custom"}};
        nlohmann::json lines = nlohmann::json::array();
        for (const QString& l : s.customLines->toPlainText().split('\n'))
            if (!l.trimmed().isEmpty()) lines.push_back(l.trimmed().toStdString());
        p["lines"] = lines;
    } else if (p.value("name", "") != chosenPact.toStdString() || p.value("kind", "") != "pact") {
        // A newly chosen Pactspirit starts with its own nodes at level 6.
        p = {{"name", chosenPact.toStdString()}, {"kind", "pact"}, {"level", 6}, {"fates", nlohmann::json::object()}};
    } else {
        p["level"] = s.level->value();
        nlohmann::json fates = nlohmann::json::object();
        for (int n = 0; n < 9; ++n)
            if (!s.nodeFate[n]->currentData().toString().isEmpty())
                fates[std::to_string(n)] = {{"name", s.nodeFate[n]->currentData().toString().toStdString()},
                                            {"values", s.nodeRoll[n]->values()}};
        p["fates"] = fates;
        const QString variant = s.undetermined->currentData().toString();
        if (variant.isEmpty()) {
            p.erase("undetermined");
        } else {
            const bool variantChanged = p.value("undetermined", nlohmann::json::object()).value("variant", "") != variant.toStdString();
            nlohmann::json extra = nlohmann::json::array();
            for (int e = 0; e < 5; ++e) {
                if (variantChanged || !s.extraFate[e]->isVisibleTo(this) || s.extraFate[e]->currentData().toString().isEmpty()) {
                    extra.push_back(nullptr);
                    continue;
                }
                extra.push_back({{"name", s.extraFate[e]->currentData().toString().toStdString()},
                                 {"values", s.extraRoll[e]->values()}});
            }
            p["undetermined"] = {{"variant", variant.toStdString()}, {"slots", extra}};
        }
    }
    finish();
    showSlot(i);
    emit changed();
}

// Recomputes lines for the whole page (Dual Kismets depend on all three) and the warnings.
void PactEditor::finish() {
    writeLines(*build_, pacts_, fates_);
    for (int i = 0; i < 3; ++i)
        if (entry(i).value("kind", "") == "pact") {
            QStringList lines;
            for (const auto& l : entry(i).value("lines", nlohmann::json::array())) lines << qs(l.get<std::string>());
            slots_[i].box->setToolTip("<b>Lines</b><br>" + lines.join("<br>").toHtmlEscaped().replace("&lt;br&gt;", "<br>"));
        }
    const QStringList issues = problems(*build_, fates_);
    warnings_->setText(issues.join("\n"));
    warnings_->setVisible(!issues.isEmpty());
}
