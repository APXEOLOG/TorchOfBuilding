#include "PrismDialog.h"
#include "Searchable.h"

#include "CraftDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

std::vector<double> valuesOf(const nlohmann::json& j) {
    std::vector<double> v;
    if (j.is_array())
        for (const auto& x : j) v.push_back(x.get<double>());
    return v;
}

// Grid cells holding a talent, as "Column 3, row 2: +6% Skill Area".
void fillSlots(QComboBox* box, const nlohmann::json& board, const nlohmann::json& skip) {
    for (const auto& n : board["nodes"]) {
        const int c = n.value("col", 0), r = n.value("row", 0);
        if (skip.is_array() && skip.size() == 2 && skip[0] == c && skip[1] == r) continue;
        const QString first = n.value("mods", nlohmann::json::array()).empty() ? qs(n.value("name", ""))
                                                                              : qs(n["mods"][0].get<std::string>());
        box->addItem(QString("Column %1, row %2: %3").arg(c + 1).arg(r + 1).arg(first), QVariantList{c, r});
    }
}

void selectSlot(QComboBox* box, const nlohmann::json& slot) {
    if (!slot.is_array() || slot.size() != 2) return;
    for (int i = 0; i < box->count(); ++i) {
        const QVariantList v = box->itemData(i).toList();
        if (v.size() == 2 && v[0].toInt() == slot[0].get<int>() && v[1].toInt() == slot[1].get<int>()) box->setCurrentIndex(i);
    }
}

