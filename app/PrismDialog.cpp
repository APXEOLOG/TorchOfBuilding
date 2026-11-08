#include "PrismDialog.h"
#include "Searchable.h"

#include "CraftDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFrame>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

std::vector<double> valuesOf(const nlohmann::json& j) {
    std::vector<double> v;
    if (j.is_array())
        for (const auto& x : j) v.push_back(x.get<double>());
    return v;
}

QString shortLabel(const QString& text) {
    QString t = text;
    t.replace(" | ", "; ");
    return t.size() > 140 ? t.left(139) + "…" : t;
}

QStringList splitLines(const QString& resolved) {
    QStringList out;
    for (const QString& l : resolved.split(" | "))
        if (!l.trimmed().isEmpty()) out << l.trimmed();
    return out;
}

} // namespace

PrismDialog::PrismDialog(const nlohmann::json& prisms, const nlohmann::json& prism, QWidget* parent)
    : QDialog(parent), prisms_(prisms), old_(prism.is_object() ? prism : nlohmann::json::object()) {
    setWindowTitle(old_.empty() ? "Craft an Ethereal Prism" : "Ethereal Prism affixes");
    resize(820, 560);
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;

    rarity_ = new QComboBox;
    rarity_->addItem("Rare (purple): slots 1 and 2", "rare");
    rarity_->addItem("Legendary: slots 1, 2 and 3", "legendary");
    form->addRow("Rarity", rarity_);

    base_ = new QComboBox;
    makeSearchable(base_);
    const auto& bases = prisms_["base"];
    baseRoll_ = new RollEditor;
    form->addRow("Base affix", base_);
    form->addRow("", baseRoll_);

    area_ = new QComboBox;
    area_->addItem("(none)", QString());
    for (const auto& a : prisms_["area"]) area_->addItem(qs(a.get<std::string>()) + " (columns x rows)", qs(a.get<std::string>()));
    form->addRow("Slot 1: area", area_);

    slot2_ = new QComboBox;
    makeSearchable(slot2_);
    slot2_->addItem("(none)", QString());
    for (const auto& s : prisms_["slot2"]) slot2_->addItem(shortLabel(qs(s.get<std::string>())), qs(s.get<std::string>()));
    slot2Roll_ = new RollEditor;
    form->addRow("Slot 2: effect in the area", slot2_);
    form->addRow("", slot2Roll_);

    slot3_ = new QComboBox;
    makeSearchable(slot3_);
    slot3Roll_ = new RollEditor;
    form->addRow("Slot 3: legendary effect", slot3_);
    form->addRow("", slot3Roll_);

    extra_ = new QPlainTextEdit;
    extra_->setMaximumHeight(70);
    form->addRow("Other affixes (uncrafted prisms)", extra_);
    // Rows keep their own height (wrapped roll texts would share out a tall window's spare height as gaps).
    for (QWidget* roll : {static_cast<QWidget*>(baseRoll_), static_cast<QWidget*>(slot2Roll_), static_cast<QWidget*>(slot3Roll_)})
        roll->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(form);
    layout->addStretch(1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    // Restore the saved prism.
    rarity_->setCurrentIndex(old_.value("rarity", "legendary") == "rare" ? 0 : 1);
    fillBases();
    for (int i = 0; i < base_->count(); ++i)
        if (base_->itemData(i).toInt() >= 0 && bases[base_->itemData(i).toInt()].value("text", "") == old_.value("base_text", ""))
            base_->setCurrentIndex(i);
    area_->setCurrentIndex(std::max(0, area_->findData(qs(old_.value("area", "")))));
    slot2_->setCurrentIndex(std::max(0, slot2_->findData(qs(old_.value("slot2_text", "")))));
    fillSlot3();
    slot3_->setCurrentIndex(std::max(0, slot3_->findData(qs(old_.value("slot3_text", "")))));
    QStringList extra;
    for (const auto& l : old_.value("lines", nlohmann::json::array())) extra << qs(l.get<std::string>());
    extra_->setPlainText(extra.join('\n'));
    updateRolls();
    baseRoll_->setText(baseRoll_->text(), valuesOf(old_.value("base_values", nlohmann::json())));
    slot2Roll_->setText(slot2Roll_->text(), valuesOf(old_.value("slot2_values", nlohmann::json())));
    slot3Roll_->setText(slot3Roll_->text(), valuesOf(old_.value("slot3_values", nlohmann::json())));

    connect(rarity_, &QComboBox::currentIndexChanged, this, [this] {
        fillBases();
        fillSlot3();
        updateRolls();
    });
    connect(base_, &QComboBox::currentIndexChanged, this, [this] {
        fillSlot3();
        updateRolls();
    });
    for (QComboBox* box : {slot2_, slot3_}) connect(box, &QComboBox::currentIndexChanged, this, &PrismDialog::updateRolls);
}

// The base affixes a prism of this rarity can roll (owner): the ones that add to the core talent (Haze types)
// only come on rare prisms; replacements such as Spell Ripple or Hare's Agility on either.
void PrismDialog::fillBases() {
    const int keep = base_->count() ? base_->currentData().toInt() : -1;
    const bool legendary = rarity_->currentData().toString() == "legendary";
    const QSignalBlocker block(base_);
    base_->clear();
    base_->addItem("(none / not crafted)", -1);
    const auto& bases = prisms_["base"];
    for (std::size_t i = 0; i < bases.size(); ++i) {
        const std::string kind = bases[i].value("kind", "");
        if (legendary && kind == "addition") continue;
        QString label = kind == "replacement" ? "Replace core talent with " + qs(bases[i].value("core", ""))
                        : kind == "addition" ? "Add to core talent: " + qs(bases[i]["lines"].dump()).remove(QRegularExpression("[\\[\\]\"]"))
                                             : qs(bases[i].value("text", ""));
        base_->addItem(shortLabel(label), static_cast<int>(i));
    }
    base_->setCurrentIndex(std::max(0, base_->findData(keep)));
}

// Slot 3's legendary effects (owner): a core talent mutation only for the core talent the base affix brings
// ("[Spell Ripple] ..." with "Replace core talent with Spell Ripple"); the other effects with any base.
void PrismDialog::fillSlot3() {
    const QString keep = slot3_->count() ? slot3_->currentData().toString() : QString();
    const int b = base_->currentData().toInt();
    const std::string core = b >= 0 && prisms_["base"][b].value("kind", "") == "replacement" ? prisms_["base"][b].value("core", "") : "";
    const QSignalBlocker block(slot3_);
    slot3_->clear();
    slot3_->addItem("(none)", QString());
    for (const auto& s : prisms_["slot3"]) {
        const std::string text = s.value("text", "");
        if (s.value("kind", "") == "mutation" && (core.empty() || text.find("[" + core + "]") == std::string::npos)) continue;
        slot3_->addItem(shortLabel(qs(text)), qs(text));
    }
    slot3_->setCurrentIndex(std::max(0, slot3_->findData(keep)));
}

void PrismDialog::updateRolls() {
    const int b = base_->currentData().toInt();
    QString baseText;
    if (b >= 0) {
        const auto& base = prisms_["base"][b];
        if (base.value("kind", "") == "addition") {
            QStringList lines;
            for (const auto& l : base["lines"]) lines << qs(l.get<std::string>());
            baseText = lines.join(" | ");
        } else if (base.value("kind", "") == "replacement" && prisms_["replacements"].contains(base.value("core", ""))) {
            QStringList lines;
            for (const auto& l : prisms_["replacements"][base.value("core", "")]) lines << qs(l.get<std::string>());
            baseText = lines.join(" | ");
        }
    }
    if (baseText != baseRoll_->text()) baseRoll_->setText(baseText);
    if (slot2_->currentData().toString() != slot2Roll_->text()) slot2Roll_->setText(slot2_->currentData().toString());
    const bool legendary = rarity_->currentData().toString() == "legendary";
    slot3_->setEnabled(legendary);
    const QString slot3 = legendary ? slot3_->currentData().toString() : QString();
    if (slot3 != slot3Roll_->text()) slot3Roll_->setText(slot3);
}

nlohmann::json PrismDialog::prism() const {
    nlohmann::json p = {{"rarity", rarity_->currentData().toString().toStdString()}};
    if (old_.contains("slot")) p["slot"] = old_["slot"];   // an installed prism stays where it is
    QStringList extra;
    for (const QString& l : extra_->toPlainText().split('\n'))
        if (!l.trimmed().isEmpty()) extra << l.trimmed();
    p["lines"] = nlohmann::json::array();
    for (const QString& l : extra) p["lines"].push_back(l.toStdString());

    const std::string slot3Raw = slot3_->isEnabled() ? slot3_->currentData().toString().toStdString() : "";
    const bool mutation = slot3Raw.find("Mutated Core Talents") != std::string::npos;
    const int b = base_->currentData().toInt();
    if (b >= 0) {
        const auto& base = prisms_["base"][b];
        const std::string kind = base.value("kind", "");
        p["base_text"] = base.value("text", "");
        p["base_values"] = baseRoll_->values();
        nlohmann::json lines = nlohmann::json::array();
        for (const QString& l : splitLines(baseRoll_->resolved())) lines.push_back(l.toStdString());
        if (kind == "amplify") p["amplify"] = true;
        // A replacement core talent replaces the page's core talent; with a mutation in slot 3 it is
        // added on top instead, once (owner): the mutation's own text below brings it.
        else if (kind == "replacement" && !mutation) p["core_replace"] = lines;
        else if (kind != "replacement") p["core_add"] = lines;
        if (kind == "replacement" && !mutation) p["core"] = base.value("core", "");   // the page's only core option
    }
    if (!area_->currentData().toString().isEmpty()) p["area"] = area_->currentData().toString().toStdString();
    if (!slot2_->currentData().toString().isEmpty()) {
        p["slot2_text"] = slot2_->currentData().toString().toStdString();
        p["slot2_values"] = slot2Roll_->values();
        p["slot2"] = slot2Roll_->resolved().toStdString();
    }
    if (!slot3Raw.empty()) {
        p["slot3_text"] = slot3Raw;
        p["slot3_values"] = slot3Roll_->values();
        p["slot3"] = slot3Roll_->resolved().toStdString();
        // A mutation adds its named core talent's effect to the page's core talent.
        if (mutation) {
            static const QRegularExpression named(R"(\[[^\]]+\]\s*(.*)$)");
            const auto m = named.match(slot3Roll_->resolved());
            if (m.hasMatch()) {
                if (!p.contains("core_add")) p["core_add"] = nlohmann::json::array();
                for (const QString& l : splitLines(m.captured(1))) p["core_add"].push_back(l.toStdString());
            }
        }
    }
    // Named as in game: after the core talent a replacement brings, "Phantasmagoria" for the one that amplifies its
    // Random Affixes (tlidb's Ethereal_Prism_Phantasmagoria), else plain "Ethereal Prism".
    p["name"] = old_.value("name", "Ethereal Prism");
    if (b >= 0 && prisms_["base"][b].value("kind", "") == "replacement")
        p["name"] = "Ethereal Prism: " + prisms_["base"][b].value("core", "");
    else if (b >= 0 && prisms_["base"][b].value("kind", "") == "amplify")
        p["name"] = "Ethereal Prism: Phantasmagoria";
    else if (old_.value("name", "").rfind("Ethereal Prism: ", 0) == 0 && old_.value("base_text", "") != p.value("base_text", ""))
        p["name"] = "Ethereal Prism";
    return p;
}

// --- Prism inventory -----------------------------------------------------------------------------

QString prismName(const nlohmann::json& prism) {
    // A Phantasmagoria saved before it had its name: its base is "+75% to the effects of Random Affixes on this Prism".
    const std::string name = prism.value("name", "Ethereal Prism");
    if (name == "Ethereal Prism" && prism.value("base_text", "").find("to the effects of Random Affixes on this Prism") != std::string::npos)
        return "Ethereal Prism: Phantasmagoria";
    return qs(name);
}

QStringList prismSummary(const nlohmann::json& prism) {
    QStringList out;
    out << QString("%1 prism").arg(prism.value("rarity", "legendary") == "rare" ? "Rare" : "Legendary");
    out << "Effect Area: " + (prism.contains("area") ? qs(prism.value("area", "")) : QString("none"));
    if (prism.value("amplify", false)) out << "Base: " + qs(prism.value("base_text", ""));
    for (const auto& l : prism.value("core_replace", nlohmann::json::array())) out << "Replaces the core talent: " + qs(l.get<std::string>());
    for (const auto& l : prism.value("core_add", nlohmann::json::array())) out << "Core talent gains: " + qs(l.get<std::string>());
    for (const char* key : {"slot2", "slot3"})
        if (prism.contains(key)) out << qs(prism.value(key, ""));
    for (const auto& l : prism.value("lines", nlohmann::json::array())) out << qs(l.get<std::string>());
    return out;
}

PrismInventoryDialog::PrismInventoryDialog(const nlohmann::json& prisms, nlohmann::json& inventory, bool inverse,
                                           const QString& installed, bool canInstall, QWidget* parent)
    : QDialog(parent), prisms_(prisms), inventory_(inventory), inverse_(inverse), canInstall_(canInstall) {
    setWindowTitle(inverse ? "Select the Inverse Image" : "Select the Prism");
    resize(1000, 560);
    setStyleSheet("QDialog { background: #17151c; } QLabel { color: #e8e8e8; }");
    auto* layout = new QVBoxLayout(this);
    auto* note = new QLabel(installed.isEmpty() ? QString("Pick %1 and press Install, then click a talent to place it.")
                                                      .arg(inverse ? "an Inverse Image" : "a prism")
                                                : installed);
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet("QScrollArea { background: transparent; border: none; }");
    cards_ = new QWidget;
    cards_->setObjectName("prismCards");
    cards_->setStyleSheet("#prismCards { background: transparent; }");
    new QHBoxLayout(cards_);
    scroll->setWidget(cards_);
    layout->addWidget(scroll, 1);
    auto* buttons = new QHBoxLayout;
    auto* craft = new QPushButton(inverse ? "Add an Inverse Image..." : "Craft a new prism...");
    auto* close = new QPushButton("Close");
    buttons->addWidget(craft);
    buttons->addStretch(1);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(craft, &QPushButton::clicked, this, [this] {
        if (inverse_) {
            InverseDialog dialog(nlohmann::json::object(), this);
            if (dialog.exec() != QDialog::Accepted) return;
            inventory_.push_back(dialog.inverse());
        } else {
            PrismDialog dialog(prisms_, nlohmann::json::object(), this);
            if (dialog.exec() != QDialog::Accepted) return;
            inventory_.push_back(dialog.prism());
        }
        showCards();
    });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    showCards();
}

void PrismInventoryDialog::showCards() {
    auto* row = static_cast<QHBoxLayout*>(cards_->layout());
    while (QLayoutItem* item = row->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    if (inventory_.empty()) {
        auto* empty = new QLabel(inverse_ ? "No Inverse Images yet. Add one to install it." : "No prisms yet. Craft one to install it.");
        empty->setStyleSheet("QLabel { color: #9a9ea6; font-size: 15px; }");
        row->addWidget(empty);
    }
    for (int i = 0; i < static_cast<int>(inventory_.size()); ++i) {
        const nlohmann::json& prism = inventory_[i];
        // Card colours as in game: Inverse Images red, legendary prisms gold, rare ones purple.
        const bool legendary = prism.value("rarity", "legendary") != "rare";
        const QString border = inverse_ ? "#d04848" : legendary ? "#e0b040" : "#9a6fd0";
        const QString top = inverse_ ? "#7a2222" : legendary ? "#7a5a14" : "#4a2f6e";
        const QString ink = inverse_ ? "#ff8a80" : legendary ? "#f5cc55" : "#c9a0f0";
        auto* card = new QFrame;
        card->setObjectName("prismCard");
        card->setFixedWidth(300);
        card->setStyleSheet(QString("#prismCard { border: 2px solid %1; border-radius: 6px; background: qlineargradient(x1:0, y1:0, "
                                    "x2:0, y2:1, stop:0 %2, stop:0.35 #2a2622, stop:1 #1d1b1f); }")
                                .arg(border, top));
        auto* v = new QVBoxLayout(card);
        auto* title = new QLabel(inverse_ ? QString("Inverse Image") : prismName(prism));
        title->setWordWrap(true);
        title->setStyleSheet(QString("QLabel { color: %1; font-size: 18px; font-weight: bold; }").arg(ink));
        v->addWidget(title);
        const QStringList lines = inverse_ ? QStringList{"Prism"} + inverseSummary(prism) : prismSummary(prism);
        for (int k = 0; k < lines.size(); ++k) {
            auto* l = new QLabel((k >= 2 ? "◆ " : "") + lines[k]);
            l->setWordWrap(true);
            l->setStyleSheet(k == 1 ? "QLabel { color: #8fd0ff; }" : k == 0 ? "QLabel { color: #b8bcc4; }" : "QLabel { color: #e0e2e6; }");
            v->addWidget(l);
        }
        v->addStretch(1);
        auto* actions = new QHBoxLayout;
        auto* edit = new QPushButton("Edit");
        auto* drop = new QPushButton("Delete");
        auto* install = new QPushButton("Install");
        install->setObjectName(QString("install%1").arg(i));
        install->setEnabled(canInstall_);
        install->setStyleSheet("QPushButton { color: #1b1b1b; font-weight: bold; padding: 6px 18px; border: none; background: "
                               "qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #f0c040, stop:1 #e0a020); } QPushButton:hover { background: "
                               "qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #ffd866, stop:1 #f4b838); } QPushButton:pressed { "
                               "background: #c88a10; } QPushButton:disabled { color: #6a6e76; background: #3a3d44; }");
        install->setCursor(Qt::PointingHandCursor);
        actions->addWidget(edit);
        actions->addWidget(drop);
        actions->addStretch(1);
        actions->addWidget(install);
        v->addLayout(actions);
        connect(edit, &QPushButton::clicked, this, [this, i] {
            if (inverse_) {
                InverseDialog dialog(inventory_[i], this);
                if (dialog.exec() != QDialog::Accepted) return;
                inventory_[i] = dialog.inverse();
            } else {
                PrismDialog dialog(prisms_, inventory_[i], this);
                if (dialog.exec() != QDialog::Accepted) return;
                inventory_[i] = dialog.prism();
            }
            showCards();
        });
        connect(drop, &QPushButton::clicked, this, [this, i] {
            inventory_.erase(inventory_.begin() + i);
            showCards();
        });
        connect(install, &QPushButton::clicked, this, [this, i] {
            chosen_ = i;
            accept();
        });
        row->addWidget(card);
    }
    row->addStretch(1);
}

// --- Inverse Image -------------------------------------------------------------------------------

namespace {
const char* kInverseKeys[] = {"micro", "medium", "legendary"};
const char* kInverseNames[] = {"Micro", "Medium", "Legendary Medium"};
const int kInverseMax[] = {200, 100, 50};   // Tempered ranges (owner): -100 up to these
} // namespace

QStringList inverseSummary(const nlohmann::json& inverse) {
    QStringList out{"Effect Area: 3x3",
                    "Reflects all Talents within the range to the mirrored area. All Talents within the reflected area "
                    "have no prerequisites."};
    for (int i = 0; i < 3; ++i) {
        const double v = inverse.value(kInverseKeys[i], -100.0);
        out << QString("%1%2% all reflected %3 Talent Effects").arg(v >= 0 ? "+" : "").arg(v).arg(kInverseNames[i]);
    }
    return out;
}

InverseDialog::InverseDialog(const nlohmann::json& inverse, QWidget* parent)
    : QDialog(parent), old_(inverse.is_object() ? inverse : nlohmann::json::object()) {
    setWindowTitle("Inverse Image affixes");
    resize(560, 260);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Reflected talents' effect: -100% (nothing) unless the affix is Tempered."));
    auto* form = new QFormLayout;
    for (int i = 0; i < 3; ++i) {
        auto* row = new QHBoxLayout;
        tempered_[i] = new QCheckBox("Tempered");
        effect_[i] = new QSlider(Qt::Horizontal);
        effect_[i]->setRange(-100, kInverseMax[i]);
        auto* value = new QLabel;
        value->setMinimumWidth(110);
        const double saved = old_.value(kInverseKeys[i], -100.0);
        tempered_[i]->setChecked(saved > -100.0);
        effect_[i]->setValue(static_cast<int>(saved));
        effect_[i]->setEnabled(tempered_[i]->isChecked());
        auto show = [this, i, value] {
            value->setText(QString("%1%2%  (-100 to %3)").arg(effect_[i]->value() >= 0 ? "+" : "").arg(effect_[i]->value()).arg(kInverseMax[i]));
        };
        show();
        connect(effect_[i], &QSlider::valueChanged, value, show);
        connect(tempered_[i], &QCheckBox::toggled, effect_[i], [this, i](bool on) {
            effect_[i]->setEnabled(on);
            if (!on) effect_[i]->setValue(-100);
        });
        row->addWidget(tempered_[i]);
        row->addWidget(effect_[i], 1);
        row->addWidget(value);
        form->addRow(QString("Reflected %1 talents").arg(kInverseNames[i]), row);
    }
    layout->addLayout(form);
    layout->addStretch(1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

nlohmann::json InverseDialog::inverse() const {
    nlohmann::json j = {{"name", "Inverse Image"}};
    if (old_.contains("slot")) j["slot"] = old_["slot"];   // an installed one stays where it is
    for (int i = 0; i < 3; ++i) j[kInverseKeys[i]] = tempered_[i]->isChecked() ? static_cast<double>(effect_[i]->value()) : -100.0;
    return j;
}
