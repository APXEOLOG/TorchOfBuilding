#include "SkillPicker.h"

#include "SkillBoard.h"
#include "SkillCard.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QEnterEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

#include "tob/Upgrades.h"

#include <algorithm>
#include <cmath>

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

constexpr int kTileWidth = 128;
constexpr int kTileHeight = 132;
constexpr int kTileGap = 8;

QPainterPath hexPath(QPointF c, double r) {
    QPainterPath p;
    for (int i = 0; i < 6; ++i) {
        const double a = M_PI / 180.0 * (60.0 * i - 90.0);   // pointy top, as the game's
        const QPointF v(c.x() + r * std::cos(a), c.y() + r * std::sin(a));
        if (i == 0) p.moveTo(v);
        else p.lineTo(v);
    }
    p.closeSubpath();
    return p;
}

// A skill's icon in a hexagon of radius r, framed; its colour when it has no picture.
void drawHexIcon(QPainter& p, QPointF c, double r, const QPixmap& icon, const QColor& colour, bool lit = false) {
    const QPainterPath hex = hexPath(c, r);
    QLinearGradient fill(c.x(), c.y() - r, c.x(), c.y() + r);
    fill.setColorAt(0, colour.lighter(130));
    fill.setColorAt(1, colour.darker(190));
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawPath(hex);
    if (!icon.isNull()) {
        p.save();
        p.setClipPath(hexPath(c, r - 1.5));
        p.drawPixmap(QRectF(c.x() - r * 0.95, c.y() - r * 0.95, r * 1.9, r * 1.9), icon, icon.rect());
        p.restore();
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(lit ? QColor(255, 214, 120) : QColor(220, 228, 240, 170), lit ? 2.2 : 1.2));
    p.drawPath(hex);
}

QString changeText(double change) {
    if (std::isnan(change)) return {};
    if (std::abs(change) < 0.00005) return QString::fromUtf8("±0%");
    return QString("%1%2%").arg(change > 0 ? "+" : "").arg(change * 100.0, 0, 'f', std::abs(change) < 0.1 ? 2 : 1);
}

} // namespace

// One skill in the picker's grid: its icon in a hexagon, its name under it (two lines at most) and its DPS change.
class SkillTile : public QAbstractButton {
public:
    SkillTile(const QString& name, const nlohmann::json* card, double change, QWidget* parent)
        : QAbstractButton(parent), name_(name), card_(card), change_(change) {
        setFixedSize(kTileWidth, kTileHeight);
        setCursor(Qt::PointingHandCursor);
        icon_ = skillIcon(card, name);
        colour_ = skillColor(card);
        if (card)
            for (const auto& t : card->value("tags", nlohmann::json::array()))
                if (t.is_string()) tags_ << qs(t.get<std::string>());
        // Searched text: the name and the card's lines.
        haystack_ = name;
        if (card)
            for (const auto& block : card->value("description", nlohmann::json::array()))
                for (const auto& l : block)
                    if (l.is_string()) haystack_ += "\n" + qs(l.get<std::string>());
    }
    QString name() const { return name_; }
    const nlohmann::json* card() const { return card_; }
    const QStringList& tags() const { return tags_; }
    bool matches(const QString& text) const { return text.isEmpty() || haystack_.contains(text, Qt::CaseInsensitive); }
    void setQueued(bool queued) {
        queued_ = queued;
        update();
    }
    double change() const { return change_; }
    void setChange(double change) {
        change_ = change;
        stale_ = false;
        update();
    }
    void setStale() {   // the number is being worked out again: shown dimmed till it comes
        stale_ = true;
        update();
    }
    std::function<void(SkillTile*)> onEnter;
    std::function<void()> onLeave;

protected:
    void enterEvent(QEnterEvent*) override {
        hover_ = true;
        update();
        if (onEnter) onEnter(this);
    }
    void leaveEvent(QEvent*) override {
        hover_ = false;
        update();
        if (onLeave) onLeave();
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF box = QRectF(rect()).adjusted(1, 1, -1, -1);
        QLinearGradient bg(0, 0, 0, height());
        bg.setColorAt(0, hover_ ? QColor(58, 64, 80) : QColor(44, 48, 60));
        bg.setColorAt(1, hover_ ? QColor(36, 40, 52) : QColor(28, 31, 40));
        p.setBrush(bg);
        p.setPen(QPen(queued_ ? QColor(255, 206, 96) : hover_ ? QColor(170, 190, 220) : QColor(70, 76, 92), queued_ ? 2.0 : 1.0));
        p.drawRoundedRect(box, 4, 4);
        drawHexIcon(p, QPointF(width() / 2.0, 46), 32, icon_, colour_, queued_);
        // Name: centred, two lines at most.
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 1.02);
        p.setFont(f);
        p.setPen(QColor(232, 236, 244));
        const QRectF text(6, 84, width() - 12, height() - 88);
        const QFontMetrics fm(f);
        QString shown = name_;
        if (fm.boundingRect(text.toRect(), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, shown).height() > text.height())
            shown = fm.elidedText(shown, Qt::ElideRight, static_cast<int>(text.width() * 1.9));
        p.drawText(text, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, shown);
        // DPS change, top left (as the game's level corner).
        if (const QString c = std::isnan(change_) && stale_ ? QString::fromUtf8("…") : changeText(change_); !c.isEmpty()) {
            QFont small = font();
            small.setPointSizeF(small.pointSizeF() * 0.85);
            small.setBold(true);
            p.setFont(small);
            const int w = QFontMetrics(small).horizontalAdvance(c) + 10;
            const QRectF pill(3, 3, w, QFontMetrics(small).height() + 2);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(16, 18, 24, 220));
            p.drawRoundedRect(pill, 3, 3);
            QColor pen = change_ > 0.00005 ? QColor(110, 210, 120) : change_ < -0.00005 ? QColor(230, 110, 100) : QColor(160, 166, 180);
            if (stale_) pen.setAlpha(110);
            p.setPen(pen);
            p.drawText(pill, Qt::AlignCenter, c);
        }
        if (queued_) {   // a tick in the corner
            p.setPen(QPen(QColor(255, 206, 96), 2.2));
            p.drawLine(QPointF(width() - 22, 14), QPointF(width() - 16, 20));
            p.drawLine(QPointF(width() - 16, 20), QPointF(width() - 7, 8));
        }
    }