nlohmann::json slotOf(const QComboBox* box) {
    const QVariantList v = box->currentData().toList();
    return v.size() == 2 ? nlohmann::json::array({v[0].toInt(), v[1].toInt()}) : nlohmann::json(nullptr);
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

PrismDialog::PrismDialog(const nlohmann::json& prisms, const nlohmann::json& board, const nlohmann::json& page,
                         QWidget* parent)
    : QDialog(parent), prisms_(prisms), old_(page.value("prism", nlohmann::json::object())) {
    setWindowTitle("Ethereal Prism: " + qs(board.value("name", "")));
    resize(820, 620);
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;

    slot_ = new QComboBox;
    fillSlots(slot_, board, page.contains("inverse") ? page["inverse"].value("slot", nlohmann::json()) : nlohmann::json());
    form->addRow("Slot (replaces this talent)", slot_);
    rarity_ = new QComboBox;
    rarity_->addItem("Rare (purple): slots 1 and 2", "rare");
    rarity_->addItem("Legendary: slots 1, 2 and 3", "legendary");
    form->addRow("Rarity", rarity_);

    base_ = new QComboBox;
    makeSearchable(base_);
    base_->addItem("(none / not crafted)", -1);
    const auto& bases = prisms_["base"];
    for (std::size_t i = 0; i < bases.size(); ++i) {
        const std::string kind = bases[i].value("kind", "");
        QString label = kind == "replacement" ? "Replace core talent with " + qs(bases[i].value("core", ""))
                        : kind == "addition" ? "Add to core talent: " + qs(bases[i]["lines"].dump()).remove(QRegularExpression("[\\[\\]\"]"))
                                             : qs(bases[i].value("text", ""));
        base_->addItem(shortLabel(label), static_cast<int>(i));
    }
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
    slot3_->addItem("(none)", QString());
    for (const auto& s : prisms_["slot3"]) slot3_->addItem(shortLabel(qs(s.value("text", ""))), qs(s.value("text", "")));
    slot3Roll_ = new RollEditor;
    form->addRow("Slot 3: legendary effect", slot3_);
    form->addRow("", slot3Roll_);

    extra_ = new QPlainTextEdit;
    extra_->setMaximumHeight(70);
    form->addRow("Other lines (uncrafted prisms)", extra_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QPushButton* remove = buttons->addButton("Remove prism", QDialogButtonBox::DestructiveRole);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(remove, &QPushButton::clicked, this, [this] {
        removed_ = true;
        accept();
    });

    // Restore the saved prism.
    selectSlot(slot_, old_.value("slot", nlohmann::json()));
    rarity_->setCurrentIndex(old_.value("rarity", "legendary") == "rare" ? 0 : 1);
    for (int i = 0; i < base_->count(); ++i)
        if (base_->itemData(i).toInt() >= 0 && bases[base_->itemData(i).toInt()].value("text", "") == old_.value("base_text", ""))
            base_->setCurrentIndex(i);
    area_->setCurrentIndex(std::max(0, area_->findData(qs(old_.value("area", "")))));
    slot2_->setCurrentIndex(std::max(0, slot2_->findData(qs(old_.value("slot2_text", "")))));
    slot3_->setCurrentIndex(std::max(0, slot3_->findData(qs(old_.value("slot3_text", "")))));
    QStringList extra;
    for (const auto& l : old_.value("lines", nlohmann::json::array())) extra << qs(l.get<std::string>());
    extra_->setPlainText(extra.join('\n'));
    updateRolls();
    baseRoll_->setText(baseRoll_->text(), valuesOf(old_.value("base_values", nlohmann::json())));
    slot2Roll_->setText(slot2Roll_->text(), valuesOf(old_.value("slot2_values", nlohmann::json())));
    slot3Roll_->setText(slot3Roll_->text(), valuesOf(old_.value("slot3_values", nlohmann::json())));

    for (QComboBox* box : {base_, slot2_, slot3_, rarity_})
        connect(box, &QComboBox::currentIndexChanged, this, &PrismDialog::updateRolls);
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
    if (removed_) return nullptr;
    nlohmann::json p = {{"name", old_.value("name", "Ethereal Prism")}, {"slot", slotOf(slot_)},
                        {"rarity", rarity_->currentData().toString().toStdString()}};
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
        // added on top instead (owner).
        else if (kind == "replacement" && !mutation) p["core_replace"] = lines;
        else p["core_add"] = lines;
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
    return p;
}

// --- Inverse Image -------------------------------------------------------------------------------

InverseDialog::InverseDialog(const nlohmann::json& board, const nlohmann::json& page, QWidget* parent) : QDialog(parent) {
    setWindowTitle("Inverse Image: " + qs(board.value("name", "")));
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Mirrors the 3x3 around its slot left-right and top-bottom. Reflected talents need no\n"
                                 "prerequisites; their effect is -100% (nothing) unless the line is Tempered."));
    auto* form = new QFormLayout;
    const nlohmann::json old = page.value("inverse", nlohmann::json::object());
    slot_ = new QComboBox;
    fillSlots(slot_, board, page.contains("prism") ? page["prism"].value("slot", nlohmann::json()) : nlohmann::json());
    selectSlot(slot_, old.value("slot", nlohmann::json()));
    form->addRow("Slot (replaces this talent)", slot_);
    // Tempered ranges (owner): Micro -100..200, Medium -100..100, Legendary Medium -100..50.
    const char* names[] = {"Micro talent effect", "Medium talent effect", "Legendary Medium talent effect"};
    const char* keys[] = {"micro", "medium", "legendary"};
    const double maxima[] = {200, 100, 50};
    for (int i = 0; i < 3; ++i) {
        auto* row = new QHBoxLayout;
        tempered_[i] = new QCheckBox("Tempered");
        effect_[i] = new QDoubleSpinBox;
        effect_[i]->setRange(-100, maxima[i]);
        effect_[i]->setSuffix(" %");
        const double value = old.value(keys[i], -100.0);
        tempered_[i]->setChecked(value > -100.0);
        effect_[i]->setValue(value);
        effect_[i]->setEnabled(tempered_[i]->isChecked());
        connect(tempered_[i], &QCheckBox::toggled, effect_[i], [this, i](bool on) {
            effect_[i]->setEnabled(on);
            if (!on) effect_[i]->setValue(-100);
        });
        row->addWidget(tempered_[i]);
        row->addWidget(effect_[i], 1);
        form->addRow(names[i], row);
    }
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QPushButton* remove = buttons->addButton("Remove Inverse Image", QDialogButtonBox::DestructiveRole);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(remove, &QPushButton::clicked, this, [this] {
        removed_ = true;
        accept();
    });
}

nlohmann::json InverseDialog::inverse() const {
    if (removed_) return nullptr;
    nlohmann::json j = {{"slot", slotOf(slot_)}};
    const char* keys[] = {"micro", "medium", "legendary"};
    for (int i = 0; i < 3; ++i) j[keys[i]] = tempered_[i]->isChecked() ? effect_[i]->value() : -100.0;
    return j;
}