private:
    QString name_;
    const nlohmann::json* card_;
    double change_;
    QPixmap icon_;
    QColor colour_;
    QStringList tags_;
    QString haystack_;
    bool hover_ = false, queued_ = false, stale_ = false;
};

namespace {

// One of the skill's support slots in the strip: its number, the support on it (or the one going in, with what it
// replaces and the Energy it adds), gold when picks go in it. A click selects it; the corner cross undoes a change.
class StripSlot : public QAbstractButton {
public:
    StripSlot(int slot, const SkillPicker::Slot& now, const QString& pending, const nlohmann::json* card, double energy,
              bool over, bool target, QWidget* parent)
        : QAbstractButton(parent), slot_(slot), now_(now), pending_(pending), energy_(energy), over_(over), target_(target) {
        const QString shown = pending.isEmpty() ? now.name : pending;
        icon_ = shown.isEmpty() ? QPixmap() : skillIcon(card, shown);
        colour_ = shown.isEmpty() ? QColor(40, 46, 58) : skillColor(card);
        setFixedSize(124, 150);
        setCursor(now.locked ? Qt::ForbiddenCursor : Qt::PointingHandCursor);
        setToolTip(now.locked ? QString("Held by a trait")
                   : target  ? QString("Picks go in this slot; click to fill the free slots instead")
                             : QString("Click to change this slot's support"));
    }
    std::function<void()> onUndo;

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (!pending_.isEmpty() && undoBox().contains(e->position()) && onUndo) {
            onUndo();
            return;
        }
        if (now_.locked) return;
        QAbstractButton::mousePressEvent(e);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF box = QRectF(rect()).adjusted(1, 1, -1, -1);
        p.setBrush(target_ ? QColor(58, 50, 26, 200) : QColor(22, 26, 34, 200));
        p.setPen(QPen(target_ ? QColor(255, 206, 96) : !pending_.isEmpty() ? QColor(120, 200, 255) : QColor(52, 58, 72),
                      target_ ? 2.0 : 1.0));
        p.drawRoundedRect(box, 4, 4);
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 0.9);
        p.setFont(f);
        p.setPen(QColor(150, 160, 180));
        p.drawText(QRectF(0, 3, width(), 16), Qt::AlignHCenter, QString("Slot %1").arg(slot_ + 1));
        const QPointF c(width() / 2.0, 52);
        const QString shown = pending_.isEmpty() ? now_.name : pending_;
        if (shown.isEmpty()) {   // empty: a dashed hexagon
            p.setBrush(QColor(16, 19, 26));
            p.setPen(QPen(QColor(90, 100, 120), 1.2, Qt::DashLine));
            p.drawPath(hexPath(c, 32));
            p.setPen(QColor(110, 120, 140));
            QFont plus = font();
            plus.setPointSizeF(plus.pointSizeF() * 1.8);
            p.setFont(plus);
            p.drawText(QRectF(c.x() - 20, c.y() - 20, 40, 40), Qt::AlignCenter, "+");
            p.setFont(f);
        } else {
            drawHexIcon(p, c, 32, icon_, colour_, !pending_.isEmpty());
        }
        p.setPen(QColor(230, 234, 242));
        p.drawText(QRectF(3, 90, width() - 6, 18), Qt::AlignHCenter,
                   shown.isEmpty() ? QString("Empty") : QFontMetrics(f).elidedText(shown, Qt::ElideRight, width() - 8));
        QString line;
        QColor colour(140, 150, 166);
        if (now_.locked) line = "Trait";
        else if (!pending_.isEmpty()) {
            QFont bold = f;
            bold.setBold(true);
            p.setFont(bold);
            line = energy_ > 0 ? QString("+%1 Energy").arg(energy_) : QString("No Energy");
            colour = over_ ? QColor(230, 110, 100) : energy_ > 0 ? QColor(120, 200, 255) : QColor(140, 150, 166);
            if (!now_.name.isEmpty()) {   // what it replaces, above
                p.setFont(f);
                p.setPen(QColor(150, 130, 120));
                p.drawText(QRectF(3, 108, width() - 6, 18), Qt::AlignHCenter,
                           QFontMetrics(f).elidedText("for " + now_.name, Qt::ElideRight, width() - 8));
                p.setFont(bold);
            }
        } else if (!now_.name.isEmpty()) line = "Equipped";
        p.setPen(colour);
        p.drawText(QRectF(3, now_.name.isEmpty() || pending_.isEmpty() ? 108 : 126, width() - 6, 18), Qt::AlignHCenter, line);
        if (!pending_.isEmpty()) {   // undo cross
            const QRectF u = undoBox();
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(70, 30, 30, 220));
            p.drawEllipse(u);
            p.setPen(QPen(QColor(240, 170, 160), 1.6));
            p.drawLine(u.topLeft() + QPointF(5, 5), u.bottomRight() - QPointF(5, 5));
            p.drawLine(QPointF(u.right() - 5, u.top() + 5), QPointF(u.left() + 5, u.bottom() - 5));
        }
    }

private:
    QRectF undoBox() const { return QRectF(width() - 22, 4, 18, 18); }
    int slot_;
    SkillPicker::Slot now_;
    QString pending_;
    double energy_;
    bool over_, target_;
    QPixmap icon_;
    QColor colour_;
};

// The picked-for skill at the start of the strip, bigger.
class StripSkill : public QWidget {
public:
    StripSkill(const QString& name, const nlohmann::json* card, QWidget* parent) : QWidget(parent), name_(name) {
        icon_ = skillIcon(card, name);
        colour_ = skillColor(card);
        setFixedSize(132, 150);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        drawHexIcon(p, QPointF(width() / 2.0, 58), 46, icon_, colour_, true);
        QFont f = font();
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(240, 226, 190));
        p.drawText(QRectF(0, 112, width(), 22), Qt::AlignHCenter, QFontMetrics(f).elidedText(name_, Qt::ElideRight, width()));
    }

private:
    QString name_;
    QPixmap icon_;
    QColor colour_;
};

const char* kStyle = R"(
QDialog { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #1c2230, stop:1 #12151d); }
QLabel { color: #d6dbe6; background: transparent; }
QScrollBar:vertical { background: #12151d; width: 10px; margin: 0; border: none; }
QScrollBar::handle:vertical { background: #3a4252; border-radius: 4px; min-height: 30px; margin: 1px; }
QScrollBar::handle:vertical:hover { background: #c9a23a; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; border: none; background: none; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
QLabel#section { color: #9aa3b8; font-weight: bold; }
QLineEdit { background: #10131a; color: #e6e9f0; border: 1px solid #3a4152; border-radius: 3px; padding: 6px 8px; }
QLineEdit:focus { border-color: #c9a64a; }
QScrollArea { background: transparent; border: 1px solid #2c3242; }
QScrollArea > QWidget > QWidget { background: transparent; }
QPushButton { background: #232a38; color: #e6e9f0; border: 1px solid #3a4152; border-radius: 3px; padding: 6px 14px; }
QPushButton:hover { border-color: #8aa0c8; }
QPushButton#gold { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #e8c45a, stop:1 #b88f2a); color: #1a1408;
                   border: 1px solid #f2d27a; font-weight: bold; }
QPushButton#gold:disabled { background: #4a4430; color: #8a826a; border-color: #5a5440; }
QPushButton#danger { color: #f0a090; }
QPushButton#all { font-weight: bold; }
QPushButton#all:checked { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #e8c45a, stop:1 #b88f2a); color: #1a1408;
                          border: 1px solid #f2d27a; }
QWidget#strip { background: rgba(10, 12, 18, 160); border: 1px solid #2c3242; border-radius: 4px; }
)";

} // namespace

SkillPicker::SkillPicker(const nlohmann::json& skillData, const QString& title, std::vector<Option> options, QWidget* parent)
    : QDialog(parent), skillData_(skillData), options_(std::move(options)) {
    setWindowTitle(title);
    setStyleSheet(kStyle);
    resize(1120, 760);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 14, 16, 14);
    outer->setSpacing(10);

    auto* body = new QHBoxLayout;
    body->setSpacing(14);
    outer->addLayout(body, 1);

    // The shop: title, search and the grid.
    auto* shop = new QVBoxLayout;
    shop->setSpacing(8);
    auto* head = new QHBoxLayout;
    auto* heading = new QLabel(title);
    QFont big = heading->font();
    big.setPointSizeF(big.pointSizeF() * 1.35);
    big.setBold(true);
    heading->setFont(big);
    heading->setStyleSheet("color: #f0e2bc;");
    head->addWidget(heading);
    head->addStretch(1);
    count_ = new QLabel;
    count_->setObjectName("section");
    head->addWidget(count_);
    shop->addLayout(head);
    search_ = new QLineEdit;
    search_->setPlaceholderText("Search names and card text");
    search_->setClearButtonEnabled(true);
    connect(search_, &QLineEdit::textChanged, this, [this] { filter(); });
    shop->addWidget(search_);
    scroll_ = new QScrollArea;
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    grid_ = new QWidget;
    gridLayout_ = new QGridLayout(grid_);
    gridLayout_->setContentsMargins(kTileGap, kTileGap, kTileGap, kTileGap);
    gridLayout_->setSpacing(kTileGap);
    gridLayout_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    scroll_->setWidget(grid_);
    scroll_->viewport()->installEventFilter(this);
    shop->addWidget(scroll_, 1);
    body->addLayout(shop, 1);

    // Tiles, and the tags they carry (most common first) for the filter.
    std::map<QString, int> tagCount;
    for (const Option& o : options_) {
        const nlohmann::json* card = skillData_.contains(o.name.toStdString()) ? &skillData_[o.name.toStdString()] : nullptr;
        auto* tile = new SkillTile(o.name, card, o.change, grid_);
        for (const QString& t : tile->tags()) ++tagCount[t];
        tile->onEnter = [this](SkillTile* t) {
            const int level = levelOf ? levelOf(t->name()) : 20;
            SkillCard::showFor(t->card(), t->name(), level, QString(), QRect(t->mapToGlobal(QPoint(0, 0)), t->size()), nullptr,
                               t->screen());
        };
        tile->onLeave = [] { SkillCard::hideCard(); };
        connect(tile, &QAbstractButton::clicked, this, [this, tile] { tileClicked(tile->name()); });
        tiles_.push_back(tile);
    }

    // Tag filter: "All" at the start; picked tags show only the skills that have every one of them.
    auto* side = new QVBoxLayout;
    side->setSpacing(6);
    auto* tagHead = new QLabel("Tag Filter");
    tagHead->setObjectName("section");
    side->addWidget(tagHead);
    allTags_ = new QPushButton("All");
    allTags_->setObjectName("all");
    allTags_->setCheckable(true);
    allTags_->setChecked(true);
    allTags_->setToolTip("Show every skill");
    connect(allTags_, &QPushButton::clicked, this, [this] {
        for (auto& [tag, button] : tagButtons_) {
            const QSignalBlocker block(button);
            button->setChecked(false);
        }
        filter();
    });
    side->addWidget(allTags_);
    std::vector<std::pair<QString, int>> tags(tagCount.begin(), tagCount.end());
    std::stable_sort(tags.begin(), tags.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    auto* tagBox = new QWidget;
    auto* tagLayout = new QVBoxLayout(tagBox);
    tagLayout->setContentsMargins(0, 0, 0, 0);
    tagLayout->setSpacing(4);
    for (const auto& [tag, n] : tags) {
        auto* b = new QPushButton(QString("%1  (%2)").arg(tag).arg(n));
        b->setCheckable(true);
        const QColor c = tagColor(tag);
        b->setStyleSheet(QString("QPushButton { text-align: left; border-radius: 11px; padding: 3px 12px; color: %1; "
                                 "background: #171a21; border: 1px solid %2; }"
                                 "QPushButton:hover { border-color: %3; }"
                                 "QPushButton:checked { color: %4; background: %5; border: 1px solid %3; font-weight: bold; }")
                             .arg(c.darker(115).name(), c.darker(260).name(), c.name(), c.lighter(150).name(),
                                  c.darker(230).name()));
        b->setToolTip(QString("Show only skills with the %1 tag (with other picked tags: skills with all of them)").arg(tag));
        connect(b, &QPushButton::toggled, this, [this] { filter(); });
        tagButtons_[tag] = b;
        tagLayout->addWidget(b);
    }
    tagLayout->addStretch(1);
    auto* tagScroll = new QScrollArea;
    tagScroll->setWidgetResizable(true);
    tagScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tagScroll->setWidget(tagBox);
    tagScroll->setFixedWidth(210);
    side->addWidget(tagScroll, 1);
    body->addLayout(side);

    // Bottom: the support queue strip (support pickers), then the buttons.
    strip_ = new QWidget;
    strip_->setObjectName("strip");
    strip_->setAttribute(Qt::WA_StyledBackground);
    stripLayout_ = new QHBoxLayout(strip_);
    stripLayout_->setContentsMargins(10, 6, 10, 6);
    strip_->hide();
    outer->addWidget(strip_);
    auto* buttons = new QHBoxLayout;
    remove_btn_ = new QPushButton("Remove from slot");
    remove_btn_->setObjectName("danger");
    remove_btn_->hide();
    connect(remove_btn_, &QPushButton::clicked, this, [this] {
        remove_ = true;
        removeSlot_ = supports_ ? setup_.target : -1;
        accept();
    });
    buttons->addWidget(remove_btn_);
    buttons->addStretch(1);
    energyLabel_ = new QLabel;
    buttons->addWidget(energyLabel_);
    auto* cancel = new QPushButton("Cancel");
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);
    equip_ = new QPushButton("Equip");
    equip_->setObjectName("gold");
    equip_->hide();
    connect(equip_, &QPushButton::clicked, this, [this] {
        for (const Placement& p : placements()) picked_ << p.name;
        accept();
    });
    buttons->addWidget(equip_);
    outer->addLayout(buttons);

    connect(this, &QDialog::finished, this, [] { SkillCard::hideNow(); });
    filter();
    search_->setFocus();
}

SkillPicker::~SkillPicker() { stopRanking(true); }

void SkillPicker::setSupportSlots(SupportSetup setup) {
    supports_ = true;
    setup_ = std::move(setup);
    setup_.current.resize(5);
    setup_.energy.resize(5, 0.0);
    if (setup_.target >= 0 && (setup_.target >= 5 || setup_.current[setup_.target].locked)) setup_.target = -1;
    pending_.assign(5, QString());
    strip_->show();
    equip_->show();
    showSlots();
}

void SkillPicker::setRemovable(bool removable) { remove_btn_->setVisible(removable); }

// The slot the next pick goes in: the clicked one, else the first free one (-1: none).
int SkillPicker::activeSlot() const {
    if (!supports_) return -1;
    if (setup_.target >= 0) return setup_.target;
    for (int k = 0; k < 5; ++k)
        if (!setup_.current[k].locked && setup_.current[k].name.isEmpty() && pending_[k].isEmpty()) return k;
    return -1;
}

void SkillPicker::filter() {
    const QString text = search_->text().trimmed();
    const int active = activeSlot();
    int shown = 0;
    for (SkillTile* t : tiles_) {
        bool visible = t->matches(text);
        for (const auto& [tag, b] : tagButtons_)
            if (visible && b->isChecked() && !t->tags().contains(tag)) visible = false;
        // Supports with their own slot (Activation Medium: 1, Magnificent: 3, Noble: 5) show only when the next pick
        // goes in it (owner, 2026-11-02), or when one is picked (so it can be undone).
        if (visible && supports_ && setup_.requiredSlot)
            if (const int want = setup_.requiredSlot(t->name());
                want > 0 && want - 1 != active && std::find(pending_.begin(), pending_.end(), t->name()) == pending_.end())
                visible = false;
        t->setProperty("tobShown", visible);
        shown += visible;
    }
    count_->setText(QString("%1 of %2").arg(shown).arg(tiles_.size()));
    bool anyTag = false;
    for (const auto& [tag, b] : tagButtons_) anyTag |= b->isChecked();
    allTags_->setChecked(!anyTag);
    layoutTiles();
}

// As many tiles to a row as the grid's width takes.
void SkillPicker::layoutTiles() {
    const int width = scroll_->viewport()->width() - 2 * kTileGap;
    columns_ = std::max(1, (width + kTileGap) / (kTileWidth + kTileGap));
    while (QLayoutItem* item = gridLayout_->takeAt(0)) delete item;
    int i = 0;
    for (SkillTile* t : tiles_) {
        const bool visible = t->property("tobShown").toBool();
        t->setVisible(visible);
        if (!visible) continue;
        gridLayout_->addWidget(t, i / columns_, i % columns_);
        ++i;
    }
}

// The grid's viewport is resized after the dialog, so the columns are counted from it.
bool SkillPicker::eventFilter(QObject* watched, QEvent* e) {
    if (watched == scroll_->viewport() && e->type() == QEvent::Resize) {
        const int width = scroll_->viewport()->width() - 2 * kTileGap;
        if (std::max(1, (width + kTileGap) / (kTileWidth + kTileGap)) != columns_) layoutTiles();
    }
    return QDialog::eventFilter(watched, e);
}

void SkillPicker::tileClicked(const QString& name) {
    if (!supports_) {   // a skill: one pick
        picked_ = {name};
        accept();
        return;
    }
    note_.clear();
    if (const auto at = std::find(pending_.begin(), pending_.end(), name); at != pending_.end()) {   // a second click undoes it
        at->clear();
        showSlots();
        return;
    }
    const int target = setup_.target;
    const int want = setup_.requiredSlot ? setup_.requiredSlot(name) : 0;
    int k = -1;
    if (want > 0) {   // a support with its own slot goes there only
        const int own = want - 1;
        if (setup_.current[own].locked) note_ = QString("%1 goes in slot %2, which a trait holds.").arg(name).arg(want);
        else if (target >= 0 && target != own) note_ = QString("%1 only goes in slot %2.").arg(name).arg(want);
        else if (target < 0 && (!setup_.current[own].name.isEmpty() || !pending_[own].isEmpty()))
            note_ = QString("%1 goes in slot %2, which is in use: click that slot below to change it.").arg(name).arg(want);
        else k = own;
    } else if (target >= 0) {
        k = target;
    } else {
        for (int i = 0; i < 5 && k < 0; ++i)
            if (!setup_.current[i].locked && setup_.current[i].name.isEmpty() && pending_[i].isEmpty()) k = i;
        if (k < 0) note_ = "No free slot: click a slot below to change its support.";
    }
    // A support and its Precise or plain version cannot be on together (owner, 2026-11-22): not next to one in another slot,
    // on the skill or picked.
    if (k >= 0) {
        const std::string family = tob::skillFamily(skillData_, name.toStdString());
        for (int i = 0; i < 5 && k >= 0; ++i) {
            if (i == k) continue;
            const QString there = !pending_[i].isEmpty() ? pending_[i] : setup_.current[i].name;
            if (!there.isEmpty() && tob::skillFamily(skillData_, there.toStdString()) == family) {
                note_ = QString("%1 cannot go on with %2 (slot %3): change that slot instead.").arg(name, there).arg(i + 1);
                k = -1;
            }
        }
    }
    if (k >= 0) pending_[k] = name;
    showSlots();
}

std::vector<SkillPicker::Placement> SkillPicker::placements() const {
    std::vector<Placement> out;
    if (!supports_) return out;
    int used = -1;   // slots up to here are unlocked already
    for (int k = 0; k < 5; ++k)
        if (!setup_.current[k].name.isEmpty()) used = k;
    for (int k = 0; k < 5; ++k) {
        if (pending_[k].isEmpty()) continue;
        double e = 0.0;
        for (int j = used + 1; j <= k; ++j) e += setup_.energy[j];
        used = std::max(used, k);
        out.push_back({k, e, pending_[k]});
    }
    return out;
}

void SkillPicker::showSlots() {
    while (QLayoutItem* item = stripLayout_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    auto cardOf = [this](const QString& n) {
        return skillData_.contains(n.toStdString()) ? &skillData_[n.toStdString()] : nullptr;
    };
    stripLayout_->addWidget(new StripSkill(setup_.skill, cardOf(setup_.skill), strip_));
    const std::vector<Placement> places = placements();
    double total = 0.0, running = setup_.energyLeft;
    std::vector<double> energy(5, 0.0);
    std::vector<bool> over(5, false);
    for (const Placement& p : places) {
        total += p.energy;
        running -= p.energy;
        energy[p.slot] = p.energy;
        over[p.slot] = setup_.energyLeft >= 0 && running < 0;
    }
    for (int k = 0; k < 5; ++k) {
        const QString shown = pending_[k].isEmpty() ? setup_.current[k].name : pending_[k];
        auto* slot = new StripSlot(k, setup_.current[k], pending_[k], cardOf(shown), energy[k], over[k], setup_.target == k, strip_);
        connect(slot, &QAbstractButton::clicked, this, [this, k] {
            if (setup_.current[k].locked) return;   // what a trait or an item placed stays
            setup_.target = setup_.target == k ? -1 : k;
            note_.clear();
            showSlots();
        });
        slot->onUndo = [this, k] {
            pending_[k].clear();
            note_.clear();
            showSlots();
        };
        stripLayout_->addWidget(slot);
    }

    // Slots fill in order: a change that leaves an empty slot before a used one waits for it.
    auto gapIn = [](const std::vector<bool>& filled) {
        bool empty = false;
        for (bool f : filled) {
            if (!f) empty = true;
            else if (empty) return true;
        }
        return false;
    };
    std::vector<bool> now(5), after(5);
    int firstEmpty = -1;
    for (int k = 0; k < 5; ++k) {
        now[k] = !setup_.current[k].name.isEmpty();
        after[k] = now[k] || !pending_[k].isEmpty();
    }
    const bool gap = gapIn(after) && !gapIn(now);
    for (int k = 0; k < 5 && gap && firstEmpty < 0; ++k)
        if (!after[k]) firstEmpty = k;

    QString hint = note_;
    if (hint.isEmpty() && gap) hint = QString("Slot %1 is empty: slots fill in order, so fill it first.").arg(firstEmpty + 1);
    if (hint.isEmpty())
        hint = setup_.target >= 0
                   ? QString("Picks go in slot %1. Click it again to fill the free slots instead.").arg(setup_.target + 1)
                   : QString("Picks fill the free slots in order. Click a slot to change only its support.");
    auto* label = new QLabel(hint);
    label->setWordWrap(true);
    label->setMinimumWidth(160);
    label->setStyleSheet(note_.isEmpty() && !gap ? "color: #8d94a8;" : "color: #e6a070;");
    stripLayout_->addWidget(label, 1);

    for (SkillTile* t : tiles_) t->setQueued(std::find(pending_.begin(), pending_.end(), t->name()) != pending_.end());
    filter();   // the slot the next pick goes in decides which own-slot supports show
    rerank();
    QString text = QString("Energy: <b>+%1</b>").arg(total);
    if (setup_.energyLeft >= 0)
        text += QString(" of %1 left").arg(setup_.energyLeft) +
                (total > setup_.energyLeft ? QString(" <span style='color:#e66e64'>(not enough)</span>") : QString());
    energyLabel_->setText(text);
    equip_->setEnabled(!places.empty() && !gap);
    equip_->setText(places.size() > 1 ? QString("Equip %1").arg(places.size()) : QString("Equip"));
    const int t = setup_.target;
    const bool removable = t >= 0 && !setup_.current[t].name.isEmpty() && setup_.current[t].removable;
    remove_btn_->setVisible(removable);
    if (removable) remove_btn_->setText(QString("Remove %1").arg(setup_.current[t].name));
}

void SkillPicker::setRanker(Ranker ranker, int openedSlot) {
    ranker_ = std::move(ranker);
    // The changes the options came with are those for the opened slot with nothing picked.
    // Only when every option came with one: else they are worked out here (a support the slot's own list left out).
    std::map<QString, double> opened;
    bool complete = true;
    for (const Option& o : options_) {
        opened[o.name] = o.change;
        complete = complete && !std::isnan(o.change);
    }
    if (complete) {
        rankCache_[QString::number(openedSlot) + "|"] = std::move(opened);
        rankKey_ = QString::number(openedSlot) + "|";
    }
    rerank();
}

void SkillPicker::stopRanking(bool waitAll) {
    if (rankCancel_) *rankCancel_ = true;
    if (rankThread_.joinable()) rankCancelled_.emplace_back(std::move(rankThread_), rankDone_);
    // The window never waits for a cancelled run: finished ones join at once, the others later or when closing.
    std::erase_if(rankCancelled_, [waitAll](auto& job) {
        if (!waitAll && !*job.second) return false;
        job.first.join();
        return true;
    });
}

// Works the tiles' changes out again when the slot the next pick goes in, or the picked supports, change; a run still
// going for an older state is stopped. Known states come from the cache at once.
void SkillPicker::rerank() {
    if (!ranker_) return;
    const int slot = activeSlot();
    QString key = QString::number(slot) + "|";
    for (const Placement& p : placements()) key += QString("%1:%2;").arg(p.slot).arg(p.name);
    if (key == rankKey_) return;
    rankKey_ = key;
    if (const auto known = rankCache_.find(key); known != rankCache_.end()) {
        stopRanking();
        setChanges(known->second);
        return;
    }
    stopRanking();
    QStringList names;
    for (SkillTile* t : tiles_) {
        names << t->name();
        t->setStale();
    }
    RankJob job = ranker_(slot, placements(), names);
    if (!job) return;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);
    rankCancel_ = cancel;
    rankDone_ = done;
    rankThread_ = std::thread([this, job = std::move(job), cancel, done, key] {
        struct Done {
            std::atomic<bool>& flag;
            ~Done() { flag = true; }
        } finished{*done};
        std::map<QString, double> changes = job(*cancel);
        if (*cancel) return;
        // Back on the window's thread (dropped with the window: its destructor stops and joins every run first).
        QMetaObject::invokeMethod(this, [this, changes = std::move(changes), key] {
            rankCache_[key] = changes;
            if (key != rankKey_) return;
            setChanges(changes);
        }, Qt::QueuedConnection);
    });
}

// The tiles were sorted by the changes they opened with; when the live ones come in (owner, 2026-11-22: a support with
// the bigger gain sat at the bottom, having opened with none), they are sorted again: best first, unknown last.
void SkillPicker::setChanges(const std::map<QString, double>& changes) {
    for (SkillTile* t : tiles_) {
        const auto c = changes.find(t->name());
        t->setChange(c != changes.end() ? c->second : std::numeric_limits<double>::quiet_NaN());
    }
    std::stable_sort(tiles_.begin(), tiles_.end(), [](const SkillTile* a, const SkillTile* b) {
        if (std::isnan(a->change()) || std::isnan(b->change())) return !std::isnan(a->change()) && std::isnan(b->change());
        return a->change() > b->change();
    });
    layoutTiles();
}

void SkillPicker::waitRanksForTest() {
    if (rankThread_.joinable()) rankThread_.join();
    QCoreApplication::sendPostedEvents(this);
}

double SkillPicker::changeForTest(const QString& name) const {
    for (const SkillTile* t : tiles_)
        if (t->name() == name) return t->change();
    return std::numeric_limits<double>::quiet_NaN();
}

QStringList SkillPicker::shownForTest() const {
    QStringList out;
    for (const SkillTile* t : tiles_)
        if (t->property("tobShown").toBool()) out << t->name();
    return out;
}

QStringList SkillPicker::tagsForTest() const {
    QStringList out;
    for (const auto& [tag, b] : tagButtons_) out << tag;
    return out;
}

void SkillPicker::searchForTest(const QString& text) { search_->setText(text); }

void SkillPicker::setTagPickedForTest(const QString& tag, bool picked) {
    if (const auto b = tagButtons_.find(tag); b != tagButtons_.end()) b->second->setChecked(picked);
}

void SkillPicker::allTagsForTest() { allTags_->click(); }

void SkillPicker::clickForTest(const QString& name) {
    for (SkillTile* t : tiles_)
        if (t->name() == name) t->click();
}

void SkillPicker::clickSlotForTest(int slot) {
    for (int i = 0; i < stripLayout_->count(); ++i)
        if (auto* w = dynamic_cast<StripSlot*>(stripLayout_->itemAt(i)->widget()); w && slot-- == 0) w->click();
}

QString SkillPicker::noteForTest() const { return note_; }

bool SkillPicker::canEquipForTest() const { return equip_->isEnabled(); }

// Per slot: what it shows ("name" or "new<-old"), "-" when empty.
QStringList SkillPicker::stripForTest() const {
    QStringList out;
    for (int k = 0; k < 5 && supports_; ++k) {
        const QString& now = setup_.current[k].name;
        out << (pending_[k].isEmpty() ? (now.isEmpty() ? QString("-") : now) : pending_[k] + (now.isEmpty() ? "" : "<-" + now));
    }
    return out;
}
